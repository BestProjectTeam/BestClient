#include "music_player_modern_render.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_STROKER_H

#include <cstring>
#include <type_traits>
#include <unordered_map>

namespace MusicModern
{
	constexpr SColor WHITE = {255, 255, 255, .98}, PANEL = {0, 0, 0, .4};
	SColor Mix(SColor A, SColor B, double T)
	{
		return {Blend(A.r, B.r, T), Blend(A.g, B.g, T), Blend(A.b, B.b, T), Blend(A.a, B.a, T)};
	}

	namespace
	{
		using TOutlineTag = std::remove_pointer_t<decltype(FT_Outline::tags)>;
		using TOutlineIndex = std::remove_pointer_t<decltype(FT_Outline::contours)>;

		struct SPath
		{
			std::vector<FT_Vector> m_vPoints;
			std::vector<TOutlineTag> m_vTags;
			std::vector<TOutlineIndex> m_vEnds;
			void Clear()
			{
				m_vPoints.clear();
				m_vTags.clear();
				m_vEnds.clear();
			}
			FT_Outline Outline()
			{
				return {static_cast<decltype(FT_Outline::n_contours)>(m_vEnds.size()),
					static_cast<decltype(FT_Outline::n_points)>(m_vPoints.size()),
					m_vPoints.data(), m_vTags.data(), m_vEnds.data(), 0};
			}
		};
		struct SGlyph
		{
			SPath m_Path;
			SPath m_Outline;
			long m_Radius = -1;
			double m_Advance = 0, m_Em = 1;
		};
		struct SLetter
		{
			SGlyph *m_pGlyph;
			double m_X, m_Width;
		};
		struct SRun
		{
			std::vector<SLetter> m_vLetters;
			double m_Width = 0;
		};
		struct STransform
		{
			SPoint m_Origin;
			double m_X = 1, m_Y = 1, m_Angle = 0;
			SPoint Apply(SPoint P) const
			{
				SPoint Q{P.x * m_X, P.y * m_Y};
				return m_Origin + (m_Angle ? Q.Rotate(m_Angle) : Q);
			}
		};
	}

	class CRenderer::CImpl
	{
		CRenderer &m_Image;
		void *m_pContext;
		FResolve m_Resolve;
		FT_Library m_Lib = nullptr;
		FT_Stroker m_Stroker = nullptr;
		std::unordered_map<int, SGlyph> m_Glyphs;
		std::unordered_map<std::string, SRun> m_Runs;
		SPath m_Path, m_Stroke, m_TextOutline;
		std::vector<uint32_t> m_vBackground;
		SDisplay m_Background;
		SParams m_BackgroundParams{};
		STransform m_Tr{};
		SColor m_Color{};
		double m_S = 1;
		int m_Begin = 0, m_ClipLeft = 0, m_ClipRight = 0;
		SPoint m_Shift;
		double m_GradientStart = 0, m_GradientScale = 0;
		FT_Face m_Face = nullptr;
		double m_Baseline = 0;

		static void Spans(int Y, int Count, const FT_Span *pSpans, void *pUser)
		{
			auto &Self = *static_cast<CImpl *>(pUser);
			auto &Img = Self.m_Image;
			if(Y < 0 || Y >= Img.m_Height)
				return;
			auto *pRow = Img.m_vPixels.data() + Y * Img.m_Width;
			const auto &C = Self.m_Color;
			const unsigned Red = (unsigned)C.r, Green = (unsigned)C.g, Blue = (unsigned)C.b;
			for(int j = 0; j < Count; j++)
			{
				auto &Span = pSpans[j];
				const int L = std::max<int>(Self.m_ClipLeft, Span.x), R = std::min<int>(Self.m_ClipRight, Span.x + Span.len);
				const unsigned Alpha = (unsigned)(C.a * Span.coverage + .5);
				if(L >= R || !Alpha)
					continue;
				unsigned Pixel = Red | (Green << 8) | (Blue << 16) | (Alpha << 24);
				if(Self.m_Base || (Alpha == 255 && !Self.m_GradientScale))
				{
					std::fill(pRow + L, pRow + R, Pixel);
					continue;
				}
				for(int i = L; i < R; i++)
				{
					unsigned A = Alpha;
					if(Self.m_GradientScale)
					{
						const double T = Unit((i + .5 - Self.m_GradientStart) * Self.m_GradientScale);
						A = (unsigned)(Alpha * (T < .55 ? .72 * T / .55 : .72 + .28 * (T - .55) / .45));
						Pixel = (Pixel & 0xffffff) | (A << 24);
					}
					const unsigned Prev = pRow[i];
					if(!Prev)
					{
						pRow[i] = Pixel;
						continue;
					}
					unsigned Back = ((Prev >> 24) * (255 - A) + 127) / 255, Sum = Back + A;
					pRow[i] = ((Red * A + (Prev & 255) * Back) / Sum) | (((Green * A + ((Prev >> 8) & 255) * Back) / Sum) << 8) | (((Blue * A + ((Prev >> 16) & 255) * Back) / Sum) << 16) | (Sum << 24);
				}
			}
		}
		bool m_Base = false;
		void PaintPath(SPath &Path, SColor Color)
		{
			if(Path.m_vEnds.empty() || Color.a <= 0 || !m_Lib)
				return;
			m_Color = Color;
			FT_Raster_Params Params{};
			Params.flags = FT_RASTER_FLAG_AA | FT_RASTER_FLAG_DIRECT | FT_RASTER_FLAG_CLIP;
			Params.gray_spans = Spans;
			Params.clip_box = {0, 0, m_Image.m_Width, m_Image.m_Height};
			Params.user = this;
			auto Outline = Path.Outline();
			FT_Outline_Render(m_Lib, &Outline, &Params);
		}
		void Expand(SPath &Input, SPath &Output, FT_Fixed Radius, bool Open)
		{
			Output.Clear();
			if(!m_Stroker || Input.m_vEnds.empty() || Radius <= 0)
				return;
			auto Outline = Input.Outline();
			FT_Stroker_Set(m_Stroker, Radius, FT_STROKER_LINECAP_ROUND, FT_STROKER_LINEJOIN_ROUND, 0);
			if(FT_Stroker_ParseOutline(m_Stroker, &Outline, Open))
				return;
			FT_UInt Points = 0, Ends = 0;
			if(FT_Stroker_GetCounts(m_Stroker, &Points, &Ends) || Points > 32767 || !Points)
				return;
			Output.m_vPoints.resize(Points);
			Output.m_vTags.resize(Points);
			Output.m_vEnds.resize(Ends);
			auto Result = Output.Outline();
			Result.n_points = Result.n_contours = 0;
			FT_Stroker_Export(m_Stroker, &Result);
			Output.m_vPoints.resize(Result.n_points);
			Output.m_vTags.resize(Result.n_points);
			Output.m_vEnds.resize(Result.n_contours);
		}
		void Stroke(SColor Color, double Thickness, bool Open = true)
		{
			if(Color.a <= 0)
				return;
			Expand(m_Path, m_Stroke, (FT_Fixed)std::lround(Thickness * m_S * 32), Open);
			PaintPath(m_Stroke, Color);
		}
		void Add(SPoint P, TOutlineTag Tag = FT_CURVE_TAG_ON)
		{
			P = m_Tr.Apply(P) * m_S + m_Shift;
			m_Path.m_vPoints.push_back({std::lround((P.x - m_Image.m_Left) * 64), std::lround((P.y - m_Image.m_Top) * 64)});
			m_Path.m_vTags.push_back(Tag);
		}
		void Quad(SPoint C, SPoint End)
		{
			Add(C, FT_CURVE_TAG_CONIC);
			Add(End);
		}
		void Cubic(SPoint A, SPoint B, SPoint End)
		{
			Add(A, FT_CURVE_TAG_CUBIC);
			Add(B, FT_CURVE_TAG_CUBIC);
			Add(End);
		}
		void End(bool Reverse = false)
		{
			if(Reverse)
			{
				std::reverse(m_Path.m_vPoints.begin() + m_Begin, m_Path.m_vPoints.end());
				std::reverse(m_Path.m_vTags.begin() + m_Begin, m_Path.m_vTags.end());
			}
			m_Path.m_vEnds.push_back(static_cast<TOutlineIndex>(m_Path.m_vPoints.size() - 1));
			m_Begin = (int)m_Path.m_vPoints.size();
		}
		void Start()
		{
			m_Path.Clear();
			m_Begin = 0;
			m_Tr = {};
		}
		void Arc(SPoint Center, double R, double A, double Sweep, bool Move = true)
		{
			const int N = std::max(1, (int)ceil(std::abs(Sweep) / (PI * .5)));
			const double D = Sweep / N, K = 4. / 3 * tan(D / 4);
			auto Pt = [&](double Angle, double S) { return Center + SPoint{R, R * S}.Rotate(Angle); };
			if(Move)
				Add(Pt(A, 0));
			for(int i = 0; i < N; i++, A += D)
				Cubic(Pt(A, K), Pt(A + D, -K), Pt(A + D, 0));
		}
		void Disc(SPoint C, double R, SColor Color)
		{
			Start();
			Arc(C, R, 0, 2 * PI);
			End();
			PaintPath(m_Path, Color);
		}
		void Ring(SPoint C, double R, double A, double Sweep, double W, SColor Color)
		{
			if(std::abs(Sweep) < .000001)
				return;
			Start();
			Arc(C, R, A, Sweep);
			End();
			Stroke(Color, W, std::abs(Sweep) < 2 * PI - .00001);
		}

