/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_HUD_MODULES_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_HUD_MODULES_H

class CHud;
class CUIRect;

class CHudModules
{
	static void MapPlayerStateHud(const CHud &Hud, const CUIRect &Rect, float Scale);
	static bool ShowPing(const CHud &Hud);

public:
	static CUIRect GetCounterHudEditorRect(const CHud &Hud, bool Fps);
	static CUIRect GetWatermarkRect(const CHud &Hud);
	static void SetWatermarkPosition(const CUIRect &Rect, float HudWidth);
	static bool WatermarkReplacesCounter(bool Fps);
	static CUIRect GetPlayerStateHudEditorRect(const CHud &Hud);
	static float PlayerStateHealthAmmoOffset(const CHud &Hud);
	static bool MapLivePlayerState(const CHud &Hud);
	static void RenderCounters(CHud &Hud);
	static void RenderCounterHudPreview(CHud &Hud, bool Fps);
	static void RenderWatermark(CHud &Hud, bool Preview);
	static float WatermarkKillfeedStartY(const CHud &Hud, float BaseY, float RowHeight);
	static void RenderPlayerStateHudPreview(CHud &Hud);
};

#endif
