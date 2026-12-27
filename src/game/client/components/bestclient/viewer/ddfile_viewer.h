#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_VIEWER_DDFILE_VIEWER_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_VIEWER_DDFILE_VIEWER_H

#include "official_catalog.h"

#include <base/hash.h>
#include <base/vmath.h>

#include <engine/shared/demo.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client/component.h>

#include <array>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class IHttpRequest;
class CUIRect;
class CCollision;

class CDDFileViewer : public CComponent, private CDemoPlayer::IListener
{
	struct CReplayMap;

	enum
	{
		ARCHIVE_WAIT = -2,
		ARCHIVE_NONE = -1,
		SOURCE_DDNET = 0,
		SOURCE_DDFILE = 1,
		SOURCE_LOCAL = 2,
		NUM_SOURCES = 3,
		PREFER_DDNET = NUM_SOURCES,
	};
	struct CArchiveRun
	{
		char m_aId[SHA256_MAXSTRSIZE] = "";
		char m_aName[512] = "";
		char m_aOfficialBlob[97] = "";
		char m_aOfficialRevision[33] = "";
		int m_Camera = -1;
		int m_MatchedCamera = -1;
		bool m_SingleFinisher = false;
		std::bitset<MAX_CLIENTS> m_Teammates;
		int m_Rank = -1;
		int m_TeamRank = -1;
		std::string m_LocalPath;
		CMapInfo m_LocalMap{};
		bool m_MapMatches = true;

		int Camera() const { return m_MatchedCamera >= 0 ? m_MatchedCamera : m_Camera; }
	};

	static constexpr int MAX_ARCHIVE_RUNS = 10;
	struct CArchiveSelection
	{
		std::array<CArchiveRun, MAX_ARCHIVE_RUNS> m_Runs;
		int m_Count = 0;
		int m_Index = -1;
		int m_Source = 0;
		bool m_TeamBoard = false;
		bool m_DDNetPlayerDemos = false;

		bool HasRun() const { return m_Index >= 0 && m_Index < m_Count && m_Index < MAX_ARCHIVE_RUNS; }
	};

	struct CArchiveHistory
	{
		std::array<std::string, 2> m_aRunIds;
		std::optional<bool> m_LastTeamBoard;
	};

	struct CDDFileRunList
	{
		std::string m_Project;
		std::vector<CArchiveRun> m_vRuns;
	};

	struct CReplayAnchor
	{
		vec2 m_Position;
		int m_Checkpoint = -1;
	};
	struct CSeekRegion
	{
		static constexpr int MAX_STEPS = 36;
		static constexpr int SIDE = 2 * MAX_STEPS + 1;
		std::array<int8_t, SIDE * SIDE> m_aSteps;
		int m_X;
		int m_Y;

		void Build(const CCollision &From, const CCollision &To, vec2 Position);
		int Steps(vec2 Position) const;
	};

