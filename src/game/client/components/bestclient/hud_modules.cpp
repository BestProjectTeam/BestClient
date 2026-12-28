/* Copyright © 2026 BestProject Team */
#include "hud_modules.h"

#include "hud_extras.h"

#include <base/time.h>

#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/bestclient/bestclient.h>
#include <game/client/components/hud.h>
#include <game/client/components/hud_layout.h>
#include <game/client/gameclient.h>

#include <algorithm>

namespace
{
	constexpr float WATERMARK_HEIGHT = 9.6f;
	constexpr float WATERMARK_FONT_SIZE = 4.2f;
	constexpr float WATERMARK_ICON_SIZE = 4.6f;
	constexpr float WATERMARK_ICON_WIDTH = 6.0f;
	constexpr float WATERMARK_ICON_GAP = 1.0f;
	constexpr float WATERMARK_PADDING = 1.7f;
	constexpr float WATERMARK_LOGO_PADDING = 1.35f;
	constexpr float WATERMARK_GAP = 1.8f;
	constexpr const char *WATERMARK_PING_ICON = "\uF012";
	constexpr const char *WATERMARK_FPS_ICON = "\uF201";
	constexpr const char *WATERMARK_TIME_ICON = "\uF017";
	constexpr int WATERMARK_PREVIEW_FPS = 1636;

	struct SWatermarkContent
	{
		const char *m_pName = "";
		char m_aPing[16]{};
		char m_aFps[16]{};
		const char *m_pFpsWidthText = "";
		char m_aTime[16]{};
	};

	struct SWatermarkLayout
	{
		CUIRect m_Rect;
		float m_Scale;
		float m_NameWidth;
		float m_PingWidth;
		float m_FpsWidth;
		float m_TimeWidth;
		bool m_HasFields;
	};

	const char *WatermarkName(const CGameClient &GameClient)
	{
		const int LocalId = GameClient.m_Snap.m_LocalClientId;
		if(LocalId >= 0 && LocalId < MAX_CLIENTS && GameClient.m_aClients[LocalId].m_aName[0])
			return GameClient.m_aClients[LocalId].m_aName;
		if(GameClient.Client()->State() == IClient::STATE_DEMOPLAYBACK)
			return "BestClient";
		if(g_Config.m_ClDummy && g_Config.m_ClDummyName[0])
			return g_Config.m_ClDummyName;
		return g_Config.m_PlayerName[0] ? g_Config.m_PlayerName : "BestClient";
	}

	SWatermarkContent WatermarkContent(const CGameClient &GameClient, int Fps)
	{
		SWatermarkContent Content;
		if(g_Config.m_BcWatermarkShowName)
			Content.m_pName = WatermarkName(GameClient);
		if(g_Config.m_BcWatermarkShowPing)
		{
			const int LocalId = GameClient.m_Snap.m_LocalClientId;
			const auto *pInfo = GameClient.Client()->State() == IClient::STATE_ONLINE && LocalId >= 0 && LocalId < MAX_CLIENTS ? GameClient.m_Snap.m_apPlayerInfos[LocalId] : nullptr;
			if(pInfo)
				str_format(Content.m_aPing, sizeof(Content.m_aPing), "%dms", std::clamp(pInfo->m_Latency, 0, 999));
			else
				str_copy(Content.m_aPing, "-- ms");
		}
		if(g_Config.m_BcWatermarkShowFps)
		{
			Content.m_pFpsWidthText = Fps >= 10000 ? "00000 fps" : "0000 fps";
			if(Fps >= 0)
				str_format(Content.m_aFps, sizeof(Content.m_aFps), "%d fps", Fps);
			else
				str_copy(Content.m_aFps, "-- fps");
		}
		if(g_Config.m_BcWatermarkShowTime)
			str_timestamp_format(Content.m_aTime, sizeof(Content.m_aTime), "%H:%M");
		return Content;
	}

	float WatermarkAnchorOffset(float X, float HudWidth, float BlockWidth)
	{
		if(X < HudWidth / 3.0f)
			return 0.0f;
		if(X > HudWidth * 2.0f / 3.0f)
			return BlockWidth;
		return BlockWidth * 0.5f;
	}

