/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "scoreboard.h"

#include <base/dbg.h>
#include <base/time.h>

#include <engine/console.h>
#include <engine/demo.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/http.h> // bestclient
#include <engine/serverbrowser.h> // bestclient
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <generated/client_data7.h>
#include <generated/protocol.h>

#include <game/client/animstate.h>
#include <game/client/components/bestclient/bestclient.h> // bestclient
#include <game/client/components/bestclient/gradient.h> // bestclient
#include <game/client/components/bestclient/platform_support.h> // bestclient
#include <game/client/components/countryflags.h>
#include <game/client/components/motd.h>
#include <game/client/components/statboard.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <cmath>

// Horizontal spacing of the scoreboard contents, both to its edges and between columns
static constexpr float MARGIN = 10.0f;
static constexpr float ROUNDING = 7.5f;
static constexpr ColorRGBA BACKGROUND_COLOR(0.0f, 0.0f, 0.0f, 0.5f);

static constexpr float POPUP_WIDTH = 150.0f; // bestclient

static constexpr ColorRGBA TEAM_RED_TITLE_COLOR(0.975f, 0.17f, 0.17f);
static constexpr ColorRGBA TEAM_BLUE_TITLE_COLOR(0.17f, 0.46f, 0.975f);

static constexpr const char *TIME_WIDTH_TEXT = "00:00:00";

CScoreboard::CScoreboard()
{
	CScoreboard::OnReset();
}

void CScoreboard::SetUiMousePos(vec2 Pos)
{
	const vec2 WindowSize = vec2(Graphics()->WindowWidth(), Graphics()->WindowHeight());
	const CUIRect *pScreen = Ui()->Screen();

	const vec2 UpdatedMousePos = Ui()->UpdatedMousePos();
	Pos = Pos / vec2(pScreen->w, pScreen->h) * WindowSize;
	Ui()->OnCursorMove(Pos.x - UpdatedMousePos.x, Pos.y - UpdatedMousePos.y);
}

void CScoreboard::LockMouse()
{
	Ui()->ClosePopupMenus();
	m_MouseUnlocked = false;
	SetUiMousePos(m_LastMousePos.value());
	m_LastMousePos = Ui()->MousePos();
}

void CScoreboard::ConKeyScoreboard(IConsole::IResult *pResult, void *pUserData)
{
	CScoreboard *pSelf = static_cast<CScoreboard *>(pUserData);

	pSelf->GameClient()->m_Spectator.OnRelease();
	pSelf->GameClient()->m_Emoticon.OnRelease();

	pSelf->m_Active = pResult->GetInteger(0) != 0;

	if(!pSelf->IsActive() && pSelf->m_MouseUnlocked)
	{
		pSelf->LockMouse();
	}
}

void CScoreboard::ConToggleScoreboardCursor(IConsole::IResult *pResult, void *pUserData)
{
	CScoreboard *pSelf = static_cast<CScoreboard *>(pUserData);

	if(!pSelf->IsActive() ||
		pSelf->GameClient()->m_Menus.IsActive() ||
		pSelf->GameClient()->m_Chat.IsActive() ||
		pSelf->Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		return;
	}

	pSelf->m_MouseUnlocked = !pSelf->m_MouseUnlocked;

	if(!pSelf->m_MouseUnlocked)
	{
		pSelf->Ui()->ClosePopupMenus();
	}

	vec2 OldMousePos = pSelf->Ui()->MousePos();

	if(pSelf->m_LastMousePos == std::nullopt)
	{
		pSelf->SetUiMousePos(pSelf->Ui()->Screen()->Center());
	}
	else
	{
		pSelf->SetUiMousePos(pSelf->m_LastMousePos.value());
	}

	// save pos, so moving the mouse in esc menu doesn't change the position
	pSelf->m_LastMousePos = OldMousePos;
}

void CScoreboard::OnConsoleInit()
{
	Console()->Register("+scoreboard", "", CFGFLAG_CLIENT, ConKeyScoreboard, this, "Show scoreboard");
	Console()->Register("toggle_scoreboard_cursor", "", CFGFLAG_CLIENT, ConToggleScoreboardCursor, this, "Toggle scoreboard cursor");
}

void CScoreboard::OnInit()
{
	m_DeadTeeTexture = Graphics()->LoadTexture("deadtee.png", IStorage::TYPE_ALL);
}

void CScoreboard::OnReset()
{
	m_Active = false;
	m_MouseUnlocked = false;
	m_LastMousePos = std::nullopt;
}

void CScoreboard::ResetTexts()
{
	for(CPlayerElement &Player : m_aPlayers)
	{
		Player.m_Score.Reset(TextRender());
		Player.m_ScoreMillis.Reset(TextRender());
		Player.m_Name.Reset(TextRender());
		Player.m_MuteMark.Reset(TextRender());
		// bestclient
		Player.m_FriendMark.Reset(TextRender());
		Player.m_GroupText = {};
		Player.m_GroupWidth = -1.0f;
		// bestclient
		Player.m_ReadyMark.Reset(TextRender());
		Player.m_Clan.Reset(TextRender());
		Player.m_Ping.Reset(TextRender());
	}
	m_TitleScore.Reset(TextRender());
	m_TitleScoreMillis.Reset(TextRender());
	m_HeadlineScore.Reset(TextRender());
	m_HeadlineName.Reset(TextRender());
	m_HeadlineClan.Reset(TextRender());
	m_HeadlinePing.Reset(TextRender());
}

void CScoreboard::OnShutdown()
{
	ResetTexts();
}

void CScoreboard::OnWindowResize()
{
	ResetTexts();
}

void CScoreboard::OnRelease()
{
	m_Active = false;

	if(m_MouseUnlocked)
	{
		LockMouse();
	}
}

bool CScoreboard::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	if(!IsActive() || !m_MouseUnlocked)
		return false;

	Ui()->ConvertMouseMove(&x, &y, CursorType);
	Ui()->OnCursorMove(x, y);

	return true;
}

bool CScoreboard::OnInput(const IInput::CEvent &Event)
{
	if(m_MouseUnlocked && Event.m_Key == KEY_ESCAPE && (Event.m_Flags & IInput::FLAG_PRESS))
	{
		LockMouse();
		return true;
	}

	return IsActive() && m_MouseUnlocked;
}