		void SpectrumSide(const SLayout &F, int i)
		{
			const double H = F.m_H, Radius = F.m_B + 3.5;
			const double Y = std::min(H * .98, Radius * .84);
			const double X = sqrt(Radius * Radius - Y * Y);
			const double E = std::max(F.m_aLength[i] - F.m_Meter - 5, Radius + 6);
			const double Corner = std::min(H * .55, (E - Radius) * .45);
			m_Tr.m_X = i ? 1 : -1;
			Add({X, -Y});
			Quad({X + 1.6, -H}, {X + 6, -H});
			Add({E - Corner, -H});
			Quad({E, -H}, {E, -H + Corner});
			Add({E, H - Corner});
			Quad({E, H}, {E - Corner, H});
			Add({X + 6, H});
			Quad({X + 1.6, H}, {X, Y});
			const double Angle = asin(Y / Radius);
			Arc({}, Radius, Angle, -2 * Angle, false);
			End(!i);
		}

		void SpectrumBars(const SLayout &F, const SDisplay &D)
		{
			const double Step = F.m_Meter / SPECTRUM_BARS;
			for(int i = 0; i < 2; i++)
			{
				for(int j = 0; j < SPECTRUM_BARS; j++)
				{
					const double Level = Unit(D.m_aBars[j]);
					const double X = (i ? 1 : -1) * (F.m_aLength[i] - F.m_Meter + 1 + j * Step);
					const double Y = F.m_BarHeight * Level;
					Start();
					Add({X, -Y});
					Add({X, Y});
					End();
					if(Level > 0)
						Stroke(D.m_Tone.Alpha(1 - .063 * j), Step * .63);
					else
						Disc({X, 0}, Step * .315, D.m_Tone.Alpha(1 - .063 * j));
				}
			}
		}

		struct SCometWing
		{
			STransform m_Frame;
			double m_End;
		};

		static SCometWing CometWing(const SLayout &F, bool Second)
		{
			const double Dir = F.m_Params.m_TailRight ? 1 : -1;
			if(Second)
				return {{F.m_Disc, -Dir * F.m_SecondWing, F.m_SecondWing}, F.m_aSide[0]};
			return {{F.m_Disc, Dir, 1}, F.m_Row * .5 - Dir * F.m_Disc.x};
		}

		void CometBody(const SLayout &F, bool Second)
		{
			const auto [Frame, E] = CometWing(F, Second);
			const double B = F.m_B, H = F.m_H + 1, Tail = F.m_Tail, X = E - Tail, N = std::min(B + 21, X - 3);
			m_Tr = Frame;
			Add({0, -B});
			Cubic({B * .7, -B}, {B * .73, -H}, {N, -H});
			Add({X, -H});
			Quad({X + Tail * .46, -H}, {E - 2, -H - 9});
			Quad({E + 1, -H - 10}, {E - 1, -H - 7});
			Quad({E - Tail * .27, -H * .38}, {X + Tail * .45, -H * .19});
			Quad({E - Tail * .25, -H * .1}, {E - 5, -H * .24});
			Quad({E - 3, -H * .25}, {E - 5, -H * .13});
			Quad({E - Tail * .46, H}, {X - 2, H});
			Add({N, H});
			Cubic({B * .72, H}, {B * .63, B}, {0, B});
			End(Frame.m_X < 0);
		}

		void Glint(SPoint Center, double X, double Y, SColor Color)
		{
			Start();
			m_Tr = {Center, X, Y};
			Add({0, -1});
			Cubic({.115, -.3}, {.235, -.16}, {.87, 0});
			Cubic({.235, .16}, {.115, .3}, {0, 1});
			Cubic({-.115, .3}, {-.235, .16}, {-.87, 0});
			Cubic({-.235, -.16}, {-.115, -.3}, {0, -1});
			End();
			PaintPath(m_Path, Color);
		}

