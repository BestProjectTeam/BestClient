#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_MUSIC_PLAYER_MODERN_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_MUSIC_PLAYER_MODERN_H

#include "music_player_modern_render.h"

#include <engine/graphics.h>

#include <game/client/ui_rect.h>

class CGameClient;
class ITextRender;

namespace MusicModern
{
	struct SMedia
	{
		SDisplay m_Display;
		std::string m_TrackKey, m_ArtKey;
		std::string m_Timer;
		bool m_Valid = false;
		int64_t m_Position = 0, m_Duration = 0;
		double m_MapProgress = -1;
		IGraphics::CTextureHandle m_Texture;
		int m_ArtWidth = 0, m_ArtHeight = 0;
	};

	class CPlayer
	{
		struct SRotation
		{
			int m_Saved = -1;
			double m_Phase = 0;
			bool m_Adjusting = false;
			bool m_Auto = false;
			void Tick(int &Angle, bool Auto, int Speed, int Direction, bool Advance, bool Drag, double Dt);
		};
		struct STween
		{
			double m_From = 0, m_To = 0, m_Start = 0;
			double Tick(double Target, double Now, double Duration, bool Linear = false);
		};
		SRotation m_Orbit, m_Sat;
		STween m_AutoSpace, m_Lyrics, m_Timer, m_TimerWidth, m_Track, m_Map, m_aHover[3], m_aZoom[3];
		CRenderer m_Renderer;
		SMedia m_Media;
		SLayout m_Frame{};
		SDisplay m_Painted;
		std::string m_PreviousTimer;
		SParams m_PaintedParams{};
		IGraphics::CTextureHandle m_Texture;
		int m_TexWidth = 0, m_TexHeight = 0;
		double m_Last = 0, m_Since = 0, m_Phase = 0, m_From = 0, m_Started = 0, m_Duration = 1, m_CloseAt = 0;
		double m_TitleStart = 0, m_Overflow = 0, m_Span = 0, m_ArtAngle = 0, m_Return = 0, m_ReturnStart = 0;
		double m_LineStart = 0;
		double m_MetaStart = 0, m_ArtStart = 0, m_ToneStart = 0, m_LastPaint = 0;
		SColor m_ToneFrom, m_ToneTarget;
		int m_Step = 1, m_MetaDirection = 1, m_Pressed = -1;
		bool m_Open = false, m_Pinned = false, m_Down = false, m_Spin = false;
		void Move(bool Open, double Now);
		void DrawArt(IGraphics *pGraphics, const SLayout &Frame, double Alpha);

	public:
		explicit CPlayer(ITextRender *pText);
		bool m_Rotating = false;
		SPoint m_RotationOrigin;
		int Update(CGameClient *pGame, SMedia Media, bool Interactive);
		void Render(IGraphics *pGraphics, bool Editor, float Alpha);
		SLayout Compact(IGraphics *pGraphics) const;
		const SLayout &Frame() const { return m_Frame; }
		void Release(IGraphics *pGraphics);
		void ResetAngles();
	};
	CUIRect ToHud(IGraphics *pGraphics, SRect Rect);
}
#endif
