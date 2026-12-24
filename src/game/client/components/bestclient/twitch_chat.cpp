/* Copyright © 2026 BestProject Team */
#include "twitch_chat.h"

#include <base/mem.h>
#include <base/secure.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <game/client/components/chat.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cinttypes>
#include <memory>

#if !defined(CONF_PLATFORM_EMSCRIPTEN)
#include <curl/curl.h>
#endif

namespace
{
	constexpr ColorRGBA TWITCH_CHAT_COLOR = ColorRGBA(0.35f, 0.65f, 1.0f, 1.0f);
	constexpr int TWITCH_ANONYMOUS_SESSION_SECONDS = 20;
	constexpr int TWITCH_IDLE_PING_SECONDS = 240;
	constexpr int TWITCH_RESPONSE_TIMEOUT_SECONDS = 30;

#if !defined(CONF_PLATFORM_EMSCRIPTEN)
	int CheckStop(void *pData, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
	{
		return static_cast<std::atomic<bool> *>(pData)->load(std::memory_order_relaxed) ? 1 : 0;
	}
#endif
}

void CTwitchChat::OnUpdate()
{
	if(!m_WorkerRunning.load(std::memory_order_relaxed))
		return;

	FlushChatMessages();
}

void CTwitchChat::OnShutdown()
{
	Stop();
}

bool CTwitchChat::IsActive() const
{
	return m_WorkerRunning.load(std::memory_order_relaxed);
}

CTwitchChat::EState CTwitchChat::State() const
{
	return m_State.load(std::memory_order_relaxed);
}

void CTwitchChat::GetStatusText(char *pBuf, int BufSize) const
{
	if(!pBuf || BufSize <= 0)
		return;
	std::lock_guard<std::mutex> Lock(m_StatusMutex);
	const char *pStatus = m_aStatusText[0] ? BcLocalize(m_aStatusText) : BcLocalize("Not connected");
	if(m_aStatusDetail[0] == '\0')
		str_copy(pBuf, pStatus, BufSize);
	else if(State() == EState::Connected)
		str_format(pBuf, BufSize, "%s #%s | %" PRIu64 " %s", pStatus, m_aStatusDetail, m_ReceivedMessages.load(std::memory_order_relaxed), BcLocalize("msgs"));
	else
		str_format(pBuf, BufSize, "%s: %s", pStatus, m_aStatusDetail);
}

void CTwitchChat::SetStatus(const char *pMessage, const char *pDetail)
{
	if(!pMessage)
		return;

	std::lock_guard<std::mutex> Lock(m_StatusMutex);
	str_copy(m_aStatusText, pMessage);
	str_copy(m_aStatusDetail, pDetail);
}

void CTwitchChat::SetState(EState State)
{
	m_State.store(State, std::memory_order_relaxed);
}

void CTwitchChat::QueueChatMessage(const char *pName, const char *pText)
{
	if(!pName || !pText || pName[0] == '\0' || pText[0] == '\0')
		return;

	if(!m_MessageQueue.try_enqueue(SQueuedMessage{pName, pText}))
	{
		m_DroppedMessages.fetch_add(1, std::memory_order_relaxed);
	}
	m_ReceivedMessages.fetch_add(1, std::memory_order_relaxed);
}

void CTwitchChat::FlushChatMessages()
{
	SQueuedMessage Message;
	int Count = 0;
	while(Count < 16 && m_MessageQueue.try_dequeue(Message))
	{
		char aLine[MAX_CHAT_LENGTH];
		str_format(aLine, sizeof(aLine), "%s: %s", Message.m_Name.c_str(), Message.m_Text.c_str());
		GameClient()->m_Chat.AddColoredLine(aLine, TWITCH_CHAT_COLOR);
		++Count;
	}
}

bool CTwitchChat::ParseChannel(const char *pInput, char *pOut, int OutSize)
{
	if(!pInput || !pOut || OutSize <= 1)
		return false;

	char aBuf[256];
	str_copy(aBuf, pInput, sizeof(aBuf));

	char *pTrim = aBuf;
	while(*pTrim && str_isspace(*pTrim))
		++pTrim;
	str_utf8_trim_right(pTrim);
	if(pTrim[0] == '\0')
		return false;

	const char *p = pTrim;
	if(const char *pHttps = str_startswith_nocase(p, "https://"))
		p = pHttps;
	else if(const char *pHttp = str_startswith_nocase(p, "http://"))
		p = pHttp;

	if(const char *pWww = str_startswith_nocase(p, "www."))
		p = pWww;

	if(const char *pTwitch = str_startswith_nocase(p, "twitch.tv/"))
		p = pTwitch;

	while(*p == '/')
		++p;

	char aChannel[MAX_CHANNEL_LENGTH];
	int Len = 0;
	while(p[Len] && p[Len] != '/' && p[Len] != '?' && p[Len] != '#' && !str_isspace(p[Len]) && Len < MAX_CHANNEL_LENGTH - 1)
	{
		aChannel[Len] = (char)std::tolower((unsigned char)p[Len]);
		++Len;
	}
	aChannel[Len] = '\0';

	if(Len < 1 || Len > 25)
		return false;

	for(int i = 0; i < Len; ++i)
	{
		const unsigned char c = (unsigned char)aChannel[i];
		if(!(std::isalnum(c) || c == '_'))
			return false;
	}

	str_copy(pOut, aChannel, OutSize);
	return true;
}

bool CTwitchChat::ExtractTagValue(const char *pTags, const char *pKey, char *pOut, int OutSize)
{
	if(!pTags || !pKey || !pOut || OutSize <= 0)
		return false;

	pOut[0] = '\0';
	const int KeyLen = str_length(pKey);
	const char *p = pTags;
	while(*p)
	{
		const char *pEq = str_find(p, "=");
		if(!pEq)
			break;

		const int NameLen = (int)(pEq - p);
		const char *pValue = pEq + 1;
		const char *pNext = str_find(pValue, ";");
		const int ValueLen = pNext ? (int)(pNext - pValue) : str_length(pValue);

		if(NameLen == KeyLen && str_comp_nocase_num(p, pKey, KeyLen) == 0)
		{
			const int CopyLen = std::min(ValueLen, OutSize - 1);
			mem_copy(pOut, pValue, CopyLen);
			pOut[CopyLen] = '\0';
			return pOut[0] != '\0';
		}

		if(!pNext)
			break;
		p = pNext + 1;
	}
	return false;
}

void CTwitchChat::Start()
{
	char aChannel[MAX_CHANNEL_LENGTH];
	if(!ParseChannel(g_Config.m_BcTwitchChatNick, aChannel, sizeof(aChannel)))
	{
		SetState(EState::Error);
		SetStatus("Invalid Twitch nick");
		return;
	}

	Stop();

#if !defined(CONF_PLATFORM_EMSCRIPTEN)
	if(curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
	{
		SetState(EState::Error);
		SetStatus("Failed to initialize TLS");
		return;
	}
#endif

	SetStatus("Connecting...");
	m_State.store(EState::Connecting, std::memory_order_relaxed);
	m_ReceivedMessages.store(0, std::memory_order_relaxed);
	m_DroppedMessages.store(0, std::memory_order_relaxed);
	SQueuedMessage DummyMsg;
	while(m_MessageQueue.try_dequeue(DummyMsg))
	{
	}

	m_StopRequested.store(false, std::memory_order_relaxed);
	m_WorkerRunning.store(true, std::memory_order_relaxed);
	m_Worker = std::thread([this, Channel = std::string(aChannel)]() {
		WorkerMain(Channel);
	});
}

void CTwitchChat::Stop()
{
	m_StopRequested.store(true, std::memory_order_relaxed);
	if(m_Worker.joinable())
	{
		m_Worker.join();
#if !defined(CONF_PLATFORM_EMSCRIPTEN)
		curl_global_cleanup();
#endif
	}
	m_WorkerRunning.store(false, std::memory_order_relaxed);

	const EState State = m_State.load(std::memory_order_relaxed);
	if(State == EState::Connected || State == EState::Connecting)
		m_State.store(EState::Disconnected, std::memory_order_relaxed);

	SQueuedMessage DummyMsg;
	while(m_MessageQueue.try_dequeue(DummyMsg))
	{
	}
}

void CTwitchChat::WorkerMain(const std::string &Channel)
{
	while(!m_StopRequested.load(std::memory_order_relaxed))
	{
		bool ImmediateReconnect = false;
		const bool Reconnect = RunConnection(Channel, ImmediateReconnect);
		if(!Reconnect || m_StopRequested.load(std::memory_order_relaxed))
			break;

		SetState(EState::Connecting);
		SetStatus(ImmediateReconnect ? "Refreshing connection..." : "Disconnected, reconnecting...");
		if(!ImmediateReconnect)
		{
			for(int i = 0; i < 30 && !m_StopRequested.load(std::memory_order_relaxed); ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
	}

	if(m_StopRequested.load(std::memory_order_relaxed))
	{
		SetState(EState::Disconnected);
		SetStatus("Stopped");
	}
	m_WorkerRunning.store(false, std::memory_order_relaxed);
}

bool CTwitchChat::RunConnection(const std::string &Channel, bool &ImmediateReconnect)
{
	ImmediateReconnect = false;
#if defined(CONF_PLATFORM_EMSCRIPTEN)
	SetState(EState::Error);
	SetStatus("Twitch IRC requires TLS support");
	return false;
#else
	std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> pCurl(curl_easy_init(), curl_easy_cleanup);
	CURL *pHandle = pCurl.get();
	if(!pHandle ||
		curl_easy_setopt(pHandle, CURLOPT_URL, "https://irc.chat.twitch.tv:6697/") != CURLE_OK ||
		curl_easy_setopt(pHandle, CURLOPT_CONNECT_ONLY, 1L) != CURLE_OK ||
		curl_easy_setopt(pHandle, CURLOPT_NOSIGNAL, 1L) != CURLE_OK ||
		curl_easy_setopt(pHandle, CURLOPT_TIMEOUT_MS, 8000L) != CURLE_OK ||
		curl_easy_setopt(pHandle, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1) != CURLE_OK ||
		curl_easy_setopt(pHandle, CURLOPT_SSL_VERIFYPEER, 1L) != CURLE_OK ||
		curl_easy_setopt(pHandle, CURLOPT_SSL_VERIFYHOST, 2L) != CURLE_OK ||
#if defined(CONF_PLATFORM_ANDROID)
		curl_easy_setopt(pHandle, CURLOPT_CAPATH, "/system/etc/security/cacerts") != CURLE_OK ||
#endif
		curl_easy_setopt(pHandle, CURLOPT_XFERINFOFUNCTION, CheckStop) != CURLE_OK ||
		curl_easy_setopt(pHandle, CURLOPT_XFERINFODATA, &m_StopRequested) != CURLE_OK ||
		curl_easy_setopt(pHandle, CURLOPT_NOPROGRESS, 0L) != CURLE_OK)
	{
		SetState(EState::Error);
		SetStatus("Failed to configure Twitch TLS");
		return false;
	}

	const CURLcode ConnectResult = curl_easy_perform(pHandle);
	if(ConnectResult != CURLE_OK)
	{
		SetState(EState::Error);
		SetStatus("Connection error", curl_easy_strerror(ConnectResult));
		return true;
	}

	auto SendLine = [this, pHandle](const char *pLine) {
		char aBuf[512];
		str_format(aBuf, sizeof(aBuf), "%s\r\n", pLine);
		const size_t Size = str_length(aBuf);
		size_t Offset = 0;
		const int64_t Deadline = time_get_impl() + time_freq();
		while(Offset < Size)
		{
			if(m_StopRequested.load(std::memory_order_relaxed) || time_get_impl() >= Deadline)
				return false;
			size_t Sent = 0;
			const CURLcode Result = curl_easy_send(pHandle, aBuf + Offset, Size - Offset, &Sent);
			if(Result == CURLE_AGAIN)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			else if(Result != CURLE_OK || Sent == 0)
				return false;
			else
				Offset += Sent;
		}
		return true;
	};

	const int FanId = 10000 + secure_rand_below(80000);
	char aNick[64];
	str_format(aNick, sizeof(aNick), "justinfan%d", FanId);

	char aLine[256];
	bool Ok = true;
	Ok = Ok && SendLine("CAP REQ :twitch.tv/tags twitch.tv/commands");
	Ok = Ok && SendLine("PASS SCHMOOPIIE");
	str_format(aLine, sizeof(aLine), "NICK %s", aNick);
	Ok = Ok && SendLine(aLine);
	str_format(aLine, sizeof(aLine), "JOIN #%s", Channel.c_str());
	Ok = Ok && SendLine(aLine);

	if(!Ok)
	{
		SetState(EState::Error);
		SetStatus("Failed to send handshake");
		return true;
	}

	char aRecvBuf[8192];
	int RecvLen = 0;
	bool Joined = false;
	bool ConnectionLost = false;
	bool Reconnect = true;
	bool WaitingForResponse = false;
	int64_t LastReceive = time_get_impl();
	int64_t PingSentAt = 0;
	int64_t ConnectedAt = 0;

	while(!m_StopRequested.load(std::memory_order_relaxed))
	{
		size_t Bytes = 0;
		const CURLcode Result = curl_easy_recv(pHandle, aRecvBuf + RecvLen, sizeof(aRecvBuf) - RecvLen - 1, &Bytes);
		if(Result == CURLE_AGAIN)
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		else if(Result == CURLE_OK && Bytes > 0)
		{
			LastReceive = time_get_impl();
			WaitingForResponse = false;
			RecvLen += (int)Bytes;
			aRecvBuf[RecvLen] = '\0';

			char *pStart = aRecvBuf;
			while(true)
			{
				char *pEnd = const_cast<char *>(str_find(pStart, "\n"));
				if(!pEnd)
					break;

				*pEnd = '\0';
				if(pEnd > pStart && pEnd[-1] == '\r')
					pEnd[-1] = '\0';

				if(str_startswith(pStart, ":tmi.twitch.tv RECONNECT") || str_startswith(pStart, "RECONNECT"))
				{
					ConnectionLost = true;
					break;
				}
				else if(str_startswith(pStart, "PING "))
				{
					char aPong[256];
					str_format(aPong, sizeof(aPong), "PONG %s", pStart + 5);
					if(!SendLine(aPong))
					{
						ConnectionLost = true;
						break;
					}
				}
				else
				{
					if(!Joined && (str_find(pStart, " 001 ") || str_find(pStart, "JOIN #")))
					{
						Joined = true;
						ConnectedAt = time_get_impl();
						SetState(EState::Connected);
						SetStatus("Connected to", Channel.c_str());
					}
					if(str_find(pStart, "Login authentication failed") || str_find(pStart, "NOTICE * :Login unsuccessful"))
					{
						SetState(EState::Error);
						SetStatus("Authentication failed");
						Reconnect = false;
						ConnectionLost = true;
						break;
					}
					HandleIrcLine(pStart);
				}

				pStart = pEnd + 1;
			}

			const int Remaining = RecvLen - (int)(pStart - aRecvBuf);
			if(Remaining > 0)
				mem_move(aRecvBuf, pStart, Remaining);
			RecvLen = std::max(0, Remaining);
			if(RecvLen >= (int)sizeof(aRecvBuf) - 1)
				RecvLen = 0;
			if(ConnectionLost)
			{
				if(Reconnect)
				{
					SetState(EState::Error);
					SetStatus("Connection lost");
				}
				break;
			}
		}
		else
		{
			SetState(EState::Error);
			if(Result == CURLE_OK)
				SetStatus("Disconnected");
			else
				SetStatus("Connection error", curl_easy_strerror(Result));
			break;
		}

		const int64_t Now = time_get_impl();
		if(Joined && Now - ConnectedAt > time_freq() * TWITCH_ANONYMOUS_SESSION_SECONDS)
		{
			ImmediateReconnect = true;
			break;
		}
		if(WaitingForResponse && Now - PingSentAt > time_freq() * TWITCH_RESPONSE_TIMEOUT_SECONDS)
		{
			SetState(EState::Error);
			SetStatus("Connection timed out");
			break;
		}
		if(!WaitingForResponse && Now - LastReceive > time_freq() * TWITCH_IDLE_PING_SECONDS)
		{
			if(!SendLine("PING :tmi.twitch.tv"))
			{
				SetState(EState::Error);
				SetStatus("Connection lost");
				break;
			}
			WaitingForResponse = true;
			PingSentAt = Now;
		}
	}

	if(!m_StopRequested.load(std::memory_order_relaxed) && State() != EState::Error)
	{
		SetState(EState::Disconnected);
		SetStatus("Disconnected");
	}
	return Reconnect;
#endif
}

void CTwitchChat::HandleIrcLine(const char *pLine)
{
	if(!pLine || pLine[0] == '\0')
		return;

	const char *p = pLine;
	char aTags[1024] = "";
	if(*p == '@')
	{
		++p;
		const char *pSpace = str_find(p, " ");
		if(!pSpace)
			return;
		const int TagLen = std::min((int)(pSpace - p), (int)sizeof(aTags) - 1);
		mem_copy(aTags, p, TagLen);
		aTags[TagLen] = '\0';
		p = pSpace + 1;
	}

	if(*p != ':')
		return;
	++p;

	const char *pPrefixEnd = str_find(p, " ");
	if(!pPrefixEnd)
		return;

	char aPrefix[128];
	const int PrefixLen = std::min((int)(pPrefixEnd - p), (int)sizeof(aPrefix) - 1);
	mem_copy(aPrefix, p, PrefixLen);
	aPrefix[PrefixLen] = '\0';
	p = pPrefixEnd + 1;

	if(!str_startswith(p, "PRIVMSG "))
		return;
	p += 8;

	const char *pMsgStart = str_find(p, " :");
	if(!pMsgStart)
		return;
	pMsgStart += 2;

	char aName[64] = "";
	if(!ExtractTagValue(aTags, "display-name", aName, sizeof(aName)))
	{
		const char *pBang = str_find(aPrefix, "!");
		const int NameLen = pBang ? (int)(pBang - aPrefix) : str_length(aPrefix);
		str_copy(aName, aPrefix, std::min((int)sizeof(aName), NameLen + 1));
	}

	if(aName[0] == '\0')
		return;

	char aText[MAX_CHAT_LENGTH];
	str_copy(aText, pMsgStart, sizeof(aText));
	str_utf8_trim_right(aText);
	char *pText = aText;
	while(*pText && str_isspace(*pText))
		++pText;
	if(pText[0] == '\0')
		return;

	QueueChatMessage(aName, pText);
}
