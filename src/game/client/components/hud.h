/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_HUD_H
#define GAME_CLIENT_COMPONENTS_HUD_H
#include <engine/client.h>
#include <engine/shared/protocol.h>
#include <engine/textrender.h>

#include <generated/protocol.h>

#include <game/client/component.h>
// bestclient
#include <game/client/components/bestclient/gradient.h>
// bestclient
#include <game/client/render.h>
#include <game/client/ui_rect.h> // bestclient

struct SScoreInfo
{
	SScoreInfo()
	{
		Reset();
	}

	void Reset()
	{
		m_TextRankContainerIndex.Reset();
		m_TextScoreContainerIndex.Reset();
		m_RoundRectQuadContainerIndex = -1;
		m_OptionalNameTextContainerIndex.Reset();
		m_aScoreText[0] = 0;
		m_aRankText[0] = 0;
		m_aPlayerNameText[0] = 0;
		m_ScoreTextWidth = 0.f;
		m_Initialized = false;
	}

	STextContainerIndex m_TextRankContainerIndex;
	STextContainerIndex m_TextScoreContainerIndex;
	float m_ScoreTextWidth;
	char m_aScoreText[16];
	char m_aRankText[16];
	char m_aPlayerNameText[MAX_NAME_LENGTH];
	int m_RoundRectQuadContainerIndex;
	STextContainerIndex m_OptionalNameTextContainerIndex;

	bool m_Initialized;
};

class CHud : public CComponent
{
	float m_Width, m_Height;
	// bestclient
	float m_LastHudWidth = -1.0f;
	CUIRect m_WatermarkRect{};
	bool m_CountersRendered = false;
	CBcGroupText m_aScoreGroupText[2];
	// bestclient

	int m_HudQuadContainerIndex;
	SScoreInfo m_aScoreInfo[2];
	STextContainerIndex m_FPSTextContainerIndex;
	STextContainerIndex m_DDRaceEffectsTextContainerIndex;
	STextContainerIndex m_PlayerAngleTextContainerIndex;
	float m_PlayerPrevAngle;
	STextContainerIndex m_aPlayerSpeedTextContainers[2];
	float m_aPlayerPrevSpeed[2];
	int m_aPlayerSpeed[2];
	enum class ESpeedChange
	{
		NONE,
		INCREASE,
		DECREASE
	};
	ESpeedChange m_aLastPlayerSpeedChange[2];
	STextContainerIndex m_aPlayerPositionContainers[2];
	float m_aPlayerPrevPosition[2];

	void RenderCursor();

	void RenderTextInfo();
	void RenderConnectionWarning();
	void RenderTeambalanceWarning();

	void PrepareAmmoHealthAndArmorQuads();
	void RenderAmmoHealthAndArmor(const CNetObj_Character *pCharacter);

	void PreparePlayerStateQuads();
	void RenderPlayerState(int ClientId);

	int m_LastSpectatorCountTick;
	bool m_FreezeInfoInitialized = false;
	uint64_t m_CachedFreezeSkinRevision = 0;
	CTeeRenderInfo m_CachedFreezeInfo;
	int m_LastFps = -1;
	// bestclient
	vec2 m_LastFpsPosition;
	float m_LastFpsFontSize = -1.0f;
	friend class CHudModules;
	// bestclient
	float m_PracticeLine1Width = -1.0f;
	float m_PracticeLine2Width = -1.0f;
	int m_LastMovementInfoTick = -1;
	void RenderSpectatorCount(bool ForcePreview = false); // bestclient
	void RenderDummyActions(bool ForcePreview = false); // bestclient
	void RenderMovementInformation(bool ForcePreview = false); // bestclient

	void UpdateMovementInformationTextContainer(STextContainerIndex &TextContainer, float FontSize, float Value, float &PrevValue, bool AllowUpdate);
	void RenderMovementInformationTextContainer(STextContainerIndex &TextContainer, const ColorRGBA &Color, float X, float Y);

	class CMovementInformation
	{
	public:
		vec2 m_Pos;
		vec2 m_Speed;
		float m_Angle = 0.0f;
	};
	class CMovementInformation GetMovementInformation(int ClientId, int Conn) const;

	void RenderGameTimer();
	void RenderPauseNotification();
	void RenderSuddenDeath();

	void RenderScoreHud(bool ForcePreview = false); // bestclient
	int m_LastLocalClientId = -1;

	void RenderSpectatorHud();
	void RenderWarmupTimer();
	void RenderLocalTime(bool ForcePreview = false); // bestclient
	void RenderFrozenHud(bool ForcePreview = false); // bestclient
	void RenderNotifyLast(bool ForcePreview = false); // bestclient

	static constexpr float MOVEMENT_INFORMATION_LINE_HEIGHT = 8.0f;

public:
	CHud();
	int Sizeof() const override { return sizeof(*this); }

