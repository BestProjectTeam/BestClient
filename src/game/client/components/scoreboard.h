/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_SCOREBOARD_H
#define GAME_CLIENT_COMPONENTS_SCOREBOARD_H

#include <engine/console.h>
#include <engine/graphics.h>

#include <game/client/component.h>
// bestclient
#include <game/client/components/bestclient/gradient.h>
// bestclient
#include <game/client/ui.h>
#include <game/client/ui_rect.h>

class CScoreboard : public CComponent
{
	struct CScoreboardRenderState
	{
		float m_TeamStartX;
		float m_TeamStartY;
		int m_CurrentDDTeamSize;
		// bestclient
		const CNetObj_PlayerInfo *m_apPlayers[MAX_CLIENTS];
		// bestclient

		CScoreboardRenderState() :
			m_TeamStartX(0), m_TeamStartY(0), m_CurrentDDTeamSize(0) {}
	};

	void RenderTitleScore(CUIRect ScoreLabel, int Team, float TitleFontSize);
	void RenderTitle(CUIRect TitleLabel, int Team, const char *pTitle, float TitleFontSize);
	void RenderTitleBar(CUIRect TitleBar, int Team, const char *pTitle);
	void RenderGoals(CUIRect Goals);
	void RenderSpectators(CUIRect Spectators);
	void RenderMouseHint(CUIRect MouseHint);
	void RenderScoreboard(CUIRect Scoreboard, int Team, int CountStart, int CountEnd, CScoreboardRenderState &State, int NumPlayersForSize = -1);
	void GetRecordingNotificationText(char (&aBuf)[512]); // bestclient
	void RenderRecordingNotification(float x, float y, const char *pText); // bestclient

	static void ConKeyScoreboard(IConsole::IResult *pResult, void *pUserData);
	static void ConToggleScoreboardCursor(IConsole::IResult *pResult, void *pUserData);

	const char *GetTeamName(int Team) const;

	bool m_Active;

	IGraphics::CTextureHandle m_DeadTeeTexture;

	std::optional<vec2> m_LastMousePos;
	bool m_MouseUnlocked = false;

	void SetUiMousePos(vec2 Pos);
	void LockMouse();

	class CScoreboardPopupContext : public SPopupMenuId
	{
	public:
		CScoreboard *m_pScoreboard = nullptr;
		CButtonContainer m_FriendAction;
		CButtonContainer m_MuteAction;
		CButtonContainer m_EmoticonAction;

		CButtonContainer m_SpectateButton;
		// bestclient
		CButtonContainer m_TeamAction;
		CButtonContainer m_WarAction;
		CButtonContainer m_ProfileButton;
		CButtonContainer m_WhisperButton;
		CButtonContainer m_CopySkinButton;
		// bestclient
		CButtonContainer m_CopyGunpackButton;
		bool m_ShowCopyGunpack = false;
		// bestclient
		CButtonContainer m_VoteKickButton;
		CButtonContainer m_FindHoursButton;
		CButtonContainer m_ClipNameButton;
		CButtonContainer m_SwapButton;
		CButtonContainer m_VoiceMuteButton;
		CButtonContainer m_VoiceVolumeSlider;
		CButtonContainer m_TeamExitButton;
		CButtonContainer m_TeamJoinButton;
		CButtonContainer m_TeamInviteButton;
		CButtonContainer m_TeamKickButton;
		CButtonContainer m_TeamLockButton;
		int m_VoiceVolumePreview = -1;
		bool m_VoiceVolumeDirty = false;
		// bestclient

		int m_ClientId;
		bool m_IsLocal;
		bool m_IsSpectating;

		static CUi::EPopupMenuFunctionResult Render(void *pContext, CUIRect View, bool Active);
	} m_ScoreboardPopupContext;

	class CMapTitlePopupContext : public SPopupMenuId
	{
	public:
		CScoreboard *m_pScoreboard = nullptr;

		float m_FontSize;

		static CUi::EPopupMenuFunctionResult Render(void *pContext, CUIRect View, bool Active);
	} m_MapTitlePopupContext;
	char m_MapTitleButtonId;

	class CPlayerElement
	{
	public:
		char m_PlayerButtonId;
		char m_TimeTooltipId;
		char m_SpectatorSecondLineButtonId;
		char m_aTimeTooltip[32];

		CCachedText m_Score;
		CCachedText m_ScoreMillis;
		CCachedText m_Name;
		CCachedText m_MuteMark;
		// bestclient
		CCachedText m_FriendMark;
		CBcGroupText m_GroupText;
		float m_GroupWidth = -1.0f;
		float m_GroupSize = -1.0f;
		// bestclient
		CCachedText m_ReadyMark;
		CCachedText m_Clan;
		CCachedText m_Ping;
	};
	CPlayerElement m_aPlayers[MAX_CLIENTS];

	CCachedText m_TitleScore;
	CCachedText m_TitleScoreMillis;
	CCachedText m_HeadlineScore;
	CCachedText m_HeadlineName;
	CCachedText m_HeadlineClan;
	CCachedText m_HeadlinePing;

	// bestclient
	vec2 m_TextPixelsPerUnit = vec2(0.0f, 0.0f);
	// bestclient

public:
	CScoreboard();
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnInit() override;
	void OnReset() override;
	void OnShutdown() override;
	void OnWindowResize() override;
	void OnRender() override;
	void OnRelease() override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	bool OnInput(const IInput::CEvent &Event) override;

	bool IsActive() const;
	// bestclient
	bool IsShown() const;
	void ResetTexts();
	bool IsMouseUnlocked() const { return IsActive() && m_MouseUnlocked; }
	// bestclient
};

#endif