		void CometLights(const SLayout &F, SColor Tone, bool Second)
		{
			const auto [Frame, E] = CometWing(F, Second);
			const double B = F.m_B, H = F.m_H + 1, Tail = F.m_Tail, X = E - Tail;
			const double Scale = Frame.m_Y;
			const double Dir = Frame.m_X > 0 ? 1 : -1;
			Tone = Tone.Alpha(Scale);
			auto Streak = [&](double From, double Y, double To, SPoint Control, SPoint Tip, double Weight) {
				Start();
				m_Tr = Frame;
				Add({From, Y});
				if(To > From)
					Add({To, Y});
				Quad(Control, Tip);
				End();
				m_GradientStart = Frame.Apply({From, 0}).x * m_S + m_Shift.x - m_Image.m_Left;
				m_GradientScale = Dir / ((Tip.x - From) * m_S * Scale);
				Stroke(Tone, Weight * Scale);
				m_GradientScale = 0;
			};
			Streak(std::max(B * .52, X - 52), -H + 2, X, {X + Tail * .46, -H + 2}, {E - 7, -H - 5}, 1.7);
			Streak(X - 16, -H - 3, X - 16, {X + Tail * .39, -H - 3}, {E - 23, -H - 9}, 1.2);
			Streak(std::max(B * .55, X - 58), H - 2, X - 2, {X + Tail * .28, H - 2}, {X + Tail * .5, H * .54}, 1.4);
			const double Sx = Tail * Scale / 66, Sy = H * Scale / 20;
			const STransform Stars{Frame.Apply({E, 0}), Dir * Sx, Sy};
			Glint(Stars.Apply({-27, 1}), 7.2 * Sx, 7.2 * Sy, Mix(Tone, WHITE.Alpha(Scale), .4));
			Glint(Stars.Apply({-6, -6}), 3.6 * Sx, 3.6 * Sy, Tone);
			Disc(Stars.Apply({-17, 7}), 1.25 * Sx, Tone);
			Disc(Stars.Apply({-2, -21}), Sx, Tone.Alpha(.72));
			if(Second)
				return;
			if(F.m_Gap)
				Glint(Frame.Apply({F.m_Origin + F.m_Params.m_StatWidth + F.m_Gap / 2, 0}), 4.5, 4.5, Tone.Alpha(1 - Ease((F.m_Params.m_Phase - .03) / .23)));
			const double Divider = F.m_Origin + (Dir > 0 ? F.m_Slot : F.m_Info) + 12;
			Start();
			m_Tr = Frame;
			Add({Divider, -12});
			Add({Divider, 12});
			End();
			Stroke(Tone.Alpha(F.m_Detail * .42), 1);
		}