	SWatermarkLayout WatermarkLayout(ITextRender *pTextRender, const SWatermarkContent &Content, float Width, float Height)
	{
		const auto Layout = HudLayout::Get(HudLayout::MODULE_WATERMARK, Width, Height);
		const float RequestedScale = Layout.m_Scale / 100.0f;
		const auto TextWidth = [&](const char *pText) {
			return pText[0] ? pTextRender->TextWidth(WATERMARK_FONT_SIZE * RequestedScale, pText) / RequestedScale : 0.0f;
		};
		const float NameWidth = std::min(TextWidth(Content.m_pName), 49.0f);
		const float PingWidth = TextWidth(Content.m_aPing);
		const float FpsWidth = TextWidth(Content.m_pFpsWidthText);
		const float TimeWidth = TextWidth(Content.m_aTime);
		const int Fields = (Content.m_pName[0] != '\0') + (Content.m_aPing[0] != '\0') + (Content.m_aFps[0] != '\0') + (Content.m_aTime[0] != '\0');
		const float FieldsWidth = Fields * (WATERMARK_GAP + WATERMARK_ICON_WIDTH + WATERMARK_ICON_GAP) + NameWidth + PingWidth + FpsWidth + TimeWidth;
		const float BaseWidth = WATERMARK_HEIGHT + (Fields > 0 ? 2.0f * WATERMARK_PADDING + FieldsWidth : 0.0f);
		const float Scale = std::min(RequestedScale, std::max(0.0f, Width - 8.0f) / BaseWidth);
		CUIRect Rect{Layout.m_X, Layout.m_Y, BaseWidth * Scale, WATERMARK_HEIGHT * Scale};
		const bool HasPosition = HudLayout::HasPositionOverride(HudLayout::MODULE_WATERMARK);
		if(!HasPosition)
			Rect.x = Width - Rect.w - 4.0f;
		else if(Layout.m_Mode == HudLayout::POSITION_MODE_WATERMARK_ANCHOR)
			Rect.x -= WatermarkAnchorOffset(Layout.m_X, Width, Rect.w);
		Rect.x = std::clamp(Rect.x, 0.0f, std::max(0.0f, Width - Rect.w));
		Rect.y = std::clamp(Rect.y, 0.0f, std::max(0.0f, Height - Rect.h));
		return {Rect, Scale, NameWidth * Scale, PingWidth * Scale, FpsWidth * Scale, TimeWidth * Scale, Fields > 0};
	}

	void DrawWatermarkIcon(ITextRender *pTextRender, const char *pIcon, vec2 Center, float Height, ColorRGBA Color)
	{
		const unsigned PreviousFlags = pTextRender->GetRenderFlags();
		pTextRender->SetRenderFlags(PreviousFlags | TEXT_RENDER_FLAG_NO_X_BEARING | TEXT_RENDER_FLAG_NO_Y_BEARING | TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
		pTextRender->SetFontPreset(EFontPreset::ICON_FONT);
		float IconHeight = 0.0f;
		float LineHeight = 0.0f;
		STextSizeProperties Metrics;
		Metrics.m_pHeight = &LineHeight;
		Metrics.m_pMaxCharacterHeightInLine = &IconHeight;
		float FontSize = Height;
		float Width = pTextRender->TextWidth(FontSize, pIcon, -1, -1.0f, 0, Metrics);
		if(IconHeight > 0.0f)
		{
			FontSize *= Height / IconHeight;
			Width = pTextRender->TextWidth(FontSize, pIcon, -1, -1.0f, 0, Metrics);
		}
		pTextRender->TextColor(Color);
		pTextRender->Text(Center.x - Width * 0.5f, Center.y + IconHeight * 0.5f - LineHeight, FontSize, pIcon, -1.0f);
		pTextRender->SetRenderFlags(PreviousFlags);
		pTextRender->SetFontPreset(EFontPreset::DEFAULT_FONT);
	}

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
		return !CHudModules::WatermarkReplacesCounter(true) && (g_Config.m_ClShowfps || g_Config.m_BcWatermark) && HudLayout::IsEnabled(HudLayout::MODULE_FPS);
	}
}

bool CHudModules::WatermarkReplacesCounter(bool Fps)
{
	return g_Config.m_BcWatermark && (Fps ? g_Config.m_BcWatermarkShowFps : g_Config.m_BcWatermarkShowPing);
}

bool CHudModules::ShowPing(const CHud &Hud)
{
	return !WatermarkReplacesCounter(false) && (g_Config.m_ClShowpred || g_Config.m_BcWatermark) && HudLayout::IsEnabled(HudLayout::MODULE_PING) && Hud.Client()->State() != IClient::STATE_DEMOPLAYBACK;
}

