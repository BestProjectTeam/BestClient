#include "menus.h"

#include <engine/message.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <climits>
#include <cmath>

using namespace ServerUi;
using namespace std::chrono_literals;

namespace
{
	constexpr ColorRGBA PANEL(0.035f, 0.065f, 0.105f, 0.92f);
	constexpr ColorRGBA GREEN(0.23f, 0.83f, 0.75f, 1);
	constexpr ColorRGBA GOLD(1.0f, 0.74f, 0.23f, 1);
	constexpr ColorRGBA MUTED(1, 1, 1, 0.14f);
	constexpr int ROUNDED = IGraphics::CORNER_ALL;

	float Seconds(TClock::time_point Start)
	{
		return std::chrono::duration<float>(TClock::now() - Start).count();
	}
}

void CMenus::RenderServerPermissions(CUIRect Screen)
{
	const int Conn = g_Config.m_ClDummy;
	auto &Menu = m_aServerMenus[Conn];
	const char *apLabels[] = {
		BcLocalize("Quest tracker"), BcLocalize("Server notices"), BcLocalize("World marker"),
		BcLocalize("Share demo score in TAB"), BcLocalize("Beacon interaction"), BcLocalize("Tutorial steps"),
		BcLocalize("Celebration effects"), BcLocalize("Player aura"), BcLocalize("Spectator flyover")};
	static CButtonContainer s_aaOptions[2][9];
	CUIRect Box{12, 124, std::min(Screen.w * 0.39f, 300.0f), 330};
	Box.Draw(PANEL, ROUNDED, 9);
	Box.Margin(12, &Box);
	CUIRect Row;
	Box.HSplitTop(26, &Row, &Box);
	Ui()->DoLabel(&Row, BcLocalize("Server permissions"), 16, TEXTALIGN_ML);
	Box.HSplitTop(23, &Row, &Box);
	Ui()->DoLabel(&Row, Menu.m_Nonce ? BcLocalize("Disable to change permissions") : BcLocalize("Choose features before enabling"), 11, TEXTALIGN_ML);
	for(int i = 0; i < 9; ++i)
	{
		const int Cap = 1 << (i + 1);
		if(!(Menu.m_Available & Cap))
			continue;
		Box.HSplitTop(28, &Row, &Box);
		auto *pButton = &s_aaOptions[Conn][i];
		const bool Enabled = (Menu.m_Caps & Cap) != 0;
		CUIRect Toggle;
		Row.VSplitRight(27, &Row, &Toggle);
		Toggle.HMargin(7, &Toggle);
		Toggle.Draw(Enabled ? GREEN : MUTED, ROUNDED, 7);
		CUIRect Knob{Toggle.x + (Enabled ? 15.0f : 2.0f), Toggle.y + 2, 10, 10};
		Knob.Draw(ColorRGBA(1, 1, 1, 1), ROUNDED, 5);
		Ui()->DoLabel(&Row, apLabels[i], 12.5f, TEXTALIGN_ML);
		Row.w += 27;
		if(!Menu.m_Nonce && Ui()->DoButtonLogic(pButton, 0, &Row, BUTTONFLAG_LEFT))
			Menu.m_Caps ^= Cap;
	}
	if(!Menu.m_Nonce)
	{
		Box = {Screen.w - 308, 124, 296, 70};
		Box.Draw(PANEL, ROUNDED, 9);
		Box.Margin(12, &Box);
		Box.HSplitTop(22, &Row, &Box);
		Ui()->DoLabel(&Row, BcLocalize("Server interface"), 15, TEXTALIGN_ML);
		Ui()->DoLabel(&Box, BcLocalize("Press Enable to start"), 12, TEXTALIGN_ML);
	}
}

void CMenus::RequestServerRefresh(int Conn)
{
	auto &Menu = m_aServerMenus[Conn];
	if(!Menu.m_Nonce || !Menu.m_Resync.Take(TClock::now()))
		return;
	CMsgPacker Msg(NETMSGTYPE_CL_SERVERUIRESYNC);
	Msg.AddInt(Menu.m_Nonce);
	Client()->SendMsg(Conn, &Msg, MSGFLAG_VITAL);
}

