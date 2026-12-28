#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_AUTO_SCROLL_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_AUTO_SCROLL_H

#include <base/vmath.h>

#include <engine/input.h>

class CUi;

class CAutoScroll
{
	const void *m_pOwner = nullptr;
	vec2 m_Anchor = vec2(0.0f, 0.0f);
	vec2 m_Mouse = vec2(0.0f, 0.0f);
	float m_Scale = 1.0f;
	float m_Direction = 0.0f;
	bool m_Horizontal = false;
	bool m_Holding = false;
	bool m_Visited = false;
	bool m_Requested = false;
	bool m_RestoreCursor = false;
	int m_BlockedKey = 0;

	void RestoreCursor();

public:
	void Reset();
	bool OnInput(const IInput::CEvent &Event);
	void Request(const IInput::CEvent &Event);
	void CancelRequest() { m_Requested = false; }
	bool Wants(const void *pOwner) const { return m_Requested || m_pOwner == pOwner; }
	bool Blocked(int Key) const { return m_BlockedKey == Key; }
	bool HidesCursor() const { return m_RestoreCursor; }
	bool Active() const { return m_Visited; }
	bool Update(CUi &Ui, const void *pOwner, bool Hovered, bool Horizontal, vec2 Mouse, float ViewSize, float &Delta);
	void FinishFrame(CUi &Ui);
};

#endif