void CScoreboard::RenderTitle(CUIRect TitleLabel, int Team, const char *pTitle, float TitleFontSize)
{
	const bool IsMapTitle = !GameClient()->IsTeamPlay();
	if(IsMapTitle && m_MouseUnlocked && GameClient()->m_aMapDescription[0] != '\0')
	{
		const int ButtonResult = Ui()->DoButtonLogic(&m_MapTitleButtonId, 0, &TitleLabel, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
		if(ButtonResult != 0)
		{
			m_MapTitlePopupContext.m_pScoreboard = this;

			m_MapTitlePopupContext.m_FontSize = 12.0f;
			const float MaxWidth = 300.0f;
			const float Margin = 5.0f;
			const char *pDescription = GameClient()->m_aMapDescription;
			const float TextWidth = std::min(std::ceil(TextRender()->TextWidth(m_MapTitlePopupContext.m_FontSize, pDescription) + 0.5f), MaxWidth);
			float TextHeight = 0.0f;
			STextSizeProperties TextSizeProps{};
			TextSizeProps.m_pHeight = &TextHeight;
			TextRender()->TextWidth(m_MapTitlePopupContext.m_FontSize, pDescription, -1, TextWidth, 0, TextSizeProps);

			Ui()->DoPopupMenu(&m_MapTitlePopupContext, Ui()->MouseX(), Ui()->MouseY(), TextWidth + Margin * 2, TextHeight + Margin * 2, &m_MapTitlePopupContext, CMapTitlePopupContext::Render);
		}
		if(Ui()->HotItem() == &m_MapTitleButtonId)
		{
			TitleLabel.Draw(ColorRGBA(0.7f, 0.7f, 0.7f, 0.3f), IGraphics::CORNER_ALL, 5.0f);
		}
	}

	SLabelProperties Props;
	Props.m_MaxWidth = TitleLabel.w;
	Props.m_EllipsisAtEnd = true;
	Ui()->DoLabel(&TitleLabel, pTitle, TitleFontSize, Team == TEAM_RED ? TEXTALIGN_ML : TEXTALIGN_MR, Props);
}

void CScoreboard::RenderTitleScore(CUIRect ScoreLabel, int Team, float TitleFontSize)
{
	// map best
	char aScore[128] = "";
	const CNetObj_GameInfo *pGameInfoObj = GameClient()->m_Snap.m_pGameInfoObj;
	const bool TimeScore = GameClient()->m_GameInfo.m_TimeScore;
	const bool Race7 = Client()->IsSixup() && pGameInfoObj && pGameInfoObj->m_GameFlags & protocol7::GAMEFLAG_RACE;
	if(GameClient()->m_ReceivedDDNetPlayerFinishTimes || TimeScore || Race7)
	{
		if(GameClient()->m_MapBestTimeSeconds != FinishTime::UNSET)
		{
			Ui()->RenderTime(ScoreLabel,
				TitleFontSize,
				GameClient()->m_MapBestTimeSeconds,
				GameClient()->m_MapBestTimeSeconds == FinishTime::NOT_FINISHED_MILLIS,
				GameClient()->m_MapBestTimeMillis,
				GameClient()->m_ReceivedDDNetPlayerFinishTimesMillis,
				m_TitleScore, m_TitleScoreMillis, TextRender()->DefaultTextColor());
			return;
		}
	}
	else if(GameClient()->IsTeamPlay()) // normal score
	{
		const CNetObj_GameData *pGameDataObj = GameClient()->m_Snap.m_pGameDataObj;
		if(pGameDataObj)
		{
			str_format(aScore, sizeof(aScore), "%d", Team == TEAM_RED ? pGameDataObj->m_TeamscoreRed : pGameDataObj->m_TeamscoreBlue);
		}
	}
	else
	{
		if(GameClient()->ViewSpecInfo().m_Active && // bestclient
			GameClient()->ViewSpecInfo().m_SpectatorId != SPEC_FREEVIEW && // bestclient
			GameClient()->m_Snap.m_apPlayerInfos[GameClient()->ViewSpecInfo().m_SpectatorId]) // bestclient
		{
			str_format(aScore, sizeof(aScore), "%d", GameClient()->m_Snap.m_apPlayerInfos[GameClient()->ViewSpecInfo().m_SpectatorId]->m_Score); // bestclient
		}
		else if(GameClient()->m_Snap.m_pLocalInfo)
		{
			str_format(aScore, sizeof(aScore), "%d", GameClient()->m_Snap.m_pLocalInfo->m_Score);
		}
	}

	const float ScoreTextWidth = aScore[0] != '\0' ? TextRender()->TextWidth(TitleFontSize, aScore, -1, -1.0f, 0) : 0.0f;
	if(ScoreTextWidth != 0.0f)
	{
		Ui()->DoLabel(&ScoreLabel, aScore, TitleFontSize, Team == TEAM_RED ? TEXTALIGN_MR : TEXTALIGN_ML);
	}
}

void CScoreboard::RenderTitleBar(CUIRect TitleBar, int Team, const char *pTitle)
{
	dbg_assert(Team == TEAM_RED || Team == TEAM_BLUE, "Team invalid");

	const float TitleFontSize = 20.0f;
	const float ScoreTextWidth = TextRender()->TextWidth(TitleFontSize, TIME_WIDTH_TEXT);
	const float TitleTextWidth = TextRender()->TextWidth(TitleFontSize, pTitle);

	TitleBar.VMargin(MARGIN, &TitleBar);
	CUIRect TitleLabel, ScoreLabel;
	if(Team == TEAM_RED)
	{
		TitleBar.VSplitRight(ScoreTextWidth, &TitleLabel, &ScoreLabel);
		TitleLabel.VSplitRight(5.0f, &TitleLabel, nullptr);
		TitleLabel.VSplitLeft(std::min(TitleTextWidth + 2.0f, TitleLabel.w), &TitleLabel, nullptr);
	}
	else
	{
		TitleBar.VSplitLeft(ScoreTextWidth, &ScoreLabel, &TitleLabel);
		TitleLabel.VSplitLeft(5.0f, nullptr, &TitleLabel);
		TitleLabel.VSplitRight(std::min(TitleTextWidth + 2.0f, TitleLabel.w), nullptr, &TitleLabel);
	}

	RenderTitle(TitleLabel, Team, pTitle, TitleFontSize);
	RenderTitleScore(ScoreLabel, Team, TitleFontSize);
}

void CScoreboard::RenderGoals(CUIRect Goals)
{
	Goals.Draw(BACKGROUND_COLOR, IGraphics::CORNER_ALL, ROUNDING);
	Goals.VMargin(5.0f, &Goals);

	const float FontSize = 10.0f;
	const CNetObj_GameInfo *pGameInfoObj = GameClient()->m_Snap.m_pGameInfoObj;
	char aBuf[64];

	if(pGameInfoObj->m_ScoreLimit)
	{
		str_format(aBuf, sizeof(aBuf), "%s: %d", Localize("Score limit"), pGameInfoObj->m_ScoreLimit);
		Ui()->DoLabel(&Goals, aBuf, FontSize, TEXTALIGN_ML);
	}

	if(pGameInfoObj->m_TimeLimit)
	{
		str_format(aBuf, sizeof(aBuf), Localize("Time limit: %d min"), pGameInfoObj->m_TimeLimit);
		Ui()->DoLabel(&Goals, aBuf, FontSize, TEXTALIGN_MC);
	}

	if(pGameInfoObj->m_RoundNum && pGameInfoObj->m_RoundCurrent)
	{
		str_format(aBuf, sizeof(aBuf), Localize("Round %d/%d"), pGameInfoObj->m_RoundCurrent, pGameInfoObj->m_RoundNum);
		Ui()->DoLabel(&Goals, aBuf, FontSize, TEXTALIGN_MR);
	}
}

void CScoreboard::RenderSpectators(CUIRect Spectators)
{
	Spectators.Draw(BACKGROUND_COLOR, IGraphics::CORNER_ALL, ROUNDING);
	constexpr float SpectatorCut = 5.0f;
	Spectators.Margin(SpectatorCut, &Spectators);

	CTextCursor Cursor;
	Cursor.SetPosition(Spectators.TopLeft());
	Cursor.m_FontSize = 11.0f;
	Cursor.m_LineWidth = Spectators.w;
	Cursor.m_MaxLines = round_truncate(Spectators.h / Cursor.m_FontSize);

	int RemainingSpectators = 0;
	for(const CNetObj_PlayerInfo *pInfo : GameClient()->m_Snap.m_apInfoByName)
	{
		if(!pInfo || pInfo->m_Team != TEAM_SPECTATORS)
			continue;
		++RemainingSpectators;
	}

	TextRender()->TextEx(&Cursor, Localize("Spectators"));

	if(RemainingSpectators > 0)
	{
		TextRender()->TextEx(&Cursor, ": ");
	}

	bool CommaNeeded = false;
	for(const CNetObj_PlayerInfo *pInfo : GameClient()->m_Snap.m_apInfoByName)
	{
		if(!pInfo || pInfo->m_Team != TEAM_SPECTATORS)
			continue;

		if(CommaNeeded)
		{
			TextRender()->TextEx(&Cursor, ", ");
		}

		if(Cursor.m_LineCount == Cursor.m_MaxLines && RemainingSpectators >= 2)
		{
			// This is less expensive than checking with a separate invisible
			// text cursor though we waste some space at the end of the line.
			char aRemaining[64];
			str_format(aRemaining, sizeof(aRemaining), Localize("%d others…", "Spectators"), RemainingSpectators);
			TextRender()->TextEx(&Cursor, aRemaining);
			break;
		}

		CUIRect SpectatorRect, SpectatorRectLineBreak;
		const float Margin = 1.0f;
		SpectatorRect.x = Cursor.m_X - Margin;
		SpectatorRect.y = Cursor.m_Y;

		// id, clan and name of the spectator, advanced through the given cursor
		const CGameClient::CClientData &ClientData = GameClient()->m_aClients[pInfo->m_ClientId];
		auto RenderEntryText = [&](CTextCursor *pCursor) {
			if(g_Config.m_ClShowIds)
			{
				char aClientId[16];
				GameClient()->FormatClientId(pInfo->m_ClientId, aClientId, EClientIdFormat::NO_INDENT);
				TextRender()->TextEx(pCursor, aClientId);
			}

			{
				const char *pClanName = ClientData.m_aClan;
				if(pClanName[0] != '\0')
				{
					if(GameClient()->m_aLocalIds[g_Config.m_ClDummy] >= 0 && str_comp(pClanName, GameClient()->m_aClients[GameClient()->m_aLocalIds[g_Config.m_ClDummy]].m_aClan) == 0)
					{
						TextRender()->TextColor(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClSameClanColor)));
					}
					else
					{
						TextRender()->TextColor(ColorRGBA(0.7f, 0.7f, 0.7f));
					}

					TextRender()->TextEx(pCursor, pClanName);
					TextRender()->TextEx(pCursor, " ");

					TextRender()->TextColor(TextRender()->DefaultTextColor());
				}
			}

			if(ClientData.m_AuthLevel)
			{
				TextRender()->TextColor(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClAuthedPlayerColor)));
			}

			// bestclient
			auto &Player = m_aPlayers[pInfo->m_ClientId];
			const auto &Gradient = GameClient()->m_BcGradient;
			const auto *pGroup = Gradient.Group(pInfo->m_ClientId, CBcNickGroup::SCOREBOARD);
			Gradient.UpdateGroupText(Player.m_GroupText, pGroup, ClientData.m_aName, TextRender()->GetTextColor(), Gradient.NickStyle(pInfo->m_ClientId));
			Player.m_GroupWidth = -1.0f;
			TextRender()->TextEx(pCursor, Player.m_GroupText.Apply(*pCursor, ClientData.m_aName));
			// bestclient
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		};

		if(m_MouseUnlocked)
		{
			// measure the entry's extent without rendering, so the highlight can be drawn behind the text
			CTextCursor MeasureCursor = Cursor;
			MeasureCursor.m_Flags &= ~TEXTFLAG_RENDER;
			RenderEntryText(&MeasureCursor);

			bool LineBreakDetected = false;
			SpectatorRect.h = Cursor.m_FontSize;

			// detect line breaks
			if(MeasureCursor.m_Y != SpectatorRect.y)
			{
				LineBreakDetected = true;
				SpectatorRectLineBreak.x = Spectators.x - SpectatorCut;
				SpectatorRectLineBreak.y = MeasureCursor.m_Y;
				SpectatorRectLineBreak.h = Cursor.m_FontSize;
				SpectatorRectLineBreak.w = MeasureCursor.m_X - Spectators.x + SpectatorCut + 2 * Margin;

				SpectatorRect.w = Spectators.x + Spectators.w + SpectatorCut - SpectatorRect.x;
			}
			else
			{
				SpectatorRect.w = MeasureCursor.m_X - SpectatorRect.x + 2 * Margin;
			}

			int ButtonResult = Ui()->DoButtonLogic(&m_aPlayers[pInfo->m_ClientId].m_PlayerButtonId, 0, &SpectatorRect, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
			// bestclient
			const auto *pGroup = GameClient()->m_BcGradient.Group(pInfo->m_ClientId, CBcNickGroup::SCOREBOARD);
			if(pGroup && pGroup->m_aDescription[0] && Ui()->MouseHovered(&SpectatorRect))
				Ui()->DoToolTip(&m_aPlayers[pInfo->m_ClientId].m_PlayerButtonId, &SpectatorRect, pGroup->m_aDescription);
			// bestclient

			if(LineBreakDetected && ButtonResult == 0)
			{
				ButtonResult = Ui()->DoButtonLogic(&m_aPlayers[pInfo->m_ClientId].m_SpectatorSecondLineButtonId, 0, &SpectatorRectLineBreak, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
			}
			if(ButtonResult != 0)
			{
				m_ScoreboardPopupContext.m_pScoreboard = this;
				m_ScoreboardPopupContext.m_ClientId = pInfo->m_ClientId;
				m_ScoreboardPopupContext.m_IsLocal = GameClient()->m_aLocalIds[0] == pInfo->m_ClientId ||
								     (Client()->DummyConnected() && GameClient()->m_aLocalIds[1] == pInfo->m_ClientId);
				m_ScoreboardPopupContext.m_IsSpectating = true;

				// bestclient
				m_ScoreboardPopupContext.m_VoiceVolumePreview = -1;
				m_ScoreboardPopupContext.m_VoiceVolumeDirty = false;
				m_ScoreboardPopupContext.m_ShowCopyGunpack = GameClient()->m_BestClient.CanCopyGunpack(pInfo->m_ClientId);
				Ui()->DoPopupMenu(&m_ScoreboardPopupContext, Ui()->MouseX(), Ui()->MouseY(), POPUP_WIDTH,
					BestClientScoreboardPlayerPopupHeight(GameClient(), m_ScoreboardPopupContext.m_IsLocal, true, m_ScoreboardPopupContext.m_ClientId, m_ScoreboardPopupContext.m_ShowCopyGunpack), &m_ScoreboardPopupContext, CScoreboardPopupContext::Render);
				// bestclient
			}

			if(Ui()->HotItem() == &m_aPlayers[pInfo->m_ClientId].m_PlayerButtonId ||
				Ui()->HotItem() == &m_aPlayers[pInfo->m_ClientId].m_SpectatorSecondLineButtonId ||
				(Ui()->IsPopupOpen(&m_ScoreboardPopupContext) && m_ScoreboardPopupContext.m_ClientId == pInfo->m_ClientId))
			{
				// draw the highlight behind the text
				if(!LineBreakDetected)
				{
					SpectatorRect.Draw(TextRender()->DefaultTextSelectionColor(), IGraphics::CORNER_ALL, 2.5f);
				}
				else
				{
					SpectatorRect.Draw(TextRender()->DefaultTextSelectionColor(), IGraphics::CORNER_L, 2.5f);
					SpectatorRectLineBreak.Draw(TextRender()->DefaultTextSelectionColor(), IGraphics::CORNER_R, 2.5f);
				}
			}
		}

		// render the entry's text on top of the highlight
		RenderEntryText(&Cursor);

		CommaNeeded = true;
		--RemainingSpectators;
	}
}