CUIRect CHudModules::GetWatermarkRect(const CHud &Hud)
{
	const auto Content = WatermarkContent(*Hud.GameClient(), WATERMARK_PREVIEW_FPS);
	return WatermarkLayout(Hud.TextRender(), Content, Hud.m_Width, Hud.m_Height).m_Rect;
}

void CHudModules::SetWatermarkPosition(const CUIRect &Rect, float HudWidth)
{
	const float AnchorX = Rect.x + WatermarkAnchorOffset(Rect.x + Rect.w * 0.5f, HudWidth, Rect.w);
	HudLayout::SetPosition(HudLayout::MODULE_WATERMARK, AnchorX * HudLayout::CANVAS_WIDTH / std::max(HudWidth, 1.0f), Rect.y, HudLayout::POSITION_MODE_WATERMARK_ANCHOR);
}

void CHudModules::RenderWatermark(CHud &Hud, bool Preview)
{
	const float Alpha = HudLayout::AlphaFactor(HudLayout::MODULE_WATERMARK);
	if(Alpha <= 0.0f)
		return;

	int Fps = Preview ? WATERMARK_PREVIEW_FPS : -1;
	if(!Preview && g_Config.m_BcWatermarkShowFps)
	{
#if defined(CONF_VIDEORECORDER)
		if(!IVideo::Current())
#endif
		{
			const float FrameTimeAverage = Hud.Client()->FrameTimeAverage();
			if(FrameTimeAverage > 0.0f)
				Fps = std::clamp(Hud.GameClient()->m_BestClient.HudFramesPerSecond(std::max(FrameTimeAverage, 0.00001f)), 0, 99999);
		}
	}

	const auto Content = WatermarkContent(*Hud.GameClient(), Fps);
	const SWatermarkLayout Layout = WatermarkLayout(Hud.TextRender(), Content, Hud.m_Width, Hud.m_Height);
	const CUIRect &Rect = Layout.m_Rect;
	if(Rect.w <= 0.0f)
		return;
	if(!Preview)
		Hud.m_WatermarkRect = Rect;

	const float Scale = Layout.m_Scale;
	const float Gap = WATERMARK_GAP * Scale;
	const float Padding = WATERMARK_PADDING * Scale;
	IGraphics *pGraphics = Hud.Graphics();
	CUIRect LogoTile, Panel;
	Rect.VSplitLeft(Rect.h, &LogoTile, &Panel);
	Panel.VSplitLeft(Gap, nullptr, &Panel);
	const auto DrawPanel = [&](const CUIRect &PanelRect) {
		const int Corners = HudLayout::BackgroundCorners(IGraphics::CORNER_ALL, PanelRect.x, PanelRect.y, PanelRect.w, PanelRect.h, Hud.m_Width, Hud.m_Height);
		pGraphics->DrawRect(PanelRect.x, PanelRect.y, PanelRect.w, PanelRect.h, HudExtras::PANEL_COLOR.WithMultipliedAlpha(Alpha), Corners, PanelRect.h * 0.24f);
	};
	DrawPanel(LogoTile);
	CUIRect LogoRect;
	LogoTile.Margin(WATERMARK_LOGO_PADDING * Scale, &LogoRect);
	BestClientRenderIndicatorIcon(pGraphics, LogoRect, false, false, false, ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
	pGraphics->TextureClear();
	if(!Layout.m_HasFields)
		return;
	DrawPanel(Panel);

	ITextRender *pTextRender = Hud.TextRender();
	pTextRender->TextOutlineColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f));
	const float IconSize = WATERMARK_ICON_SIZE * Scale;
	const float IconWidth = WATERMARK_ICON_WIDTH * Scale;
	const float IconGap = WATERMARK_ICON_GAP * Scale;
	const float FontSize = WATERMARK_FONT_SIZE * Scale;
	STextSizeProperties TextMetrics;
	float TextHeight = 0.0f;
	float DigitHeight = 0.0f;
	TextMetrics.m_pHeight = &TextHeight;
	TextMetrics.m_pMaxCharacterHeightInLine = &DigitHeight;
	pTextRender->TextWidth(FontSize, "0123456789", -1, -1.0f, 0, TextMetrics);
	const float TextY = CUi::CalcAlignedCursorPos(&Rect, vec2(0.0f, TextHeight), TEXTALIGN_ML, &DigitHeight).y;
	const ColorRGBA IconColor(0.90f, 0.92f, 0.96f, 0.88f * Alpha);
	const float IconCenterY = Panel.y + Panel.h * 0.5f;
	float X = Panel.x + Padding;
	const auto RenderValue = [&](float TextX, const char *pText, float MaxWidth = -1.0f) {
		pTextRender->SetFontPreset(EFontPreset::DEFAULT_FONT);
		pTextRender->TextColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
		CTextCursor Cursor;
		Cursor.SetPosition(vec2(TextX, TextY));
		Cursor.m_FontSize = FontSize;
		if(MaxWidth >= 0.0f)
		{
			Cursor.m_Flags |= TEXTFLAG_ELLIPSIS_AT_END;
			Cursor.m_LineWidth = MaxWidth + 0.25f * Scale;
			Cursor.m_MaxLines = 1;
		}
		pTextRender->TextEx(&Cursor, pText);
	};
	const auto RenderField = [&](const char *pIcon, const char *pText, float TextWidth, bool Ellipsis = false, ETextAlignment Align = TEXTALIGN_ML) {
		DrawWatermarkIcon(pTextRender, pIcon, vec2(X + IconWidth * 0.5f, IconCenterY), IconSize, IconColor);
		X += IconWidth + IconGap;
		const float TextX = Align == TEXTALIGN_MR ? X + TextWidth - pTextRender->TextWidth(FontSize, pText) : X;
		RenderValue(TextX, pText, Ellipsis ? TextWidth : -1.0f);
		X += TextWidth + Gap;
	};
	if(Content.m_pName[0])
		RenderField(FontIcon::USER, Content.m_pName, Layout.m_NameWidth, true);
	if(Content.m_aPing[0])
		RenderField(WATERMARK_PING_ICON, Content.m_aPing, Layout.m_PingWidth);
	if(Content.m_aFps[0])
		RenderField(WATERMARK_FPS_ICON, Content.m_aFps, Layout.m_FpsWidth, false, TEXTALIGN_MR);
	if(Content.m_aTime[0])
		RenderField(WATERMARK_TIME_ICON, Content.m_aTime, Layout.m_TimeWidth);
	pTextRender->TextColor(pTextRender->DefaultTextColor());
	pTextRender->TextOutlineColor(pTextRender->DefaultTextOutlineColor());
}

