/* Copyright © 2026 BestProject Team */
#include "hud_modules.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/hud.h>
#include <game/client/components/hud_layout.h>
#include <game/client/gameclient.h>

#include <algorithm>

namespace
{
	void RenderCounterText(ITextRender *pTextRender, const CUIRect &Rect, const char *pText, float Alpha)
	{
		const float Width = pTextRender->TextWidth(Rect.h, pText, -1, -1.0f);
		ColorRGBA TextColor = pTextRender->DefaultTextColor();
		ColorRGBA OutlineColor = pTextRender->DefaultTextOutlineColor();
		TextColor.a *= Alpha;
		OutlineColor.a *= Alpha;
		pTextRender->TextColor(TextColor);
		pTextRender->TextOutlineColor(OutlineColor);
		pTextRender->Text(Rect.x + Rect.w - Width, Rect.y, Rect.h, pText, -1.0f);
		pTextRender->TextColor(pTextRender->DefaultTextColor());
		pTextRender->TextOutlineColor(pTextRender->DefaultTextOutlineColor());
	}

	bool ShowFps()
	{
#if defined(CONF_VIDEORECORDER)
		if(IVideo::Current())
			return false;
#endif
		return g_Config.m_ClShowfps && HudLayout::IsEnabled(HudLayout::MODULE_FPS);
	}
}

CUIRect CHudModules::GetCounterHudEditorRect(const CHud &Hud, bool Fps)
{
	const auto Module = Fps ? HudLayout::MODULE_FPS : HudLayout::MODULE_PING;
	const auto Layout = HudLayout::Get(Module, Hud.m_Width, Hud.m_Height);
	const float Scale = Layout.m_Scale / 100.0f;
	CUIRect Rect{Layout.m_X, Layout.m_Y, 42.0f * Scale, 12.0f * Scale};
	if(!HudLayout::HasPositionOverride(Module))
	{
		Rect.x = Hud.m_Width - 10.0f - Rect.w;
		if(!Fps)
		{
			const bool EditorActive = Hud.GameClient()->m_HudEditor.IsActive();
			if(!EditorActive && !ShowFps())
				Rect.y = 5.0f;
			else if(!HudLayout::HasPositionOverride(HudLayout::MODULE_FPS))
				Rect.y = std::max(Rect.y, 8.0f + 12.0f * HudLayout::Get(HudLayout::MODULE_FPS, Hud.m_Width, Hud.m_Height).m_Scale / 100.0f);
		}
	}
	Rect.x = std::clamp(Rect.x, 0.0f, std::max(0.0f, Hud.m_Width - Rect.w));
	Rect.y = std::clamp(Rect.y, 0.0f, std::max(0.0f, Hud.m_Height - Rect.h));
	return Rect;
}

void CHudModules::RenderCounterHudPreview(CHud &Hud, bool Fps)
{
	const auto Module = Fps ? HudLayout::MODULE_FPS : HudLayout::MODULE_PING;
	RenderCounterText(Hud.TextRender(), GetCounterHudEditorRect(Hud, Fps), Fps ? "1636" : "23", HudLayout::AlphaFactor(Module));
}

void CHudModules::RenderCounters(CHud &Hud)
{
	if(Hud.GameClient()->m_HudEditor.IsActive())
		return;

	if(ShowFps())
	{
		const int FramesPerSecond = Hud.GameClient()->m_BestClient.HudFramesPerSecond(Hud.Client()->FrameTimeAverage());
		const CUIRect Rect = GetCounterHudEditorRect(Hud, true);
		const vec2 Position(Rect.x + Rect.w, Rect.y);
		if(FramesPerSecond != Hud.m_LastFps || Position != Hud.m_LastFpsPosition || Rect.h != Hud.m_LastFpsFontSize || !Hud.m_FPSTextContainerIndex.Valid())
		{
			Hud.m_LastFps = FramesPerSecond;
			Hud.m_LastFpsPosition = Position;
			Hud.m_LastFpsFontSize = Rect.h;

			char aBuf[16];
			str_format(aBuf, sizeof(aBuf), "%d", FramesPerSecond);
			CTextCursor Cursor;
			Cursor.SetPosition(vec2(Position.x - Hud.TextRender()->TextWidth(Rect.h, aBuf, -1, -1.0f), Position.y));
			Cursor.m_FontSize = Rect.h;
			if(Hud.m_FPSTextContainerIndex.Valid())
				Hud.TextRender()->RecreateTextContainerSoft(Hud.m_FPSTextContainerIndex, &Cursor, aBuf);
			else
				Hud.TextRender()->CreateTextContainer(Hud.m_FPSTextContainerIndex, &Cursor, aBuf);
		}
		if(Hud.m_FPSTextContainerIndex.Valid())
		{
			const float Alpha = HudLayout::AlphaFactor(HudLayout::MODULE_FPS);
			ColorRGBA TextColor = Hud.TextRender()->DefaultTextColor();
			ColorRGBA OutlineColor = Hud.TextRender()->DefaultTextOutlineColor();
			TextColor.a *= Alpha;
			OutlineColor.a *= Alpha;
			Hud.TextRender()->RenderTextContainer(Hud.m_FPSTextContainerIndex, TextColor, OutlineColor);
		}
	}

	if(g_Config.m_ClShowpred && HudLayout::IsEnabled(HudLayout::MODULE_PING) && Hud.Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		const CUIRect Rect = GetCounterHudEditorRect(Hud, false);
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "%d", Hud.Client()->GetPredictionTime());
		RenderCounterText(Hud.TextRender(), Rect, aBuf, HudLayout::AlphaFactor(HudLayout::MODULE_PING));
	}
}