void CScoreboard::RenderScoreboard(CUIRect Scoreboard, int Team, int CountStart, int CountEnd, CScoreboardRenderState &State, int NumPlayersForSize)
{
	dbg_assert(Team == TEAM_RED || Team == TEAM_BLUE, "Team invalid");

	const CNetObj_GameInfo *pGameInfoObj = GameClient()->m_Snap.m_pGameInfoObj;
	const CNetObj_GameData *pGameDataObj = GameClient()->m_Snap.m_pGameDataObj;
	const bool TimeScore = GameClient()->m_GameInfo.m_TimeScore;
	const bool MillisecondScore = GameClient()->m_ReceivedDDNetPlayerFinishTimes;
	const bool TrueMilliseconds = GameClient()->m_ReceivedDDNetPlayerFinishTimesMillis;
	const int NumPlayers = NumPlayersForSize >= 0 ? NumPlayersForSize : (CountEnd - CountStart);
	const bool LowScoreboardWidth = Scoreboard.w < 350.0f;

	bool Race7 = Client()->IsSixup() && pGameInfoObj && pGameInfoObj->m_GameFlags & protocol7::GAMEFLAG_RACE;

	const bool UseTime = Race7 || TimeScore || MillisecondScore;

	// calculate measurements
	float LineHeight;
	float TeeSizeMod;
	float Spacing;
	float RoundRadius;
	float FontSize;
	if(NumPlayers <= 8)
	{
		LineHeight = 30.0f;
		TeeSizeMod = 0.5f;
		Spacing = 8.0f;
		RoundRadius = 5.0f;
		FontSize = 12.0f;
	}
	else if(NumPlayers <= 12)
	{
		LineHeight = 25.0f;
		TeeSizeMod = 0.45f;
		Spacing = 2.5f;
		RoundRadius = 5.0f;
		FontSize = 12.0f;
	}
	else if(NumPlayers <= 16)
	{
		LineHeight = 20.0f;
		TeeSizeMod = 0.4f;
		Spacing = 0.0f;
		RoundRadius = 2.5f;
		FontSize = 12.0f;
	}
	else if(NumPlayers <= 24)
	{
		LineHeight = 13.5f;
		TeeSizeMod = 0.3f;
		Spacing = 0.0f;
		RoundRadius = 2.5f;
		FontSize = 10.0f;
	}
	else if(NumPlayers <= 32)
	{
		LineHeight = 10.0f;
		TeeSizeMod = 0.2f;
		Spacing = 0.0f;
		RoundRadius = 2.5f;
		FontSize = 8.0f;
	}
	else if(LowScoreboardWidth && NumPlayers <= 48)
	{
		LineHeight = 7.5f;
		TeeSizeMod = 0.125f;
		Spacing = 0.0f;
		RoundRadius = 1.0f;
		FontSize = 7.0f;
	}
	else
	{
		LineHeight = 5.0f;
		TeeSizeMod = 0.1f;
		Spacing = 0.0f;
		RoundRadius = 1.0f;
		FontSize = 5.0f;
	}

	const float ScoreOffset = Scoreboard.x + MARGIN;
	const float ScoreLength = TextRender()->TextWidth(FontSize, UseTime ? TIME_WIDTH_TEXT : "99999");
	const float TeeOffset = ScoreOffset + ScoreLength + MARGIN;
	const float TeeLength = 60.0f * TeeSizeMod;
	const float NameOffset = TeeOffset + TeeLength;
	// bestclient
	const bool ShowPoints = GameClient()->m_ShowPoints.ActiveOnCurrentServer();
	const float PointsLength = ShowPoints ? 50.0f : 0.0f;
	const float PointsReserve = ShowPoints ? (PointsLength + 15.0f - 2.5f) : 0.0f;
	// bestclient
	const float CountryFlagSize = TeeSizeMod * 5.0f;
	const float CountryLength = (LineHeight - Spacing - CountryFlagSize) * 2.0f;
	constexpr float PingLength = 27.5f;
	const float PingOffset = Scoreboard.x + Scoreboard.w - PingLength - MARGIN;
	const float CountryOffset = PingOffset - CountryLength;

	float NameLength = (LowScoreboardWidth ? 90.0f : 150.0f) - TeeLength;
	const float MinMiddleGap = 5.0f; // 2.5 before and after clan
	const float AvailableMiddle = CountryOffset - NameOffset - PointsReserve; // bestclient
	if(NameLength + MinMiddleGap > AvailableMiddle)
	{
		const float Shrinkable = AvailableMiddle - MinMiddleGap;
		NameLength = std::max(0.0f, Shrinkable * 0.7f);
	}

	// bestclient
	const float PointsOffset = NameOffset + NameLength + (ShowPoints ? 7.5f : 0.0f);
	const float ClanOffset = ShowPoints ? (PointsOffset + PointsLength + 7.5f) : (NameOffset + NameLength + 2.5f);
	// bestclient
	const float ClanLength = std::max(0.0f, CountryOffset - ClanOffset - 2.5f);

	// render headlines
	constexpr float HeadlineFontsize = 11.0f;
	CUIRect Headline;
	Scoreboard.HSplitTop(HeadlineFontsize * 2.0f, &Headline, &Scoreboard);
	const float HeadlineY = Headline.y + Headline.h / 2.0f - HeadlineFontsize / 2.0f;
	const ColorRGBA HeadlineColor = TextRender()->DefaultTextColor();
	m_HeadlineScore.Update(TextRender(), UseTime ? Localize("Time") : Localize("Score"), HeadlineFontsize);
	m_HeadlineName.Update(TextRender(), Localize("Name"), HeadlineFontsize);
	m_HeadlineClan.Update(TextRender(), Localize("Clan"), HeadlineFontsize);
	m_HeadlinePing.Update(TextRender(), Localize("Ping"), HeadlineFontsize);
	m_HeadlineScore.Render(TextRender(), vec2(ScoreOffset + ScoreLength - m_HeadlineScore.Width(), HeadlineY), HeadlineColor);
	m_HeadlineName.Render(TextRender(), vec2(NameOffset, HeadlineY), HeadlineColor);
	// bestclient
	if(ShowPoints)
	{
		const char *pPointsLabel = Localize("Points");
		TextRender()->Text(PointsOffset + (PointsLength - TextRender()->TextWidth(HeadlineFontsize, pPointsLabel)) / 2.0f, HeadlineY, HeadlineFontsize, pPointsLabel);
	}
	// bestclient
	m_HeadlineClan.Render(TextRender(), vec2(ClanOffset + (ClanLength - m_HeadlineClan.Width()) / 2.0f, HeadlineY), HeadlineColor);
	m_HeadlinePing.Render(TextRender(), vec2(PingOffset + PingLength - m_HeadlinePing.Width(), HeadlineY), HeadlineColor);

	// render player entries
	int CountRendered = 0;
	int PrevDDTeam = -1;
	int &CurrentDDTeamSize = State.m_CurrentDDTeamSize;

	char aBuf[64];
	int MaxTeamSize = GameClient()->MaxTeamSize();

	for(int RenderDead = 0; RenderDead < 2; RenderDead++)
	{
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			// make sure that we render the correct team
			// bestclient
			const CNetObj_PlayerInfo *pInfo = State.m_apPlayers[i];
			// bestclient
			if(!pInfo || pInfo->m_Team != Team)
				continue;
			bool IsDead = Client()->m_TranslationContext.m_aClients[pInfo->m_ClientId].m_PlayerFlags7 & protocol7::PLAYERFLAG_DEAD;
			if(!RenderDead && IsDead)
				continue;
			if(RenderDead && !IsDead)
				continue;
			if(CountRendered++ < CountStart)
				continue;

			int DDTeam = GameClient()->m_Teams.Team(pInfo->m_ClientId);
			int NextDDTeam = 0;

			ColorRGBA TextColor = TextRender()->DefaultTextColor();
			TextColor.a = RenderDead ? 0.5f : 1.0f;
			TextRender()->TextColor(TextColor);

			for(int j = i + 1; j < MAX_CLIENTS; j++)
			{
				// bestclient
				const CNetObj_PlayerInfo *pInfoNext = State.m_apPlayers[j];
				// bestclient
				if(!pInfoNext || pInfoNext->m_Team != Team)
					continue;

				NextDDTeam = GameClient()->m_Teams.Team(pInfoNext->m_ClientId);
				break;
			}

			if(PrevDDTeam == -1)
			{
				for(int j = i - 1; j >= 0; j--)
				{
					// bestclient
					const CNetObj_PlayerInfo *pInfoPrev = State.m_apPlayers[j];
					// bestclient
					if(!pInfoPrev || pInfoPrev->m_Team != Team)
						continue;

					PrevDDTeam = GameClient()->m_Teams.Team(pInfoPrev->m_ClientId);
					break;
				}
			}

			const bool IsFirstDDTeamRow = DDTeam != TEAM_FLOCK && PrevDDTeam != DDTeam;

			CUIRect RowAndSpacing, Row;
			Scoreboard.HSplitTop(LineHeight + Spacing, &RowAndSpacing, &Scoreboard);
			RowAndSpacing.HSplitTop(LineHeight, &Row, nullptr);
			const float TextY = Row.y + (Row.h - FontSize) / 2.0f;

			// team background
			if(DDTeam != TEAM_FLOCK)
			{
				const ColorRGBA Color = GameClient()->GetDDTeamColor(DDTeam).WithAlpha(0.5f);
				int TeamRectCorners = 0;
				if(PrevDDTeam != DDTeam)
				{
					TeamRectCorners |= IGraphics::CORNER_T;
					State.m_TeamStartX = Row.x;
					State.m_TeamStartY = Row.y;
				}
				if(NextDDTeam != DDTeam)
					TeamRectCorners |= IGraphics::CORNER_B;
				RowAndSpacing.Draw(Color, TeamRectCorners, RoundRadius);

				CurrentDDTeamSize++;

				if(NextDDTeam != DDTeam)
				{
					const float TeamFontSize = FontSize / 1.5f;

					if(NumPlayers > 8)
					{
						if(DDTeam == GameClient()->m_Teams.TeamSuper())
							str_copy(aBuf, Localize("Super"));
						else if(CurrentDDTeamSize <= 1)
							str_format(aBuf, sizeof(aBuf), "%d", DDTeam);
						else
							str_format(aBuf, sizeof(aBuf), Localize("%d\n(%d/%d)", "Team and size"), DDTeam, CurrentDDTeamSize, MaxTeamSize);
						TextRender()->Text(State.m_TeamStartX, std::max(State.m_TeamStartY + Row.h / 2.0f - TeamFontSize, State.m_TeamStartY + 1.5f /* padding top */), TeamFontSize, aBuf);
					}
					else
					{
						if(DDTeam == GameClient()->m_Teams.TeamSuper())
							str_copy(aBuf, Localize("Super"));
						else if(CurrentDDTeamSize > 1)
							str_format(aBuf, sizeof(aBuf), Localize("Team %d (%d/%d)"), DDTeam, CurrentDDTeamSize, MaxTeamSize);
						else
							str_format(aBuf, sizeof(aBuf), Localize("Team %d"), DDTeam);
						TextRender()->Text(Row.x + Row.w / 2.0f - TextRender()->TextWidth(TeamFontSize, aBuf) / 2.0f + 5.0f, Row.y + Row.h, TeamFontSize, aBuf);
					}

					CurrentDDTeamSize = 0;
				}
			}
			PrevDDTeam = DDTeam;
			// bestclient
			const auto &Gradient = GameClient()->m_BcGradient;
			const auto *pGroup = Gradient.Group(pInfo->m_ClientId, CBcNickGroup::SCOREBOARD);
			if(pGroup && pGroup->m_Background.a > 0.0f)
				Row.Draw(pGroup->m_Background.WithMultipliedAlpha(TextColor.a), IGraphics::CORNER_ALL, RoundRadius);
			// bestclient

			// background so it's easy to find the local player or the followed one in spectator mode
			if((!GameClient()->ViewSpecInfo().m_Active && pInfo->m_Local) || // bestclient
				(GameClient()->ViewSpecInfo().m_SpectatorId == SPEC_FREEVIEW && pInfo->m_Local) || // bestclient
				(GameClient()->ViewSpecInfo().m_Active && pInfo->m_ClientId == GameClient()->ViewSpecInfo().m_SpectatorId)) // bestclient
			{
				Row.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), IGraphics::CORNER_ALL, RoundRadius);
			}

			const CGameClient::CClientData &ClientData = GameClient()->m_aClients[pInfo->m_ClientId];
			CPlayerElement &Player = m_aPlayers[pInfo->m_ClientId];

			if(m_MouseUnlocked)
			{
				const int ButtonResult = Ui()->DoButtonLogic(&Player.m_PlayerButtonId, 0, &Row, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
				if(ButtonResult != 0)
				{
					m_ScoreboardPopupContext.m_pScoreboard = this;
					m_ScoreboardPopupContext.m_ClientId = pInfo->m_ClientId;
					m_ScoreboardPopupContext.m_IsLocal = GameClient()->m_aLocalIds[0] == pInfo->m_ClientId ||
									     (Client()->DummyConnected() && GameClient()->m_aLocalIds[1] == pInfo->m_ClientId);
					m_ScoreboardPopupContext.m_IsSpectating = false;

					// bestclient
					m_ScoreboardPopupContext.m_VoiceVolumePreview = -1;
					m_ScoreboardPopupContext.m_VoiceVolumeDirty = false;
					m_ScoreboardPopupContext.m_ShowCopyGunpack = GameClient()->m_BestClient.CanCopyGunpack(pInfo->m_ClientId);
					Ui()->DoPopupMenu(&m_ScoreboardPopupContext, Ui()->MouseX(), Ui()->MouseY(), POPUP_WIDTH,
						BestClientScoreboardPlayerPopupHeight(GameClient(), m_ScoreboardPopupContext.m_IsLocal, false, m_ScoreboardPopupContext.m_ClientId, m_ScoreboardPopupContext.m_ShowCopyGunpack), &m_ScoreboardPopupContext, CScoreboardPopupContext::Render);
					// bestclient
				}

				if(Ui()->HotItem() == &Player.m_PlayerButtonId ||
					Ui()->HotItem() == &Player.m_TimeTooltipId ||
					(Ui()->IsPopupOpen(&m_ScoreboardPopupContext) && m_ScoreboardPopupContext.m_ClientId == pInfo->m_ClientId))
				{
					Row.Draw(ColorRGBA(0.7f, 0.7f, 0.7f, 0.7f), IGraphics::CORNER_ALL, RoundRadius);
				}
			}

			// score
			CUIRect ScorePosition;
			ScorePosition.x = ScoreOffset;
			ScorePosition.w = ScoreLength;
			ScorePosition.y = Row.y;
			ScorePosition.h = Row.h;

			// bestclient
			const int ClientIndicatorImage = g_Config.m_BcClientIndicatorInScoreboard ? GameClient()->m_ClientIndicator.PlayerIndicatorImage(pInfo->m_ClientId) : -1;
			const bool ShowClientIndicator = ClientIndicatorImage >= 0;
			const bool TeamNumberVisible = NumPlayers > 8 && IsFirstDDTeamRow;
			const bool ShiftIndicatorForTeamTime = ShowClientIndicator && UseTime && TeamNumberVisible;
			const float IndicatorIconSize = FontSize * (0.8f + 0.3f * g_Config.m_BcClientIndicatorInSoreboardSize / 100.0f);
			const float IndicatorIconSpacing = 4.0f;
			float IndicatorIconPosX = 0.0f;
			if(ShowClientIndicator)
			{
				if(ShiftIndicatorForTeamTime)
				{
					const float TeamFontSize = FontSize / 1.5f;
					char aTeamWidthBuf[64];
					if(DDTeam == GameClient()->m_Teams.TeamSuper())
						str_copy(aTeamWidthBuf, Localize("Super"));
					else
						str_format(aTeamWidthBuf, sizeof(aTeamWidthBuf), "%d", DDTeam);
					const float TeamNumberWidth = TextRender()->TextWidth(TeamFontSize, aTeamWidthBuf);
					IndicatorIconPosX = Row.x + TeamNumberWidth + IndicatorIconSpacing;
					ScorePosition.x += IndicatorIconSize * 0.5f;
				}
				else
				{
					const float IconOffsetRight = 10.0f;
					IndicatorIconPosX = ScoreOffset - IndicatorIconSize - IndicatorIconSpacing + IconOffsetRight;
					if(TeamNumberVisible)
					{
						const float TeamFontSize = FontSize / 1.5f;
						char aTeamWidthBuf[64];
						str_format(aTeamWidthBuf, sizeof(aTeamWidthBuf), "%d", DDTeam);
						float TeamLabelWidth = TextRender()->TextWidth(TeamFontSize, aTeamWidthBuf);
						str_format(aTeamWidthBuf, sizeof(aTeamWidthBuf), "(%d/%d)", MaxTeamSize, MaxTeamSize);
						TeamLabelWidth = std::max(TeamLabelWidth, TextRender()->TextWidth(TeamFontSize, aTeamWidthBuf));
						IndicatorIconPosX += TeamLabelWidth + 4.0f;
					}
				}
			}
			// bestclient
			auto DoMillisecondTooltip = [&](const CUIRect *pRect, int64_t TimeInMillis, float WidthHint) {
				if(m_MouseUnlocked && pRect->Inside(Ui()->MousePos()))
				{
					Ui()->SetHotItem(&Player.m_TimeTooltipId);
					str_time(TimeInMillis / 10, ETimeFormat::HOURS_CENTISECS, Player.m_aTimeTooltip, sizeof(Player.m_aTimeTooltip));
					Ui()->DoToolTip({&Player.m_TimeTooltipId,
						*pRect,
						Player.m_aTimeTooltip,
						WidthHint * 1.5f,
						FontSize,
						true});
				}
			};
			constexpr int SecondsPerHour = 60 * 60;

			if(Race7)
			{
				Ui()->RenderTime(ScorePosition, FontSize, pInfo->m_Score / 1000, pInfo->m_Score == protocol7::FinishTime::NOT_FINISHED, pInfo->m_Score % 1000, true,
					Player.m_Score, Player.m_ScoreMillis, TextColor);
				if(pInfo->m_Score / 1000 >= SecondsPerHour)
				{
					DoMillisecondTooltip(&ScorePosition, time_milliseconds_from_seconds(pInfo->m_Score / 1000.0f), Player.m_Score.Width());
				}
			}
			else if(MillisecondScore)
			{
				Ui()->RenderTime(ScorePosition, FontSize, ClientData.m_FinishTimeSeconds, ClientData.m_FinishTimeSeconds == FinishTime::NOT_FINISHED_MILLIS, ClientData.m_FinishTimeMillis, TrueMilliseconds,
					Player.m_Score, Player.m_ScoreMillis, TextColor);
				if(ClientData.m_FinishTimeSeconds >= SecondsPerHour)
				{
					DoMillisecondTooltip(&ScorePosition, static_cast<int64_t>(ClientData.m_FinishTimeSeconds) * 1000 + ClientData.m_FinishTimeMillis, Player.m_Score.Width());
				}
			}
			else if(TimeScore)
			{
				Ui()->RenderTime(ScorePosition, FontSize, pInfo->m_Score, pInfo->m_Score == FinishTime::NOT_FINISHED_TIMESCORE, -1, false,
					Player.m_Score, Player.m_ScoreMillis, TextColor);
			}
			else
			{
				str_format(aBuf, sizeof(aBuf), "%d", std::clamp(pInfo->m_Score, -999, 99999));
				Player.m_Score.Update(TextRender(), aBuf, FontSize);
				Player.m_Score.Render(TextRender(), vec2(ScoreOffset + ScoreLength - Player.m_Score.Width(), TextY), TextColor);
			}

			// bestclient
			if(ShowClientIndicator)
			{
				const CUIRect IconRect = {
					IndicatorIconPosX,
					Row.y + (Row.h - IndicatorIconSize) / 2.0f,
					IndicatorIconSize,
					IndicatorIconSize};
				BestClientRenderIndicatorImage(Graphics(), IconRect, ClientIndicatorImage);
			}
			// bestclient

			// CTF flag
			if(pGameInfoObj && (pGameInfoObj->m_GameFlags & GAMEFLAG_FLAGS) &&
				pGameDataObj && (pGameDataObj->m_FlagCarrierRed == pInfo->m_ClientId || pGameDataObj->m_FlagCarrierBlue == pInfo->m_ClientId))
			{
				Graphics()->TextureSet(pGameDataObj->m_FlagCarrierBlue == pInfo->m_ClientId ? GameClient()->m_GameSkin.m_SpriteFlagBlue : GameClient()->m_GameSkin.m_SpriteFlagRed);
				Graphics()->QuadsBegin();
				Graphics()->QuadsSetSubset(1.0f, 0.0f, 0.0f, 1.0f);
				IGraphics::CQuadItem QuadItem(TeeOffset, Row.y - 2.5f - Spacing / 2.0f, Row.h / 2.0f, Row.h);
				Graphics()->QuadsDrawTL(&QuadItem, 1);
				Graphics()->QuadsEnd();
			}

			// skin
			if(RenderDead)
			{
				Graphics()->TextureSet(m_DeadTeeTexture);
				Graphics()->QuadsBegin();
				if(GameClient()->IsTeamPlay())
				{
					Graphics()->SetColor(GameClient()->m_Skins7.GetTeamColor(true, 0, GameClient()->m_aClients[pInfo->m_ClientId].m_Team, protocol7::SKINPART_BODY));
				}
				CTeeRenderInfo TeeInfo = GameClient()->m_aClients[pInfo->m_ClientId].m_RenderInfo;
				TeeInfo.m_Size *= TeeSizeMod;
				IGraphics::CQuadItem QuadItem(TeeOffset, Row.y, TeeInfo.m_Size, TeeInfo.m_Size);
				Graphics()->QuadsDrawTL(&QuadItem, 1);
				Graphics()->QuadsEnd();
			}
			else
			{
				CTeeRenderInfo TeeInfo = GameClient()->m_BestClient.TeeRenderInfoForClient(pInfo->m_ClientId); // bestclient
				TeeInfo.m_EnchantmentTime = BestClientShouldEnchant(GameClient(), pInfo->m_ClientId) ? Client()->LocalTime() : -1.0f; // bestclient
				TeeInfo.m_EnchantmentPreview = true; // bestclient
				TeeInfo.m_Size *= TeeSizeMod;
				RenderTools()->RenderIdleTeeAtCenter(&TeeInfo, vec2(TeeOffset + TeeLength / 2, Row.y + Row.h / 2.0f));

				if(m_MouseUnlocked)
				{
					const CUIRect SkinRect = {TeeOffset, Row.y, TeeLength, Row.h};
					Ui()->DoToolTip(&m_aPlayers[pInfo->m_ClientId].m_PlayerButtonId, &SkinRect, ClientData.m_aSkinName);
				}
			}

			// name
			{
				// bestclient
				char aClientId[16] = "";
				// bestclient
				if(g_Config.m_ClShowIds)
				{
					GameClient()->FormatClientId(pInfo->m_ClientId, aClientId, EClientIdFormat::INDENT_AUTO);
					str_copy(aBuf, aClientId);
					str_append(aBuf, ClientData.m_aName);
				}
				else
				{
					str_copy(aBuf, ClientData.m_aName);
				}
				ColorRGBA NameColor = TextColor;
				if(ClientData.m_AuthLevel)
				{
					NameColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClAuthedPlayerColor));
				}
				// TClient
				if(pInfo->m_ClientId >= 0 && g_Config.m_TcWarList && g_Config.m_TcWarListScoreboard && GameClient()->m_WarList.GetAnyWar(pInfo->m_ClientId))
				{
					NameColor = GameClient()->m_WarList.GetNameplateColor(pInfo->m_ClientId);
				}

				float NameTextOffset = NameOffset;
				// bestclient
				if(pInfo->m_ClientId >= 0 && GameClient()->m_aClients[pInfo->m_ClientId].m_Friend && g_Config.m_BcScoreboardFriendMark)
				{
					TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
					Player.m_FriendMark.Update(TextRender(), FontIcon::HEART, FontSize);
					TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
					Player.m_FriendMark.Render(TextRender(), vec2(NameTextOffset, TextY), ColorRGBA(1.0f, 0.0f, 0.0f, TextColor.a));
					NameTextOffset += Player.m_FriendMark.Width() + TextRender()->TextWidth(FontSize, " ");
				}
				// bestclient
				const bool Muted = pInfo->m_ClientId >= 0 && (GameClient()->m_aClients[pInfo->m_ClientId].m_Foe || GameClient()->m_aClients[pInfo->m_ClientId].m_ChatIgnore);
				if(Muted)
				{
					TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
					Player.m_MuteMark.Update(TextRender(), FontIcon::COMMENT_SLASH, FontSize);
					TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
					Player.m_MuteMark.Render(TextRender(), vec2(NameTextOffset, TextY), NameColor);
					NameTextOffset += Player.m_MuteMark.Width();
				}
				// bestclient
				const auto &Titles = GameClient()->m_BestClient.Titles();
				const CUIRect NameArea{NameTextOffset, Row.y, std::max(NameLength - (NameTextOffset - NameOffset), 0.0f), Row.h};
				const auto TitleLayout = Titles.Layout(pInfo->m_ClientId, NameArea.w, TextY, FontSize, Row.h);
				const bool HasWarNameColor = pInfo->m_ClientId >= 0 && g_Config.m_TcWarList && g_Config.m_TcWarListScoreboard && GameClient()->m_WarList.GetAnyWar(pInfo->m_ClientId);
				const bool GroupChanged = Gradient.UpdateGroupText(Player.m_GroupText, pGroup, aBuf, NameColor.WithAlpha(1.0f), Gradient.NickStyle(pInfo->m_ClientId), HasWarNameColor, str_length(aClientId));
				if(Player.m_GroupText.Active())
				{
					if(GroupChanged || Player.m_GroupWidth != TitleLayout.m_NameWidth || Player.m_GroupSize != FontSize)
					{
						Player.m_GroupWidth = TitleLayout.m_NameWidth;
						Player.m_GroupSize = FontSize;
						const char *pText = Player.m_GroupText.m_Text.c_str();
						const float Width = TextRender()->TextWidth(FontSize, pText);
						const float Size = Width > Player.m_GroupWidth && Width > 0.0f ? FontSize * std::max(0.7f, Player.m_GroupWidth / Width) : FontSize;
						Player.m_Name.UpdateColored(TextRender(), pText, Size, Player.m_GroupText.m_vSplits, TitleLayout.m_NameWidth, TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END);
					}
					Player.m_Name.Render(TextRender(), vec2(NameTextOffset, TitleLayout.m_NameY), ColorRGBA(1.0f, 1.0f, 1.0f, TextColor.a));
				}
				else if(!HasWarNameColor && pInfo->m_ClientId >= 0 && g_Config.m_BcNameplateGradient && CBcGradient::AppliesTo(pInfo->m_ClientId, GameClient()))
				{
					const float Phase = CBcGradient::AnimatePhase(Client()->GlobalTime());
					std::vector<STextColorSplit> vGradientSplits;
					if(ClientData.m_AuthLevel)
					{
						const ColorRGBA Auth = NameColor.WithAlpha(1.0f);
						const ColorRGBA AuthDim = ColorRGBA(Auth.r * 0.4f, Auth.g * 0.4f, Auth.b * 0.4f, 1.0f);
						vGradientSplits = CBcGradient::BuildAnimatedColorSplits(aBuf, AuthDim, Auth, Phase);
					}
					else
						vGradientSplits = CBcGradient::BuildAnimatedTextSplits(aBuf, pInfo->m_ClientId, GameClient(), Phase);
					Player.m_Name.UpdateColored(TextRender(), aBuf, FontSize, vGradientSplits, TitleLayout.m_NameWidth, TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END);
					Player.m_Name.Render(TextRender(), vec2(NameTextOffset, TitleLayout.m_NameY), ColorRGBA(1.0f, 1.0f, 1.0f, NameColor.a));
				}
				else
				{
					Player.m_Name.Update(TextRender(), aBuf, FontSize, TitleLayout.m_NameWidth, TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END);
					Player.m_Name.Render(TextRender(), vec2(NameTextOffset, TitleLayout.m_NameY), NameColor);
				}

				if(Client()->IsSixup() && Client()->m_TranslationContext.m_aClients[pInfo->m_ClientId].m_PlayerFlags7 & protocol7::PLAYERFLAG_READY)
				{
					Player.m_ReadyMark.Update(TextRender(), "✓", FontSize);
					Player.m_ReadyMark.Render(TextRender(), vec2(NameTextOffset + Player.m_Name.Width(), TitleLayout.m_NameY), ColorRGBA(0.1f, 1.0f, 0.1f, TextColor.a));
				}
				Titles.Render(*GameClient(), pInfo->m_ClientId, TitleLayout, NameArea, FontSize, TextColor.a, m_MouseUnlocked ? &Player.m_PlayerButtonId : nullptr);
				if(m_MouseUnlocked && pGroup && pGroup->m_aDescription[0] && Ui()->MouseHovered(&NameArea))
					Ui()->DoToolTip(&Player.m_PlayerButtonId, &NameArea, pGroup->m_aDescription);
				// bestclient
			}

			// bestclient
			if(ShowPoints)
			{
				GameClient()->m_ShowPoints.RequestPoints(ClientData.m_aName);
				int Points = 0;
				if(GameClient()->m_ShowPoints.TryGetPoints(ClientData.m_aName, &Points))
				{
					str_format(aBuf, sizeof(aBuf), "%d", Points);
					TextRender()->TextColor(TextColor.r, TextColor.g, TextColor.b, TextColor.a * 0.75f);
					TextRender()->Text(PointsOffset + (PointsLength - std::min(TextRender()->TextWidth(FontSize, aBuf), PointsLength)) / 2.0f, TextY, FontSize, aBuf);
					TextRender()->TextColor(TextColor);
				}
			}
			// bestclient

			// clan
			{
				ColorRGBA ClanColor = TextColor;
				if(GameClient()->m_aLocalIds[g_Config.m_ClDummy] >= 0 && str_comp(ClientData.m_aClan, GameClient()->m_aClients[GameClient()->m_aLocalIds[g_Config.m_ClDummy]].m_aClan) == 0)
				{
					ClanColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClSameClanColor));
				}
				// TClient
				if(pInfo->m_ClientId >= 0 && g_Config.m_TcWarList && g_Config.m_TcWarListScoreboard && GameClient()->m_WarList.GetAnyWar(pInfo->m_ClientId))
				{
					ClanColor = GameClient()->m_WarList.GetClanColor(pInfo->m_ClientId);
				}

				// bestclient
				const bool HasWarClanColor = pInfo->m_ClientId >= 0 && g_Config.m_TcWarList && g_Config.m_TcWarListScoreboard && GameClient()->m_WarList.GetAnyWar(pInfo->m_ClientId);
				const bool SameClanColor = GameClient()->m_aLocalIds[g_Config.m_ClDummy] >= 0 && ClientData.m_aClan[0] != '\0' && str_comp(ClientData.m_aClan, GameClient()->m_aClients[GameClient()->m_aLocalIds[g_Config.m_ClDummy]].m_aClan) == 0;
				if(!HasWarClanColor && pInfo->m_ClientId >= 0 && g_Config.m_BcNameplateGradientClan && CBcGradient::AppliesTo(pInfo->m_ClientId, GameClient()))
				{
					const float Phase = CBcGradient::AnimatePhase(Client()->GlobalTime());
					std::vector<STextColorSplit> vGradientSplits;
					if(SameClanColor)
					{
						const ColorRGBA Clan = ClanColor.WithAlpha(1.0f);
						const ColorRGBA ClanDim = ColorRGBA(Clan.r * 0.4f, Clan.g * 0.4f, Clan.b * 0.4f, 1.0f);
						vGradientSplits = CBcGradient::BuildAnimatedColorSplits(ClientData.m_aClan, ClanDim, Clan, Phase);
					}
					else
						vGradientSplits = CBcGradient::BuildAnimatedTextSplits(ClientData.m_aClan, pInfo->m_ClientId, GameClient(), Phase);
					Player.m_Clan.UpdateColored(TextRender(), ClientData.m_aClan, FontSize, vGradientSplits, ClanLength, TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END);
					Player.m_Clan.Render(TextRender(), vec2(ClanOffset + (ClanLength - std::min(Player.m_Clan.Width(), ClanLength)) / 2.0f, TextY), ColorRGBA(1.0f, 1.0f, 1.0f, ClanColor.a));
				}
				else
				{
					Player.m_Clan.Update(TextRender(), ClientData.m_aClan, FontSize, ClanLength, TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END);
					Player.m_Clan.Render(TextRender(), vec2(ClanOffset + (ClanLength - std::min(Player.m_Clan.Width(), ClanLength)) / 2.0f, TextY), ClanColor);
				}
				// bestclient
			}

			// country flag
			GameClient()->m_CountryFlags.Render(ClientData.m_Country, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f),
				CountryOffset, Row.y + (Spacing + CountryFlagSize) / 2.0f, CountryLength, Row.h - Spacing - CountryFlagSize);

			// ping
			ColorRGBA PingColor = g_Config.m_ClEnablePingColor ? CRenderTools::GetPingTextColor(pInfo->m_Latency) : TextRender()->DefaultTextColor();
			str_format(aBuf, sizeof(aBuf), "%d", std::clamp(pInfo->m_Latency, 0, 999));
			Player.m_Ping.Update(TextRender(), aBuf, FontSize);
			Player.m_Ping.Render(TextRender(), vec2(PingOffset + PingLength - Player.m_Ping.Width(), TextY), PingColor);
			TextRender()->TextColor(TextRender()->DefaultTextColor());

			if(CountRendered == CountEnd)
				break;
		}
		if(CountRendered == CountEnd)
			break;
	}
}

