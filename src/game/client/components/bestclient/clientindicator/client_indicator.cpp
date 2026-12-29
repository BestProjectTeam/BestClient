/* Copyright © 2026 BestProject Team */
#include "client_indicator.h"

#include "../http_json.h"
#include "../subsystem_runtime.h"
#include "../version.h"
#include "indicator_server_ca.h"
#include "protocol.h"
#include "version_label.h"

#include <base/log.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/http.h>
#include <engine/serverbrowser.h>
#include <engine/shared/bestclient_indicator_protocol.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/shared/network.h>

#include <generated/engine/shared/indicator_signature.h>

#include <game/client/gameclient.h>

#include <algorithm>
#include <cstdarg>
#include <cstring>

class CBrowserCacheJob : public IJob
{
	std::shared_ptr<IHttpRequest> m_pBrowserTask;

public:
	CBrowserCache m_LoadedCache;
	bool m_Success = false;

	CBrowserCacheJob(std::shared_ptr<IHttpRequest> pBrowserTask) :
		m_pBrowserTask(std::move(pBrowserTask))
	{
		Abortable(true);
	}

	void Run() override
	{
		if(State() == STATE_ABORTED || !m_pBrowserTask)
			return;
		json_value *pJson = BestClient::ParseHttpJson(*m_pBrowserTask, 16 * 1024 * 1024, 8);
		if(State() == STATE_ABORTED)
		{
			if(pJson)
				json_value_free(pJson);
			return;
		}
		if(pJson)
		{
			m_Success = m_LoadedCache.Load(*pJson);
			json_value_free(pJson);
		}
	}
};

namespace
{
	constexpr const char *LOG_SCOPE = "clientindicator-cl";
	constexpr const char *OLD_BC_BROWSER_URL = "http://150.241.70.188:8779/users.json";
	constexpr const char *OLD_BC_TOKEN_URL = "http://150.241.70.188:8779/token.json";
	constexpr const char *NEW_BC_BROWSER_URL = "https://150.241.70.188:8779/users.json";
	constexpr const char *NEW_BC_TOKEN_URL = "https://150.241.70.188:8779/token.json";

	void TrimConfigString(char *pValue, int Size)
	{
		if(!pValue || Size <= 0)
			return;

		const int Length = str_length(pValue);
		int Start = 0;
		while(Start < Length && str_isspace(pValue[Start]))
			++Start;

		int End = Length;
		while(End > Start && str_isspace(pValue[End - 1]))
			--End;

		if(Start == 0 && End == Length)
			return;

		const std::string Trimmed(pValue + Start, End - Start);
		str_copy(pValue, Trimmed.c_str(), Size);
	}

	int64_t SlowPacketProcessTicks()
	{
		return time_freq() / 500; // ~2ms
	}

	void NormalizeBestClientIndicatorConfig()
	{
		TrimConfigString(g_Config.m_BcClientIndicatorServerAddress, sizeof(g_Config.m_BcClientIndicatorServerAddress));
		TrimConfigString(g_Config.m_BcClientIndicatorBrowserUrl, sizeof(g_Config.m_BcClientIndicatorBrowserUrl));
		TrimConfigString(g_Config.m_BcClientIndicatorTokenUrl, sizeof(g_Config.m_BcClientIndicatorTokenUrl));
		TrimConfigString(g_Config.m_BcClientIndicatorSharedToken, sizeof(g_Config.m_BcClientIndicatorSharedToken));
		TrimConfigString(g_Config.m_BcClientIndicatorSecretKey, sizeof(g_Config.m_BcClientIndicatorSecretKey));

		if(g_Config.m_BcClientIndicatorBrowserUrl[0] == '\0' || str_comp(g_Config.m_BcClientIndicatorBrowserUrl, OLD_BC_BROWSER_URL) == 0)
			str_copy(g_Config.m_BcClientIndicatorBrowserUrl, NEW_BC_BROWSER_URL, sizeof(g_Config.m_BcClientIndicatorBrowserUrl));
		if(g_Config.m_BcClientIndicatorTokenUrl[0] == '\0' || str_comp(g_Config.m_BcClientIndicatorTokenUrl, OLD_BC_TOKEN_URL) == 0)
			str_copy(g_Config.m_BcClientIndicatorTokenUrl, NEW_BC_TOKEN_URL, sizeof(g_Config.m_BcClientIndicatorTokenUrl));
	}

	bool IsBlockedIndicatorAddress(const NETADDR &Addr)
	{
		return net_addr_is_local(&Addr);
	}

	void StripVersionProof(char *pVersion)
	{
		BestClientStripVersionProof(pVersion);
	}

	void CopyVersionLabel(const char *pRaw, char *pVersion, int VersionSize)
	{
		str_copy(pVersion, pRaw ? pRaw : "", VersionSize);
		StripVersionProof(pVersion);
	}

	constexpr int V4_JOIN = 17;
	constexpr int V4_EXPIRED = 20;
	constexpr int V4_SELF_STATUS = 21;

	bool IsValidPeerClientId(int ClientId)
	{
		return ClientId >= 0 && ClientId < MAX_CLIENTS;
	}

	const char *PacketTypeName(int PacketType)
	{
		switch(PacketType)
		{
		case BestClientIndicator::PACKET_JOIN:
			return "join";
		case BestClientIndicator::PACKET_HEARTBEAT:
			return "heartbeat";
		case BestClientIndicator::PACKET_LEAVE:
			return "leave";
		case BestClientIndicator::PACKET_PEER_STATE:
			return "peer_state";
		case BestClientIndicator::PACKET_PEER_REMOVE:
			return "peer_remove";
		case BestClientIndicator::PACKET_PEER_LIST:
			return "peer_list";
		case BestClientIndicator::PACKET_DEV_AUTH:
			return "dev_auth";
		case BestClientIndicator::PACKET_PEER_DEV_STATE:
			return "peer_dev_state";
		case BestClientIndicator::PACKET_PEER_DEV_LIST:
			return "peer_dev_list";
		case BestClientIndicator::PACKET_DEV_AUTH_RESULT:
			return "dev_auth_result";
		case BestClientIndicator::PACKET_VERSION_ANNOUNCE:
			return "version_announce";
		case BestClientIndicator::PACKET_PEER_VERSION_STATE:
			return "peer_version_state";
		case BestClientIndicator::PACKET_PEER_EDITION_STATE:
			return "peer_edition_state";
		case BestClientIndicator::PACKET_SECURE_JOIN:
			return "secure_join";
		case BestClientIndicator::PACKET_SECURE_HEARTBEAT:
			return "secure_heartbeat";
		case BestClientIndicator::PACKET_SECURE_LEAVE:
			return "secure_leave";
		default:
			return "unknown";
		}
	}
}

CClientIndicator::CClientIndicator()
{
	OnReset();
}

void CClientIndicator::OnInit()
{
	NormalizeBestClientIndicatorConfig();
	if(m_ClientInstanceId == UUID_ZEROED)
		m_ClientInstanceId = RandomUuid();
	DebugLog("initialized");
}