float CHudModules::WatermarkKillfeedStartY(const CHud &Hud, float BaseY, float RowHeight)
{
	constexpr float HudToKillfeed = 6.0f;
	const auto MoveBelow = [&](const CUIRect &Rect) {
		if(Rect.w > 0.0f && Rect.x + Rect.w >= Hud.m_Width * 0.5f && Rect.y * HudToKillfeed < BaseY + RowHeight)
			BaseY = std::max(BaseY, (Rect.y + Rect.h + 2.0f) * HudToKillfeed);
	};
	if(!Hud.m_CountersRendered)
		return BaseY;
	MoveBelow(Hud.m_WatermarkRect);
	if(ShowFps() && HudLayout::Alpha(HudLayout::MODULE_FPS) > 0)
		MoveBelow(GetCounterHudEditorRect(Hud, true));
	if(ShowPing(Hud) && HudLayout::Alpha(HudLayout::MODULE_PING) > 0)
		MoveBelow(GetCounterHudEditorRect(Hud, false));
	return BaseY;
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
		const bool EditorActive = Hud.GameClient()->m_HudEditor.IsActive();
		if(!Fps)
		{
			const bool FpsVisible = EditorActive ? !WatermarkReplacesCounter(true) : ShowFps();
			if(!FpsVisible)
				Rect.y = 5.0f;
			else if(!HudLayout::HasPositionOverride(HudLayout::MODULE_FPS))
			{
				const CUIRect FpsRect = GetCounterHudEditorRect(Hud, true);
				Rect.y = std::max(Rect.y, FpsRect.y + FpsRect.h + 3.0f);
			}
		}
		if(g_Config.m_BcWatermark)
		{
			const CUIRect Watermark = EditorActive ? GetWatermarkRect(Hud) : Hud.m_WatermarkRect;
			if(Watermark.w > 0.0f && Rect.x < Watermark.x + Watermark.w && Rect.x + Rect.w > Watermark.x &&
				Rect.y < Watermark.y + Watermark.h && Rect.y + Rect.h > Watermark.y)
				Rect.y = Watermark.y + Watermark.h + 2.0f;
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

	if(g_Config.m_BcWatermark)
	{
		Hud.m_CountersRendered = true;
		RenderWatermark(Hud, false);
	}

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

	if(ShowPing(Hud))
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