		void Body(const SLayout &F)
		{
			const auto &V = F.m_Params;
			const bool Detached = V.m_Shape == ORBIT || V.m_Shape == SATELLITES;
			const double B = F.m_B, H = F.m_H;
			Start();
			Arc(F.m_Disc, B, 0, 2 * PI);
			End();
			if(V.m_Shape == COMET)
			{
				CometBody(F, false);
				if(F.m_SecondWing > 0)
					CometBody(F, true);
			}
			else if(V.m_Shape == SPECTRUM)
			{
				for(int i = 0; i < 2; i++)
					if(F.m_aReveal[i] == 1)
						SpectrumSide(F, i);
			}
			else
				for(int i = 0; i < 2; i++)
				{
					if(!F.m_aReveal[i])
						continue;
					m_Tr.m_X = (i ? 1 : -1) * F.m_aReveal[i];
					const double L = std::max(F.m_aLength[i], B + 1), Flare = std::min(B * 2.15, L - H);
					const double Off = V.m_Shape == ORBIT ? (i ? 6 : -6) * F.m_Spread : 0;
					if(V.m_Shape == SATELLITES)
					{
						const double X = B + 8 + H;
						Arc({std::max(L - H, X), 0}, H, -PI / 2, PI);
						Arc({X, 0}, H, PI / 2, PI);
					}
					else
					{
						Add({0, -B});
						Cubic({B * .75, -B}, {Flare * .56, Off - H}, {Flare, Off - H});
						if(V.m_Shape == WINGS)
						{
							const double Lift = B * (.38 - .24 * F.m_Spread), Tip = L - 20;
							Add({L - 5, -H - Lift});
							Quad({L + 3, -H - Lift - 1}, {L - 1, -H - Lift + 6});
							Add({Tip + 4, H - 5});
							Quad({Tip + 1, H}, {Tip - 4, H});
						}
						else
							Arc({L - H, Off}, H, -PI / 2, PI);
						Add({Flare, Off + H});
						Cubic({Flare * .56, Off + H}, {B * .75, B}, {0, B});
					}
					End(!i);
				}
			m_Tr = {};
			if(!Detached)
			{
				if(F.m_Params.m_Lower > 0)
				{
					const auto &C = F.m_LowerArc;
					m_Tr = {{C.m_X, C.m_Offset}};
					Arc({C.m_Span, 0}, C.m_Padding, -PI / 2, PI);
					Arc({-C.m_Span, 0}, C.m_Padding, PI / 2, PI);
					End();
				}
			}
			else if(V.m_Lower > 0)
			{
				const auto &Curve = F.m_LowerArc;
				m_Tr.m_X = m_Tr.m_Y = Curve.Scale(B, V.m_Lower);
				const double Angle = Curve.m_Theta, Radius = Curve.Radius();
				const double Extra = Curve.m_Padding, Edge = Radius + Extra, Sin = sin(Angle), Cos = cos(Angle);
				const double X = Edge * Sin, Y = Curve.Depth() - Edge * (1 - Cos);
				const double Mx = X + Extra * (Cos - Sin), My = Y - Extra * (Sin + Cos);
				auto Side = [&](int i) {
					const double Dir = i ? 1 : -1;
					return std::array<SPoint, 6>{
						SPoint{Dir * (B - 3), 0}, SPoint{Dir * (B - 4), My - Sin * 6},
						SPoint{Dir * (Mx - Sin * 6), My - Cos * 6}, SPoint{Dir * Mx, My},
						SPoint{Dir * (Mx + Sin * 6), My + Cos * 6}, SPoint{Dir * (X + Cos * 6), Y - Sin * 6}};
				};
				const auto L = Side(0), R = Side(1);
				Add(L[0]);
				Quad({0, -B * .22}, R[0]);
				Cubic(R[1], R[2], R[3]);
				Cubic(R[4], R[5], {X, Y});
				Arc({0, Curve.m_Offset - Radius}, Edge, PI / 2 - Angle, 2 * Angle, false);
				Cubic(L[5], L[4], L[3]);
				Cubic(L[2], L[1], L[0]);
				End();
			}
			m_Base = true;
			PaintPath(m_Path, (V.m_Shape == COMET || V.m_Shape == SPECTRUM) ? SColor{0, 0, 0, .5} : PANEL);
			m_Base = false;
			if(V.m_Shape == SPECTRUM)
				for(int i = 0; i < 2; i++)
					if(F.m_aReveal[i] > 0 && F.m_aReveal[i] < 1)
					{
						Start();
						SpectrumSide(F, i);
						PaintPath(m_Path, {0, 0, 0, .5 * F.m_aReveal[i]});
					}
		}
		void Decorations(const SLayout &F, SColor Tone)
		{
			if(!F.m_Params.m_Lines)
				return;
			const double Amount = F.m_Params.m_Lower;
			if(F.m_Params.m_Shape == COMET)
			{
				CometLights(F, Tone, false);
				if(F.m_SecondWing > 0)
					CometLights(F, Tone, true);
			}
			if(!F.m_LowerArc.m_Theta)
			{
				if(F.m_Params.m_Lower > 0)
				{
					const auto &C = F.m_LowerArc;
					Start();
					for(int Side : {-1, 1})
						Add({C.m_X + Side * C.m_Span * .35, C.m_Offset + C.m_Padding});
					End();
					Stroke(Tone.Alpha(.85 * F.m_Params.m_Lower), 1.6);
				}
			}
			else if(Amount > .75)
			{
				const auto &Curve = F.m_LowerArc;
				const double A = Curve.m_Theta * .64, R = Curve.Radius();
				const double Scale = Curve.Scale(F.m_B, Amount);
				Ring({0, (Curve.m_Offset - R) * Scale}, (R + Curve.m_Padding - 2) * Scale, PI / 2 - A, 2 * A, 1.6, Tone.Alpha(.85 * Ease((Amount - .75) / .25)));
			}
			for(int i = 0; i < 2; i++)
			{
				if(F.m_Params.m_Shape == WINGS && F.m_aReveal[i] > 0)
				{
					const double L = std::max(F.m_aLength[i], F.m_B + 1);
					Start();
					m_Tr.m_X = (i ? 1 : -1) * F.m_aReveal[i];
					Add({L - 12, -F.m_H - F.m_B * (.38 - .24 * F.m_Spread) + 9});
					Add({L - 23, F.m_H - 7});
					End();
					Stroke(Tone, 2);
				}
				if(F.m_Params.m_Shape == ORBIT)
					Ring({}, F.m_B - 2, i ? 0 : PI, PI / 2, 2, Tone.Alpha(Ease((F.m_Params.m_Phase - .2) / .28)));
			}
		}
		SGlyph &Glyph(int Code)
		{
			auto [It, New] = m_Glyphs.try_emplace(Code);
			auto &G = It->second;
			if(!New)
				return G;
			FT_Face Face = nullptr;
			unsigned Index = m_Resolve(m_pContext, Code, &Face);
			if(!Face || !Index || FT_Load_Glyph(Face, Index, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP | FT_LOAD_IGNORE_TRANSFORM))
				return G;
			const auto &O = Face->glyph->outline;
			G.m_Em = std::max(1, (int)Face->units_per_EM);
			G.m_Advance = Face->glyph->advance.x / G.m_Em;
			if(O.n_points > 0)
			{
				G.m_Path.m_vPoints.assign(O.points, O.points + O.n_points);
				G.m_Path.m_vTags.assign(O.tags, O.tags + O.n_points);
				G.m_Path.m_vEnds.assign(O.contours, O.contours + O.n_contours);
				const char *pName = FT_Get_Postscript_Name(Face);
				if(pName && std::strcmp(pName, "ActayWide-Bold") == 0)
				{
					auto Outline = G.m_Path.Outline();
					const auto Weight = (FT_Pos)std::round(G.m_Em / 24);
					FT_Outline_Embolden(&Outline, Weight);
					FT_Outline_Translate(&Outline, -Weight / 2, -Weight / 2);
				}
			}
			return G;
		}
		const SRun &Run(const std::string &Text)
		{
			auto [It, New] = m_Runs.try_emplace(Text);
			auto &R = It->second;
			if(!New)
				return R;
			const auto *p = (const unsigned char *)Text.c_str();
			while(*p && R.m_vLetters.size() < 1024)
			{
				int C = *p++, Extra = C < 128 ? 0 : C < 224 ? 1 :
							    C < 240         ? 2 :
									      3;
				if(Extra)
					C &= 63 >> Extra;
				while(Extra-- > 0 && (*p & 192) == 128)
					C = C * 64 + (*p++ & 63);
				if(C == 0xfe0f || C == 0x200d)
					continue;
				auto &G = Glyph(C);
				const double Width = G.m_Advance;
				R.m_vLetters.push_back({&G, R.m_Width, Width});
				R.m_Width += Width;
			}
			return R;
		}
		void Append(SGlyph &G, SPoint Pos, double X, double Y, double Angle, double Factor = 1)
		{
			if(G.m_Path.m_vEnds.empty())
				return;
			const double Px = Y * m_S;
			const int HalfStroke = Px > 48 ? 4 : (Px >= 18 ? 2 : 1);
			const long Radius = std::lround(HalfStroke * Factor * G.m_Em / Y);
			if(G.m_Radius != Radius)
			{
				Expand(G.m_Path, G.m_Outline, Radius, false);
				G.m_Radius = Radius;
			}
			const double Sin = sin(Angle), Cos = cos(Angle);
			const double Sx = X / G.m_Em * m_S * 64, Sy = -Y / G.m_Em * m_S * 64;
			const double Dx = (Pos.x * m_S + m_Shift.x - m_Image.m_Left) * 64, Dy = (Pos.y * m_S + m_Shift.y - m_Image.m_Top) * 64;
			auto AppendPath = [&](const SPath &Path, SPath &Dest) {
				const auto Base = Dest.m_vPoints.size();
				if(Path.m_vPoints.size() + Base > 32000)
					return;
				for(const auto &P : Path.m_vPoints)
					Dest.m_vPoints.push_back({std::lround(Dx + P.x * Sx * Cos - P.y * Sy * Sin), std::lround(Dy + P.x * Sx * Sin + P.y * Sy * Cos)});
				Dest.m_vTags.insert(Dest.m_vTags.end(), Path.m_vTags.begin(), Path.m_vTags.end());
				for(auto N : Path.m_vEnds)
					Dest.m_vEnds.push_back(static_cast<TOutlineIndex>(Base + N));
			};
			AppendPath(G.m_Path, m_Path);
			AppendPath(G.m_Outline, m_TextOutline);
		}
		void Ink(SColor Color)
		{
			PaintPath(m_TextOutline, {0, 0, 0, .3 * Color.a});
			m_TextOutline.Clear();
			PaintPath(m_Path, Color);
		}
		void Text(const std::string &Str, double Size, SPoint Pos, SColor Color, double MaxWidth = 1e5, double Align = .5, double Factor = 1, bool Ellipsis = false)
		{
			if(Str.empty() || Color.a <= 0 || MaxWidth <= 0)
				return;
			const auto &R = Run(Str);
			double W = R.m_Width * Size;
			size_t Count = R.m_vLetters.size();
			SGlyph *pDots = nullptr;
			if(Ellipsis && W > MaxWidth)
			{
				pDots = &Glyph(0x2026);
				W += pDots->m_Advance * Size;
				while(Count && W > MaxWidth)
					W -= R.m_vLetters[--Count].m_Width * Size;
			}
			const double Fit = W > MaxWidth ? MaxWidth / W : 1;
			Pos.x -= Align * W * Fit;
			Start();
			for(size_t i = 0; i < Count; i++)
			{
				auto &L = R.m_vLetters[i];
				if(Pos.x + (L.m_X + L.m_Width) * Size * Fit < m_Image.m_Left / m_S - Size)
					continue;
				if(Pos.x + L.m_X * Size * Fit > m_Image.m_Left / m_S + m_Image.m_Width / m_S + Size)
					break;
				Append(*L.m_pGlyph, {Pos.x + L.m_X * Size * Fit, Pos.y}, Size * Fit, Size, 0, Factor);
			}
			if(pDots)
				Append(*pDots, {Pos.x + (W - pDots->m_Advance * Size) * Fit, Pos.y}, Size * Fit, Size, 0, Factor);
			Ink(Color);
		}

