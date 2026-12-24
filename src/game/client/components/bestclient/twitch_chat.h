/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_TWITCH_CHAT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_TWITCH_CHAT_H

#include <base/lock.h>

#include <engine/external/readerwriterqueue/ReaderWriterQueue.h>

#include <game/client/component.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

class CTwitchChat : public CComponent
{
public:
	enum class EState
	{
		Disconnected,
		Connecting,
		Connected,
		Error,
	};

	int Sizeof() const override { return sizeof(*this); }

	void OnUpdate() override;
	void OnShutdown() override;

	void Start() REQUIRES_STD_MUTEX_UNLOCKED(m_StatusMutex);
	void Stop();
	bool IsActive() const;
	EState State() const;
	void GetStatusText(char *pBuf, int BufSize) const REQUIRES_STD_MUTEX_UNLOCKED(m_StatusMutex);

private:
	enum
	{
		MAX_CHANNEL_LENGTH = 64,
		MAX_STATUS_LENGTH = 128,
		MAX_QUEUED_MESSAGES = 256,
	};

	struct SQueuedMessage
	{
		std::string m_Name;
		std::string m_Text;
	};

	mutable std::mutex m_StatusMutex;
	std::thread m_Worker;
	std::atomic<bool> m_StopRequested{false};
	std::atomic<bool> m_WorkerRunning{false};
	std::atomic<EState> m_State{EState::Disconnected};
	char m_aStatusText[MAX_STATUS_LENGTH] = "";
	char m_aStatusDetail[MAX_STATUS_LENGTH] = "";
	std::atomic<uint64_t> m_ReceivedMessages{0};
	std::atomic<uint64_t> m_DroppedMessages{0};
	moodycamel::ReaderWriterQueue<SQueuedMessage> m_MessageQueue{MAX_QUEUED_MESSAGES};

	void SetStatus(const char *pMessage, const char *pDetail = "") REQUIRES_STD_MUTEX_UNLOCKED(m_StatusMutex);
	void SetState(EState State);
	void QueueChatMessage(const char *pName, const char *pText);
	void FlushChatMessages();
	void WorkerMain(const std::string &Channel) REQUIRES_STD_MUTEX_UNLOCKED(m_StatusMutex);
	bool RunConnection(const std::string &Channel, bool &ImmediateReconnect) REQUIRES_STD_MUTEX_UNLOCKED(m_StatusMutex);
	void HandleIrcLine(const char *pLine);

	static bool ParseChannel(const char *pInput, char *pOut, int OutSize);
	static bool ExtractTagValue(const char *pTags, const char *pKey, char *pOut, int OutSize);
};

#endif
