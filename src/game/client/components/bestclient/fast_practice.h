/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_FAST_PRACTICE_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_FAST_PRACTICE_H

#include <engine/client/enums.h>
#include <engine/console.h>

#include <generated/protocol.h>

#include <game/client/component.h>
#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>
#include <game/prng.h>

#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>

class CFastPractice : public CComponent
{
public:
	struct SLocalRaceState
	{
		vec2 m_Position = vec2(0.0f, 0.0f);
		int m_CurrentTick = -1;
		int m_StartTick = -1;
		bool m_Finished = false;
	};

	int Sizeof() const override { return sizeof(*this); }

	bool Enabled() const { return m_Enabled; }
	bool Active() const { return m_Enabled; }
	bool CanEnable() const;
	void Toggle();
	void Enable();
	void Disable();
	bool ConsumeKillCommand();
	bool ConsumePracticeChatCommand(int Team, const char *pLine);
	void ResetPracticeToAnchor();

	void PrepareInputForSend(int *pData, int Size, bool Dummy);
	void BuildNeutralInput(CNetObj_PlayerInput &OutInput, bool Dummy) const;
	void SyncFromPrediction();
	bool HandleDeath(CCharacter *pChar);
	void HandleTeleport(CCharacter *pChar, int Index);
	bool TeleGunTile(vec2 Pos, int Weapon, bool &Blue) const;
	void QueueTeleGun(CCharacter *pChar, vec2 Pos, vec2 PrevPos, bool PlayerHit, bool Blue) const;
	bool Playing() const;
	bool Spectating() const;
	bool IsPaused(int Id) const { return LocalSpectating() && Id >= 0 && Id == m_aPracticeIds[m_SpectatorConn]; }
	bool IsSpecCharacter(int Id) const { return IsPaused(Id) && m_SpecCharacter; }
	bool LocalSpectating() const { return Active() && m_LocalSpectating; }
	void OnWeaponPickup(CCharacter *pChar, int Weapon);
	void OnDummySwap();
	void OnDummyDisconnect();
	bool SelectSpectator(int ClientId);
	void UpdateSpectatorView();
	ivec2 SpectatorViewOffset(int Conn, ivec2 Previous) const;
	bool ConsumeCursorTeleport(int Conn, vec2 Pos);
	bool HasPracticePickup(int Id, const CPickupData &Data);
	bool HasMapDoor(const CLaserData &Data) const;
	bool HasDragger(int Id, const CLaserData &Data);
	void RenderMapDoors();
	void InvalidateBufferedInputState();
	bool IsPracticeParticipant(int ClientId) const;
	bool IsOtherTeamForRender(int ClientId) const;
	bool ShouldShowPracticeFrozenSkin(int ClientId) const;
	int ControlledPracticeId() const;
	int PartnerPracticeId() const;
	int CurrentPracticeDummyId() const;
	bool GetRaceState(int ClientId, SLocalRaceState &State) const;
	void ApplyRaceTime(int &Seconds) const;

	CGameWorld &PracticeWorld() { return m_PracticeWorld; }
	CGameWorld &PracticePrevWorld() { return m_PracticePrevWorld; }
	const CGameWorld &PracticeWorld() const { return m_PracticeWorld; }
	const CGameWorld &PracticePrevWorld() const { return m_PracticePrevWorld; }

	void UpdateCharacterView(int ClientId);
	bool GetMeowClientRenderPosition(int ClientId, vec2 &Pos) const;

	void OnReset() override;
	void OnMapLoad() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnNewSnapshot() override;
	void OnRender() override;
	void OnConsoleInit() override;

private:
	enum
	{
		INPUT_HISTORY_SIZE = 200,
	};

	struct SStoredInput
	{
		CNetObj_PlayerInput m_Input{};
		int m_Tick = -1;
	};

	struct SGhostData
	{
		bool m_Valid = false;
		int m_ClientId = -1;
		vec2 m_Pos = vec2(0.0f, 0.0f);
		vec2 m_Direction = vec2(1.0f, 0.0f);
		int m_Angle = 0;
		int m_Weapon = WEAPON_HAMMER;
		int m_HookState = HOOK_RETRACTED;
		vec2 m_HookPos = vec2(0.0f, 0.0f);
	};