void CClientIndicator::OnReset()
{
	StopPresence(true);
	ResetTokenState();
}

void CClientIndicator::OnStateChange(int NewState, int OldState)
{
	(void)OldState;
	if(NewState == IClient::STATE_OFFLINE)
	{
		StopPresence(true);
		ResetTokenState();
	}
	else if(NewState == IClient::STATE_ONLINE)
	{
		DebugLog("state -> online, refreshing token/browser cache");
		RefreshBrowserCache(false);
		RefreshToken(false);
	}
}

void CClientIndicator::OnShutdown()
{
	StopPresence(true);
	ResetBrowserTask();
	ResetTokenTask();
}

const CClientIndicator::CPeerInfo *CClientIndicator::PeerInfo(int ClientId) const
{
	const auto It = m_Peers.find(ClientId);
	if(It == m_Peers.end() || It->second.m_Name != PlayerNameForClient(ClientId))
		return nullptr;
	return &It->second;
}

CClientIndicator::CPeerInfo &CClientIndicator::UpdatePeer(int ClientId, const std::string &Name)
{
	auto &Peer = m_Peers[ClientId];
	if(Peer.m_Name != Name)
	{
		if(!Peer.m_Name.empty())
			m_DeveloperClientIds.erase(ClientId);
		Peer = {};
		Peer.m_Name = Name;
		Peer.m_SeenInGame = GameClient()->m_aClients[ClientId].m_Active && Name == PlayerNameForClient(ClientId);
	}
	m_PresenceCache.SetPresent(ClientId, true);
	return Peer;
}

void CClientIndicator::ForgetPeer(int ClientId)
{
	m_PresenceCache.SetPresent(ClientId, false);
	m_DeveloperClientIds.erase(ClientId);
	m_Peers.erase(ClientId);
}

bool CClientIndicator::IsPlayerBestClient(int ClientId) const
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return false;
	for(const int LocalId : GameClient()->m_aLocalIds)
	{
		if(LocalId >= 0 && ClientId == LocalId)
			return true;
	}
	if(m_PresenceCache.IsPresent(ClientId))
	{
		const auto It = m_Peers.find(ClientId);
		return It == m_Peers.end() || It->second.m_Name == PlayerNameForClient(ClientId);
	}

	const char *pPlayerName = PlayerNameForClient(ClientId);
	if(pPlayerName[0] == '\0')
		return false;

	const char *pServerAddress = m_aCachedGameServerAddr[0] != '\0' ? m_aCachedGameServerAddr : nullptr;
	char aFallbackAddress[NETADDR_MAXSTRSIZE];
	if(!pServerAddress)
	{
		net_addr_str(&Client()->ServerAddress(), aFallbackAddress, sizeof(aFallbackAddress), true);
		pServerAddress = aFallbackAddress;
	}
	if(m_BrowserCache.HasPlayer(pServerAddress, pPlayerName))
		return true;

	const IServerBrowser::CServerEntry *pCurrentServer = ServerBrowser()->Find(Client()->ServerAddress());
	if(!pCurrentServer)
		return false;

	for(const auto &ClientInfo : pCurrentServer->m_Info.m_vClients)
	{
		if(ClientInfo.m_BestClient && str_comp(ClientInfo.m_aName, pPlayerName) == 0)
			return true;
	}

	return false;
}

bool CClientIndicator::IsPlayerDeveloper(int ClientId) const
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return false;
	if(m_DeveloperClientIds.find(ClientId) != m_DeveloperClientIds.end())
		return true;

	const char *pPlayerName = PlayerNameForClient(ClientId);
	if(pPlayerName[0] == '\0')
		return false;

	const char *pServerAddress = m_aCachedGameServerAddr[0] != '\0' ? m_aCachedGameServerAddr : nullptr;
	char aFallbackAddress[NETADDR_MAXSTRSIZE];
	if(!pServerAddress)
	{
		net_addr_str(&Client()->ServerAddress(), aFallbackAddress, sizeof(aFallbackAddress), true);
		pServerAddress = aFallbackAddress;
	}
	bool BrowserDeveloper = false;
	if(m_BrowserCache.HasPlayer(pServerAddress, pPlayerName, &BrowserDeveloper) && BrowserDeveloper)
		return true;

	const IServerBrowser::CServerEntry *pCurrentServer = ServerBrowser()->Find(Client()->ServerAddress());
	if(!pCurrentServer)
		return false;

	for(const auto &ClientInfo : pCurrentServer->m_Info.m_vClients)
	{
		if(ClientInfo.m_BestClientDeveloper && str_comp(ClientInfo.m_aName, pPlayerName) == 0)
			return true;
	}

	return false;
}

bool CClientIndicator::IsPlayerFakeVersion(int ClientId) const
{
	if(!IsPlayerBestClient(ClientId))
		return false;

	for(const int LocalId : GameClient()->m_aLocalIds)
	{
		if(LocalId >= 0 && ClientId == LocalId)
		{
			if(m_ReleaseSession.Rejected())
				return true;
			const auto It = m_LocalPlayers.find(ClientId);
			return m_ReleaseSession.Active() && It != m_LocalPlayers.end() &&
			       It->second.m_Session == m_ReleaseSession.Id() && It->second.m_FakeUntil > time_get() &&
			       It->second.m_Name == PlayerNameForClient(ClientId);
		}
	}

	if(const auto *pPeer = PeerInfo(ClientId))
		return pPeer->m_Fake;

	const char *pPlayerName = PlayerNameForClient(ClientId);
	if(pPlayerName[0] != '\0')
	{
		const char *pServerAddress = m_aCachedGameServerAddr[0] != '\0' ? m_aCachedGameServerAddr : nullptr;
		char aFallbackAddress[NETADDR_MAXSTRSIZE];
		if(!pServerAddress)
		{
			net_addr_str(&Client()->ServerAddress(), aFallbackAddress, sizeof(aFallbackAddress), true);
			pServerAddress = aFallbackAddress;
		}
		bool BrowserFake = false;
		if(m_BrowserCache.HasPlayer(pServerAddress, pPlayerName, nullptr, &BrowserFake) && BrowserFake)
			return true;

		const IServerBrowser::CServerEntry *pCurrentServer = ServerBrowser()->Find(Client()->ServerAddress());
		if(pCurrentServer)
		{
			for(const auto &ClientInfo : pCurrentServer->m_Info.m_vClients)
			{
				if(ClientInfo.m_BestClientFake && str_comp(ClientInfo.m_aName, pPlayerName) == 0)
					return true;
			}
		}
	}

	return false;
}