		void Badge(const SLayout &F, const SDisplay &D, int i)
		{
			auto &V = F.m_Params;
			const double Alpha = 1 - F.m_Fade;
			const bool Sat = V.m_Shape == SATELLITES;
			const double Scale = 1 - F.m_Fade * (Sat ? .46 : .24);
			if(Alpha <= 0)
				return;
			if(Sat)
			{
				const SPoint C = F.m_aSatellite[i] * Scale;
				const double Q = F.m_SatScale * Scale;
				Disc(C, 30 * Q, PANEL.Alpha(Alpha));
				if(V.m_Lines)
					Ring(C, 26 * Q, (i ? -62 : 118) * PI / 180, 31. / 26, 2 * Q, D.m_Tone.Alpha(Alpha));
				Text(D.m_aTag[i], 10 * Q, {C.x, C.y - 6 * Q}, Mix(D.m_Tone, {255, 255, 255}, .35).Alpha(Alpha), 49 * Q, .5, Q);
				Text(D.m_aValue[i], 16 * Q, {C.x, C.y + 12 * Q}, WHITE.Alpha(Alpha), 53 * Q, .5, Q);
				return;
			}
			auto &O = F.m_aOrbit[i];
			auto Rail = [&](double Span, double Offset, double Thickness, SColor Color) {
				const double EndD = O.Limit(Span);
				Start();
				const int N = std::max(1, (int)ceil(EndD * O.m_Bend / O.m_Radius / .6));
				Add(O.Point(-EndD, Offset) * Scale);
				for(int n = 0; n < N; n++)
				{
					double D0 = EndD * (2. * n / N - 1), D1 = EndD * (2. * (n + 1) / N - 1);
					const double K = O.m_Bend ? 4. / 3 * (O.m_Radius / O.m_Bend - O.m_Turn * Offset) * tan((D1 - D0) * O.m_Bend / O.m_Radius / 4) : (D1 - D0) / 3;
					Cubic((O.Point(D0, Offset) + SPoint{K, 0}.Rotate(O.Tangent(D0))) * Scale, (O.Point(D1, Offset) - SPoint{K, 0}.Rotate(O.Tangent(D1))) * Scale, O.Point(D1, Offset) * Scale);
				}
				End();
				Stroke(Color, Thickness * Scale);
			};
			Rail(O.m_Span, 0, 22, PANEL.Alpha(Alpha));
			if(V.m_Lines)
				Rail(O.m_Span * .55, -O.m_Turn * 9.5, 2, D.m_Tone.Alpha(Alpha * O.m_Bend));
			const auto &R = Run(D.m_aValue[i] + UnitLabel(V.m_aField[i], true));
			const double Ratio = 1 - O.m_Turn * O.m_Offset * O.m_Bend / O.m_Radius;
			const double Size = std::min(O.m_Font, 2 * O.Limit(O.m_Span + 7) * Ratio / std::max(.01, R.m_Width));
			Start();
			for(auto &L : R.m_vLetters)
			{
				double Dist = (L.m_X + .5 * L.m_Width - .5 * R.m_Width) * Size / Ratio;
				double Angle = O.Tangent(Dist);
				Append(*L.m_pGlyph, (O.Point(Dist, O.m_Offset) - SPoint{.5 * L.m_Width * Size, 0}.Rotate(Angle)) * Scale, Size * Scale, Size * Scale, Angle, Scale);
			}
			Ink(WHITE.Alpha(Alpha * D.m_OrbitAlpha));
		}
		void Lyrics(const SLayout &F, const SDisplay &D)
		{
			const auto &Curve = F.m_LowerArc;
			const auto &R = Run(D.m_Line);
			const double Width = Measure(D.m_Line, 14, true);
			if(Width <= 0)
				return;
			const double Fit = std::clamp(2 * Curve.m_Span / Width, .9 * F.m_LetterScale, F.m_LetterScale);
			const double Overflow = std::max(0., Width * Fit - 2 * Curve.m_Span);
			const double Scroll = Unit((D.m_Progress - .08) / .84);
			const double Offset = Width * Fit / 2 + Overflow * (Scroll - .5);
			if(!Curve.m_Theta)
			{
				m_ClipLeft = std::max(0, (int)floor((Curve.m_X - Curve.m_Span - 2) * m_S + m_Shift.x) - m_Image.m_Left);
				m_ClipRight = std::min(m_Image.m_Width, (int)ceil((Curve.m_X + Curve.m_Span + 2) * m_S + m_Shift.x) - m_Image.m_Left);
			}
			const double Radius = Curve.Radius(), Size = 14 * F.m_LetterScale;
			const double Progress = D.m_Progress * std::count_if(R.m_vLetters.begin(), R.m_vLetters.end(), [](const auto &L) { return L.m_Width > 0; });
			int Cluster = -1;
			double Prior = 0;
			double X = 0;
			for(size_t i = 0; i < R.m_vLetters.size(); i++)
			{
				const auto &L = R.m_vLetters[i];
				double W = L.m_Width * 14;
				if(W > 0)
				{
					++Cluster;
					W += .35;
					Prior = W;
				}
				double S = (X + (W > 0 ? W : -Prior) / 2) * Fit - Offset;
				X += W;
				const double Alpha = Overflow > .01 ? Unit((Curve.m_Span - std::abs(S) + Prior * Fit / 2) / 8) : 1;
				if(!Alpha)
					continue;
				const double Angle = Radius ? S / Radius : 0;
				SPoint C = {Radius ? Radius * sin(Angle) : Curve.m_X + S, Curve.m_Offset - Radius * (1 - cos(Angle))};
				Start();
				Append(*L.m_pGlyph, C + SPoint{(W > 0 ? -7 * L.m_Width : Prior / 2) * Fit, m_Baseline * Size}.Rotate(-Angle), 14 * Fit, Size, -Angle, F.m_LetterScale);
				Ink(Mix({187, 188, 202}, {255, 255, 255}, Unit(Progress - Cluster)).Alpha(Alpha * D.m_LineAlpha));
			}
			m_ClipLeft = 0;
			m_ClipRight = m_Image.m_Width;
		}
		static std::string UnitLabel(int Field, bool Space = false)
		{
			if(Field == FPS)
				return Space ? " FPS" : "FPS";
			if(Field == PING)
				return Space ? " ms" : "ms";
			return "";
		}
		double FieldWidth(const SParams &V, const SDisplay &D, int i, double Size)
		{
			auto UnitText = UnitLabel(V.m_aField[i]);
			return Measure(D.m_aValue[i], Size) + (UnitText.empty() ? 0 : 4 + Measure(UnitText, Size * .7));
		}
		void Field(const SParams &V, const SDisplay &D, int i, double Size, double X, double Y, double Alpha, double Max)
		{
			const double W = FieldWidth(V, D, i, Size);
			if(Alpha <= 0 || Max <= 0)
				return;
			if(W > Max)
			{
				const double Gap = UnitLabel(V.m_aField[i]).empty() ? 0 : 4;
				const double Fit = std::max(0., Max - Gap) / (W - Gap);
				Y -= (1 - Fit) * Size * m_Baseline;
				Size *= Fit;
			}
			const double Total = FieldWidth(V, D, i, Size);
			const double Left = X - Total / 2;
			Text(D.m_aValue[i], Size, {Left, Y}, WHITE.Alpha(Alpha), Max, 0);
			Text(UnitLabel(V.m_aField[i]), Size * .7, {Left + Total, Y}, SColor{255, 255, 255, .92}.Alpha(Alpha), Max, 1);
		}
		void Information(const SLayout &F, const SDisplay &D)
		{
			auto &V = F.m_Params;
			const bool Comet = V.m_Shape == COMET, Spectrum = V.m_Shape == SPECTRUM;
			const double Scale = F.m_FontScale;
			const double Dir = V.m_TailRight ? 1 : -1;
			const double Row = F.m_Disc.x + Dir * F.m_Origin;
			const double StartX = Dir > 0 ? Row : Row - F.m_Slot - 24 - F.m_Info;
			const double Off = V.m_Shape == ORBIT ? 6 * F.m_Spread : 0;
			const double StatSize = (Spectrum ? 14 : 13) * Scale, TimeSize = (Spectrum ? 12 : 11) * Scale;
			const double Info = Comet ? F.m_Info : F.m_Slot;
			const double Detail = Comet ? StartX + F.m_Slot + 24 - 10 * Dir * (1 - F.m_Detail) : F.m_Origin - 8 * (1 - F.m_Detail);
			const double Gap = Comet || Spectrum ? 11 : 12;
			double Fields = 0;
			for(int i = 0; i < 2; i++)
				if(V.m_aField[i])
					Fields += FieldWidth(V, D, i, StatSize) + (Fields ? Gap : 0);
			const double Fit = Fields > Info ? Info / Fields : 1;
			double X = Detail + (Spectrum ? (Info - Fields * Fit) / 2 : 0);
			for(int i = 0; i < 2; i++)
			{
				if(!V.m_aField[i])
					continue;
				if(V.m_Shape == ORBIT || V.m_Shape == SATELLITES)
					Badge(F, D, i);
				else if(Comet)
				{
					const double Width = V.m_StatWidth;
					const double Left = Dir > 0 ? Row : Row - Width - (F.m_Gap ? Width + F.m_Gap : 0);
					const double Fade = Ease((V.m_Phase - .03) / .23);
					Field(V, D, i, 17.5 * Scale, Left + (i && F.m_Gap ? Width + F.m_Gap : 0) + Width / 2, 17.5 * Scale * m_Baseline - 4 * Fade, 1 - Fade, Width);
				}
				else
				{
					const double Width = V.m_StatWidth;
					const double Alpha = 1 - Ease((V.m_Phase - (i ? .2 : 0)) / (i ? .18 : .2));
					const double Size = (Spectrum ? 18 : 19) * Scale;
					Field(V, D, i, Size, (i ? 1 : -1) * (F.m_Half + 10 + Width / 2), Size * m_Baseline - (Spectrum ? 0 : 2.8) + (i ? 5 * F.m_Detail : -5 * F.m_Meta), Alpha, Width);
				}
				const double W = FieldWidth(V, D, i, StatSize) * Fit;
				Field(V, D, i, StatSize, X + W / 2, Off - 1.5 + StatSize * m_Baseline - TimeSize * 1.15 / 2, F.m_Detail, W);
				X += W + Gap * Fit;
			}
			if(F.m_Meta > 0)
			{
				const double Left = (Comet ? StartX - 10 * Dir * (1 - F.m_Meta) : -F.m_Origin - F.m_Slot + 16 * (1 - F.m_Meta)) + D.m_MetaShift;
				const double Align = Comet ? 0 : Spectrum ? .5 :
									    1;
				const double Alpha = F.m_Meta * D.m_MetaAlpha;
				m_ClipLeft = std::max(0, (int)std::round(Left * m_S + m_Shift.x) - m_Image.m_Left);
				m_ClipRight = std::min(m_Image.m_Width, (int)std::round((Left + F.m_Slot) * m_S + m_Shift.x) - m_Image.m_Left);
				const double Size = (Spectrum ? 14 : 15.1) * Scale;
				const double SongW = Measure(D.m_Title, Size);
				Text(D.m_Title, Size, {Left + std::max(0., F.m_Slot - SongW) * Align - D.m_TitleOffset, -Off - 2.5 + Size * m_Baseline - 11 * 1.15 * Scale / 2}, WHITE.Alpha(Alpha), 1e5, 0);
				const auto Artist = Spectrum || Comet ? Mix(D.m_Tone, WHITE, .27) : Mix(D.m_Tone, {199, 207, 219}, .35);
				Text(D.m_Artist, 11 * Scale, {Left + Align * F.m_Slot, -Off + 2.5 + 11 * Scale * m_Baseline + Size * 1.15 / 2}, Artist.Alpha(.94 * Alpha), F.m_Slot, Align, 1, true);
				m_ClipLeft = 0;
				m_ClipRight = m_Image.m_Width;
			}
			const double Align = Spectrum ? .5 : 0;
			Text(D.m_Time, TimeSize, {Detail + Info * Align, Off + 1.5 + TimeSize * m_Baseline + (Fields ? StatSize * 1.15 / 2 : 0)}, SColor{255, 255, 255, .92}.Alpha(F.m_Detail), Info, Align);
		}