int CMenus::ServerProfileGeneration(int ClientId) const
{
	const auto &Menu = m_aServerMenus[g_Config.m_ClDummy];
	if(Client()->State() != IClient::STATE_ONLINE || !Menu.m_Nonce || !(Menu.m_Caps & CAP_CONTEXT) || Menu.m_WorldUntil <= TClock::now() || ClientId != Menu.m_World.m_Target || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return 0;
	return Menu.m_World.m_TargetGeneration;
}

void CMenus::RequestServerProfile(int Target, int Generation)
{
	if(Generation && ServerProfileGeneration(Target) == Generation && GameClient()->m_Scoreboard.IsMouseUnlocked())
		SendServerInteraction(CAP_CONTEXT, Target, Generation);
}

void CMenus::SendServerInteraction(int Capability, int Target, int Generation)
{
	const int Conn = g_Config.m_ClDummy;
	auto &Menu = m_aServerMenus[Conn];
	const auto Now = TClock::now();
	if(Client()->State() != IClient::STATE_ONLINE || !Menu.m_Nonce || !(Menu.m_Caps & Capability) || !Menu.m_Session.Revision() || Menu.m_Seq == INT_MAX || !Menu.m_Traffic.m_Clicks.Take(Now) || !m_ServerMenuTotal.m_Clicks.Take(Now))
		return;
	if(Capability == CAP_CAMERA)
		Menu.m_CameraRequest = Now + 2s;
	if(Capability == CAP_CONTEXT)
	{
		Menu.m_ProfileId = Target;
		Menu.m_ProfileGeneration = Generation;
	}
	CMsgPacker Msg(NETMSGTYPE_CL_SERVERUIINTERACT);
	for(int Field : {MODULE_VERSION, Menu.m_Nonce, Menu.m_Session.Revision(), ++Menu.m_Seq, Capability, Target, Generation})
		Msg.AddInt(Field);
	Client()->SendMsg(Conn, &Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH);
}

void CMenus::ApplyServerCamera(vec2 &Center)
{
	auto &Menu = m_aServerMenus[g_Config.m_ClDummy];
	if(IsActive() || Input()->KeyPress(KEY_ESCAPE) || !GameClient()->ViewSpecInfo().m_Active)
		Menu.m_CameraRequest = {};
	if(!Menu.m_CameraReady && Menu.m_CameraStart == TClock::time_point{})
		return;
	if(Client()->State() != IClient::STATE_ONLINE || !(Menu.m_Caps & CAP_CAMERA) || !GameClient()->ViewSpecInfo().m_Active || m_ServerMenuConn != g_Config.m_ClDummy || IsActive() || GameClient()->m_Chat.IsActive() || GameClient()->m_GameConsole.IsActive() || Input()->KeyPress(KEY_ESCAPE))
	{
		Menu.m_CameraReady = false;
		Menu.m_CameraStart = {};
		return;
	}
	if(Menu.m_CameraReady)
	{
		Menu.m_CameraReady = false;
		Menu.m_CameraStart = TClock::now();
	}
	const float T = Seconds(Menu.m_CameraStart) / 4.0f;
	if(T >= 1.0f)
	{
		Menu.m_CameraStart = {};
		return;
	}
	// Render offset only. Never write back to the spectator cursor or prediction.
	const float Ease = 0.5f - 0.5f * std::cos(T * 2.0f * pi);
	Center += vec2(260.0f * Ease, -96.0f * Ease);
}

void CMenus::RenderServerModules()
{
	const int Conn = g_Config.m_ClDummy;
	auto &Menu = m_aServerMenus[Conn];
	const int Caps = Menu.m_Caps;
	const auto &State = Menu.m_Modules;
	const auto &World = Menu.m_World;
	const auto &Screen = *Ui()->Screen();
	const float Age = Seconds(Menu.m_EventTime);
	const bool Playing = !GameClient()->ViewSpecInfo().m_Active && GameClient()->m_Snap.m_pLocalCharacter;
	const bool Live = Menu.m_WorldUntil > TClock::now();
	const bool Settings = IsActive() && m_GamePage == PAGE_SERVER_UI;
	const float Center = Screen.w * 0.5f;
	char aText[160];
	if(Menu.m_CameraStart != TClock::time_point{})
	{
		CUIRect Top{0, 0, Screen.w, 47};
		Top.Draw(PANEL, 0, 0);
		Top.y = Screen.h - 47;
		Top.Draw(PANEL, 0, 0);
		Ui()->DoLabel(&Top, BcLocalize("Server flyover   /   Esc to exit"), 14, TEXTALIGN_MC);
		return;
	}
	if(!Settings && (Caps & CAP_HUD))
	{
		CUIRect Box{12, 124, std::min(215.0f, Screen.w * 0.29f), 58};
		Box.Draw(PANEL, ROUNDED, 8);
		Box.Margin(10, &Box);
		CUIRect Line, Amount;
		Box.HSplitTop(22, &Line, &Box);
		Line.VSplitRight(60, &Line, &Amount);
		str_format(aText, sizeof(aText), "%d / 100", State.m_Score);
		Ui()->DoLabel(&Line, BcLocalize("Server quest"), 13, TEXTALIGN_ML);
		Ui()->DoLabel(&Amount, aText, 12, TEXTALIGN_MR);
		Box.HSplitBottom(7, nullptr, &Box);
		Box.Draw(MUTED, ROUNDED, 3);
		Box.w *= State.m_Score / 100.0f;
		if(Box.w > 0)
			Box.Draw(GOLD, ROUNDED, std::min(Box.w / 2, 3.0f));
	}
	if(!Settings && (Caps & CAP_TUTORIAL))
	{
		CUIRect Help{12, (Caps & CAP_HUD) ? 191.0f : 124.0f, std::min(252.0f, Screen.w * 0.32f), 59};
		Help.Draw(PANEL, ROUNDED, 8);
		Help.Margin(10, &Help);
		CUIRect Step;
		Help.HSplitTop(18, &Step, &Help);
		const bool Beacon = Caps & CAP_INTERACT;
		const int Stage = State.m_Score >= 100 ? 3 : (State.m_Score > 0 ? 2 : 1);
		Ui()->DoLabel(&Step, Stage == 1 ? BcLocalize("Training   /   1 of 3") : Stage == 2 ? BcLocalize("Training   /   2 of 3") :
												     BcLocalize("Training   /   3 of 3"),
			11, TEXTALIGN_ML);
		Ui()->DoLabel(&Help, Stage == 1 ? BcLocalize("Open Esc and press +10") : Stage == 3         ? BcLocalize("Quest complete!") :
										 Beacon && !State.m_Claimed ? BcLocalize("Activate the nearby beacon") :
													      BcLocalize("Reach 100 points"),
			12, TEXTALIGN_ML);
	}
	if(!IsActive() && Age < 4 && ((State.m_Event == EEvent::PROFILE && (Caps & CAP_CONTEXT) && Menu.m_ProfileGeneration && ServerProfileGeneration(Menu.m_ProfileId) == Menu.m_ProfileGeneration) || ((Caps & CAP_NOTICES) && (State.m_Event == EEvent::SCORE || State.m_Event == EEvent::CLAIM))))
	{
		CUIRect Toast{Center - 124, 60, 248, 34};
		if(State.m_Event == EEvent::PROFILE)
		{
			str_format(aText, sizeof(aText), "%s   /   %s   %d", BcLocalize("Server score"), GameClient()->m_aClients[Menu.m_ProfileId].m_aName, State.m_Value);
		}
		else
			str_format(aText, sizeof(aText), "%s   /   %d", State.m_Event == EEvent::CLAIM ? BcLocalize("Beacon activated") : BcLocalize("Server score"), State.m_Score);
		Toast.Draw(PANEL, ROUNDED, 8);
		Ui()->DoLabel(&Toast, aText, 13, TEXTALIGN_MC);
	}
	const auto &Camera = GameClient()->m_Camera;
	const auto Bounds = Graphics()->MapScreenToWorld(Camera.m_Center.x, Camera.m_Center.y, 100, 100, 100, 0, 0, Graphics()->ScreenAspect(), Camera.m_Zoom);
	auto Project = [&](vec2 Pos) {
		return (Pos - Bounds.m_TopLeft) * vec2(Screen.w / Bounds.Width(), Screen.h / Bounds.Height());
	};
	const vec2 Player = Project(GameClient()->m_LocalCharacterPos);
	if(Playing && (Caps & CAP_COSMETIC))
	{
		for(int i = 0; i < 12; ++i)
		{
			const float Angle = i * pi / 6 + std::fmod(Client()->LocalTime(), 6.28f);
			CUIRect Dot{Player.x + std::cos(Angle) * 24 - 2, Player.y + std::sin(Angle) * 24 - 2, 4, 4};
			Dot.Draw(i % 3 ? GREEN : GOLD, ROUNDED, 2);
		}
	}
	const vec2 Beacon((float)World.m_X, (float)World.m_Y);
	if(Playing && (Caps & CAP_FX) && Age < 2.8f && (State.m_Event == EEvent::CLAIM || State.m_Event == EEvent::SCORE))
	{
		for(int i = 0; i < 36; ++i)
		{
			const float Vx = (i * 37 % 181) - 90;
			const float Vy = -(110 + i * 23 % 100);
			CUIRect Part{Player.x + Vx * Age, Player.y + Vy * Age + 85 * Age * Age, 4, 7};
			Part.Draw(i % 3 == 0 ? GOLD : i % 3 == 1 ? GREEN :
								   ColorRGBA(1, 0.37f, 0.48f, 1),
				ROUNDED, 1);
		}
	}
	if(Playing && Live && World.m_Generation && (Caps & CAP_WORLD))
	{
		const vec2 Pos = Project(Beacon);
		if(Pos.x > 52 && Pos.x < Screen.w - 52 && Pos.y > 68 && Pos.y < Screen.h - 20)
		{
			CUIRect Marker{Pos.x - 49, Pos.y - 51, 98, 22};
			Marker.Draw(PANEL, ROUNDED, 6);
			Ui()->DoLabel(&Marker, State.m_Claimed ? BcLocalize("Activated") : BcLocalize("Beacon"), 12, TEXTALIGN_MC);
			CUIRect Stem{Pos.x - 1, Pos.y - 29, 2, 29};
			Stem.Draw(State.m_Claimed ? GREEN : GOLD, 0, 0);
			CUIRect Dot{Pos.x - 5, Pos.y - 5, 10, 10};
			Dot.Draw(State.m_Claimed ? GREEN : GOLD, ROUNDED, 5);
		}
	}
	const bool Near = Playing && Live && World.m_Generation && distance(GameClient()->m_LocalCharacterPos, Beacon) <= BEACON_RADIUS;
	if((Near && (Caps & CAP_INTERACT) && !State.m_Claimed) || (!Playing && GameClient()->ViewSpecInfo().m_Active && (Caps & CAP_CAMERA)))
	{
		CUIRect Action{Center - 111, Screen.h - 107, 222, 31};
		static CButtonContainer s_aaAction[2][2];
		auto *pId = &s_aaAction[Conn][Playing ? 0 : 1];
		Action.Draw(IsActive() ? ColorRGBA(0.08f, 0.38f, 0.36f, 0.98f) : PANEL, ROUNDED, 7);
		const char *pAction = Playing ? BcLocalize("Activate beacon   +30") : BcLocalize("Start flyover   4 s");
		str_format(aText, sizeof(aText), "%s%s", IsActive() ? "" : "Esc   /   ", pAction);
		Ui()->DoLabel(&Action, aText, 13, TEXTALIGN_MC);
		if(IsActive() && Ui()->DoButtonLogic(pId, 0, &Action, BUTTONFLAG_LEFT))
		{
			SendServerInteraction(Playing ? CAP_INTERACT : CAP_CAMERA, Playing ? 1 : 0, Playing ? World.m_Generation : 0);
			SetActive(false);
		}
	}
}