bool CClientIndicator::IsPlayerLightEdition(int ClientId) const
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return false;
	for(const int LocalId : GameClient()->m_aLocalIds)
	{
		if(LocalId >= 0 && ClientId == LocalId)
			return false;
	}
	if(const auto *pPeer = PeerInfo(ClientId))
		return pPeer->m_Light;

	const char *pPlayerName = PlayerNameForClient(ClientId);
	if(pPlayerName[0] == '\0')
		return false;

	const char *pServerAddress = m_aCachedGameServerAddr[0] != '\0' ? m_aCachedGameServerAddr : nullptr;
	char aFallbackAddress[NETADDR_MAXSTRSIZE];
	if(!pServerAddress)
	{
		net_addr_str(&Client()->ServerAddress(), aFallbackAddress, sizeof(aFallbackAddress), true);
		pServerAddress = aFallbackAddress;
	}
	bool BrowserLight = false;
	if(m_BrowserCache.HasPlayer(pServerAddress, pPlayerName, nullptr, nullptr, &BrowserLight) && BrowserLight)
		return true;

	const IServerBrowser::CServerEntry *pCurrentServer = ServerBrowser()->Find(Client()->ServerAddress());
	if(!pCurrentServer)
		return false;

	for(const auto &ClientInfo : pCurrentServer->m_Info.m_vClients)
	{
		if(ClientInfo.m_BestClientLight && str_comp(ClientInfo.m_aName, pPlayerName) == 0)
			return true;
	}

	return false;
}

bool CClientIndicator::GetPlayerVersionLabel(int ClientId, char *pVersion, int VersionSize) const
{
	if(!pVersion || VersionSize <= 0)
		return false;
	pVersion[0] = '\0';

	if(Client()->State() != IClient::STATE_ONLINE)
		return false;

	for(const int LocalId : GameClient()->m_aLocalIds)
	{
		if(LocalId >= 0 && ClientId == LocalId)
		{
			str_copy(pVersion, m_ReleaseSession.Active() && !IsPlayerFakeVersion(ClientId) ? BESTCLIENT_VERSION " [V]" : BESTCLIENT_VERSION, VersionSize);
			return true;
		}
	}

	const char *pPlayerName = PlayerNameForClient(ClientId);
	if(pPlayerName[0] == '\0')
		return false;

	if(const auto *pPeer = PeerInfo(ClientId))
	{
		CopyVersionLabel(pPeer->m_Version.empty() ? "under" : pPeer->m_Version.c_str(), pVersion, VersionSize);
		return true;
	}
	char aCurrentServerAddress[NETADDR_MAXSTRSIZE];
	net_addr_str(&Client()->ServerAddress(), aCurrentServerAddress, sizeof(aCurrentServerAddress), true);
	if(m_BrowserCache.GetPlayerVersion(aCurrentServerAddress, pPlayerName, pVersion, VersionSize))
	{
		StripVersionProof(pVersion);
		return true;
	}

	if(IsPlayerBestClient(ClientId))
	{
		str_copy(pVersion, "under", VersionSize);
		return true;
	}

	return false;
}

void CClientIndicator::RefreshBrowserCache(bool Force)
{
	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcClientIndicatorEnabled)
		return;
#if defined(CONF_HEADLESS_CLIENT)
	(void)Force;
	return;
#endif
	NormalizeBestClientIndicatorConfig();
	if(g_Config.m_BcClientIndicatorBrowserUrl[0] == '\0')
	{
		DebugLog("browser refresh skipped: browser url is empty");
		return;
	}
	if(m_pBrowserTask || m_pBrowserJob)
	{
		if(!Force)
		{
			DebugLog("browser refresh skipped: request already running");
			return;
		}
		DebugLog("browser refresh forcing reset of running request");
		ResetBrowserTask();
	}

	m_pBrowserTask = HttpGet(g_Config.m_BcClientIndicatorBrowserUrl);
	m_pBrowserTask->MaxResponseSize(8 * 1024 * 1024);
	m_pBrowserTask->Timeout(CTimeout{10000, 0, 500, 5});
	m_pBrowserTask->IpResolve(IPRESOLVE::V4);
	m_pBrowserTask->VerifyPeer(true);
	if(str_comp(g_Config.m_BcClientIndicatorBrowserUrl, NEW_BC_BROWSER_URL) == 0)
		m_pBrowserTask->CaInfoBlob(INDICATOR_SERVER_CA, sizeof(INDICATOR_SERVER_CA) - 1);
	m_pBrowserTask->FailOnErrorStatus(false);
	m_pBrowserTask->LogProgress(HTTPLOG::SENSITIVE);
	DebugLog("starting browser request");
	m_LastBrowserRefreshTick = time_get();
	Http()->Run(m_pBrowserTask);
}

void CClientIndicator::RefreshToken(bool Force)
{
	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcClientIndicatorEnabled)
		return;
#if defined(CONF_HEADLESS_CLIENT)
	(void)Force;
	return;
#endif
	NormalizeBestClientIndicatorConfig();
	if(g_Config.m_BcClientIndicatorTokenUrl[0] == '\0')
	{
		DebugLog("token refresh skipped: token url is empty");
		return;
	}
	if(m_pTokenTask && !m_pTokenTask->Done())
	{
		if(!Force)
		{
			DebugLog("token refresh skipped: request already running");
			return;
		}
		DebugLog("token refresh forcing reset of running request");
		ResetTokenTask();
	}

	m_pTokenTask = HttpGet(g_Config.m_BcClientIndicatorTokenUrl);
	m_pTokenTask->MaxResponseSize(4096);
	m_pTokenTask->Timeout(CTimeout{10000, 0, 500, 5});
	m_pTokenTask->IpResolve(IPRESOLVE::V4);
	m_pTokenTask->VerifyPeer(true);
	if(str_comp(g_Config.m_BcClientIndicatorTokenUrl, NEW_BC_TOKEN_URL) == 0)
		m_pTokenTask->CaInfoBlob(INDICATOR_SERVER_CA, sizeof(INDICATOR_SERVER_CA) - 1);
	m_pTokenTask->FailOnErrorStatus(false);
	m_pTokenTask->LogProgress(HTTPLOG::SENSITIVE);
	DebugLog("starting token request");
	m_LastTokenRefreshTick = time_get();
	Http()->Run(m_pTokenTask);
}