void CScoreboard::RenderMouseHint(CUIRect MouseHint)
{
	constexpr float FontSize = 11.0f;
	constexpr float PillPaddingX = 8.0f;
	constexpr float PillPaddingY = 5.0f;
	constexpr float TextKeycapGap = 5.0f;
	constexpr float KeycapPaddingX = 4.0f;
	constexpr float KeycapPaddingY = 2.0f;
	constexpr float KeycapRadius = 3.5f;

	char aKey[64];
	GameClient()->m_Binds.GetKey("toggle_scoreboard_cursor", aKey, sizeof(aKey));

	char aHint[128];
	if(!aKey[0])
	{
		str_copy(aHint, Localize("not bound"));
	}
	else
	{
		str_copy(aHint, Localize("Show cursor"));
	}

	const bool HasKeycap = aKey[0] != '\0';
	const char *pChipText = HasKeycap ? aKey : "toggle_scoreboard_cursor";
	const float TextWidth = TextRender()->TextWidth(FontSize, aHint, -1);
	const float ChipWidth = TextRender()->TextWidth(FontSize, pChipText, -1) + 2 * KeycapPaddingX;
	const float ContentWidth = ChipWidth + TextKeycapGap + TextWidth;
	const float PillHeight = FontSize + 2 * PillPaddingY;
	const float PillWidth = std::min(ContentWidth + 2 * PillPaddingX, MouseHint.w);

	// content-sized pill, top center in the available space
	CUIRect Pill = {MouseHint.x + (MouseHint.w - PillWidth) / 2.0f, MouseHint.y, PillWidth, PillHeight};
	Pill.Draw(BACKGROUND_COLOR, IGraphics::CORNER_ALL, ROUNDING);

	CUIRect Content = Pill;
	Content.x += (Pill.w - ContentWidth) / 2.0f;
	Content.w = ContentWidth;

	CUIRect Label, Chip;
	if(HasKeycap)
	{
		// key behind the text: "Show cursor [key]"
		Content.VSplitLeft(TextWidth, &Label, &Content);
		Content.VSplitLeft(TextKeycapGap, nullptr, &Content);
		Content.VSplitLeft(ChipWidth, &Chip, nullptr);
	}
	else
	{
		// bind name in front of the text: "[bind name] not bound"
		Content.VSplitLeft(ChipWidth, &Chip, &Content);
		Content.VSplitLeft(TextKeycapGap, nullptr, &Content);
		Label = Content;
	}

	// floating chip, vertically centered in the pill
	Chip.HMargin((Chip.h - (FontSize + 2 * KeycapPaddingY)) / 2.0f, &Chip);
	Chip.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.15f), IGraphics::CORNER_ALL, KeycapRadius);

	Ui()->DoLabel(&Label, aHint, FontSize, TEXTALIGN_ML);
	Ui()->DoLabel(&Chip, pChipText, FontSize, TEXTALIGN_MC);
}