	struct SPracticeCommandState
	{
		bool m_RescueManual = false;
		bool m_HasRescueAuto = false;
		bool m_HasRescueManual = false;
		bool m_HasLastTeleport = false;
		bool m_HasLastDeath = false;
		bool m_InvincibleAddedEndlessJump = false;
		vec2 m_RescueAutoPos = vec2(0.0f, 0.0f);
		vec2 m_RescueManualPos = vec2(0.0f, 0.0f);
		vec2 m_LastTeleportPos = vec2(0.0f, 0.0f);
		vec2 m_LastDeathPos = vec2(0.0f, 0.0f);
	};

	struct SPracticeRaceState
	{
		int m_StartTick = -1;
		int m_FinishTick = -1;
	};

	struct SMapDoor
	{
		vec2 m_From = vec2(0.0f, 0.0f);
		vec2 m_To = vec2(0.0f, 0.0f);
		int m_Number = 0;
	};

	bool m_Enabled = false;
	int m_DummyCopyMoves = 0;
	int m_DummyHammer = 0;
	int m_DummyControl = 0;
	int m_DummyFire = 0;
	int m_DummyHook = 0;
	int m_DummyJump = 0;
	bool m_LocalSpectating = false;
	int m_SpectatorStartId = -1;
	bool m_WantSpec = false;
	bool m_SpecCharacter = false;
	std::array<CNetObj_PlayerInput, NUM_DUMMIES> m_aSpectatorInputs{};
	int m_SpectatorId = -1;
	int m_SpectatorConn = 0;
	int m_SpectatorWaitTick = -1;
	std::array<int, NUM_DUMMIES> m_aPracticeIds{-1, -1};
	std::array<CNetObj_PlayerInput, NUM_DUMMIES> m_aServerInputs{};
	std::array<vec2, MAX_CLIENTS> m_aSpawnPos{};
	std::array<int, NUM_DUMMIES> m_aHealth{};
	std::array<int, NUM_DUMMIES> m_aArmor{};
	SStoredInput m_aaStoredInputs[NUM_DUMMIES][INPUT_HISTORY_SIZE]{};
	CNetObj_Character m_aFastRenderPrev[MAX_CLIENTS]{};
	CNetObj_Character m_aFastRenderCur[MAX_CLIENTS]{};
	std::array<bool, MAX_CLIENTS> m_aFastRenderValid{};
	bool m_SnowHookLogic = false;
	std::array<int, MAX_CLIENTS> m_aLastEventTick{};
	std::array<CCharacterCore, MAX_CLIENTS> m_aPublishedPredicted{};
	std::array<CCharacterCore, MAX_CLIENTS> m_aPublishedPrevPredicted{};
	std::array<CCharacterCore, MAX_CLIENTS> m_aPublishedRegularPredicted{};
	std::array<bool, MAX_CLIENTS> m_aPublishedValid{};

	SGhostData m_MainGhost;
	SGhostData m_DummyGhost;
	std::array<int, MAX_CLIENTS> m_aFreezeSkinTicks{};
	int m_LastFreezeSkinDebounceTick = -1;
	std::array<SPracticeCommandState, MAX_CLIENTS> m_aPracticeCommandState{};
	std::array<SPracticeRaceState, MAX_CLIENTS> m_aPracticeRaceState{};

	CCollision m_Collision;
	std::array<CTuningParams, TuneZone::NUM> m_aTuning;
	CPrng m_Random;
	CPrng m_PreviewRandom;
	CGameWorld m_PracticeWorld;
	CGameWorld m_PreviewWorld;
	CGameWorld m_PracticePrevWorld;
	bool m_MapEntitiesReady = false;
	std::vector<CPickupData> m_vMapPickups;
	std::vector<SMapDoor> m_vMapDoors;
	std::vector<vec2> m_vSpawns;
	std::vector<CLaserData> m_vDraggers;
	using TMoverPoint = std::pair<int, int>;
	std::map<TMoverPoint, std::set<TMoverPoint>> m_MoverPaths;
	void IndexMover(vec2 Origin);
	bool MatchesOrigin(vec2 Origin, vec2 Pos) const;

	static constexpr int FREEZE_SKIN_DEBOUNCE_TICKS = 3;

	static void ConFastPracticeToggle(IConsole::IResult *pResult, void *pUserData);