	void ResetHudContainers();
	void OnWindowResize() override;
	void OnReset() override;
	void OnRender() override;
	void OnInit() override;
	void OnNewSnapshot() override;

	// bestclient
	void EnsureHudSize(float Width, float Height)
	{
		m_Width = Width;
		m_Height = Height;
	}
	CUIRect GetScoreHudRect(bool ForcePreview = false) const;
	CUIRect GetSpectatorCountRect(bool ForcePreview = false);
	CUIRect GetDummyActionsRect(bool ForcePreview = false) const;
	CUIRect GetMovementInformationRect(bool ForcePreview = false) const;
	CUIRect GetLocalTimeRect(bool ForcePreview = false) const;
	CUIRect GetFrozenHudRect(bool ForcePreview = false) const;
	CUIRect GetNotifyLastRect(bool ForcePreview = false) const;

	CUIRect GetScoreHudEditorRect() const { return GetScoreHudRect(true); }
	void RenderScoreHudPreview() { RenderScoreHud(true); }
	CUIRect GetSpectatorCountHudEditorRect() { return GetSpectatorCountRect(true); }
	void RenderSpectatorCountPreview() { RenderSpectatorCount(true); }
	CUIRect GetDummyActionsHudEditorRect() const { return GetDummyActionsRect(true); }
	void RenderDummyActionsPreview() { RenderDummyActions(true); }
	CUIRect GetMovementInformationHudEditorRect() const { return GetMovementInformationRect(true); }
	void RenderMovementInformationPreview() { RenderMovementInformation(true); }
	CUIRect GetLocalTimeHudEditorRect() const { return GetLocalTimeRect(true); }
	void RenderLocalTimePreview() { RenderLocalTime(true); }
	CUIRect GetFrozenHudEditorRect() const { return GetFrozenHudRect(true); }
	void RenderFrozenHudPreview() { RenderFrozenHud(true); }
	CUIRect GetNotifyLastHudEditorRect() const { return GetNotifyLastRect(true); }
	void RenderNotifyLastPreview() { RenderNotifyLast(true); }
	// bestclient
	float GetPlayerRecordSeconds(int Dummy) const { return m_aPlayerRecord[Dummy]; }
	// bestclient

	// DDRace

	void OnMessage(int MsgType, void *pRawMsg) override;
	void RenderNinjaBarPos(float x, float y, float Width, float Height, float Progress, float Alpha = 1.0f);

private:
	void RenderRecord();
	void RenderDDRaceEffects();
	bool GetFrozenCountText(char (&aBuf)[64]) const; // bestclient
	CUIRect GetFrozenCountTextRect(const char *pText) const; // bestclient
	CUIRect GetRaceEffectsRect(float Width, float Height) const; // bestclient
	CUIRect GetCenteredHudNoticeRect() const; // bestclient
	void GetFrozenTeamCounts(int &NumInTeam, int &NumFrozen, int &LocalTeamId, int *pNumUnfreezing = nullptr) const; // bestclient
	float m_TimeCpDiff;
	float m_aPlayerRecord[NUM_DUMMIES];
	float m_FinishTimeDiff;
	int m_DDRaceTime;
	int m_FinishTimeLastReceivedTick;
	int m_TimeCpLastReceivedTick;
	bool m_ShowFinishTime;

	inline float GetMovementInformationBoxHeight() const; // bestclient
	inline int GetDigitsIndex(int Value, int Max);

	// Quad Offsets
	int m_aAmmoOffset[NUM_WEAPONS];
	int m_HealthOffset;
	int m_EmptyHealthOffset;
	int m_ArmorOffset;
	int m_EmptyArmorOffset;
	int m_aCursorOffset[NUM_WEAPONS];
	int m_FlagOffset;
	int m_AirjumpOffset;
	int m_AirjumpEmptyOffset;
	int m_aWeaponOffset[NUM_WEAPONS];
	int m_EndlessJumpOffset;
	int m_EndlessHookOffset;
	int m_JetpackOffset;
	int m_TeleportGrenadeOffset;
	int m_TeleportGunOffset;
	int m_TeleportLaserOffset;
	int m_SoloOffset;
	int m_CollisionDisabledOffset;
	int m_HookHitDisabledOffset;
	int m_HammerHitDisabledOffset;
	int m_GunHitDisabledOffset;
	int m_ShotgunHitDisabledOffset;
	int m_GrenadeHitDisabledOffset;
	int m_LaserHitDisabledOffset;
	int m_DeepFrozenOffset;
	int m_LiveFrozenOffset;
	int m_DummyHammerOffset;
	int m_DummyCopyOffset;
	int m_PracticeModeOffset;
	int m_Team0ModeOffset;
	int m_LockModeOffset;
};

#endif