// bestclient
void CScoreboard::GetRecordingNotificationText(char (&aBuf)[512])
{
	aBuf[0] = '\0';

	const auto &&AppendRecorderInfo = [&](int Recorder, const char *pName) {
		if(GameClient()->DemoRecorder(Recorder)->IsRecording())
		{
			char aTime[32];
			str_time((int64_t)GameClient()->DemoRecorder(Recorder)->Length() * 100, ETimeFormat::HOURS, aTime, sizeof(aTime));
			str_append(aBuf, pName);
			str_append(aBuf, " ");
			str_append(aBuf, aTime);
			str_append(aBuf, "  ");
		}
	};

	AppendRecorderInfo(RECORDER_MANUAL, Localize("Manual"));
	AppendRecorderInfo(RECORDER_RACE, Localize("Race"));
	AppendRecorderInfo(RECORDER_AUTO, Localize("Auto"));
	AppendRecorderInfo(RECORDER_REPLAYS, Localize("Replay"));
}

void CScoreboard::RenderRecordingNotification(float x, float y, const char *pText)
{
	if(pText[0] == '\0')
		return;

	constexpr float FontSize = 10.0f;
	constexpr float CircleSize = 10.0f;
	constexpr float Gap = 5.0f;

	CUIRect Rect = {x, y, TextRender()->TextWidth(FontSize, pText) + 30.0f, 25.0f};
	Rect.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.4f), y == 0.0f ? IGraphics::CORNER_B : IGraphics::CORNER_ALL, ROUNDING);
	Rect.VSplitLeft(CircleSize, nullptr, &Rect);
	Rect.VSplitRight(Gap, &Rect, nullptr);

	CUIRect Circle;
	Rect.VSplitLeft(CircleSize, &Circle, &Rect);
	Circle.HMargin((Circle.h - Circle.w) / 2.0f, &Circle);
	Circle.Draw(ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f), IGraphics::CORNER_ALL, Circle.h / 2.0f);

	Rect.VSplitLeft(Gap, nullptr, &Rect);
	Ui()->DoLabel(&Rect, pText, FontSize, TEXTALIGN_ML);
}

static bool HudRectsOverlap(const CUIRect &A, const CUIRect &B)
{
	return A.x < B.x + B.w && B.x < A.x + A.w &&
	       A.y < B.y + B.h && B.y < A.y + A.h;
}