float CHudModules::PlayerStateHealthAmmoOffset(const CHud &Hud)
{
	if(!g_Config.m_ClShowhudHealthAmmo)
		return 0.0f;
	return (Hud.GameClient()->m_GameInfo.m_HudHealthArmor ? 24.0f : 0.0f) +
	       (Hud.GameClient()->m_GameInfo.m_HudAmmo ? 12.0f : 0.0f);
}

CUIRect CHudModules::GetPlayerStateHudEditorRect(const CHud &Hud)
{
	const auto Layout = HudLayout::Get(HudLayout::MODULE_PLAYER_STATE, Hud.m_Width, Hud.m_Height);
	const float Scale = Layout.m_Scale / 100.0f;
	CUIRect Rect{5.0f, 5.0f + PlayerStateHealthAmmoOffset(Hud), 120.0f * Scale, 72.0f * Scale};
	if(HudLayout::HasPositionOverride(HudLayout::MODULE_PLAYER_STATE))
	{
		Rect.x = Layout.m_X;
		Rect.y = Layout.m_Y;
	}
	Rect.x = std::clamp(Rect.x, 0.0f, std::max(0.0f, Hud.m_Width - Rect.w));
	Rect.y = std::clamp(Rect.y, 0.0f, std::max(0.0f, Hud.m_Height - Rect.h));
	return Rect;
}

void CHudModules::MapPlayerStateHud(const CHud &Hud, const CUIRect &Rect, float Scale)
{
	const float Left = 5.0f - Rect.x / Scale;
	const float Top = 5.0f + PlayerStateHealthAmmoOffset(Hud) - Rect.y / Scale;
	Hud.Graphics()->MapScreen({Left, Top, Hud.m_Width / Scale, Hud.m_Height / Scale});
}

void CHudModules::RenderPlayerStateHudPreview(CHud &Hud)
{
	const float Scale = HudLayout::Get(HudLayout::MODULE_PLAYER_STATE, Hud.m_Width, Hud.m_Height).m_Scale / 100.0f;
	MapPlayerStateHud(Hud, GetPlayerStateHudEditorRect(Hud), Scale);
	const float Alpha = HudLayout::AlphaFactor(HudLayout::MODULE_PLAYER_STATE);
	const float OffsetY = PlayerStateHealthAmmoOffset(Hud);
	Hud.Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
	Hud.Graphics()->QuadsSetRotation(pi * 7 / 4);
	Hud.Graphics()->TextureSet(Hud.GameClient()->m_GameSkin.m_aSpritePickupWeapons[WEAPON_HAMMER]);
	Hud.Graphics()->RenderQuadContainerAsSprite(Hud.m_HudQuadContainerIndex, Hud.m_aWeaponOffset[WEAPON_HAMMER], 14.0f, 17.0f + OffsetY);
	Hud.Graphics()->TextureSet(Hud.GameClient()->m_GameSkin.m_aSpritePickupWeapons[WEAPON_GUN]);
	Hud.Graphics()->RenderQuadContainerAsSprite(Hud.m_HudQuadContainerIndex, Hud.m_aWeaponOffset[WEAPON_GUN], 30.0f, 17.0f + OffsetY);
	Hud.Graphics()->QuadsSetRotation(0.0f);
	Hud.Graphics()->TextureSet(Hud.GameClient()->m_HudSkin.m_SpriteHudAirjump);
	Hud.Graphics()->RenderQuadContainerEx(Hud.m_HudQuadContainerIndex, Hud.m_AirjumpOffset, 2, 0.0f, OffsetY);
	Hud.Graphics()->TextureSet(Hud.GameClient()->m_HudSkin.m_SpriteHudEndlessHook);
	Hud.Graphics()->RenderQuadContainerAsSprite(Hud.m_HudQuadContainerIndex, Hud.m_EndlessHookOffset, 5.0f, 41.0f + OffsetY);
	Hud.Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	Hud.Graphics()->MapScreenToSize(Hud.m_Width, Hud.m_Height);
}

bool CHudModules::MapLivePlayerState(const CHud &Hud)
{
	const float Scale = HudLayout::Get(HudLayout::MODULE_PLAYER_STATE, Hud.m_Width, Hud.m_Height).m_Scale / 100.0f;
	const bool CustomPosition = HudLayout::HasPositionOverride(HudLayout::MODULE_PLAYER_STATE) || Scale != 1.0f;
	if(CustomPosition)
		MapPlayerStateHud(Hud, GetPlayerStateHudEditorRect(Hud), Scale);
	return CustomPosition;
}