	void ResetPracticeState();
	void ClearMapEntities();
	void BuildMapEntities();
	void SpawnMapEntities(CGameWorld &World) const;
	void ResetCommandState();
	void ResetPracticeRaceStates();
	void UpdatePracticeRaceState(int ClientId, const CCharacter *pChar, int Tick);
	void SyncPracticeWorldConfig(CGameWorld &World);
	void UpdateGhostData();
	void UpdateGhostForClientId(int ClientId, SGhostData &Ghost);
	void Rebuild();
	bool InitParticipant(int Id, int Conn);
	void RefreshFastInputs();
	void PrunePracticeWorld(CGameWorld &World) const;
	void UpdateFreezeSkinDebounce();
	void RenderGhost(const SGhostData &Ghost, float Alpha) const;
	void ReleaseBufferedInputState();
	void CaptureServerInputs();
	void ResetStoredInputs();
	void StoreInput(const CNetObj_PlayerInput &Input, int Conn, int Tick);
	CNetObj_PlayerInput StoredInput(int Tick, int Conn) const;
	bool CanSpectate(int Id) const;
	bool HasSpectatorPosition(int Id) const;
	void SetSpectating(bool Active, int Target, bool WantSpec = false);
	void AdvanceWorld(CGameWorld &World, int Tick, bool Preview);
	void TickPracticeWorld();
	void StorePredictionState(CGameWorld &World, bool Preview);
	void SeedPredictionHistory();
	void CachePredictedCore(int ClientId, const CCharacterCore &Core);
	void CachePrevPredictedCore(int ClientId, const CCharacterCore &Core);
	void CacheRegularPredictedCore(int ClientId, const CCharacterCore &Core);
	void RepublishCachedCores() const;
	void FinishMutation();
	void FillRenderCharacter(CCharacter *pChar, CNetObj_Character &Out) const;
	bool IsDeathTile(CCharacter *pChar) const;
	void ResetCharacterToSaved(int ClientId, CCharacter *pChar, bool Preview);
	void PlayCoreEvents(CCharacter *pChar, int Tick);
	void PublishParticipantCores(int LocalClientId, int DummyClientId);

	[[gnu::format(printf, 2, 3)]]
	void EchoPractice(const char *pFormat, ...) const;
	static bool ParseCommandArgs(const char *pLine, std::vector<std::string> &vArgs);
	static bool ParseCoordinateToken(const char *pToken, float Base, float &Out);
	int FindClientByName(const char *pName) const;
	void NormalizeCharacterAfterReset(CCharacter *pChar, vec2 Pos) const;
	void TeleportCharacter(CCharacter *pChar, const vec2 &Pos) const;
	void SaveTeleportHistory(int ClientId, const vec2 &CurrentPos, const vec2 &TargetPos);
	void ApplyPracticeTeleport(int ClientId, CCharacter *pChar, vec2 TargetPos, bool Rescue = false);
	void GivePracticeWeapon(CCharacter *pChar, int Weapon, bool Remove) const;
	void EnsureActiveWeaponIsValid(CCharacter *pChar) const;
	void TogglePracticeHit(CCharacter *pChar, int Weapon) const;
	vec2 ClampToPracticePlayableBounds(const vec2 &Pos) const;
	void StoreLastTeleport(int ClientId, const vec2 &Pos);
	void StoreLastDeathPosition(int ClientId, const vec2 &Pos);
	bool IsSafeRescueTile(int Tile) const;
	bool IsSafeRescuePosition(const vec2 &Pos, float ProximityRadius) const;
	void TrackSafeRescuePosition(int ClientId, CCharacter *pChar);
	bool ExecutePracticeMetaCommand(const std::string &Cmd);
	bool ExecutePracticeRescueCommand(int LocalClientId, CCharacter *pChar, const std::string &Cmd, const std::vector<std::string> &vArgs);
	bool ExecutePracticeTeleportCommand(int LocalClientId, CCharacter *pChar, const std::string &Cmd, const std::vector<std::string> &vArgs);
	bool ExecutePracticeStateCommand(CCharacter *pChar, const std::string &Cmd);
	bool ExecutePracticeWeaponCommand(CCharacter *pChar, const std::string &Cmd, const std::vector<std::string> &vArgs);
	bool ExecutePracticeMovementCommand(int LocalClientId, CCharacter *pChar, const std::string &Cmd, const std::vector<std::string> &vArgs);
	bool ExecutePracticeInvincibleCommand(int LocalClientId, CCharacter *pChar, const std::vector<std::string> &vArgs);
	bool ExecutePracticeCollisionCommand(CCharacter *pChar, const std::string &Cmd);
	bool ExecutePracticeHitOthersCommand(CCharacter *pChar, const std::vector<std::string> &vArgs);
	bool ExecutePracticeCommand(int LocalClientId, CCharacter *pChar, const std::vector<std::string> &vArgs);
};

#endif