static void ReserveMusicPlayerSpace(const CUIRect &Screen, const CUIRect &Music, float BoardWidth,
	float BoardHeight, float HeadingHeight, float &Scale, float &BoardTop, CUIRect &Recording)
{
	float MinBoardTop = 0.0f;
	if(Recording.w > 0.0f && HudRectsOverlap(Recording, Music))
	{
		const float Right = Music.x + Music.w + 1.0f;
		const float Left = Music.x - Recording.w - 1.0f;
		if(Right + Recording.w <= Screen.w)
			Recording.x = Right;
		else if(Left >= 0.0f)
			Recording.x = Left;
		else
		{
			Recording.y = Music.y + Music.h + 1.0f;
			MinBoardTop = Recording.y + Recording.h;
		}
	}

	const CUIRect Header = {(Screen.w - BoardWidth * Scale) / 2.0f,
		BoardTop - HeadingHeight * Scale, BoardWidth * Scale, (30.0f + HeadingHeight) * Scale};
	if(HudRectsOverlap(Header, Music))
		MinBoardTop = std::max(MinBoardTop, Music.y + Music.h + 1.0f);

	if(MinBoardTop > 0.0f)
	{
		const float Fit = (Screen.h - MinBoardTop) / (BoardHeight + HeadingHeight);
		if(Fit >= 0.25f)
		{
			Scale = std::min(Scale, Fit);
			BoardTop = std::max(75.0f * Scale, MinBoardTop + HeadingHeight * Scale);
		}
	}
}
// bestclient

