/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_BESTCLIENT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_BESTCLIENT_H

#include "animated_skin.h"
#include "animated_titles.h"
#include "changelog.h"
#include "local_kill_protection.h"
#include "menu_media_background.h"
#include "shared_gunpacks.h"
#include "skin_folders.h"

#include <base/color.h>
#include <base/vmath.h>

#include <engine/client.h>
#include <engine/client/enums.h>
#include <engine/graphics.h>
#include <engine/keys.h>

#include <game/client/component.h>
#include <game/teamscore.h>

#include <memory>
#include <string>
#include <vector>

class IHttpRequest;
class IConfigManager;
class IStorage;

class CManagedTeeRenderInfo;
class CTeeRenderInfo;

constexpr float BESTCLIENT_LOCAL_HAMMER_HIT_RADIUS = 120.0f;

bool BestClientShouldMuteOthersHookSound(int SoundId, bool MuteEnabled, bool LocalJustGrabbed);
bool BestClientShouldMuteOthersHammerHitSound(bool MuteEnabled, bool IsOtherPlayer);
bool BestClientShouldMuteOthersHammerWorldSound(int SoundId, bool MuteEnabled, bool IsOtherPlayer);
bool BestClientShouldMuteOthersAirJumpSound(bool MuteEnabled, bool IsOtherPlayer);
bool BestClientIsLocalHammerHitEvent(vec2 HitPos, bool LocalJustFired, vec2 LocalPos, float Radius = BESTCLIENT_LOCAL_HAMMER_HIT_RADIUS);

class CGameClient;
class CUIRect;
struct SUIAnimator;
class IGraphics;
struct CDataSprite;
bool BestClientShouldEnchant(const CGameClient *pGameClient, int ClientId, bool Weapon = false);
void BestClientDrawGlint(IGraphics *pGraphics, vec2 Center, vec2 Size, float Angle, float Time, float Alpha, int Flip = 0, const CDataSprite *pSprite = nullptr, bool Weapon = false, bool Preview = false);
void BestClientSetSkinPreview(CTeeRenderInfo &Info, float Time);

void BestClientPlayAirJump(CGameClient *pGameClient, int ClientId, vec2 Pos, float Alpha, float Volume);
void BestClientPlayHammerHit(CGameClient *pGameClient, vec2 Pos, float Alpha, float Volume, int ClientId);

class CBestClient : public CComponent
{
	CMenuMediaBackground m_MenuMediaBackground;
	IGraphics::CTextureHandle m_SeasonalButtonsTexture;
	CChangelog m_Changelog;
	CSharedGunpacks m_SharedGunpacks;
	CAnimatedSkin m_AnimatedSkin;
	CAnimatedTitles m_Titles;
	std::vector<std::string> m_vChatMuteParts;
	bool m_GoresHeavyWeapon = false;
	bool m_AbsoluteMenuCursor = false;
#if !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_IOS)
	int m_PreviousMenuCursorVisibility = 0;
#endif

	int m_aAutoTeamLockLastTeam[NUM_DUMMIES] = {TEAM_FLOCK, TEAM_FLOCK};
	int64_t m_aAutoTeamLockDeadlineTick[NUM_DUMMIES] = {};
	bool m_aAutoTeamLockPending[NUM_DUMMIES] = {};
	std::string m_VoteAnnouncement;
	int m_SixupVoteCaller = -1;
	CLocalKillProtectionState m_aLocalKillProtection[NUM_DUMMIES];
	bool m_LocalKillProtectionWasEnabled = false;
	int m_HoldKillKey = KEY_UNKNOWN;
	int m_HoldKillClientId = -1;
	int64_t m_HoldKillDeadline = 0;
	int m_SpecMovedActiveTick = -1;
	int m_SpecMovedLastTick = -1;
	float m_SpecMovedNotifyTime = -999.0f;
	bool m_SavesNotifySchedule = false;
	int64_t m_SavesNotifyDeadline = 0;

	std::shared_ptr<IHttpRequest> m_pFindHoursTask;
	char m_aFindHoursPlayer[MAX_NAME_LENGTH]{};

	float m_HudMaxFpsWindow = 0.0f;
	float m_HudMaxFpsShortest = 1.0f;
	int m_HudMaxFps = 1;
	int m_DynamicCameraClientId = -1;
	float m_DynamicCameraAngle = 0.0f;
	SScreenRotation m_DynamicCameraRotation;

	void UpdateFindHours();
	void UpdateLocalKillProtection();
	void UpdateLocalKillProtectionMessage(int MsgType, const void *pRawMsg);
	bool LocalKillProtectionActive(int Dummy) const;
	void UpdateHoldKill();
	void ResetFindHours();
	void DrawSeasonalButtonDecoration(const CUIRect &Rect, const CUIRect &TextureRect);
	static void SaveUiThemeFileCallback(IConfigManager *pConfigManager, void *pUserData);
	static void SaveChatMutePartsCallback(IConfigManager *pConfigManager, void *pUserData);

public:
	CSkinFolders m_SkinFolders;

