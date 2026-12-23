/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_BC_MENU_BADGES_H
#define GAME_CLIENT_BC_MENU_BADGES_H

#include <base/color.h>

#include <engine/graphics.h>
#include <engine/textrender.h>

#include <game/client/components/bestclient/ui_theme/style.h>
#include <game/client/ui.h>
#include <game/client/ui_rect.h>

namespace BcMenuBadges
{

	struct SBadge
	{
		const char *m_pText;
		float m_FontSize;
		ColorRGBA m_Left;
		ColorRGBA m_Right;
		float m_Rounding;
	};

	inline constexpr SBadge New{
		"NEW", 11.0f,
		ColorRGBA(0.35f, 0.85f, 0.45f, 1.0f), ColorRGBA(0.15f, 0.55f, 0.25f, 1.0f),
		5.0f};
	inline constexpr SBadge EClient{
		"E-Client", 12.0f,
		ColorRGBA(0.95f, 0.80f, 0.20f, 1.0f), ColorRGBA(0.75f, 0.55f, 0.05f, 1.0f),
		5.0f};
	inline constexpr SBadge RClient{
		"R-Client", 12.0f,
		ColorRGBA(0.30f, 0.55f, 0.95f, 1.0f), ColorRGBA(0.15f, 0.35f, 0.75f, 1.0f),
		5.0f};

	inline void DrawAt(IGraphics *pGraphics, CUi *pUi, const CUIRect &Badge, const SBadge &Style)
	{
		if(BestClientUiTheme::IsCustomUiBadge())
		{
			BestClientUiTheme::DrawUiBadge(&Badge, Style.m_Left.a, Style.m_Right.a, Style.m_Rounding, false);
		}
		else
		{
			pGraphics->DrawRect4(
				Badge.x, Badge.y, Badge.w, Badge.h,
				Style.m_Left, Style.m_Right, Style.m_Left, Style.m_Right,
				IGraphics::CORNER_ALL, Style.m_Rounding);
		}
		pUi->DoLabel(&Badge, Style.m_pText, Style.m_FontSize, TEXTALIGN_MC);
	}

	inline void DrawCornerNew(IGraphics *pGraphics, CUi *pUi, ITextRender *pTextRender, const CUIRect &Button, float RightOffset, const char *pLabel)
	{
		const SBadge CornerNew{pLabel, 8.0f, New.m_Left, New.m_Right, 3.0f};
		const float Width = pTextRender->TextWidth(CornerNew.m_FontSize, pLabel) + 8.0f;
		const CUIRect Badge{Button.x + Button.w - Width + RightOffset, Button.y - 4.0f, Width, 11.0f};
		DrawAt(pGraphics, pUi, Badge, CornerNew);
	}

	inline void Draw(IGraphics *pGraphics, CUi *pUi, ITextRender *pTextRender, CUIRect *pRow, const SBadge &Style, float Gap)
	{
		const float BadgeWidth = pTextRender->TextWidth(Style.m_FontSize, Style.m_pText) + 10.0f;
		CUIRect Badge;
		pRow->VSplitRight(BadgeWidth + Gap, pRow, &Badge);
		Badge.VSplitLeft(Gap, nullptr, &Badge);
		Badge.HMargin(2.0f, &Badge);
		DrawAt(pGraphics, pUi, Badge, Style);
	}

	inline void DrawNew(IGraphics *pGraphics, CUi *pUi, ITextRender *pTextRender, CUIRect *pRow, float Gap)
	{
		Draw(pGraphics, pUi, pTextRender, pRow, New, Gap);
	}

	inline void DrawEClient(IGraphics *pGraphics, CUi *pUi, ITextRender *pTextRender, CUIRect *pRow, float Gap)
	{
		Draw(pGraphics, pUi, pTextRender, pRow, EClient, Gap);
	}

	inline void DrawRClient(IGraphics *pGraphics, CUi *pUi, ITextRender *pTextRender, CUIRect *pRow, float Gap)
	{
		Draw(pGraphics, pUi, pTextRender, pRow, RClient, Gap);
	}

} // namespace BcMenuBadges

#endif