void CClientIndicator::OnUpdate()
{
	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcClientIndicatorEnabled)
	{
		if(m_Socket || m_pTokenTask || m_pBrowserTask || m_pBrowserJob || m_LastBrowserRefreshTick)
		{
			StopPresence(false);
			ResetTokenState();
			ResetBrowserTask();
			m_BrowserCache = {};
			m_LastBrowserRefreshTick = 0;
			m_LastTokenRefreshTick = 0;
			ApplyBrowserSnapshot();
		}
		return;
	}
	const bool PresenceEnabled = IsPresenceEnabled();
	const int64_t Now = time_get();
	const int64_t PerfStart = g_Config.m_DbgClientIndicator >= 2 ? Now : 0;
	const int64_t TokenRefreshInterval = (EffectiveSharedToken()[0] ? 300 : 5) * time_freq();

	if(!m_pBrowserTask && !m_pBrowserJob && m_LastBrowserRefreshTick == 0)
		RefreshBrowserCache(false);

	if(PresenceEnabled && !m_WasPresenceEnabled)
	{
		RefreshToken(false);
	}
	else if(PresenceEnabled)
	{
		if(!m_pTokenTask && (m_LastTokenRefreshTick == 0 || Now - m_LastTokenRefreshTick >= TokenRefreshInterval))
			RefreshToken(false);
	}
	else
	{
		if(m_WasPresenceEnabled || m_Socket || m_HasServerAddr || m_pTokenTask || m_aWebSharedToken[0] != '\0')
		{
			StopPresence(true);
			ResetTokenState();
		}
		SetPresenceBlockReason("presence update skipped: client offline");
		m_WasPresenceEnabled = false;
		m_aCachedGameServerAddr[0] = '\0';
	}

	if(m_pBrowserJob && m_pBrowserJob->Done())
	{
		if(m_pBrowserJob->State() == IJob::STATE_DONE && m_pBrowserJob->m_Success)
		{
			m_BrowserCache = std::move(m_pBrowserJob->m_LoadedCache);
			DebugLogF("browser cache loaded %llu entries", (unsigned long long)m_BrowserCache.Players().size());
			ApplyBrowserSnapshot();
		}
		else
		{
			DebugLog("browser cache background job failed or was aborted");
		}
		ResetBrowserTask();
	}
	else if(!m_pBrowserJob && m_pBrowserTask && m_pBrowserTask->State() == EHttpState::DONE)
	{
		DebugLogF("browser request done http_status=%d, dispatching background parse job", m_pBrowserTask->StatusCode());
		m_pBrowserJob = std::make_shared<CBrowserCacheJob>(m_pBrowserTask);
		Engine()->AddJob(m_pBrowserJob);
	}
	else if(!m_pBrowserJob && m_pBrowserTask && (m_pBrowserTask->State() == EHttpState::ERROR || m_pBrowserTask->State() == EHttpState::ABORTED))
	{
		DebugLogF("browser request ended with state=%d", (int)m_pBrowserTask->State());
		ResetBrowserTask();
	}

	if(m_pTokenTask && m_pTokenTask->State() == EHttpState::DONE)
	{
		DebugLogF("token request done http_status=%d", m_pTokenTask->StatusCode());
		FinishTokenRefresh();
		ResetTokenTask();
	}
	else if(m_pTokenTask && m_pTokenTask->State() == EHttpState::ERROR)
	{
		DebugLog("token request ended with error");
		ResetTokenTask();
	}
	else if(m_pTokenTask && m_pTokenTask->State() == EHttpState::ABORTED)
	{
		DebugLog("token request aborted");
		ResetTokenTask();
	}

	if(PresenceEnabled)
		UpdatePresence();

	if(g_Config.m_DbgClientIndicator >= 2)
	{
		m_LastUpdateCostTick = time_get() - PerfStart;
		m_MaxUpdateCostTick = std::max(m_MaxUpdateCostTick, m_LastUpdateCostTick);
		m_TotalUpdateCostTick += m_LastUpdateCostTick;
		++m_UpdateSamples;
		if(m_LastPerfReportTick == 0 || Now - m_LastPerfReportTick >= time_freq())
		{
			DebugLogF("perf last=%.3fms avg=%.3fms max=%.3fms samples=%lld socket=%d",
				m_LastUpdateCostTick * 1000.0 / (double)time_freq(),
				m_UpdateSamples > 0 ? (m_TotalUpdateCostTick * 1000.0 / (double)time_freq()) / (double)m_UpdateSamples : 0.0,
				m_MaxUpdateCostTick * 1000.0 / (double)time_freq(),
				(long long)m_UpdateSamples,
				m_Socket != nullptr ? 1 : 0);
			m_LastPerfReportTick = Now;
			m_TotalUpdateCostTick = 0;
			m_UpdateSamples = 0;
			m_MaxUpdateCostTick = 0;
		}
	}
}

void CClientIndicator::OpenPresenceSocket()
{
	NormalizeBestClientIndicatorConfig();
	if(m_Socket)
	{
		DebugLog("presence socket already open");
		return;
	}
	if(g_Config.m_BcClientIndicatorServerAddress[0] == '\0')
	{
		SetPresenceBlockReason("presence socket open skipped: server address is empty");
		return;
	}
	if(!BestClientIndicator::ParseAddress(g_Config.m_BcClientIndicatorServerAddress, BestClientIndicator::DEFAULT_PORT, m_ServerAddr))
	{
		SetPresenceBlockReason("presence socket open failed: invalid server address");
		return;
	}
	if(IsBlockedIndicatorAddress(m_ServerAddr))
	{
		SetPresenceBlockReason("presence socket open blocked: local target");
		return;
	}

	NETADDR Bind = NETADDR_ZEROED;
	Bind.type = NETTYPE_ALL;
	Bind.port = 0;
	m_Socket = net_udp_create(Bind);
	if(!m_Socket)
	{
		SetPresenceBlockReason("presence socket open failed: net_udp_create returned null");
		return;
	}
	net_set_non_blocking(m_Socket);
	m_HasServerAddr = true;
	str_copy(m_aLastPresenceServerAddr, g_Config.m_BcClientIndicatorServerAddress, sizeof(m_aLastPresenceServerAddr));
	ClearPresenceBlockReason();
	DebugLog("presence socket opened");
}

void CClientIndicator::ClosePresenceSocket()
{
	if(m_Socket)
	{
		DebugLog("closing presence socket");
		net_udp_close(m_Socket);
		m_Socket = nullptr;
	}
	m_HasServerAddr = false;
	m_aLastPresenceServerAddr[0] = '\0';
}

void CClientIndicator::StopPresence(bool SendLeavePackets)
{
	const bool HadPresenceState = m_Socket || !m_LocalPlayers.empty() || m_aLastPresenceServerAddr[0] != '\0';
	if(HadPresenceState && SendLeavePackets)
	{
		DebugLog("stopping presence and sending leave packets");
		SendLeaveForAll();
	}
	else if(HadPresenceState)
	{
		DebugLog("stopping presence without leave packets");
	}
	ClosePresenceSocket();
	ResetPresenceState();
}

void CClientIndicator::EnsurePresenceSocket()
{
	NormalizeBestClientIndicatorConfig();
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		SetPresenceBlockReason("presence socket skipped: client offline");
		return;
	}

	const bool HadPresenceServer = m_aLastPresenceServerAddr[0] != '\0' || m_Socket || m_HasServerAddr;
	const bool ServerChanged = HadPresenceServer && str_comp(m_aLastPresenceServerAddr, g_Config.m_BcClientIndicatorServerAddress) != 0;
	if(ServerChanged)
	{
		DebugLog("presence server address changed, resetting state");
		StopPresence(true);
	}

	if(m_Socket || g_Config.m_BcClientIndicatorServerAddress[0] == '\0')
	{
		if(!m_Socket && g_Config.m_BcClientIndicatorServerAddress[0] == '\0')
			SetPresenceBlockReason("presence socket skipped: indicator server address is empty");
		return;
	}

	const int64_t Now = time_get();
	if(m_LastPresenceStartAttempt != 0 && Now - m_LastPresenceStartAttempt < time_freq())
	{
		if(m_LastPresenceBlockReason.empty())
			SetPresenceBlockReason("presence socket skipped: retry throttled");
		return;
	}
	m_LastPresenceStartAttempt = Now;
	OpenPresenceSocket();
}

