#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_ANIMATED_TITLES_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_ANIMATED_TITLES_H

#include <memory>

class CGameClient;
class CUIRect;

class CAnimatedTitles
{
	class CImpl;
	std::unique_ptr<CImpl> m_pImpl;

public:
	struct SLayout
	{
		float m_NameWidth;
		float m_NameY;
		bool m_Inline;
		bool m_Visible;
	};

	CAnimatedTitles();
	~CAnimatedTitles();
	void OnUpdate(CGameClient &Game);
	void OnNewSnapshot(CGameClient &Game);
	void OnStateChange(CGameClient &Game, int NewState);
	void OnShutdown(CGameClient &Game);
	const char *StatusText() const;
	bool HasError() const;
	bool IsDeveloper() const;
	void Preview(CGameClient &Game, const CUIRect &Row) const;
	SLayout Layout(int Slot, float Width, float TextY, float FontSize, float Height) const;
	void Render(CGameClient &Game, int Slot, const SLayout &Layout, const CUIRect &Area, float FontSize, float Alpha, const void *pButtonId) const;
};

#endif