		void Button(const SButton &Btn, const SDisplay &D, int i, bool Dark)
		{
			const bool Central = i == 1;
			double A = Btn.m_Opacity * (D.m_aEnabled[i] ? 1 : .38);
			if(!A)
				return;
			const double Hover = D.m_aHover[i], K = 1 + .16 * Hover;
			auto Tone = D.m_Tone;
			auto Bright = [&](double C) { return std::min(255., C * K); };
			Disc(Btn.m_Pos, Btn.m_Scale * (Central ? 24 : 21), Central ? SColor{Bright(Tone.r), Bright(Tone.g), Bright(Tone.b), A} : Dark ? SColor{0, 0, 0, A * Blend(.57, .41, Hover)} :
																			SColor{0, 0, 0, A * Blend(.4, .28, Hover)});
			double Scale = Btn.m_Scale * D.m_aZoom[i] * (Central ? 23 : 18) / 24;
			Start();
			m_Tr = {Btn.m_Pos - SPoint{12, 12} * Scale, Scale, Scale};
			if(!Central)
			{
				if(i == 2)
				{
					m_Tr.m_Origin.x += 24 * Scale;
					m_Tr.m_X = -Scale;
				}
				Add({4, 5});
				Add({7, 5});
				Add({7, 19});
				Add({4, 19});
				End();
				Add({19, 5});
				Add({19, 19});
				Add({7, 12});
				End();
			}
			else if(D.m_Playing)
			{
				for(double X : {5., 13.6})
				{
					Arc({X + 3.8, 5.6}, 1.6, -PI / 2, PI / 2);
					Arc({X + 3.8, 18.4}, 1.6, 0, PI / 2);
					Arc({X + 1.6, 18.4}, 1.6, PI / 2, PI / 2);
					Arc({X + 1.6, 5.6}, 1.6, PI, PI / 2);
					End();
				}
			}
			else
			{
				Add({6, 4});
				Quad({6, 2}, {8, 3});
				Add({21, 11});
				Quad({22, 12}, {21, 13});
				Add({8, 21});
				Quad({6, 22}, {6, 20});
				End();
			}
			SColor Icon = Central ? (Tone.r * .3 + Tone.g * .59 + Tone.b * .11 > 136 ? SColor{13, 21, 40} : SColor{255, 255, 255}) : Mix({235, 235, 235}, {255, 255, 255}, Hover);
			PaintPath(m_Path, Icon.Alpha(A));
		}