	int Sizeof() const override { return sizeof(*this); }

	void OnInit() override;
	void OnShutdown() override;
	void OnReset() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	void OnMapLoad() override;
	void OnUpdate() override;
	void OnNewSnapshot() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnConsoleInit() override;

	void SetSixupVoteCaller(int ClientId) { m_SixupVoteCaller = ClientId; }
	int TakeVoteCaller(const char *pDescription);

	CMenuMediaBackground &MenuMediaBackground() { return m_MenuMediaBackground; }
	const CMenuMediaBackground &MenuMediaBackground() const { return m_MenuMediaBackground; }
	void RenderSeasonalButtonSnow(const CUIRect &Button);
	void RenderSeasonalBestClientTabOrnament(const CUIRect &Button, const SUIAnimator *pAnimator = nullptr);
	CChangelog &Changelog() { return m_Changelog; }
	void OnGunpackLoaded(const char *pPath);
	IGraphics::CTextureHandle HeldWeaponTexture(int ClientId, int Weapon, bool Ghost);
	CSharedGunpacks::SHookTextures HookTextures(int ClientId);
	CAnimatedTitles &Titles() { return m_Titles; }
	CAnimatedSkin &AnimatedSkin() { return m_AnimatedSkin; }
	IGraphics::CTextureHandle SpectatedCursorTexture(int ClientId, int Weapon);

	int ClientSideSkinSlot(int ClientId) const;
	void ApplyClientSideSkinForSlot(CTeeRenderInfo &RenderInfo, int Slot);
	CTeeRenderInfo TeeRenderInfoForClient(int ClientId);
	CTeeRenderInfo TeeRenderInfoForEvent(const CManagedTeeRenderInfo &Info);
	bool ApplyFrozenSkin(CTeeRenderInfo &RenderInfo, bool Frozen);
	bool UseDefaultFreezeColor(int ClientId, bool Frozen) const;

	void EnsureAudioDefaultPack();

	void UpdateAbsoluteMenuCursor(bool MenuActive);
	bool AbsoluteMenuCursorActive() const { return m_AbsoluteMenuCursor; }

	void UpdateGoresMode();
	void OnGoresFireInput(int Pressed);

	void UpdateAutoTeamLock();
	bool HandleKillBind();
	bool HandleCopiedKillBind(int Dummy);
	void OnChatCommandSent(const char *pLine);
	void OnBindRelease(int Key);
	void OnLocalKillProtectionDummyDisconnect();
	void UpdateSpecMovedNotify();
	void RenderSpecMovedNotify();
	void UpdateDynamicCamera();
	void PrepareDynamicCamera(const CComponent *pComponent);
	vec2 DynamicCameraCursorPosition(const CScreenRect &Screen, vec2 Target) const;
	const SScreenRotation &DynamicCameraRotation() const { return m_DynamicCameraRotation; }

	void OnClientNameChanged(int ClientId, const char *pNewName, const char *pNewClan);
	bool IsChatMutedByNamePart(int ClientId, int Team) const;
	bool SetChatMutePart(const char *pPart, bool Muted);

	int HudFramesPerSecond(float FrameTimeAverage);

	void CopyPlayerSkin(int ClientId);
	bool CanCopyGunpack(int ClientId) const;
	void CopyGunpack(int ClientId);
	void FetchFindHours(const char *pName);
};

float BestClientScoreboardPlayerPopupHeight(const class CGameClient *pGameClient, bool IsLocal, bool IsSpectatorRow, int ClientId, bool ShowCopyGunpack);

float BestClientTeeRenderSize(const class CGameClient *pGameClient, int ClientId);
void BestClientRenderRealHitbox(class IGraphics *pGraphics, class CGameClient *pGameClient, int ClientId, vec2 Position);
void BestClientRenderVotePercentages(class CUi *pUi, class ITextRender *pTextRender, const class CUIRect &Bars, int Yes, int No, int Total);
void BestClientRenderIndicatorIcon(class IGraphics *pGraphics, const class CUIRect &Rect, bool Developer = false, bool Fake = false, bool Light = false, ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
void BestClientRenderIndicatorImage(class IGraphics *pGraphics, const class CUIRect &Rect, int ImageId, ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
void BestClientRenderRushieIcon(class IGraphics *pGraphics, const class CUIRect &Rect);

constexpr const char *BESTCLIENT_BETTER_FONT_FACE = "ActayWide Bold";
void BestClientApplyMenuFont(class ITextRender *pTextRender);
void BestClientRefreshMenuFont(class CGameClient *pGameClient);
bool BestClientOpenDemoInNewClient(IStorage *pStorage, const char *pAbsoluteDemoPath);

#endif