const char *CClientIndicator::CurrentGameServerAddress()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		m_aLastBlockedGameServerAddr[0] = '\0';
		DebugLog("current game server address unavailable: client offline");
		return "";
	}
	if(IsBlockedIndicatorAddress(Client()->ServerAddress()))
	{
		char aAddr[NETADDR_MAXSTRSIZE];
		net_addr_str(&Client()->ServerAddress(), aAddr, sizeof(aAddr), true);
		if(str_comp(m_aLastBlockedGameServerAddr, aAddr) != 0)
		{
			DebugLog("current game server blocked: local address");
			str_copy(m_aLastBlockedGameServerAddr, aAddr, sizeof(m_aLastBlockedGameServerAddr));
		}
		return "";
	}
	m_aLastBlockedGameServerAddr[0] = '\0';
	char aAddr[NETADDR_MAXSTRSIZE];
	net_addr_str(&Client()->ServerAddress(), aAddr, sizeof(aAddr), true);
	str_copy(m_aLastGameServerAddr, aAddr, sizeof(m_aLastGameServerAddr));
	return m_aLastGameServerAddr;
}

const char *CClientIndicator::PlayerNameForClient(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return "";
	if(GameClient()->m_aClients[ClientId].m_Active && GameClient()->m_aClients[ClientId].m_aName[0] != '\0')
		return GameClient()->m_aClients[ClientId].m_aName;
	if(ClientId == GameClient()->m_aLocalIds[IClient::CONN_MAIN])
		return Client()->PlayerName();
	if(ClientId == GameClient()->m_aLocalIds[IClient::CONN_DUMMY])
		return Client()->DummyName();
	return "";
}