	CSnapshotDelta m_Delta;
	CNetObjHandler m_NetObjects;
	std::shared_ptr<IHttpRequest> m_pArchiveRequest;
	COfficialReplayCatalog m_OfficialCatalog;
	std::shared_ptr<IHttpRequest> m_pMenuCheckRequest;
	std::shared_ptr<IHttpRequest> m_pMenuRanksRequest;
	std::shared_ptr<IHttpRequest> m_pMenuMapRequest;
	const char *m_pMenuProject = nullptr;
	std::string m_MenuResolvedProject;
	int64_t m_MenuCheckExpiry = 0;
	int64_t m_MenuRanksExpiry = 0;
	int64_t m_MenuMapRetry = 0;
	std::optional<bool> m_MenuSharedMap;
	bool m_MenuHasDDFile = false;
	bool m_MenuHasOfficial = false;
	std::array<bool, 2> m_aEnabledOnlineSources{true, true};
	class CUnpackDemoJob;
	class CIndexDemoJob;
	class CLocalDemosJob;
	std::shared_ptr<CUnpackDemoJob> m_pUnpackJob;
	std::shared_ptr<CIndexDemoJob> m_pIndexJob;
	std::shared_ptr<CLocalDemosJob> m_pLocalDemosJob;
	std::vector<CArchiveRun> m_vLocalRuns;
	int64_t m_NextLocalScan = 0;
	bool m_LocalScanReady = false;
	std::shared_ptr<const CDemoPlayer::CFileIndex> m_pPreparedIndex;
	CArchiveSelection m_Archive;
	std::optional<CArchiveSelection> m_ArchiveBehindPicker;
	std::array<CArchiveHistory, NUM_SOURCES> m_aArchiveHistory;
	std::optional<CDDFileRunList> m_CachedDDFileRuns;
	std::shared_ptr<IHttpRequest> m_pLoginRequest;
	std::string m_LoginTicket;
	std::string m_AccountName;
	uint64_t m_LoginGeneration = 0;
	std::string m_DeviceProof;
	bool m_AccountLoaded = false;
	const char *m_pLoginError = nullptr;
	bool m_RenewingDevice = false;
	bool m_TriedDeviceRenewal = false;
	int m_RenewRun = -1;
	char m_aLoginProof[SHA256_MAXSTRSIZE] = "";
	char m_aLoginCode[9] = "";
	std::chrono::steady_clock::time_point m_LoginDeadline;
	std::chrono::steady_clock::time_point m_NextLoginPoll;
	int m_NextRunIndex = -1;
	int m_NextSource = -1;
	int m_SkippedArchiveSource = -1;
	int m_TrackedTee = -1;
	bool m_TeeVisible = false;
	bool m_ArchiveOpen = false;
	bool m_WaitingForArchiveSources = false;
	bool m_ArchivePickerOpen = false;
	bool m_DDNetHasNoReplay = false;
	bool m_SharedArchiveMap = false;
	bool m_TryNextSource = false;
	std::array<bool, NUM_SOURCES> m_aTriedSources{};
	bool m_SaveArchiveSource = false;
	bool m_CheckingAvailability = false;
	bool m_DDFileAvailable = false;
	bool m_TriedDDFileListRefresh = false;
	bool m_OfficialDownload = false;
	const char *m_pArchiveError = nullptr;
	const char *m_pServerProject = "auto";
	std::string m_ArchiveProject;
	char m_aArchiveError[192] = "";
	char m_aTemporaryDemo[IO_MAX_PATH_LENGTH] = "";
	struct CCachedDemo
	{
		std::string m_Key;
		std::string m_Path;
		std::shared_ptr<const CDemoPlayer::CFileIndex> m_pIndex;
	};
	static constexpr size_t MAX_CACHED_DEMOS = 2;
	std::vector<CCachedDemo> m_vCachedDemos;
	std::string m_DemoCacheKey;
	bool m_UsingCachedDemo = false;
	char m_aCompressedDemo[IO_MAX_PATH_LENGTH] = "";
	std::optional<CReplayAnchor> m_ViewerPosition;
	std::optional<CReplayAnchor> m_ViewerTeammatePosition;
	std::optional<CReplayAnchor> m_SeekAnchor;
	std::unique_ptr<CDemoPlayer> m_pPendingPlayer;
	std::unique_ptr<CReplayMap> m_pPendingReplayMap;
	CCollision *m_pSeekCollision = nullptr;
	struct CSeekPlayer
	{
		int m_Checkpoint = -1;
		std::optional<vec2> m_PreviousPosition;
	};
	std::array<CSeekPlayer, MAX_CLIENTS> m_aSeekPlayers;
	CSeekPlayer m_SeekPrimary;
	bool m_SeekAnyPlayer = false;
	int m_BestPositionPlayer = -1;
	int m_BestPositionCheckpoint = -1;
	enum class ESeekRace
	{
		UNTRACKED,
		BEFORE_START,
		RUNNING,
		FINISHED,
	};
	ESeekRace m_SeekRace = ESeekRace::UNTRACKED;
	std::chrono::steady_clock::time_point m_PositionDeadline;
	CSeekRegion m_SeekRegion;
	std::optional<CSeekRegion> m_SeekTeammateRegion;
	bool m_BestPositionUsesTeammateAnchor = false;
	int m_BestPositionTick = -1;
	int m_BestPositionSteps = CSeekRegion::MAX_STEPS + 1;
	float m_BestPositionDistance = 0.0f;
	int m_PositionSamples = 0;
	const char *PlayLocal(const char *pPath, const std::optional<CReplayAnchor> &Anchor = std::nullopt, bool *pWrongMap = nullptr, std::unique_ptr<CReplayMap> pReplayMap = {});
	const char *ActivateReplay(std::unique_ptr<CDemoPlayer> pPlayer, std::optional<int> Tick);
	void ClearPendingReplay();
	void CompleteArchivePlayback();
	void ShowArchiveError(const char *pError);
	bool TryArchiveFallback();
	bool TryNextArchiveRun();
	bool ArchiveLoading() const;
	static std::unique_ptr<CReplayMap> LoadReplayMap(IStorage &Storage, CDemoPlayer &Player, const CMapInfo &MapInfo);
	void CancelArchiveRequest();
	const char *ServerProject() const;
	std::shared_ptr<IHttpRequest> PlayerDemoListRequest(const char *pProject, bool Availability);
	bool m_Enabled = false;
	void InitViewer();
	void ResetMenuCheck();
	void ResetLocalDemos();
	void UpdateLocalDemos(int64_t Now);
	int NextAutomaticArchive() const;
	void OpenPreferredArchive();
	void UpdateMenuAvailability();
	void UpdateMenuDDFile(const char *pQuery, int64_t Now);
	void UpdateSharedMap(int64_t Now);
	std::string_view MenuArchiveProject() const;
	void FetchArchive(bool CheckAvailability = false);
	void SelectArchive(int Source);
	static bool SourceEnabled(int Source);
	bool HasOfficialReplay() const { return SourceEnabled(SOURCE_DDNET) && m_MenuHasOfficial && !m_DDNetHasNoReplay; }
	int NextArchiveSource(bool Backwards) const;
	bool HasDDFileAccount() const { return !m_LoginTicket.empty() || !m_DeviceProof.empty(); }
	void LoadAccount();
	bool RemoveDeviceProof();
	void StartLogin(const char *pProject);
	void LoginFailed(const char *pMessage);
	std::string ReadDeviceProof();
	void SaveDeviceProof(std::string_view Proof);
	const char *AccountProject() const;
	std::shared_ptr<IHttpRequest> RequestDeviceTicket(const char *pProject);
	bool ReadLoginResponse(const IHttpRequest &Request);
	void RejectDevice();
	bool StartDeviceRenewal(int RunIndex = -1);
	void FinishDeviceRenewal(const IHttpRequest &Request, int Status);
	void UpdateLogin();
	void CancelLogin();
	void SetLoginTicket(std::string Ticket);
	void AddArchiveAuthorization(IHttpRequest &Request);
	void RenderArchivePicker(CUIRect Screen);
	void ReturnFromArchive();
	void KeepReplayBehindPicker(bool CaptureTeammate = false);
	std::optional<CReplayAnchor> ReplayTeammateAnchor(int Focus, vec2 Position, const CCollision &Collision) const;
	const CArchiveSelection &DisplayedArchive() const { return m_ArchiveBehindPicker ? *m_ArchiveBehindPicker : m_Archive; }
	struct CBoardRuns
	{
		std::array<int, MAX_ARCHIVE_RUNS> m_aIndices{};
		int m_Count = 0;
	};
	static CBoardRuns BoardRuns(const CArchiveSelection &Archive, bool Team);
	static const char *ArchiveRunId(const CArchiveSelection &Archive, int Index);
	int PreferredBoardRun(const CArchiveSelection &Archive, bool Team, const CBoardRuns &Board) const;
	void RememberArchiveRun();
	int OtherBoardRun() const;
	int ReadDDFileRuns(const IHttpRequest &Request);
	std::optional<int> ReadOfficialRuns(const IHttpRequest &Request);
	void StartPreferredArchiveRun();
	void StartRun(int RunIndex, bool UseCache = true);
	void FinishLocalRun(std::unique_ptr<CReplayMap> pReplayMap);
	const CCachedDemo *FindCachedDemo() const;
	void ClearDemoCache();
	void UseCachedDemo(const CCachedDemo &Demo);
	void UpdateArchive();
	void FinishDownload(int Status, bool Ready, bool TooLarge = false);
	void RemoveTemporaryDemo();
	void FindStartPosition();
	void ReadSeekSnapshot(const CSnapshot &Snapshot, int Tick);
	void RenderOpeningPanel(class CMenus &Menus);
	CUi *Ui() const;
	CGameClient *m_pNativeScene = nullptr;
	bool m_ReplacingNativePlayback = false;
	bool m_NativeWasPaused = false;
	int FindTee() const;
	void ToggleFollow();
	void CancelOpening();
	void OnDemoPlayerSnapshot(void *pData, int Size) override;
	void OnDemoPlayerMessage(void *pData, int Size) override {}
	vec2 m_ViewCenter{};
	float m_ViewZoom = 1.0f;
	bool m_ViewFollowsTee = false;
	std::string m_ViewFollowName;

public:
	CDDFileViewer();
	~CDDFileViewer() override;
	int Sizeof() const override { return sizeof(*this); }
	bool Active() const { return IsNativePlayback() || m_ArchiveOpen; }
	bool Opening() const { return m_ArchiveOpen && ArchiveLoading(); }
	bool LoggedIn();
	const char *AccountName() const { return m_AccountName.c_str(); }
	const char *LoginCode() const { return m_aLoginCode; }
	const char *TakeLoginError() { return std::exchange(m_pLoginError, nullptr); }
	void ToggleLogin();
	bool ShowViewerButton() const;
	bool HasRecording() const;
	bool Searching() const;
	const char *MenuStatus() const;
	void RestoreView();
	void RestoreFollow();
	static constexpr float BAR_WIDTH = 674.0f;
	static constexpr float BAR_HEIGHT = 65.0f;
	enum class EPlaybackAction
	{
		NONE,
		CLOSE,
		STOP,
		PLAY_PAUSE,
		PREV_MARKER,
		NEXT_MARKER,
		BACK,
		FORWARD,
		SLOWER,
		FASTER
	};
	EPlaybackAction DrawPlaybackBar(const CUIRect &Bar, CUIRect &SeekBar, std::span<const std::string> Durations, int &SkipIndex);
	void UpdateAutoPause();
	void ResetAutoPause();
	bool IsNativePlayback() const { return m_pNativeScene != nullptr; }
	int ArchiveCamera() const;
	void SetNativeScene(CGameClient *pScene);
	void RenderArchivePanel(class CMenus &Menus, CUIRect Screen);
	bool ArchivePickerOpen() const { return m_ArchivePickerOpen; }
	bool CanSwitchArchive() const { return m_ArchiveOpen && NextArchiveSource(false) >= 0; }
	const char *ArchiveName() const;
	bool IsOpeningLocalArchive() const { return m_Archive.m_Source == SOURCE_LOCAL; }
	void SwitchArchive(bool Backwards);
	void FormatCurrentBoard(char *pBuffer, int BufferSize) const;
	bool CanSwitchBoard() const { return OtherBoardRun() >= 0; }
	void SwitchBoard();
	int ReplaySeries(int &Position) const;
	void SwitchRun(bool Backwards);
	const char *Open();
	const char *ReplayName() const;
	void Close();
	void OnReset() override
	{
		Close();
		CancelLogin();
		m_OfficialCatalog.CancelRequests();
		ClearDemoCache();
		ResetMenuCheck();
		ResetLocalDemos();
	}
	void OnMapLoad() override { OnReset(); }
	void OnShutdown() override { OnReset(); }
	void OnUpdate() override;
	void OnRender() override;
	bool OnInput(const IInput::CEvent &Event) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	bool OnTouchState(std::vector<IInput::CTouchFingerState> &vTouchFingerStates) override { return Active(); }
};

#endif