	public:
		CImpl(CRenderer &Image, void *pContext, FResolve Resolve) : m_Image(Image), m_pContext(pContext), m_Resolve(Resolve)
		{
			if(!FT_Init_FreeType(&m_Lib))
				FT_Stroker_New(m_Lib, &m_Stroker);
		}
		~CImpl()
		{
			if(m_Stroker)
				FT_Stroker_Done(m_Stroker);
			if(m_Lib)
				FT_Done_FreeType(m_Lib);
		}
		double Measure(const std::string &Text, double Size, bool Lyrics = false)
		{
			if(Text.empty())
				return 0;
			const auto &R = Run(Text);
			double W = R.m_Width * Size;
			if(Lyrics)
				for(auto &L : R.m_vLetters)
					if(L.m_Width > 0)
						W += .35;
			return W;
		}
		void MeasureFields(SParams &V)
		{
			FT_Face Face = nullptr;
			m_Resolve(m_pContext, 'A', &Face);
			if(Face != m_Face || m_Runs.size() > 256 || m_Glyphs.size() > 2048)
			{
				m_Face = Face;
				m_Image.m_vPixels.clear();
				m_Baseline = Face && Face->units_per_EM ? (Face->ascender + Face->descender) / (2. * Face->units_per_EM) : 0;
				m_vBackground.clear();
				m_Runs.clear();
				m_Glyphs.clear();
			}
			const double FontScale = std::clamp(V.m_Size / 105., .72, 1.);
			const double Size = (V.m_Shape == SPECTRUM ? 14 : 13) * FontScale;
			const bool Comet = V.m_Shape == COMET;
			const double CompactSize = (Comet ? 17.5 : V.m_Shape == WINGS ? 19 :
											18) *
						   FontScale;
			const char *apSample[] = {"", "88:88", "100%", "88:88", "1888", "88"};
			V.m_StatWidth = 0;
			double Info = 0;
			for(int Field : V.m_aField)
			{
				if(!Field)
					continue;
				const auto Label = UnitLabel(Field);
				auto Stat = [&](double Px) {
					return ceil(Measure(apSample[Field], Px)) + (Label.empty() ? 0 : 4 + ceil(Measure(Label, Px * .7))) + 4;
				};
				V.m_StatWidth = std::max(V.m_StatWidth, Stat(CompactSize));
				Info += Stat(Size);
			}
			if(V.m_aField[0] && V.m_aField[1])
				Info += Comet || V.m_Shape == SPECTRUM ? 11 : 12;
			else if(Comet && V.m_StatWidth > 0)
				V.m_StatWidth = std::max(V.m_StatWidth, 96 * FontScale);
			V.m_FieldsWidth = std::max(Info, ceil(Measure("3:28 / 3:41", 11 * FontScale)) + 3);
		}
		void PaintIcons()
		{
			m_Image.m_Width = m_ClipRight = ICON_SIZE * ICON_COUNT;
			m_Image.m_Height = ICON_SIZE;
			m_Image.m_vPixels.assign(m_Image.m_Width * ICON_SIZE, 0);
			m_S = ICON_SIZE / 36.;
			auto Begin = [&](int Index) {
				Start();
				m_Shift = {double(Index * ICON_SIZE) + 2 * m_S, 10 * m_S};
			};
			auto Fill = [&]() {End();PaintPath(m_Path,WHITE); };
			auto Line = [&](SPoint A, SPoint B, double W = 2.4) {Start();Add(A);Add(B);End();Stroke(WHITE,W); };
			for(int i = 0; i < 5; i++)
			{
				Begin(i);
				Disc({i == COMET ? 7. : 16., 8}, i == COMET ? 6 : 5.5, WHITE);
				switch(i)
				{
				case ORBIT:
					Ring({14, 10}, 9, PI, PI / 2, 2.4, WHITE);
					Ring({18, 6}, 9, 0, PI / 2, 2.4, WHITE);
					break;
				case WINGS:
					for(int Side : {-1, 1})
					{
						Start();
						m_Tr = {{16, 0}, double(Side), 1};
						Add({6, 4});
						Add({16, 1});
						Add({13, 12});
						Add({6, 12});
						Quad({8.5, 8}, {6, 4});
						Fill();
					}
					break;
				case SPECTRUM:
					for(int j = 0; j < 4; j++)
					{
						const double aHeights[] = {1, 5, 3, 6};
						for(int Side : {-1, 1})
						{
							const double X = 16 + Side * (15 - 3 * j);
							Line({X, 8 - aHeights[j]}, {X, 8 + aHeights[j]}, 1.8);
						}
					}
					break;
				case SATELLITES:
					Disc({5.5, 13}, 3.2, WHITE);
					Disc({26.5, 3}, 3.2, WHITE);
					break;
				case COMET:
					Start();
					Add({7, 2});
					Quad({16, 6}, {31, 1});
					Quad({27, 7}, {18, 8});
					Add({24, 9});
					Quad({17, 14}, {7, 14});
					Fill();
					Glint({28, 11}, 3.5, 3, WHITE);
					break;
				}
			}
			Begin(5 + NONE);
			Ring({16, 8}, 11.7, 0, 2 * PI, 2.5, WHITE);
			Line({8, 0}, {24, 16});
			Begin(5 + TIMER);
			Ring({16, 10}, 10.5, 0, 2 * PI, 2.5, WHITE);
			Line({13, -5}, {19, -5});
			Line({16, -5}, {16, -1});
			Line({24, 3}, {26, 1});
			Line({16, 4}, {16, 10});
			Begin(5 + MAP);
			Add({4, -1});
			Add({12, -4});
			Add({20, -1});
			Add({28, -4});
			Add({28, 17});
			Add({20, 20});
			Add({12, 17});
			Add({4, 20});
			End();
			Stroke(WHITE, 2.1, false);
			Line({12, -4}, {12, 17}, 2.1);
			Line({20, -1}, {20, 20}, 2.1);
			Begin(5 + CLOCK);
			Ring({16, 8}, 12, 0, 2 * PI, 2.5, WHITE);
			Line({16, 1}, {16, 8});
			Line({16, 8}, {22, 11});
			Begin(5 + FPS);
			Ring({16, 14}, 12, PI, PI, 2.6, WHITE);
			Line({8, 18}, {24, 18});
			Line({16, 13}, {22, 6});
			Disc({16, 13}, 2, WHITE);
			Begin(5 + PING);
			for(int j = 0; j < 4; j++)
				Line({5.5 + 7 * j, 19}, {5.5 + 7 * j, 15. - 6 * j}, 3.6);
		}

