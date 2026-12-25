#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_MUSIC_PLAYER_MODERN_RENDER_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_MUSIC_PLAYER_MODERN_RENDER_H

#include "music_player_modern_layout.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct FT_FaceRec_;

namespace MusicModern
{
	struct SColor
	{
		double r = 0, g = 0, b = 0, a = 1;
		SColor Alpha(double Factor) const { return {r, g, b, a * Unit(Factor)}; }
		bool operator==(const SColor &) const = default;
	};
	SColor Mix(SColor A, SColor B, double T);

	constexpr int SPECTRUM_BARS = 10;
	struct SDisplay
	{
		std::string m_aValue[2], m_aTag[2], m_Title, m_Artist, m_Time, m_Line;
		double m_OrbitAlpha = 1;
		std::array<float, SPECTRUM_BARS> m_aBars{};
		bool m_Playing = false, m_aEnabled[3] = {};
		double m_Track = 0, m_Map = 0, m_Progress = 0, m_LineAlpha = 1, m_TitleOffset = 0, m_MetaShift = 0, m_MetaAlpha = 1;
		double m_aHover[3] = {}, m_aZoom[3] = {1, 1, 1};
		SColor m_Tone;
		int m_Ring = 0;
		bool operator==(const SDisplay &) const = default;
	};

	class CRenderer
	{
		class CImpl;
		std::unique_ptr<CImpl> m_pImpl;

	public:
		using FResolve = unsigned (*)(void *, int, FT_FaceRec_ **);
		CRenderer(void *pContext, FResolve Resolve);
		~CRenderer();
		double Measure(const std::string &Text, double Size, bool Lyrics = false);
		double FieldsWidth(SParams &Params, const SDisplay &Display);
		static constexpr int ICON_SIZE = 128, ICON_COUNT = 11;
		void PaintIcons();
		void Paint(const SLayout &Frame, const SDisplay &Display);
		std::vector<uint32_t> m_vPixels;
		int m_Left = 0, m_Top = 0, m_Width = 0, m_Height = 0;
	};
}
#endif