void CClientIndicator::SendPresencePacket(int ClientId, int PacketType)
{
	if(!m_Socket || !m_HasServerAddr || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	const char *pSharedToken = EffectiveSharedToken();
	if(!pSharedToken || pSharedToken[0] == '\0')
		return;

	std::vector<uint8_t> vPacket;
	vPacket.reserve(256);
	const int JoinType = m_ReleaseSession.Active() ? V4_JOIN : (int)BestClientIndicator::PACKET_SECURE_JOIN;
	const int SecurePacketType = JoinType + PacketType - BestClientIndicator::PACKET_JOIN;
	BestClientIndicator::WriteHeader(vPacket, (BestClientIndicator::EPacketType)SecurePacketType);
	BestClientIndicator::WriteUuid(vPacket, m_ClientInstanceId);
	const CUuid Nonce = RandomUuid();
	BestClientIndicator::WriteUuid(vPacket, Nonce);
	BestClientIndicator::WriteU64(vPacket, (uint64_t)time_timestamp());
	BestClientIndicator::WriteString(vPacket, PacketType == BestClientIndicator::PACKET_LEAVE ? m_aCachedGameServerAddr : CurrentGameServerAddress());
	BestClientIndicator::WriteString(vPacket, PlayerNameForClient(ClientId));
	BestClientIndicator::WriteS16(vPacket, (int16_t)ClientId);
	if(m_ReleaseSession.Active())
	{
		if(PacketType != BestClientIndicator::PACKET_LEAVE)
		{
			const auto It = m_LocalPlayers.find(ClientId);
			if(It == m_LocalPlayers.end())
				return;
			auto &Local = It->second;
			const int64_t Now = time_get();
			const char *pName = PlayerNameForClient(ClientId);
			if(Local.m_Session != m_ReleaseSession.Id() || Local.m_Name != pName)
			{
				Local = {};
				Local.m_Session = m_ReleaseSession.Id();
				Local.m_Name = pName;
			}
			if(PacketType == BestClientIndicator::PACKET_HEARTBEAT && Local.m_SentAt && Now - Local.m_SentAt < time_freq() / 4)
				return;
			Local.m_Nonce = Nonce;
			Local.m_SentAt = Now;
			Local.m_Revision = 0;
		}
		BestClientIndicator::WriteUuid(vPacket, m_ReleaseSession.Id());
		BestClientIndicator::AppendHmacSha256(vPacket, m_ReleaseSession.Secret());
	}
	else
		BestClientIndicator::AppendProof(vPacket, pSharedToken);

	const int Sent = net_udp_send(m_Socket, &m_ServerAddr, vPacket.data(), (int)vPacket.size());
	if(g_Config.m_DbgClientIndicator >= 2 || Sent < 0)
		DebugLogF("sent %s bytes=%d result=%d", PacketTypeName(PacketType), (int)vPacket.size(), Sent);
}

void CClientIndicator::SendDevAuthPacket(int ClientId)
{
	NormalizeBestClientIndicatorConfig();
	if(!m_Socket || !m_HasServerAddr || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(g_Config.m_BcClientIndicatorSecretKey[0] == '\0')
		return;

	std::vector<uint8_t> vPacket;
	vPacket.reserve(256);
	BestClientIndicator::WriteHeader(vPacket, BestClientIndicator::PACKET_DEV_AUTH);
	BestClientIndicator::WriteUuid(vPacket, m_ClientInstanceId);
	const CUuid Nonce = RandomUuid();
	BestClientIndicator::WriteUuid(vPacket, Nonce);
	BestClientIndicator::WriteU64(vPacket, (uint64_t)time_timestamp());
	BestClientIndicator::WriteString(vPacket, CurrentGameServerAddress());
	BestClientIndicator::WriteString(vPacket, PlayerNameForClient(ClientId));
	BestClientIndicator::WriteS16(vPacket, (int16_t)ClientId);
	BestClientIndicator::AppendHmacSha256(vPacket, g_Config.m_BcClientIndicatorSecretKey);

	const int Sent = net_udp_send(m_Socket, &m_ServerAddr, vPacket.data(), (int)vPacket.size());
	if(g_Config.m_DbgClientIndicator >= 2 || Sent < 0)
		DebugLogF("sent %s bytes=%d result=%d", PacketTypeName(BestClientIndicator::PACKET_DEV_AUTH), (int)vPacket.size(), Sent);
}

void CClientIndicator::SendVersionPacket(int ClientId)
{
	if(!m_Socket || !m_HasServerAddr || !m_ReleaseSession.Rejected())
		return;
	const char *pSharedToken = EffectiveSharedToken();
	if(!pSharedToken[0])
		return;

	std::vector<uint8_t> vPacket;
	vPacket.reserve(256);
	BestClientIndicator::WriteHeader(vPacket, BestClientIndicator::PACKET_VERSION_ANNOUNCE);
	BestClientIndicator::WriteUuid(vPacket, m_ClientInstanceId);
	CUuid Nonce = RandomUuid();
	BestClientIndicator::WriteUuid(vPacket, Nonce);
	BestClientIndicator::WriteU64(vPacket, (uint64_t)time_timestamp());
	BestClientIndicator::WriteString(vPacket, CurrentGameServerAddress());
	BestClientIndicator::WriteString(vPacket, PlayerNameForClient(ClientId));
	BestClientIndicator::WriteS16(vPacket, (int16_t)ClientId);
	BestClientIndicator::WriteString(vPacket, BESTCLIENT_VERSION);
	BestClientIndicator::WriteString(vPacket, "");
	BestClientIndicator::AppendProof(vPacket, pSharedToken);

	const int Sent = net_udp_send(m_Socket, &m_ServerAddr, vPacket.data(), (int)vPacket.size());
	if(g_Config.m_DbgClientIndicator >= 2 || Sent < 0)
		DebugLogF("sent %s bytes=%d result=%d", PacketTypeName(BestClientIndicator::PACKET_VERSION_ANNOUNCE), (int)vPacket.size(), Sent);
}

void CClientIndicator::SendLeaveForAll()
{
	if(!m_Socket || !m_HasServerAddr)
		return;
	for(const auto &[ClientId, Local] : m_LocalPlayers)
		SendPresencePacket(ClientId, BestClientIndicator::PACKET_LEAVE);
}

void CClientIndicator::ProcessIncomingPackets(bool Force)
{
	if(!m_Socket || !m_HasServerAddr)
		return;

	const int64_t StartTick = time_get();
	if(!CSubsystemTicker::ShouldRunPeriodic(StartTick, m_LastPresencePollTick, time_freq() / 20, Force))
		return;
	int ReceivedPackets = 0;
	int ProcessedPackets = 0;

	for(int PacketCount = 0; PacketCount < BestClientIndicator::MAX_RECEIVE_PACKETS_PER_TICK; ++PacketCount)
	{
		NETADDR From = NETADDR_ZEROED;
		unsigned char *pRawData = nullptr;
		const int DataSize = net_udp_recv(m_Socket, &From, &pRawData);
		if(DataSize <= 0 || !pRawData)
			break;
		ReceivedPackets++;
		if(g_Config.m_DbgClientIndicator >= 2)
		{
			BestClientIndicator::EPacketType Type = BestClientIndicator::PACKET_JOIN;
			int Offset = 0;
			const bool HasHeader = BestClientIndicator::ReadHeader(pRawData, DataSize, Type, Offset);
			DebugLogF("received udp bytes=%d type=%s", DataSize, HasHeader ? PacketTypeName((int)Type) : "invalid");
		}

		if(net_addr_comp(&From, &m_ServerAddr) != 0)
		{
			if(g_Config.m_DbgClientIndicator >= 2)
				DebugLog("ignoring packet from unexpected source");
			continue;
		}

		const int PayloadSize = DataSize - BestClientIndicator::SERVER_SIGNATURE_SIZE;
		if(PayloadSize <= 0 || !RustVerifyClientIndicatorSignature(
					       rust::Slice<const uint8_t>(pRawData, PayloadSize),
					       rust::Slice<const uint8_t>(pRawData + PayloadSize, BestClientIndicator::SERVER_SIGNATURE_SIZE)))
		{
			DebugLogF("discarded unauthenticated indicator response bytes=%d", DataSize);
			continue;
		}

		ProcessedPackets++;
		if(PayloadSize == 6 + 2 + (int)sizeof(CUuid) + 8 + 1 && pRawData[4] == V4_SELF_STATUS)
		{
			BestClientIndicator::EPacketType Type;
			int Offset;
			int16_t ClientId;
			CUuid Nonce;
			uint64_t Revision;
			uint8_t Fake;
			if(!m_ReleaseSession.Active() ||
				!BestClientIndicator::ReadHeader(pRawData, PayloadSize, Type, Offset) ||
				!BestClientIndicator::ReadS16(pRawData, PayloadSize, Offset, ClientId) ||
				!BestClientIndicator::ReadUuid(pRawData, PayloadSize, Offset, Nonce) ||
				!BestClientIndicator::ReadU64(pRawData, PayloadSize, Offset, Revision) ||
				!BestClientIndicator::ReadU8(pRawData, PayloadSize, Offset, Fake) || Fake > 1)
				continue;
			const auto It = m_LocalPlayers.find(ClientId);
			if(It == m_LocalPlayers.end())
				continue;
			auto &Local = It->second;
			if(Local.m_Session != m_ReleaseSession.Id() || Local.m_Nonce != Nonce ||
				Local.m_Name != PlayerNameForClient(ClientId) || Revision <= Local.m_Revision)
				continue;
			Local.m_Revision = Revision;
			Local.m_FakeUntil = Fake ? Local.m_SentAt + 15 * time_freq() : 0;
			continue;
		}
		if(PayloadSize == 6 + (int)sizeof(CUuid) && m_ReleaseSession.Active() && pRawData[4] == V4_EXPIRED)
		{
			BestClientIndicator::EPacketType Type;
			int Offset;
			CUuid Session;
			if(BestClientIndicator::ReadHeader(pRawData, PayloadSize, Type, Offset) &&
				BestClientIndicator::ReadUuid(pRawData, PayloadSize, Offset, Session) && Session == m_ReleaseSession.Id())
				m_ReleaseSession.Reset();
			continue;
		}
		BestClientIndicator::CPeerState PeerState;
		if(BestClientIndicator::ReadPeerStatePacket(pRawData, PayloadSize, PeerState))
		{
			DebugLogF("received peer_state client_id=%d", PeerState.m_ClientId);
			if(IsValidPeerClientId(PeerState.m_ClientId) && PeerState.m_ServerAddress == m_PresenceCache.ServerAddress())
			{
				UpdatePeer(PeerState.m_ClientId, PeerState.m_PlayerName);
			}
			continue;
		}

		if(BestClientIndicator::ReadPeerRemovePacket(pRawData, PayloadSize, PeerState))
		{
			DebugLogF("received peer_remove client_id=%d", PeerState.m_ClientId);
			if(IsValidPeerClientId(PeerState.m_ClientId) && PeerState.m_ServerAddress == m_PresenceCache.ServerAddress())
			{
				const auto It = m_Peers.find(PeerState.m_ClientId);
				if(It == m_Peers.end() || It->second.m_Name == PeerState.m_PlayerName)
					ForgetPeer(PeerState.m_ClientId);
			}
			continue;
		}

		BestClientIndicator::CPeerList PeerList;
		if(BestClientIndicator::ReadPeerListPacket(pRawData, PayloadSize, PeerList) &&
			PeerList.m_ServerAddress == m_PresenceCache.ServerAddress())
		{
			DebugLogF("received peer_list count=%llu", (unsigned long long)PeerList.m_vClientIds.size());
			PeerList.m_vClientIds.erase(std::remove_if(PeerList.m_vClientIds.begin(), PeerList.m_vClientIds.end(),
							    [](int ClientId) { return !IsValidPeerClientId(ClientId); }),
				PeerList.m_vClientIds.end());
			m_PresenceCache.Replace(PeerList.m_vClientIds);
			for(auto It = m_Peers.begin(); It != m_Peers.end();)
			{
				if(!m_PresenceCache.IsPresent(It->first))
					It = m_Peers.erase(It);
				else
					++It;
			}
			continue;
		}

		if(BestClientIndicator::ReadPeerDevStatePacket(pRawData, PayloadSize, PeerState))
		{
			DebugLogF("received peer_dev_state client_id=%d", PeerState.m_ClientId);
			if(IsValidPeerClientId(PeerState.m_ClientId) && PeerState.m_ServerAddress == m_PresenceCache.ServerAddress())
			{
				if(PeerState.m_Developer)
					m_DeveloperClientIds.insert(PeerState.m_ClientId);
				else
					m_DeveloperClientIds.erase(PeerState.m_ClientId);
			}
			continue;
		}

		if(BestClientIndicator::ReadPeerDevListPacket(pRawData, PayloadSize, PeerList) &&
			PeerList.m_ServerAddress == m_PresenceCache.ServerAddress())
		{
			DebugLogF("received peer_dev_list count=%llu", (unsigned long long)PeerList.m_vClientIds.size());
			m_DeveloperClientIds.clear();
			for(const int ClientId : PeerList.m_vClientIds)
			{
				if(IsValidPeerClientId(ClientId))
					m_DeveloperClientIds.insert(ClientId);
			}
			continue;
		}

		BestClientIndicator::CPeerVersionState PeerVersionState;
		if(BestClientIndicator::ReadPeerVersionStatePacket(pRawData, PayloadSize, PeerVersionState))
		{
			DebugLogF("received peer_version_state client_id=%d", PeerVersionState.m_ClientId);
			if(IsValidPeerClientId(PeerVersionState.m_ClientId) && PeerVersionState.m_ServerAddress == m_PresenceCache.ServerAddress())
			{
				const bool Verified = !PeerVersionState.m_Fake && PeerVersionState.m_Checksum == "verified";
				auto &Peer = UpdatePeer(PeerVersionState.m_ClientId, PeerVersionState.m_PlayerName);
				Peer.m_Version = BestClientDisplayVersion(PeerVersionState.m_ClientVersion, Verified);
				Peer.m_Fake = PeerVersionState.m_Fake;
				if(Verified)
					Peer.m_Light = false;
			}
			continue;
		}

		if(BestClientIndicator::ReadPeerEditionStatePacket(pRawData, PayloadSize, PeerState))
		{
			DebugLogF("received peer_edition_state client_id=%d", PeerState.m_ClientId);
			if(IsValidPeerClientId(PeerState.m_ClientId) && PeerState.m_ServerAddress == m_PresenceCache.ServerAddress())
			{
				UpdatePeer(PeerState.m_ClientId, PeerState.m_PlayerName).m_Light = PeerState.m_Light;
			}
			continue;
		}

		BestClientIndicator::CDevAuthResult DevAuthResult;
		if(BestClientIndicator::ReadDevAuthResultPacket(pRawData, PayloadSize, DevAuthResult) &&
			DevAuthResult.m_ServerAddress == m_PresenceCache.ServerAddress())
		{
			DebugLogF("received dev_auth_result success=%d", DevAuthResult.m_Success ? 1 : 0);
			if(IsValidPeerClientId(DevAuthResult.m_ClientId))
			{
				if(DevAuthResult.m_Success)
				{
					m_DeveloperClientIds.insert(DevAuthResult.m_ClientId);
				}
				else
					m_DeveloperClientIds.erase(DevAuthResult.m_ClientId);
			}
			continue;
		}

		if(g_Config.m_DbgClientIndicator >= 2)
			DebugLogF("received udp packet from indicator server but did not match known packet formats bytes=%d", DataSize);
	}

	const int64_t EndTick = time_get();
	const int64_t Delta = EndTick - StartTick;
	if(g_Config.m_DbgClientIndicator && Delta > SlowPacketProcessTicks())
	{
		const int64_t Ms = (Delta * 1000) / time_freq();
		DebugLogF("ProcessIncomingPackets slow: %lldms received=%d processed=%d", (long long)Ms, ReceivedPackets, ProcessedPackets);
	}
}

void CClientIndicator::SyncLocalRegistrations(bool Force)
{
	if(!m_Socket || !m_HasServerAddr)
		return;

	const int64_t Now = time_get();
	if(!CSubsystemTicker::ShouldRunPeriodic(Now, m_LastRegistrationSyncTick, time_freq() / 4, Force))
		return;

	std::array<bool, MAX_CLIENTS> aClientActive{};
	for(const int ClientId : GameClient()->m_aLocalIds)
	{
		if(ClientId >= 0 && ClientId < MAX_CLIENTS)
			aClientActive[ClientId] = GameClient()->m_aClients[ClientId].m_Active;
	}
	const auto DesiredClientIds = BestClientIndicatorClient::CollectActiveLocalClientIds(GameClient()->m_aLocalIds, aClientActive);

	for(const int ClientId : DesiredClientIds.m_vClientIds)
	{
		if(m_LocalPlayers.try_emplace(ClientId).second)
		{
			SendPresencePacket(ClientId, BestClientIndicator::PACKET_JOIN);
			SendVersionPacket(ClientId);
			SendDevAuthPacket(ClientId);
			ForgetPeer(ClientId);
			m_PresenceCache.SetPresent(ClientId, true);
			DebugLogF("registered local client_id=%d", ClientId);
		}
	}

	for(auto It = m_LocalPlayers.begin(); It != m_LocalPlayers.end();)
	{
		if(!DesiredClientIds.Contains(It->first))
		{
			SendPresencePacket(It->first, BestClientIndicator::PACKET_LEAVE);
			ForgetPeer(It->first);
			DebugLogF("unregistered local client_id=%d", It->first);
			It = m_LocalPlayers.erase(It);
		}
		else
		{
			++It;
		}
	}
}

void CClientIndicator::UpdatePresence()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		if(m_WasPresenceEnabled || m_Socket)
			StopPresence(true);
		SetPresenceBlockReason("presence update skipped: client offline");
		m_WasPresenceEnabled = false;
		return;
	}

	if(EffectiveSharedToken()[0] == '\0')
	{
		SetPresenceBlockReason("presence update skipped: effective shared token is empty");
		m_WasPresenceEnabled = true;
		return;
	}

	EnsurePresenceSocket();
	if(!m_Socket || !m_HasServerAddr)
	{
		if(m_LastPresenceBlockReason.empty())
			SetPresenceBlockReason("presence update skipped: udp socket is not ready");
		m_WasPresenceEnabled = true;
		return;
	}

	const char *pCurrentGameServer = CurrentGameServerAddress();
	if(m_PresenceCache.ServerAddress() != pCurrentGameServer && !m_LocalPlayers.empty())
		SendLeaveForAll();
	if(pCurrentGameServer[0] == '\0')
	{
		SetPresenceBlockReason("presence update skipped: current game server address is empty");
		if(m_PresenceCache.SetServerAddress(""))
		{
			m_LocalPlayers.clear();
			m_DeveloperClientIds.clear();
			m_Peers.clear();
			m_LastHeartbeatTick = 0;
		}
		m_WasPresenceEnabled = true;
		return;
	}
	if(m_PresenceCache.SetServerAddress(pCurrentGameServer))
	{
		DebugLog("presence game server changed");
		m_LocalPlayers.clear();
		m_DeveloperClientIds.clear();
		m_Peers.clear();
		m_LastHeartbeatTick = 0;
	}
	str_copy(m_aCachedGameServerAddr, pCurrentGameServer, sizeof(m_aCachedGameServerAddr));
	ClearPresenceBlockReason();

	const int64_t Now = time_get();
	if(m_LastPollTick == 0 || Now - m_LastPollTick >= time_freq() / 10) // 10 Hz (~every 5 ticks)
	{
		m_LastPollTick = Now;
		for(auto It = m_Peers.begin(); It != m_Peers.end();)
		{
			const int ClientId = It->first;
			const bool Matches = GameClient()->m_aClients[ClientId].m_Active && It->second.m_Name == PlayerNameForClient(ClientId);
			if(Matches)
				It->second.m_SeenInGame = true;
			const bool Stale = !Matches && It->second.m_SeenInGame;
			++It;
			if(Stale)
				ForgetPeer(ClientId);
		}
		if(str_comp(g_Config.m_BcClientIndicatorServerAddress, "150.241.70.188:8778") == 0)
		{
			const CUuid PreviousSession = m_ReleaseSession.Id();
			const bool WasRejected = m_ReleaseSession.Rejected();
			m_ReleaseSession.Update(Engine(), Http(), Storage(), m_ClientInstanceId);
			if(PreviousSession != m_ReleaseSession.Id() || WasRejected != m_ReleaseSession.Rejected())
			{
				m_LastHeartbeatTick = 0;
				DebugLog(m_ReleaseSession.Active() ? "release verified" : (m_ReleaseSession.Rejected() ? "release rejected" : "release pending"));
			}
		}
		SyncLocalRegistrations(false);
		ProcessIncomingPackets(false);
	}
	if(m_LastHeartbeatTick == 0 || Now - m_LastHeartbeatTick > time_freq() * 5)
	{
		const bool SendDevAuth = g_Config.m_BcClientIndicatorSecretKey[0] != '\0';
		for(const auto &[ClientId, Local] : m_LocalPlayers)
		{
			SendPresencePacket(ClientId, BestClientIndicator::PACKET_HEARTBEAT);
			SendVersionPacket(ClientId);
			if(SendDevAuth)
				SendDevAuthPacket(ClientId);
		}
		m_LastHeartbeatTick = Now;
		DebugLogF("heartbeat tick sent for %llu local clients", (unsigned long long)m_LocalPlayers.size());
	}

	m_WasPresenceEnabled = true;
}