		void Paint(const SLayout &F, const SDisplay &D)
		{
			m_S = F.m_Scale;
			m_Shift = F.m_Center - SPoint{std::round(F.m_Center.x), std::round(F.m_Center.y)};
			auto &Img = m_Image;
			const auto &Box = F.m_Reserve;
			Img.m_Left = (int)floor(Box.x * m_S) - 3;
			Img.m_Top = (int)floor(Box.y * m_S) - 3;
			Img.m_Width = (int)ceil((Box.x + Box.w) * m_S) - Img.m_Left + 3;
			Img.m_Height = (int)ceil((Box.y + Box.h) * m_S) - Img.m_Top + 3;
			m_ClipLeft = 0;
			m_ClipRight = Img.m_Width;
			auto Key = F.m_Params;
			if((F.m_Fade == 1 && Key.m_Auto == 1) || (Key.m_Shape != ORBIT && Key.m_Shape != SATELLITES))
				Key.m_Angle = 0;
			const auto &Cached = m_Background;
			const bool Stable = Key.m_Phase == 0 || Key.m_Phase == 1;
			const bool Reuse = Stable && m_vBackground.size() == (size_t)Img.m_Width * Img.m_Height && Key == m_BackgroundParams && D.m_Tone == Cached.m_Tone && (F.m_Fade == 1 || D.m_OrbitAlpha == Cached.m_OrbitAlpha) &&
					   D.m_aValue[0] == Cached.m_aValue[0] && D.m_aValue[1] == Cached.m_aValue[1] && D.m_aTag[0] == Cached.m_aTag[0] && D.m_aTag[1] == Cached.m_aTag[1] &&
					   (!F.m_Meta || (D.m_Title == Cached.m_Title && D.m_Artist == Cached.m_Artist && D.m_Time == Cached.m_Time && D.m_TitleOffset == Cached.m_TitleOffset && D.m_MetaAlpha == Cached.m_MetaAlpha && D.m_MetaShift == Cached.m_MetaShift));
			if(Reuse)
				Img.m_vPixels = m_vBackground;
			else
			{
				Img.m_vPixels.assign((size_t)Img.m_Width * Img.m_Height, 0);
				Body(F);
				Decorations(F, D.m_Tone);
				Information(F, D);
				if(Stable)
				{
					m_BackgroundParams = Key;
					m_Background = D;
					m_vBackground = Img.m_vPixels;
				}
			}
			const double UnitSize = 61 * F.m_R / 80;
			for(int i = 0; i < 2; i++)
			{
				if(D.m_Ring != 2 && D.m_Ring != i)
					continue;
				const bool Inner = i && D.m_Ring == 2;
				double R = UnitSize * (Inner ? 32.5 : 37);
				Ring(F.m_Disc, R, 0, PI * 2, UnitSize * 2.4, {255, 255, 255, 35. / 255});
				Ring(F.m_Disc, R, -PI / 2, 2 * PI * Unit(i ? D.m_Map : D.m_Track), UnitSize * (i ? 2.7 : 2.4), Inner ? Mix(D.m_Tone, {255, 255, 255}, .72) : D.m_Tone);
			}
			if(F.m_Params.m_Shape == SPECTRUM && F.m_Params.m_Meter)
				SpectrumBars(F, D);
			if(F.m_Params.m_Lower > 0 && !D.m_Line.empty() && D.m_LineAlpha > 0)
				Lyrics(F, D);
			for(int i = 0; i < 3; i++)
				Button(F.m_aButton[i], D, i, F.m_Params.m_Shape == COMET || F.m_Params.m_Shape == SPECTRUM);
		}
	};
	CRenderer::CRenderer(void *pContext, FResolve Resolve) : m_pImpl(std::make_unique<CImpl>(*this, pContext, Resolve)) {}
	CRenderer::~CRenderer() = default;
	double CRenderer::Measure(const std::string &Text, double Size, bool Lyrics) { return m_pImpl->Measure(Text, Size, Lyrics); }
	void CRenderer::MeasureFields(SParams &V) { m_pImpl->MeasureFields(V); }
	void CRenderer::PaintIcons() { m_pImpl->PaintIcons(); }
	void CRenderer::Paint(const SLayout &F, const SDisplay &D) { m_pImpl->Paint(F, D); }
}
