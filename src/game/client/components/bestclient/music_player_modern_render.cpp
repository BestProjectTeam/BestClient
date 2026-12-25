#include "music_player_modern_render.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_STROKER_H

#include <cstring>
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
		struct SPath
		{
			std::vector<FT_Vector> m_vPoints;
			std::vector<char> m_vTags;
			std::vector<short> m_vEnds;
			void Clear()
			{
				m_vPoints.clear();
				m_vTags.clear();
				m_vEnds.clear();
			}
			FT_Outline Outline()
			{
				return {(short)m_vEnds.size(), (short)m_vPoints.size(), m_vPoints.data(), m_vTags.data(), m_vEnds.data(), 0};
			}
		};
		struct SGlyph
		{
			SPath m_Path;
			SPath m_Outline;
			long m_Radius = -1;
			double m_Advance = 0, m_Em = 1;
			SPoint m_Center;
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
		FT_Face m_Face = nullptr;
		double m_Baseline = 0, m_DigitWidth = 0;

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
				if(Self.m_Base || Alpha == 255)
				{
					std::fill(pRow + L, pRow + R, Pixel);
					continue;
				}
				for(int i = L; i < R; i++)
				{
					const unsigned Prev = pRow[i];
					if(!Prev)
					{
						pRow[i] = Pixel;
						continue;
					}
					unsigned Back = ((Prev >> 24) * (255 - Alpha) + 127) / 255, Sum = Back + Alpha;
					pRow[i] = ((Red * Alpha + (Prev & 255) * Back) / Sum) | (((Green * Alpha + ((Prev >> 8) & 255) * Back) / Sum) << 8) | (((Blue * Alpha + ((Prev >> 16) & 255) * Back) / Sum) << 16) | (Sum << 24);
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
		void Add(SPoint P, char Tag = FT_CURVE_TAG_ON)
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
			m_Path.m_vEnds.push_back((short)m_Path.m_vPoints.size() - 1);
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

		void Body(const SLayout &F)
		{
			const auto &V = F.m_Params;
			const bool Detached = V.m_Shape == ORBIT || V.m_Shape == SATELLITES;
			const double B = F.m_B, H = F.m_H;
			Start();
			Arc({}, B, 0, 2 * PI);
			End();
			for(int i = 0; i < 2; i++)
			{
				if(!F.m_aReveal[i])
					continue;
				m_Tr.m_X = (i ? 1 : -1) * F.m_aReveal[i];
				const double L = std::max(F.m_aLength[i], B + 1), Flare = std::min(B * 2.15, L - H);
				const double Off = V.m_Shape == ORBIT ? (i ? 6 : -6) * F.m_Spread * (1 - V.m_Lower) : 0;
				if(V.m_Shape == SATELLITES)
				{
					const double X = (B + 8 + H) * (1 - V.m_Lower);
					Arc({std::max(L - H, X), 0}, H, -PI / 2, PI);
					Arc({X, 0}, H, PI / 2, PI);
					if(V.m_Lower > 0)
					{
						End(!i);
						const double Neck = Blend(H, B, V.m_Lower);
						const double Join = Flare * V.m_Lower;
						Add({0, -Neck});
						Cubic({Join * .35, -Neck}, {Join * .56, -H}, {Join, -H});
						Add({Join, H});
						Cubic({Join * .56, H}, {Join * .35, Neck}, {0, Neck});
					}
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
			for(int Sign : {-1, 1})
			{
				const double Amount = Sign < 0 ? V.m_Upper : V.m_Lower;
				if(Amount <= 0)
					continue;
				const auto &Curve = F.Arc(Sign);
				m_Tr.m_X = Curve.Scale(B, Amount);
				m_Tr.m_Y = Sign * m_Tr.m_X;
				const double T = F.m_Straight, Angle = Curve.m_Theta, Radius = Curve.Radius();
				const double Extra = Curve.m_Padding, Edge = Radius + Extra, Sin = sin(Angle), Cos = cos(Angle);
				const double X = Edge * Sin, Y = Curve.Depth() - Edge * (1 - Cos);
				const double Mx = X + Extra * (Cos - Sin), My = Y - Extra * (Sin + Cos);
				const double Corner = Blend(12, 11, T), Top = H - .5, Lower = Y - 9 * tan(Angle);
				auto Side = [&](int i) {
					double Round = Detached || !V.m_aField[i] ? 1 - Ease(T * 3) : 0;
					auto Join = [&](double Ax, double Ay, double Bx, double By) { return SPoint{(i ? 1 : -1) * Blend(Ax, Bx, Round), Blend(Ay, By, Round)}; };
					std::array<SPoint, 6> Points = {
						Join(X + 2 * Corner, Top, B - 3, 0),
						Join(X + Blend(17, 1.42 * Corner, T), H - .25, B - 4, My - Sin * 6),
						Join(X + Blend(13.25, Corner, T), Blend((Top + 2 * H + Lower) / 4, H + (Y - H) * .24, T), Mx - Sin * 6, My - Cos * 6),
						Join(X + Blend(10.125, Corner, T), Blend((Top + 3 * H + 3 * Lower + Y) / 8, (H + Y) / 2, T), Mx, My),
						Join(X + Blend(7, Corner, T), Blend((H + 2 * Lower + Y) / 4, Y - (Y - H) * .24, T), Mx + Sin * 6, My + Cos * 6),
						Join(X + Blend(4.5, Corner * .55 * Cos, T), Blend((Lower + Y) / 2, Y - Corner * .55 * Sin, T), X + Cos * 6, Y - Sin * 6)};
					if(Curve.m_TimerMix > 0)
					{
						const double Flare = std::min(B * 2.15, F.m_aLength[i] - H);
						const double StartX = std::max(X + 20, Flare);
						const double Handle = std::min(20., (StartX - X) * .55);
						const double EndHandle = std::clamp((Y - H) / Sin, 2., Handle);
						const double RoundHandle = std::min(B * .52, Y * .55);
						const auto P0 = Join(StartX, H, B * .96, -B * .28);
						const auto P1 = Join(StartX - Handle, H, B * 1.17, B * .44);
						const auto P2 = Join(X + Cos * EndHandle, Y - Sin * EndHandle, X + Cos * RoundHandle, Y - Sin * RoundHandle);
						const SPoint P3{(i ? X : -X), Y};
						const std::array<SPoint, 6> Timer = {P0, (P0 + P1) * .5, (P0 + P1 * 2 + P2) * .25,
							(P0 + (P1 + P2) * 3 + P3) * .125, (P1 + P2 * 2 + P3) * .25, (P2 + P3) * .5};
						for(size_t j = 0; j < Points.size(); j++)
							Points[j] = Points[j] + (Timer[j] - Points[j]) * Curve.m_TimerMix;
					}
					return Points;
				};
				const auto L = Side(0), R = Side(1);
				Add(L[0]);
				Quad({0, -B * .22}, R[0]);
				Cubic(R[1], R[2], R[3]);
				Cubic(R[4], R[5], {X, Y});
				Arc({0, Curve.m_Offset - Radius}, Edge, PI / 2 - Angle, 2 * Angle, false);
				Cubic(L[5], L[4], L[3]);
				Cubic(L[2], L[1], L[0]);
				End(Sign < 0);
			}
			m_Base = true;
			PaintPath(m_Path, PANEL);
			m_Base = false;
		}
		void Decorations(const SLayout &F, SColor Tone)
		{
			if(!F.m_Params.m_Lines)
				return;
			for(int Sign : {-1, 1})
			{
				const double Amount = Sign < 0 ? F.m_Params.m_Upper : F.m_Params.m_Lower;
				if(Amount <= .75)
					continue;
				const auto &Curve = F.Arc(Sign);
				const double A = Curve.m_Theta * Blend(.64, .48, F.m_Straight), R = Curve.Radius();
				const double Scale = Curve.Scale(F.m_B, Amount);
				Ring({0, Sign * (Curve.m_Offset - R) * Scale}, (R + Curve.m_Padding - 2) * Scale, Sign * PI / 2 - A, 2 * A, 1.6, Tone.Alpha(.85 * Ease((Amount - .75) / .25)));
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
		SGlyph &Glyph(int Code, bool Timer = false)
		{
			auto [It, New] = m_Glyphs.try_emplace(Timer ? Code + 0x110000 : Code);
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
				if(Timer)
				{
					FT_BBox Box;
					FT_Outline_Get_CBox(&O, &Box);
					G.m_Center = {(Box.xMin + Box.xMax) / (2 * G.m_Em), (Box.yMin + Box.yMax) / (2 * G.m_Em)};
				}
				else if(pName && std::strcmp(pName, "ActayWide-Bold") == 0)
				{
					auto Outline = G.m_Path.Outline();
					const auto Weight = (FT_Pos)std::round(G.m_Em / 24);
					FT_Outline_Embolden(&Outline, Weight);
					FT_Outline_Translate(&Outline, -Weight / 2, -Weight / 2);
				}
			}
			return G;
		}
		const SRun &Run(const std::string &Text, bool Timer = false)
		{
			auto [It, New] = m_Runs.try_emplace(Timer ? "\xff" + Text : Text);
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
				auto &G = Glyph(C, Timer);
				double Width = G.m_Advance;
				if(Timer)
				{
					if(C >= '0' && C <= '9')
						Width = m_DigitWidth + .02;
					else if(C == ':')
						Width += .06;
				}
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
					Dest.m_vEnds.push_back((short)(Base + N));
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
			const double Scale = 1 - F.m_Fade * (Sat ? .46 : .24) * (1 - V.m_Lower);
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
		void Timer(const SLayout &F, const SDisplay &D, int Sign)
		{
			const double Amount = Sign < 0 ? F.m_Params.m_Upper : F.m_Params.m_Lower;
			const double Alpha = Sign < 0 ? D.m_TimerAbove : D.m_TimerBelow;
			if(Alpha <= 0 || Amount <= .75 || D.m_Timer.empty())
				return;
			const auto &R = Run(D.m_Timer, true);
			const auto &Curve = F.Arc(Sign);
			const double Width = std::min(F.m_TimerSize, (2 * Curve.m_Span - 2) / std::max(.01, R.m_Width));
			const double Height = std::min(F.m_TimerSize, Width * 1.18);
			const double Radius = Curve.Radius();
			Start();
			for(const auto &L : R.m_vLetters)
			{
				const double Angle = (L.m_X + .5 * L.m_Width - R.m_Width * .5) * Width / Radius;
				const SPoint C{Radius * sin(Angle), Sign * (Curve.m_Offset - Radius * (1 - cos(Angle)))};
				const double Rotation = -Sign * Angle;
				const SPoint Center = L.m_pGlyph->m_Center;
				Append(*L.m_pGlyph, C + SPoint{-Center.x * Width, Center.y * Height}.Rotate(Rotation), Width, Height, Rotation);
			}
			Ink(WHITE.Alpha(Alpha * Ease((Amount - .75) / .25)));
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
			const double Offset = Overflow ? Curve.m_Span + Overflow * Unit((D.m_Progress - .08) / .84) : Width * Fit / 2;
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
				const double Angle = S / Radius;
				SPoint C = {Radius * sin(Angle), Curve.m_Offset - Radius * (1 - cos(Angle))};
				Start();
				Append(*L.m_pGlyph, C + SPoint{(W > 0 ? -7 * L.m_Width : Prior / 2) * Fit, m_Baseline * Size}.Rotate(-Angle), 14 * Fit, Size, -Angle, F.m_LetterScale);
				Ink(Mix({187, 188, 202}, {255, 255, 255}, Unit(Progress - Cluster)).Alpha(Alpha * D.m_LineAlpha));
			}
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
			if(W > Max)
				Size *= std::max(0., Max - 4) / W;
			const double Total = FieldWidth(V, D, i, Size);
			const double Left = X - Total / 2;
			Text(D.m_aValue[i], Size, {Left, Y}, WHITE.Alpha(Alpha), Max, 0);
			Text(UnitLabel(V.m_aField[i]), Size * .7, {Left + Total, Y}, SColor{255, 255, 255, .92}.Alpha(Alpha), Max, 1);
		}
		void Information(const SLayout &F, const SDisplay &D)
		{
			auto &V = F.m_Params;
			double Scale = F.m_FontScale;
			const double Inset = V.m_Shape == WINGS ? 20 : 0;
			const double Off = V.m_Shape == ORBIT ? 6 * F.m_Spread * (1 - V.m_Lower) : 0;
			double X = F.m_Origin - 8 * (1 - F.m_Detail);
			for(int i = 0; i < 2; i++)
			{
				if(!V.m_aField[i])
					continue;
				if(V.m_Shape == ORBIT || V.m_Shape == SATELLITES)
					Badge(F, D, i);
				else
				{
					double W = F.m_aSide[i] - F.m_Half - 10 - Inset;
					double Alpha = 1 - Ease((V.m_Phase - (i ? .2 : 0)) / (i ? .18 : .2));
					Field(V, D, i, 19 * Scale, (i ? 1 : -1) * (F.m_Half + 10 + W / 2), 19 * Scale * m_Baseline - Inset * .14 + (i ? 5 * F.m_Detail : -5 * F.m_Meta), Alpha, W);
				}
				const double W = FieldWidth(V, D, i, 13 * Scale);
				Field(V, D, i, 13 * Scale, X + W / 2, Off - 1.5 + (13 * m_Baseline - 11 * 1.15 / 2) * Scale, F.m_Detail, W);
				X += W + 12;
			}
			if(F.m_Meta > 0)
			{
				const double Right = -F.m_Origin + 16 * (1 - F.m_Meta) + D.m_MetaShift;
				const double Alpha = F.m_Meta * D.m_MetaAlpha;
				m_ClipLeft = std::max(0, (int)std::round((Right - F.m_Slot) * m_S + m_Shift.x) - m_Image.m_Left);
				m_ClipRight = std::min(m_Image.m_Width, (int)std::round(Right * m_S + m_Shift.x) - m_Image.m_Left);
				const double SongW = Measure(D.m_Title, 15.1 * Scale);
				Text(D.m_Title, 15.1 * Scale, {Right - std::min(SongW, F.m_Slot) - D.m_TitleOffset, -Off - 2.5 + (15.1 * m_Baseline - 11 * 1.15 / 2) * Scale}, WHITE.Alpha(Alpha), 1e5, 0);
				Text(D.m_Artist, 11 * Scale, {Right, -Off + 2.5 + (11 * m_Baseline + 15.1 * 1.15 / 2) * Scale}, Mix(D.m_Tone, {199, 207, 219}, .35).Alpha(.94 * Alpha), F.m_Slot, 1, 1, true);
				m_ClipLeft = 0;
				m_ClipRight = m_Image.m_Width;
			}
			const bool HasFields = V.m_aField[0] || V.m_aField[1];
			Text(D.m_Time, 11 * Scale, {F.m_Origin - 8 * (1 - F.m_Detail), Off + 1.5 + (11 * m_Baseline + (HasFields ? 13 * 1.15 / 2 : 0)) * Scale}, SColor{255, 255, 255, .92}.Alpha(F.m_Detail), F.m_Slot, 0);
		}

		void Button(const SButton &Btn, const SDisplay &D, int i)
		{
			const bool Central = i == 1;
			double A = Btn.m_Opacity * (D.m_aEnabled[i] ? 1 : .38);
			if(!A)
				return;
			const double Hover = D.m_aHover[i], K = 1 + .16 * Hover;
			auto Tone = D.m_Tone;
			auto Bright = [&](double C) { return std::min(255., C * K); };
			Disc(Btn.m_Pos, Btn.m_Scale * (Central ? 24 : 21), Central ? SColor{Bright(Tone.r), Bright(Tone.g), Bright(Tone.b), A} : SColor{0, 0, 0, A * Blend(.4, .6, Hover)});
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
			SColor Icon = Central ? (Tone.r * .3 + Tone.g * .59 + Tone.b * .11 > 136 ? SColor{13, 21, 40} : SColor{255, 255, 255}) : Mix({230, 235, 245}, {255, 255, 255}, Hover);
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
		double TimerWidth(const std::string &Text)
		{
			if(!m_DigitWidth)
				for(int Code = '0'; Code <= '9'; Code++)
					m_DigitWidth = std::max(m_DigitWidth, Glyph(Code, true).m_Advance);
			return Run(Text, true).m_Width;
		}

		double FieldsWidth(const SParams &V, const SDisplay &D)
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
				m_DigitWidth = 0;
			}
			const double Size = 13 * std::clamp(V.m_Size / 105., .72, 1.);
			double Width = 0;
			for(int i = 0; i < 2; i++)
				if(V.m_aField[i])
					Width += FieldWidth(V, D, i, Size) + (Width ? 12 : 0);
			return Width;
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
				Ring({}, R, 0, PI * 2, UnitSize * 2.4, {255, 255, 255, 35. / 255});
				Ring({}, R, -PI / 2, 2 * PI * Unit(i ? D.m_Map : D.m_Track), UnitSize * (i ? 2.7 : 2.4), Inner ? Mix(D.m_Tone, {255, 255, 255}, .72) : D.m_Tone);
			}
			Timer(F, D, -1);
			Timer(F, D, 1);
			if(!D.m_Line.empty() && D.m_LineAlpha > 0)
				Lyrics(F, D);
			for(int i = 0; i < 3; i++)
				Button(F.m_aButton[i], D, i);
		}
	};
	CRenderer::CRenderer(void *pContext, FResolve Resolve) : m_pImpl(std::make_unique<CImpl>(*this, pContext, Resolve)) {}
	CRenderer::~CRenderer() = default;
	double CRenderer::Measure(const std::string &Text, double Size, bool Lyrics) { return m_pImpl->Measure(Text, Size, Lyrics); }
	double CRenderer::TimerWidth(const std::string &Text) { return m_pImpl->TimerWidth(Text); }
	double CRenderer::FieldsWidth(const SParams &V, const SDisplay &D) { return m_pImpl->FieldsWidth(V, D); }
	void CRenderer::Paint(const SLayout &F, const SDisplay &D) { m_pImpl->Paint(F, D); }
}