void CScoreboard::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(!IsActive())
	{
		// lock mouse if scoreboard was opened by being dead or game pause
		if(m_MouseUnlocked)
		{
			LockMouse();
		}
		return;
	}

	// bestclient
	if(g_Config.m_ClFocusMode && g_Config.m_ClFocusModeHideScoreboard)
	{
		if(m_MouseUnlocked)
			LockMouse();
		return;
	}
	// bestclient

	if(!GameClient()->m_Menus.IsActive() && !GameClient()->m_Chat.IsActive())
	{
		Ui()->StartCheck();
		Ui()->Update();
	}

	constexpr float TitleHeight = 30.0f;
	constexpr float ScoreboardSmallWidth = 375.0f + 10.0f;
	constexpr float ScoreboardSpacing = 5.0f;

	// if the score board is active, then we should clear the motd message as well
	if(GameClient()->m_Motd.IsActive())
		GameClient()->m_Motd.Clear();

	const CUIRect GlobalScreen = *Ui()->Screen(); // bestclient
	Ui()->MapScreen();

	const CNetObj_GameInfo *pGameInfoObj = GameClient()->m_Snap.m_pGameInfoObj;
	const bool Teams = GameClient()->IsTeamPlay();
	const auto &aTeamSize = GameClient()->m_Snap.m_aTeamSize;
	const int NumPlayers = Teams ? std::max(aTeamSize[TEAM_RED], aTeamSize[TEAM_BLUE]) : aTeamSize[TEAM_RED];

	const bool ShowPoints = GameClient()->m_ShowPoints.ActiveOnCurrentServer();
	int NumScoreboardColumns = 1;
	if(Teams || (!Teams && NumPlayers > 16 && NumPlayers <= 64))
		NumScoreboardColumns = 2;
	else if(!Teams && NumPlayers > 64)
		NumScoreboardColumns = 3;
	const float PointsColumnExtra = 62.5f;
	const float ScoreboardWidthBase = !Teams && NumPlayers <= 16 ? ScoreboardSmallWidth : 750.0f;
	const float ScoreboardWidth = ScoreboardWidthBase + (ShowPoints ? NumScoreboardColumns * PointsColumnExtra : 0.0f);

	const float UserScale = std::clamp(g_Config.m_BcScoreboardScale / 100.0f, 0.5f, 1.0f);
	const float HorizontalMargin = 40.0f;
	const float FitScale = ScoreboardWidth > 0.0f ? GlobalScreen.w / (ScoreboardWidth + HorizontalMargin * 2.0f) : UserScale;
	float ScoreboardScale = std::clamp(std::min(UserScale, FitScale), 0.25f, 1.0f);
	float ScoreboardTop = 75.0f * ScoreboardScale;
	char aRecordingText[512];
	GetRecordingNotificationText(aRecordingText);
	CUIRect Recording = {GlobalScreen.w / 7.0f * 4.0f + 10.0f * ScoreboardScale, 0.0f,
		aRecordingText[0] ? (TextRender()->TextWidth(10.0f, aRecordingText) + 30.0f) * ScoreboardScale : 0.0f, 25.0f * ScoreboardScale};
	if(g_Config.m_BcMusicPlayerMode)
	{
		const auto Reservation = GameClient()->m_MusicPlayer.HudReservation();
		if(Reservation.m_Active && Reservation.m_Visible)
		{
			const float X = GlobalScreen.w / (300.0f * Graphics()->ScreenAspect());
			const float Y = GlobalScreen.h / 300.0f;
			const float PadX = 5.0f * GlobalScreen.w / std::max(1, Graphics()->ScreenWidth());
			const float PadY = 5.0f * GlobalScreen.h / std::max(1, Graphics()->ScreenHeight());
			const auto &Rect = Reservation.m_Rect;
			const CUIRect Music = {Rect.x * X - PadX, Rect.y * Y - PadY,
				Rect.w * X + 2.0f * PadX, Rect.h * Y + 2.0f * PadY};
			const float HeadingHeight = Teams && pGameInfoObj &&
								    (pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) && GameClient()->m_Snap.m_pGameDataObj ?
							    42.0f :
							    0.0f;
			const float BoardHeight = 355.0f + TitleHeight + ScoreboardSpacing + 100.0f +
						  (m_MouseUnlocked ? 0.0f : ScoreboardSpacing + 26.0f);
			ReserveMusicPlayerSpace(GlobalScreen, Music, ScoreboardWidth, BoardHeight, HeadingHeight, ScoreboardScale, ScoreboardTop, Recording);
		}
	}
	const CUIRect Screen = {0.0f, 0.0f, GlobalScreen.w / ScoreboardScale, GlobalScreen.h / ScoreboardScale};
	Graphics()->MapScreenToSize(Screen.w, Screen.h);
	const vec2 RealMousePos = Ui()->MousePos();
	const vec2 WindowSize = vec2(Graphics()->WindowWidth(), Graphics()->WindowHeight());
	Ui()->SetMousePos(Ui()->UpdatedMousePos() * vec2(Screen.w, Screen.h) / WindowSize);
	// bestclient

	// bestclient
	const vec2 TextPixelsPerUnit = Graphics()->ScreenSize() / vec2(Screen.w, Screen.h);
	if(TextPixelsPerUnit != m_TextPixelsPerUnit)
	{
		ResetTexts();
		m_TextPixelsPerUnit = TextPixelsPerUnit;
	}
	// bestclient

	CUIRect Scoreboard = {(Screen.w - ScoreboardWidth) / 2.0f, ScoreboardTop / ScoreboardScale, ScoreboardWidth, 355.0f + TitleHeight};
	CScoreboardRenderState RenderState{};
	// bestclient
	GameClient()->m_BcGradient.ScoreboardOrder(RenderState.m_apPlayers);
	// bestclient

	if(Teams)
	{
		const char *pRedTeamName = GetTeamName(TEAM_RED);
		const char *pBlueTeamName = GetTeamName(TEAM_BLUE);

		// Game over title
		const CNetObj_GameData *pGameDataObj = GameClient()->m_Snap.m_pGameDataObj;
		if((pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) && pGameDataObj)
		{
			char aTitle[256];
			if(pGameDataObj->m_TeamscoreRed > pGameDataObj->m_TeamscoreBlue)
			{
				TextRender()->TextColor(TEAM_RED_TITLE_COLOR);
				if(pRedTeamName == nullptr)
				{
					str_copy(aTitle, Localize("Red team wins!"));
				}
				else
				{
					str_format(aTitle, sizeof(aTitle), Localize("%s wins!"), pRedTeamName);
				}
			}
			else if(pGameDataObj->m_TeamscoreBlue > pGameDataObj->m_TeamscoreRed)
			{
				TextRender()->TextColor(TEAM_BLUE_TITLE_COLOR);
				if(pBlueTeamName == nullptr)
				{
					str_copy(aTitle, Localize("Blue team wins!"));
				}
				else
				{
					str_format(aTitle, sizeof(aTitle), Localize("%s wins!"), pBlueTeamName);
				}
			}
			else
			{
				TextRender()->TextColor(ColorRGBA(0.91f, 0.78f, 0.33f, 1.0f));
				str_copy(aTitle, Localize("Draw!"));
			}

			const float TitleFontSize = 36.0f;
			CUIRect GameOverTitle = {Scoreboard.x, Scoreboard.y - TitleFontSize - 6.0f, Scoreboard.w, TitleFontSize};
			Ui()->DoLabel(&GameOverTitle, aTitle, TitleFontSize, TEXTALIGN_MC);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}

		CUIRect RedScoreboard, BlueScoreboard, RedTitle, BlueTitle;
		Scoreboard.VSplitMid(&RedScoreboard, &BlueScoreboard, ROUNDING);
		RedScoreboard.HSplitTop(TitleHeight, &RedTitle, &RedScoreboard);
		BlueScoreboard.HSplitTop(TitleHeight, &BlueTitle, &BlueScoreboard);

		RedTitle.Draw(TEAM_RED_TITLE_COLOR.WithAlpha(0.5f), IGraphics::CORNER_T, ROUNDING);
		BlueTitle.Draw(TEAM_BLUE_TITLE_COLOR.WithAlpha(0.5f), IGraphics::CORNER_T, ROUNDING);
		RedScoreboard.Draw(BACKGROUND_COLOR, IGraphics::CORNER_B, ROUNDING);
		BlueScoreboard.Draw(BACKGROUND_COLOR, IGraphics::CORNER_B, ROUNDING);

		RenderTitleBar(RedTitle, TEAM_RED, pRedTeamName == nullptr ? Localize("Red team") : pRedTeamName);
		RenderTitleBar(BlueTitle, TEAM_BLUE, pBlueTeamName == nullptr ? Localize("Blue team") : pBlueTeamName);

		auto RenderTeamScoreboard = [&](CUIRect TeamScoreboard, int Team, int TeamSize) {
			if(TeamSize <= 64)
			{
				RenderScoreboard(TeamScoreboard, Team, 0, TeamSize, RenderState);
			}
			else
			{
				const int FirstColumnSize = 64;
				CUIRect LeftColumn, RightColumn;
				TeamScoreboard.VSplitMid(&LeftColumn, &RightColumn, 2.5f);

				RenderScoreboard(LeftColumn, Team, 0, FirstColumnSize, RenderState, FirstColumnSize);
				RenderScoreboard(RightColumn, Team, FirstColumnSize, TeamSize, RenderState, FirstColumnSize);
			}
		};

		RenderTeamScoreboard(RedScoreboard, TEAM_RED, aTeamSize[TEAM_RED]);
		RenderTeamScoreboard(BlueScoreboard, TEAM_BLUE, aTeamSize[TEAM_BLUE]);
	}
	else
	{
		Scoreboard.Draw(BACKGROUND_COLOR, IGraphics::CORNER_ALL, ROUNDING);

		const char *pTitle;
		if(pGameInfoObj && (pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
		{
			pTitle = Localize("Game over");
		}
		else
		{
			pTitle = GameClient()->Map()->BaseName();
		}

		CUIRect Title;
		Scoreboard.HSplitTop(TitleHeight, &Title, &Scoreboard);
		RenderTitleBar(Title, TEAM_GAME, pTitle);

		if(NumPlayers <= 16)
		{
			RenderScoreboard(Scoreboard, TEAM_GAME, 0, NumPlayers, RenderState);
		}
		else if(NumPlayers <= 64)
		{
			int PlayersPerSide;
			if(NumPlayers <= 24)
				PlayersPerSide = 12;
			else if(NumPlayers <= 32)
				PlayersPerSide = 16;
			else if(NumPlayers <= 48)
				PlayersPerSide = 24;
			else
				PlayersPerSide = 32;

			CUIRect LeftScoreboard, RightScoreboard;
			Scoreboard.VSplitMid(&LeftScoreboard, &RightScoreboard);
			RenderScoreboard(LeftScoreboard, TEAM_GAME, 0, PlayersPerSide, RenderState);
			RenderScoreboard(RightScoreboard, TEAM_GAME, PlayersPerSide, 2 * PlayersPerSide, RenderState);
		}
		else
		{
			const int NumColumns = 3;
			const int PlayersPerColumn = std::ceil(128.0f / NumColumns);
			CUIRect RemainingScoreboard = Scoreboard;
			for(int i = 0; i < NumColumns; ++i)
			{
				CUIRect Column;
				RemainingScoreboard.VSplitLeft(Scoreboard.w / NumColumns, &Column, &RemainingScoreboard);
				RenderScoreboard(Column, TEAM_GAME, i * PlayersPerColumn, (i + 1) * PlayersPerColumn, RenderState);
			}
		}
	}

	CUIRect Spectators = {(Screen.w - ScoreboardSmallWidth) / 2.0f, Scoreboard.y + Scoreboard.h + ScoreboardSpacing, ScoreboardSmallWidth, 100.0f};
	if(pGameInfoObj && (pGameInfoObj->m_ScoreLimit || pGameInfoObj->m_TimeLimit || (pGameInfoObj->m_RoundNum && pGameInfoObj->m_RoundCurrent)))
	{
		CUIRect Goals;
		Spectators.HSplitTop(25.0f, &Goals, &Spectators);
		Spectators.HSplitTop(ScoreboardSpacing, nullptr, &Spectators);
		RenderGoals(Goals);
	}
	RenderSpectators(Spectators);

	if(!m_MouseUnlocked)
	{
		constexpr float MouseHintSize = 26.0f;
		CUIRect MouseHint = {Spectators.x, Spectators.y + Spectators.h + ScoreboardSpacing, ScoreboardSmallWidth, MouseHintSize};
		RenderMouseHint(MouseHint);
	}

	RenderRecordingNotification(Recording.x / ScoreboardScale, Recording.y / ScoreboardScale, aRecordingText); // bestclient

	if(!GameClient()->m_Menus.IsActive() && !GameClient()->m_Chat.IsActive())
	{
		Ui()->RenderPopupMenus();

		if(m_MouseUnlocked)
			RenderTools()->RenderCursor(Ui()->MousePos(), 24.0f);

		Ui()->FinishCheck();
	}

	// bestclient
	Ui()->SetMousePos(RealMousePos);
	// bestclient
}

bool CScoreboard::IsActive() const
{
	// if statboard is active don't show scoreboard
	if(GameClient()->m_Statboard.IsActive())
		return false;

	if(m_Active)
		return true;

	const CNetObj_GameInfo *pGameInfoObj = GameClient()->m_Snap.m_pGameInfoObj;
	if(GameClient()->m_Snap.m_pLocalInfo && !GameClient()->ViewSpecInfo().m_Active) // bestclient
	{
		// we are not a spectator, check if we are dead and the game isn't paused
		// bestclient
		if(!GameClient()->ViewLocalCharacter() && g_Config.m_ClScoreboardOnDeath &&
			!(pGameInfoObj && pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
			return true;
		// bestclient
	}

	// if the game is over
	if(pGameInfoObj && pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER)
		return true;

	return false;
}

// bestclient
bool CScoreboard::IsShown() const
{
	if(!IsActive())
		return false;
	if(g_Config.m_ClFocusMode && g_Config.m_ClFocusModeHideScoreboard)
		return false;
	return true;
}
// bestclient

const char *CScoreboard::GetTeamName(int Team) const
{
	dbg_assert(Team == TEAM_RED || Team == TEAM_BLUE, "Team invalid");

	int ClanPlayers = 0;
	const char *pClanName = nullptr;
	for(const CNetObj_PlayerInfo *pInfo : GameClient()->m_Snap.m_apInfoByScore)
	{
		if(!pInfo || pInfo->m_Team != Team)
			continue;

		if(!pClanName)
		{
			pClanName = GameClient()->m_aClients[pInfo->m_ClientId].m_aClan;
			ClanPlayers++;
		}
		else
		{
			if(str_comp(GameClient()->m_aClients[pInfo->m_ClientId].m_aClan, pClanName) == 0)
				ClanPlayers++;
			else
				return nullptr;
		}
	}

	if(ClanPlayers > 1 && pClanName[0] != '\0')
		return pClanName;
	else
		return nullptr;
}

CUi::EPopupMenuFunctionResult CScoreboard::CScoreboardPopupContext::Render(void *pContext, CUIRect View, bool Active)
{
	CScoreboardPopupContext *pPopupContext = static_cast<CScoreboardPopupContext *>(pContext);
	CScoreboard *pScoreboard = pPopupContext->m_pScoreboard;
	CUi *pUi = pPopupContext->m_pScoreboard->Ui();

	CGameClient::CClientData &Client = pScoreboard->GameClient()->m_aClients[pPopupContext->m_ClientId];

	if(!Client.m_Active)
		return CUi::POPUP_CLOSE_CURRENT;
	// bestclient
	if(pPopupContext->m_ShowCopyGunpack && !pScoreboard->GameClient()->m_BestClient.CanCopyGunpack(pPopupContext->m_ClientId))
		return CUi::POPUP_CLOSE_CURRENT;
	// bestclient

	constexpr float Margin = 5.0f;
	constexpr float ItemSpacing = 2.0f;
	constexpr float FontSize = 12.0f;
	constexpr float ButtonSize = 17.5f;

	View.Margin(Margin, &View);

	CUIRect Label, Container, Action;

	View.HSplitTop(FontSize, &Label, &View);
	pUi->DoLabel(&Label, Client.m_aName, FontSize, TEXTALIGN_ML);

	if(!pPopupContext->m_IsLocal)
	{
		constexpr int ActionsNum = 3;
		constexpr float ActionSize = 25.0f;
		const float ActionSpacing = (View.w - (ActionsNum * ActionSize)) / 2;
		int ActionCorners = IGraphics::CORNER_ALL;

		View.HSplitTop(ItemSpacing * 2, nullptr, &View);
		View.HSplitTop(ActionSize, &Container, &View);

		Container.VSplitLeft(ActionSize, &Action, &Container);

		ColorRGBA FriendActionColor = Client.m_Friend ? ColorRGBA(0.95f, 0.3f, 0.3f, 0.85f * pUi->ButtonColorMul(&pPopupContext->m_FriendAction)) :
								ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f * pUi->ButtonColorMul(&pPopupContext->m_FriendAction));
		const char *pFriendActionIcon = pUi->HotItem() == &pPopupContext->m_FriendAction && Client.m_Friend ? FontIcon::HEART_CRACK : FontIcon::HEART;
		if(pUi->DoButton_FontIcon(&pPopupContext->m_FriendAction, pFriendActionIcon, Client.m_Friend, &Action, BUTTONFLAG_LEFT, ActionCorners, true, FriendActionColor))
		{
			if(Client.m_Friend)
			{
				pScoreboard->GameClient()->Friends()->RemoveFriend(Client.m_aName, Client.m_aClan);
			}
			else
			{
				pScoreboard->GameClient()->Friends()->AddFriend(Client.m_aName, Client.m_aClan);
			}
		}

		pScoreboard->Ui()->DoToolTip(&pPopupContext->m_FriendAction, &Action, Client.m_Friend ? Localize("Remove friend") : Localize("Add friend"));

		Container.VSplitLeft(ActionSpacing, nullptr, &Container);
		Container.VSplitLeft(ActionSize, &Action, &Container);

		if(pUi->DoButton_FontIcon(&pPopupContext->m_MuteAction, FontIcon::BAN, Client.m_ChatIgnore, &Action, BUTTONFLAG_LEFT, ActionCorners))
		{
			Client.m_ChatIgnore ^= 1;
		}
		pScoreboard->Ui()->DoToolTip(&pPopupContext->m_MuteAction, &Action, Client.m_ChatIgnore ? Localize("Unmute") : Localize("Mute"));

		Container.VSplitLeft(ActionSpacing, nullptr, &Container);
		Container.VSplitLeft(ActionSize, &Action, &Container);

		const char *EmoticonActionIcon = Client.m_EmoticonIgnore ? FontIcon::COMMENT_SLASH : FontIcon::COMMENT;
		if(pUi->DoButton_FontIcon(&pPopupContext->m_EmoticonAction, EmoticonActionIcon, Client.m_EmoticonIgnore, &Action, BUTTONFLAG_LEFT, ActionCorners))
		{
			Client.m_EmoticonIgnore ^= 1;
		}
		pUi->DoToolTip(&pPopupContext->m_EmoticonAction, &Action, Client.m_EmoticonIgnore ? Localize("Unmute emoticons") : Localize("Mute emoticons"));

		// bestclient
		View.HSplitTop(ItemSpacing * 2, nullptr, &View);
		View.HSplitTop(ActionSize, &Container, &View);
		Container.VSplitLeft(ActionSize, &Action, &Container);

		const CWarDataCache &WarData = pScoreboard->GameClient()->m_WarList.GetWarData(Client.ClientId());
		const bool IsInTeamList = WarData.m_WarGroupMatches.size() > 2 && WarData.m_WarGroupMatches[2];
		const bool TeamHot = pUi->HotItem() == &pPopupContext->m_TeamAction;
		ColorRGBA TeamActionColor = TeamHot ? (IsInTeamList ? ColorRGBA(1.0f, 0.42f, 0.42f, 0.8f * pUi->ButtonColorMul(&pPopupContext->m_TeamAction)) : ColorRGBA(0.53f, 0.78f, 0.53f, 0.8f * pUi->ButtonColorMul(&pPopupContext->m_TeamAction))) : (IsInTeamList ? ColorRGBA(0.53f, 0.78f, 0.53f, 0.8f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f));
		if(pUi->DoButton_FontIcon(&pPopupContext->m_TeamAction, FontIcon::ICON_USERS, IsInTeamList, &Action, BUTTONFLAG_LEFT, ActionCorners, true, TeamActionColor))
		{
			if(IsInTeamList)
				pScoreboard->GameClient()->m_WarList.RemoveWarEntryInGame(2, Client.m_aName, false);
			else
				pScoreboard->GameClient()->m_WarList.AddWarEntryInGame(2, Client.m_aName, "", false);
		}
		pUi->DoToolTip(&pPopupContext->m_TeamAction, &Action, IsInTeamList ? Localize("Remove from teammates") : Localize("Add to teammates"));

		Container.VSplitLeft(ActionSpacing, nullptr, &Container);
		Container.VSplitLeft(ActionSize, &Action, &Container);

		const bool IsInWarList = WarData.m_WarGroupMatches.size() > 1 && WarData.m_WarGroupMatches[1];
		const bool WarHot = pUi->HotItem() == &pPopupContext->m_WarAction;
		ColorRGBA WarActionColor = WarHot ? (IsInWarList ? ColorRGBA(0.53f, 0.78f, 0.53f, 0.8f * pUi->ButtonColorMul(&pPopupContext->m_WarAction)) : ColorRGBA(1.0f, 0.42f, 0.42f, 0.8f * pUi->ButtonColorMul(&pPopupContext->m_WarAction))) : (IsInWarList ? ColorRGBA(1.0f, 0.42f, 0.42f, 0.8f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f));
		if(pUi->DoButton_FontIcon(&pPopupContext->m_WarAction, FontIcon::FLAG_CHECKERED, IsInWarList, &Action, BUTTONFLAG_LEFT, ActionCorners, true, WarActionColor))
		{
			if(IsInWarList)
				pScoreboard->GameClient()->m_WarList.RemoveWarEntryInGame(1, Client.m_aName, false);
			else
				pScoreboard->GameClient()->m_WarList.AddWarEntryInGame(1, Client.m_aName, "", false);
		}
		pUi->DoToolTip(&pPopupContext->m_WarAction, &Action, IsInWarList ? Localize("Remove from warlist") : Localize("Add to warlist"));
		// bestclient
	}

	bool IsSpectating = pScoreboard->GameClient()->ViewSpecInfo().m_Active && pScoreboard->GameClient()->ViewSpecInfo().m_SpectatorId == pPopupContext->m_ClientId; // bestclient
	ColorRGBA SpectateButtonColor = ColorRGBA(1.0f, 1.0f, 1.0f, (IsSpectating ? 0.25f : 0.5f) * pUi->ButtonColorMul(&pPopupContext->m_SpectateButton));
	if(!pPopupContext->m_IsSpectating)
	{
		// bestclient
		View.HSplitTop(ItemSpacing * 2, nullptr, &View);
		View.HSplitTop(ButtonSize, &Container, &View);
		// bestclient
		if(pUi->DoButton_PopupMenu(&pPopupContext->m_SpectateButton, Localize("Spectate"), &Container, FontSize, TEXTALIGN_MC, 0.0f, false, true, SpectateButtonColor))
		{
			if(IsSpectating)
			{
				pScoreboard->GameClient()->m_Spectator.Spectate(SPEC_FREEVIEW);
				pScoreboard->Console()->ExecuteLine("say /spec", IConsole::CLIENT_ID_UNSPECIFIED);
			}
			else
			{
				if(pScoreboard->GameClient()->ViewSpecInfo().m_Active) // bestclient
				{
					pScoreboard->GameClient()->m_Spectator.Spectate(pPopupContext->m_ClientId);
				}
				else
				{
					// escape the name
					char aEscapedCommand[2 * MAX_NAME_LENGTH + 32];
					str_copy(aEscapedCommand, "say /spec \"");
					char *pDst = aEscapedCommand + str_length(aEscapedCommand);
					str_escape(&pDst, Client.m_aName, aEscapedCommand + sizeof(aEscapedCommand));
					str_append(aEscapedCommand, "\"");

					pScoreboard->Console()->ExecuteLine(aEscapedCommand, IConsole::CLIENT_ID_UNSPECIFIED);
				}
			}
		}
	}

	// bestclient
	auto AddTextButton = [&](CButtonContainer *pButton, const char *pLabel, auto &&OnClick) {
		View.HSplitTop(ItemSpacing * 2, nullptr, &View);
		View.HSplitTop(ButtonSize, &Container, &View);
		const ColorRGBA ButtonColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f * pUi->ButtonColorMul(pButton));
		if(pUi->DoButton_PopupMenu(pButton, pLabel, &Container, FontSize, TEXTALIGN_MC, 0.0f, false, true, ButtonColor))
			OnClick();
	};
	auto SayNamed = [&](const char *pCommand) {
		char aEscapedCommand[2 * MAX_NAME_LENGTH + 64];
		str_format(aEscapedCommand, sizeof(aEscapedCommand), "say %s \"", pCommand);
		char *pDst = aEscapedCommand + str_length(aEscapedCommand);
		str_escape(&pDst, Client.m_aName, aEscapedCommand + sizeof(aEscapedCommand));
		str_append(aEscapedCommand, "\"");
		pScoreboard->Console()->ExecuteLine(aEscapedCommand, IConsole::CLIENT_ID_UNSPECIFIED);
	};

	AddTextButton(&pPopupContext->m_ProfileButton, Localize("Profile"), [&]() {
		const CServerInfo &ServerInfo = pScoreboard->Client()->ServerInfo();
		char aEncodedName[256];
		EscapeUrl(aEncodedName, sizeof(aEncodedName), Client.m_aName);
		char aLink[512];
		if(str_comp(ServerInfo.m_aCommunityId, "kog") == 0)
			str_format(aLink, sizeof(aLink), "https://kog.tw/#p=players&player=%s", aEncodedName);
		else if(str_comp(ServerInfo.m_aCommunityId, "unique") == 0)
			str_format(aLink, sizeof(aLink), "https://uniqueclan.net/ranks/player/%s", aEncodedName);
		else
			str_format(aLink, sizeof(aLink), "https://ddnet.org/players/%s", aEncodedName);
		pScoreboard->Client()->ViewLink(aLink);
	});
	AddTextButton(&pPopupContext->m_WhisperButton, Localize("Whisper"), [&]() {
		char aWhisperBuf[256];
		str_copy(aWhisperBuf, "chat all \"/whisper ", sizeof(aWhisperBuf));
		char *pDst = aWhisperBuf + str_length(aWhisperBuf);
		str_escape(&pDst, Client.m_aName, aWhisperBuf + sizeof(aWhisperBuf) - 2);
		str_append(aWhisperBuf, " \"");
		pScoreboard->Console()->ExecuteLine(aWhisperBuf, IConsole::CLIENT_ID_UNSPECIFIED);
	});
	AddTextButton(&pPopupContext->m_CopySkinButton, Localize("Copy Skin"), [&]() {
		pScoreboard->GameClient()->m_BestClient.CopyPlayerSkin(pPopupContext->m_ClientId);
	});
	if(pPopupContext->m_ShowCopyGunpack)
		AddTextButton(&pPopupContext->m_CopyGunpackButton, Localize("Copy Gunpack", "BestClient"), [&]() {
			pScoreboard->GameClient()->m_BestClient.CopyGunpack(pPopupContext->m_ClientId);
		});
	AddTextButton(&pPopupContext->m_VoteKickButton, Localize("Vote Kick"), [&]() {
		pScoreboard->GameClient()->m_Voting.CallvoteKick(pPopupContext->m_ClientId, "");
	});
	AddTextButton(&pPopupContext->m_FindHoursButton, Localize("Find Hours"), [&]() {
		pScoreboard->GameClient()->m_BestClient.FetchFindHours(Client.m_aName);
	});
	AddTextButton(&pPopupContext->m_ClipNameButton, Localize("Clip Name"), [&]() {
		pScoreboard->Input()->SetClipboardText(Client.m_aName);
	});
	AddTextButton(&pPopupContext->m_SwapButton, Localize("/Swap"), [&]() {
		SayNamed("/swap");
	});

	if(!BestClientPlatform::MOBILE && !pPopupContext->m_IsLocal && g_Config.m_BcVoiceChatEnable)
	{
		View.HSplitTop(ItemSpacing * 2, nullptr, &View);
		View.HSplitTop(ButtonSize, &Container, &View);
		const bool VoiceMuted = pScoreboard->GameClient()->m_VoiceChat.IsNameMuted(Client.m_aName);
		if(pUi->DoButton_PopupMenu(&pPopupContext->m_VoiceMuteButton, VoiceMuted ? Localize("Voice unmute") : Localize("Voice mute"), &Container, FontSize, TEXTALIGN_MC))
		{
			char aCmd[MAX_NAME_LENGTH + 32];
			str_format(aCmd, sizeof(aCmd), !VoiceMuted ? "!vmute \"%s\"" : "!vunmute \"%s\"", Client.m_aName);
			pScoreboard->GameClient()->m_VoiceChat.TryHandleChatCommand(aCmd);
		}

		View.HSplitTop(ItemSpacing * 2, nullptr, &View);
		View.HSplitTop(ButtonSize, &Container, &View);
		const int ConfigVoiceVolume = pScoreboard->GameClient()->m_VoiceChat.GetNameVolumePercent(Client.m_aName);
		if(pPopupContext->m_VoiceVolumePreview < 1 || pPopupContext->m_VoiceVolumePreview > 100)
			pPopupContext->m_VoiceVolumePreview = ConfigVoiceVolume;
		if(!pUi->CheckActiveItem(&pPopupContext->m_VoiceVolumeSlider) && !pPopupContext->m_VoiceVolumeDirty)
			pPopupContext->m_VoiceVolumePreview = ConfigVoiceVolume;

		CUIRect VoiceVolumeLabel, VoiceVolumeSlider;
		Container.VSplitLeft(36.0f, &VoiceVolumeLabel, &VoiceVolumeSlider);
		char aVoiceVolume[16];
		str_format(aVoiceVolume, sizeof(aVoiceVolume), "%d%%", std::clamp(pPopupContext->m_VoiceVolumePreview, 1, 100));
		pUi->DoLabel(&VoiceVolumeLabel, aVoiceVolume, FontSize, TEXTALIGN_ML);
		const float CurrentVoiceVolumeRel = std::clamp(pPopupContext->m_VoiceVolumePreview / 100.0f, 0.01f, 1.0f);
		const float NewVoiceVolumeRel = pUi->DoScrollbarH(&pPopupContext->m_VoiceVolumeSlider, &VoiceVolumeSlider, CurrentVoiceVolumeRel);
		const int NewVoiceVolume = std::clamp((int)std::lround(NewVoiceVolumeRel * 100.0f), 1, 100);
		if(NewVoiceVolume != pPopupContext->m_VoiceVolumePreview)
		{
			pPopupContext->m_VoiceVolumePreview = NewVoiceVolume;
			pPopupContext->m_VoiceVolumeDirty = true;
		}
		if(pPopupContext->m_VoiceVolumeDirty && !pUi->CheckActiveItem(&pPopupContext->m_VoiceVolumeSlider))
		{
			char aCmd[MAX_NAME_LENGTH + 48];
			str_format(aCmd, sizeof(aCmd), "!volume \"%s\" %d", Client.m_aName, std::clamp(pPopupContext->m_VoiceVolumePreview, 1, 100));
			pScoreboard->GameClient()->m_VoiceChat.TryHandleChatCommand(aCmd);
			pPopupContext->m_VoiceVolumeDirty = false;
		}
	}

	const int LocalId = pScoreboard->GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	const int LocalTeam = LocalId >= 0 ? pScoreboard->GameClient()->m_Teams.Team(LocalId) : TEAM_FLOCK;
	const int TargetTeam = pScoreboard->GameClient()->m_Teams.Team(pPopupContext->m_ClientId);
	const bool LocalInTeam = LocalTeam != TEAM_FLOCK && LocalTeam != TEAM_SUPER;
	const bool TargetInTeam = TargetTeam != TEAM_FLOCK && TargetTeam != TEAM_SUPER;
	const bool LocalIsTarget = LocalId == pPopupContext->m_ClientId;
	if(LocalInTeam || TargetInTeam)
	{
		View.HSplitTop(ItemSpacing * 4, nullptr, &View);
		auto AddTeamButton = [&](CButtonContainer *pButton, const char *pLabel, auto &&OnClick) {
			View.HSplitTop(ItemSpacing * 2, nullptr, &View);
			View.HSplitTop(ButtonSize, &Container, &View);
			const ColorRGBA ButtonColor = pUi->HotItem() == pButton ? ColorRGBA(0.31f, 0.52f, 0.78f, 0.8f) : ColorRGBA(0.32f, 0.32f, 0.72f, 0.8f);
			if(pUi->DoButton_PopupMenu(pButton, pLabel, &Container, FontSize, TEXTALIGN_MC, 0.0f, false, true, ButtonColor))
				OnClick();
		};

		if(LocalInTeam && LocalTeam == TargetTeam)
			AddTeamButton(&pPopupContext->m_TeamExitButton, Localize("Exit"), [&]() { pScoreboard->Console()->ExecuteLine("say /team 0", IConsole::CLIENT_ID_UNSPECIFIED); });
		if(TargetInTeam && LocalTeam != TargetTeam)
		{
			AddTeamButton(&pPopupContext->m_TeamJoinButton, Localize("Join"), [&]() {
				char aCmd[64];
				str_format(aCmd, sizeof(aCmd), "say /team %d", TargetTeam);
				pScoreboard->Console()->ExecuteLine(aCmd, IConsole::CLIENT_ID_UNSPECIFIED);
			});
		}
		if(LocalInTeam && TargetTeam != LocalTeam)
			AddTeamButton(&pPopupContext->m_TeamInviteButton, Localize("Invite"), [&]() { SayNamed("/invite"); });
		if(!LocalIsTarget && LocalInTeam && TargetTeam == LocalTeam)
			AddTeamButton(&pPopupContext->m_TeamKickButton, Localize("Kick"), [&]() { pScoreboard->GameClient()->m_Voting.CallvoteKick(pPopupContext->m_ClientId, ""); });
		if(LocalInTeam && LocalTeam == TargetTeam)
			AddTeamButton(&pPopupContext->m_TeamLockButton, Localize("Lock"), [&]() { pScoreboard->Console()->ExecuteLine("say /lock", IConsole::CLIENT_ID_UNSPECIFIED); });
	}
	// bestclient

	return CUi::POPUP_KEEP_OPEN;
}

CUi::EPopupMenuFunctionResult CScoreboard::CMapTitlePopupContext::Render(void *pContext, CUIRect View, bool Active)
{
	CMapTitlePopupContext *pPopupContext = static_cast<CMapTitlePopupContext *>(pContext);
	CScoreboard *pScoreboard = pPopupContext->m_pScoreboard;

	pScoreboard->TextRender()->Text(View.x, View.y, pPopupContext->m_FontSize, pScoreboard->GameClient()->m_aMapDescription, View.w);

	return CUi::POPUP_KEEP_OPEN;
}
