/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_CLIENTINDICATOR_CLIENT_INDICATOR_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_CLIENTINDICATOR_CLIENT_INDICATOR_H

#include "browser_cache.h"
#include "client_indicator_sync.h"
#include "presence_cache.h"
#include "release_session.h"

#include <base/net.h>

#include <engine/http.h>
#include <engine/shared/uuid_manager.h>

#include <game/client/component.h>

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

class CClientIndicator : public CComponent
{
public:
	CClientIndicator();
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnReset() override;
	void OnUpdate() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnShutdown() override;

	bool IsPlayerBestClient(int ClientId) const;
	bool IsPlayerBClient(int ClientId) const { return IsPlayerBestClient(ClientId); }
	bool IsPlayerDeveloper(int ClientId) const;
	bool IsPlayerFakeVersion(int ClientId) const;
	bool IsPlayerLightEdition(int ClientId) const;
	bool GetPlayerVersionLabel(int ClientId, char *pVersion, int VersionSize) const;
	int PlayerIndicatorImage(int ClientId, bool *pIsBestClient = nullptr) const;
	static int BrowserPlayerIndicatorImage(const CServerInfo::CClient &Player);
	static int ServerIndicatorImage(const CServerInfo &Server);

	const std::unordered_map<std::string, std::unordered_map<std::string, std::string>> &AllPlayerVersions() const { return m_BrowserCache.PlayerVersionsByServer(); }

	void RefreshBrowserCache(bool Force);
	void RefreshToken(bool Force);
	void ReapplyBrowserSnapshot();
	bool IsBrowserCacheRefreshing() const;

private:
	NETSOCKET m_Socket = nullptr;
	NETADDR m_ServerAddr{};
	bool m_HasServerAddr = false;
	char m_aLastPresenceServerAddr[256] = "";
	char m_aLastGameServerAddr[NETADDR_MAXSTRSIZE] = "";
	char m_aLastBlockedGameServerAddr[NETADDR_MAXSTRSIZE] = "";
	bool m_WasPresenceEnabled = false;
	int64_t m_LastHeartbeatTick = 0;
	int64_t m_LastPresenceStartAttempt = 0;
	int64_t m_LastBrowserRefreshTick = 0;
	int64_t m_LastTokenRefreshTick = 0;
	int64_t m_LastPresencePollTick = 0;
	int64_t m_LastPollTick = 0;
	int64_t m_LastRegistrationSyncTick = 0;
	int64_t m_LastPerfReportTick = 0;
	int64_t m_LastUpdateCostTick = 0;
	int64_t m_MaxUpdateCostTick = 0;
	int64_t m_TotalUpdateCostTick = 0;
	int64_t m_UpdateSamples = 0;
	char m_aCachedGameServerAddr[NETADDR_MAXSTRSIZE] = "";
	CUuid m_ClientInstanceId = UUID_ZEROED;
	struct CLocalStatus
	{
		CUuid m_Session = UUID_ZEROED;
		CUuid m_Nonce = UUID_ZEROED;
		std::string m_Name;
		uint64_t m_Revision = 0;
		int64_t m_SentAt = 0;
		int64_t m_FakeUntil = 0;
	};
	std::unordered_map<int, CLocalStatus> m_LocalPlayers;
	std::unordered_set<int> m_DeveloperClientIds;
	struct CPeerInfo
	{
		std::string m_Name;
		std::string m_Version;
		bool m_Fake = false;
		bool m_Light = false;
		bool m_SeenInGame = false;
	};
	std::unordered_map<int, CPeerInfo> m_Peers;
	CPresenceCache m_PresenceCache;
	CReleaseSession m_ReleaseSession;

	std::shared_ptr<IHttpRequest> m_pBrowserTask = nullptr;
	std::shared_ptr<class CBrowserCacheJob> m_pBrowserJob = nullptr;
	std::shared_ptr<IHttpRequest> m_pTokenTask = nullptr;
	CBrowserCache m_BrowserCache;
	char m_aWebSharedToken[256] = "";
	std::string m_LastPresenceBlockReason;

	const CPeerInfo *PeerInfo(int ClientId) const;
	CPeerInfo &UpdatePeer(int ClientId, const std::string &Name);
	void ForgetPeer(int ClientId);
	void OpenPresenceSocket();
	void ClosePresenceSocket();
	void StopPresence(bool SendLeavePackets);
	void EnsurePresenceSocket();
	void UpdatePresence();
	void ProcessIncomingPackets(bool Force = false);
	void SyncLocalRegistrations(bool Force = false);
	void SendPresencePacket(int ClientId, int PacketType);
	void SendDevAuthPacket(int ClientId);
	void SendVersionPacket(int ClientId);
	void SendLeaveForAll();
	const char *CurrentGameServerAddress();
	const char *PlayerNameForClient(int ClientId) const;

	void ResetBrowserTask();
	void FinishTokenRefresh();
	void ResetTokenTask();
	void ResetPresenceState();
	void ResetTokenState();
	void ApplyBrowserSnapshot();
	bool IsPresenceEnabled() const;
	const char *EffectiveSharedToken() const;
	void DebugLog(const char *pText) const;
	[[gnu::format(printf, 2, 3)]]
	void DebugLogF(const char *pFormat, ...) const;
	void SetPresenceBlockReason(const char *pReason);
	void ClearPresenceBlockReason();
};

#endif