void CClientIndicator::ResetBrowserTask()
{
	if(m_pBrowserJob)
	{
		m_pBrowserJob->Abort();
		m_pBrowserJob = nullptr;
	}
	if(m_pBrowserTask)
	{
		m_pBrowserTask->Abort();
		m_pBrowserTask = nullptr;
	}
}

void CClientIndicator::FinishTokenRefresh()
{
	if(!m_pTokenTask)
		return;
	json_value *pJson = BestClient::ParseHttpJson(*m_pTokenTask, 32 * 1024, 2);
	if(!pJson)
	{
		DebugLog("token request returned invalid data");
		return;
	}
	const json_value &Token = (*pJson)["token"];
	if(Token.type == json_string && Token.u.string.length > 0 && Token.u.string.length < sizeof(m_aWebSharedToken) &&
		Token.u.string.length == std::strlen(Token.u.string.ptr) && !str_has_cc(Token.u.string.ptr))
	{
		const bool Changed = str_comp(EffectiveSharedToken(), Token.u.string.ptr) != 0;
		str_copy(m_aWebSharedToken, Token.u.string.ptr);
		if(Changed)
			StopPresence(true);
	}
	json_value_free(pJson);
}

void CClientIndicator::ResetTokenTask()
{
	if(m_pTokenTask)
	{
		m_pTokenTask->Abort();
		m_pTokenTask = nullptr;
	}
}

