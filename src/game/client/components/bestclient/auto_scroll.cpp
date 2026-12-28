/* Copyright © 2026 BestProject Team */
#include "auto_scroll.h"

#include "cursor_palette.h"

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/config.h>

#include <game/client/ui.h>

#include <SDL.h>

#include <algorithm>
#include <cmath>

static float DisplayScale()
{
#if defined(CONF_FAMILY_WINDOWS)
	float Dpi;
	if(SDL_GetDisplayDPI(g_Config.m_GfxScreen, nullptr, &Dpi, nullptr) == 0 && Dpi > 0.0f)
		return Dpi / 96.0f;
#endif
	return 1.0f;
}

void CAutoScroll::RestoreCursor()
{
	if(m_RestoreCursor)
	{
		SDL_ShowCursor(SDL_ENABLE);
		m_RestoreCursor = false;
	}
}

void CAutoScroll::Reset()
{
	RestoreCursor();
	*this = {};
}

bool CAutoScroll::OnInput(const IInput::CEvent &Event)
{
	if(!(Event.m_Flags & IInput::FLAG_PRESS))
		return false;
	m_Requested = false;
	if(!m_pOwner)
		return false;

	m_pOwner = nullptr;
	if(Event.m_Key >= KEY_MOUSE_1 && Event.m_Key <= KEY_MOUSE_3)
	{
		m_BlockedKey = Event.m_Key;
		return true;
	}
	return Event.m_Key == KEY_ESCAPE;
}

void CAutoScroll::Request(const IInput::CEvent &Event)
{
	if(g_Config.m_BcAutoScroll && Event.m_Key == KEY_MOUSE_3 && (Event.m_Flags & IInput::FLAG_PRESS))
		m_Requested = true;
}

bool CAutoScroll::Update(CUi &Ui, const void *pOwner, bool Hovered, bool Horizontal, vec2 Mouse, float ViewSize, float &Delta)
{
	if(m_Visited || !g_Config.m_BcAutoScroll)
		return false;
	if(!m_pOwner && m_Requested && Hovered)
	{
		m_Requested = false;
		m_pOwner = pOwner;
		m_BlockedKey = KEY_MOUSE_3;
		m_Anchor = Mouse;
		m_Scale = DisplayScale();
		m_Horizontal = Horizontal;
		m_Holding = false;
	}
	if(m_pOwner != pOwner || Horizontal != m_Horizontal || !static_cast<IEngineGraphics *>(Ui.Graphics())->WindowActive())
		return false;

	m_Mouse = Mouse;
	const vec2 Offset = (Mouse - m_Anchor) / m_Scale;
	if(Ui.Input()->KeyIsPressed(KEY_MOUSE_3))
		m_Holding |= std::abs(Offset.x) > 15.0f || std::abs(Offset.y) > 15.0f;
	else if(m_Holding)
	{
		m_pOwner = nullptr;
		return false;
	}

	m_Visited = true;
	const float Distance = Horizontal ? Offset.x : Offset.y;
	m_Direction = std::abs(Distance) <= 15.0f ? 0.0f : std::copysign(1.0f, Distance);
	const float Pixels = Horizontal ? Ui.Graphics()->WindowWidth() : Ui.Graphics()->WindowHeight();
	const float Speed = m_Direction == 0.0f ? 0.0f : m_Direction * 0.04f * std::pow(std::abs(Distance), 2.2f);
	Delta = Speed * Ui.Client()->RenderFrameTime() * m_Scale * ViewSize / std::max(1.0f, Pixels);
	return true;
}

void CAutoScroll::FinishFrame(CUi &Ui)
{
	m_Requested = false;
	if(m_BlockedKey && !Ui.Input()->KeyIsPressed(m_BlockedKey))
		m_BlockedKey = 0;
	if(!m_Visited || !g_Config.m_BcAutoScroll)
	{
		m_pOwner = nullptr;
		RestoreCursor();
		return;
	}
	m_Visited = false;
	if(!m_RestoreCursor && !SDL_GetRelativeMouseMode() && SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE)
	{
		SDL_ShowCursor(SDL_DISABLE);
		m_RestoreCursor = true;
	}

	IGraphics *pGraphics = Ui.Graphics();
	const CScreenRect Previous = pGraphics->GetScreen();
	pGraphics->MapScreenToSize(pGraphics->WindowWidth() / m_Scale, pGraphics->WindowHeight() / m_Scale);
	pGraphics->TextureClear();
	pGraphics->QuadsBegin();
	const vec2 Center = m_Anchor / m_Scale;
	const vec2 Axis = m_Horizontal ? vec2(1, 0) : vec2(0, 1);
	const auto &Colors = BestClientCursor::Palette();
	const auto DrawDot = [&](vec2 Pos) {
		pGraphics->SetColor(Colors.m_Outline);
		pGraphics->DrawCircle(Pos.x, Pos.y, 4.5f, 20);
		pGraphics->SetColor(Colors.m_Tip);
		pGraphics->DrawCircle(Pos.x, Pos.y, 2.5f, 16);
	};
	const auto DrawArrow = [&](vec2 Pos, float Direction, float Size) {
		const vec2 Forward = Axis * (Direction * Size);
		const vec2 Side(-Forward.y, Forward.x);
		const IGraphics::CFreeformItem Border(Pos + Forward * 6.0f, Pos - Forward * 6.0f + Side * 8.5f,
			Pos - Forward * 6.0f - Side * 8.5f, Pos - Forward * 3.0f);
		pGraphics->SetColor(Colors.m_Outline);
		pGraphics->QuadsDrawFreeform(&Border, 1);

		const bool Active = Direction == m_Direction;
		const ColorRGBA Base = Active ? Colors.m_ActiveBase : Colors.m_Base;
		const IGraphics::CFreeformItem Fill(Pos + Forward * 3.0f, Pos - Forward * 3.0f + Side * 4.5f,
			Pos - Forward * 3.0f - Side * 4.5f, Pos - Forward * 1.4f);
		pGraphics->SetColor4(Active ? Colors.m_ActiveTip : Colors.m_Tip, Base, Base, Active ? Colors.m_Tip : Colors.m_Middle);
		pGraphics->QuadsDrawFreeform(&Fill, 1);
	};
	DrawDot(Center);
	DrawArrow(Center - Axis * 9.0f, -1.0f, 1.0f);
	DrawArrow(Center + Axis * 9.0f, 1.0f, 1.0f);
	const vec2 Cursor = m_Mouse / m_Scale;
	const float Distance = distance(Cursor, Center);
	if(m_Direction != 0.0f)
	{
		const float Padding = std::max(0.0f, 33.0f - Distance) * 0.5f;
		DrawArrow(Cursor + Axis * (m_Direction * Padding), m_Direction, 1.25f);
	}
	else if(Distance > 15.0f)
		DrawDot(Cursor);
	pGraphics->QuadsEnd();
	pGraphics->MapScreen(Previous);
}