void CClientIndicator::ApplyBrowserSnapshot()
{
	ServerBrowser()->SetBestClientPlayers(m_BrowserCache.Players());
}

void CClientIndicator::ResetPresenceState()
{
	m_ReleaseSession.Reset();
	m_LastHeartbeatTick = 0;
	m_LastPollTick = 0;
	m_LastPresenceStartAttempt = 0;
	m_WasPresenceEnabled = false;
	m_LocalPlayers.clear();
	m_DeveloperClientIds.clear();
	m_Peers.clear();
	m_PresenceCache.Clear();
	m_aLastGameServerAddr[0] = '\0';
	m_aLastBlockedGameServerAddr[0] = '\0';
	m_aCachedGameServerAddr[0] = '\0';
	m_LastPresenceBlockReason.clear();
}

void CClientIndicator::ResetTokenState()
{
	ResetTokenTask();
	m_aWebSharedToken[0] = '\0';
}

void CClientIndicator::ReapplyBrowserSnapshot()
{
	ApplyBrowserSnapshot();
}

bool CClientIndicator::IsBrowserCacheRefreshing() const
{
	return (m_pBrowserTask && !m_pBrowserTask->Done()) || (m_pBrowserJob && !m_pBrowserJob->Done());
}

bool CClientIndicator::IsPresenceEnabled() const
{
	return Client()->State() == IClient::STATE_ONLINE;
}

const char *CClientIndicator::EffectiveSharedToken() const
{
	if(m_aWebSharedToken[0] != '\0')
		return m_aWebSharedToken;
	return g_Config.m_BcClientIndicatorSharedToken;
}

void CClientIndicator::DebugLog(const char *pText) const
{
	if(!g_Config.m_DbgClientIndicator)
		return;
	log_info(LOG_SCOPE, "%s", pText);
}

void CClientIndicator::DebugLogF(const char *pFormat, ...) const
{
	if(!g_Config.m_DbgClientIndicator)
		return;
	char aBuf[1024];
	va_list Args;
	va_start(Args, pFormat);
	str_format_v(aBuf, sizeof(aBuf), pFormat, Args);
	va_end(Args);
	log_info(LOG_SCOPE, "%s", aBuf);
}

void CClientIndicator::SetPresenceBlockReason(const char *pReason)
{
	if(m_LastPresenceBlockReason == pReason)
		return;
	m_LastPresenceBlockReason = pReason;
	DebugLog(pReason);
}

void CClientIndicator::ClearPresenceBlockReason()
{
	m_LastPresenceBlockReason.clear();
}
