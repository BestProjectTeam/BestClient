#include "music_player_modern_layout.h"

namespace MusicModern
{
	double Unit(double T) { return std::clamp(T, 0., 1.); }
	double Ease(double T)
	{
		T = Unit(T);
		return T * T * (3 - 2 * T);
	}
	double Blend(double A, double B, double T) { return A + (B - A) * T; }
	double CssEase(double X, double X1, double Y1, double X2, double Y2)
	{
		if(X <= 0 || X >= 1)
			return Unit(X);
		auto Cubic = [](double A, double B, double T) { return T * (3 * (1 - T) * (A * (1 - T) + B * T) + T * T); };
		double Lo = 0, Hi = 1;
		for(int i = 0; i < 18; i++)
		{
			double T = (Lo + Hi) * .5;
			if(Cubic(X1, X2, T) < X)
				Lo = T;
			else
				Hi = T;
		}
		return Cubic(Y1, Y2, (Lo + Hi) * .5);
	}

	double PhaseDuration(bool Spring, bool Open, double From)
	{
		return (Spring ? (Open ? 440 : 320) : (Open ? 540 : 400)) * (.48 + .52 * std::abs(double(Open) - From));
	}

	void SRect::Include(SPoint P, double R)
	{
		const double Right = std::max(x + w, P.x + R), Bottom = std::max(y + h, P.y + R);
		x = std::min(x, P.x - R);
		y = std::min(y, P.y - R);
		w = Right - x;
		h = Bottom - y;
	}

	SOrbit OrbitPose(double Degrees, double Radius, double Half, int Field)
	{
		const double A = Degrees * PI / 180, X = cos(A), Y = sin(A);
		const double Turn = Y < 0 ? 1. : -1., Bend = Ease((std::abs(Y) - .08) / .63);
		const double Tilt = atan2(Turn * X, std::abs(Y)) * Bend;
		const double D = Radius + 25 * (1 - Bend) + 7 * sin(PI * Bend);
		const double Font = std::clamp(Radius * .27, 10., 13.);
		SOrbit O = {{D * X, D * Y}, Radius, Tilt, Bend, Turn, Blend(22, (Half + 14) * .77, Bend), Font, Font * .36};
		O.m_Font = std::min(Font, 2 * O.Limit(O.m_Span + 7) * (1 - Turn * O.m_Offset * Bend / Radius) / (Field == FPS ? 4.7 : 3.85));
		return O;
	}
	double SOrbit::Limit(double Span) const
	{
		return m_Bend > 0 ? std::min(Span, (1.43 - std::abs(m_Tilt)) * m_Radius / m_Bend) : Span;
	}
	double SOrbit::Tangent(double D) const { return m_Tilt + m_Turn * D * m_Bend / m_Radius; }
	SPoint SOrbit::Point(double D, double Offset) const
	{
		if(!m_Bend)
			return m_Center + SPoint{D, Offset};
		const double A = D * m_Bend / m_Radius, R = m_Radius / m_Bend - m_Turn * Offset;
		return m_Center + SPoint{R * sin(A), Offset + m_Turn * R * (1 - cos(A))}.Rotate(m_Tilt);
	}
	SRect SOrbit::Bounds() const
	{
		const double End = Limit(m_Span);
		SRect Box = {m_Center.x, m_Center.y, 0, 0};
		Box.Include(Point(-End, 0), 11);
		Box.Include(Point(End, 0), 11);
		if(m_Bend)
			Box.Include(Point(std::clamp(-m_Tilt * m_Radius / (m_Bend * m_Turn), -End, End), 0), 11);
		return Box;
	}

	SRect SLayout::Screen(SRect Rect) const
	{
		return {m_Center.x + m_Scale * Rect.x, m_Center.y + m_Scale * Rect.y, Rect.w * m_Scale, Rect.h * m_Scale};
	}
	int SLayout::ButtonAt(SPoint P) const
	{
		for(int i = 0; i < 3; i++)
		{
			const auto &Btn = m_aButton[i];
			if(m_Params.m_Phase > Btn.m_Delay + .10 && (P - Btn.m_Pos).Length() <= Btn.m_Scale * (i == 1 ? 24 : 21))
				return i;
		}
		return -1;
	}

	SLayout Layout(const SParams &V)
	{
		SLayout F{};
		F.m_Params = V;
		const int Shape = V.m_Shape;
		const bool Orbit = Shape == ORBIT, Sat = Shape == SATELLITES, Detached = Orbit || Sat;
		const bool Info = V.m_aField[0] || V.m_aField[1], Lyrics = V.m_Lyrics;
		const double R = F.m_R = V.m_Size / 123., A = F.m_Half = 33 * R;
		F.m_FontScale = std::clamp(V.m_Size / 105., .72, 1.);
		const double Bottom = A + (Detached ? 10 : 14), Width = A + (Detached ? 10 : 18);
		const double Tilt = Detached ? .97 : Shape == WINGS ? .71 :
								      .8,
			     Radius = Width / sin(Tilt);
		const double Clearance = Lyrics ? hypot(Width, Bottom - Radius * (1 - cos(Tilt))) + 11 : A;
		F.m_SatScale = .65 * A / 30;
		F.m_SatRadius = std::max(A * 1.82, Clearance + 30 * F.m_SatScale + 1);
		const double Extent = F.m_SatRadius + 30 * F.m_SatScale;
		const double Ro = F.m_OrbitRadius = Clearance + 14;
		F.m_Pad = !Info ? 0 : Orbit ? Ro + 13 - A :
			      Sat           ? Extent - A :
					      0;
		F.m_Footer = Lyrics ? std::max(0., Bottom - A - F.m_Pad + 11) : 0;
		F.m_Origin = A + (Sat ? 32 : Orbit ? 21 :
						     16);
		F.m_Slot = std::max(116., std::round(V.m_FieldsWidth) + 2);
		F.m_Expanded = F.m_Origin + F.m_Slot + (Shape == WINGS ? 32 : Sat ? 23 :
										    19);
		for(int i = 0; i < 2; i++)
		{
			const int Field = V.m_aField[i];
			double Side = A;
			if(Orbit && V.m_Auto && Info)
				Side = Ro + 59;
			else if(Sat && Info)
				Side = Extent;
			else if(!Detached && Field)
				Side += (Field == FPS ? 119 : 105) + (Shape == WINGS ? 10 : 0);
			F.m_aSide[i] = std::max(Side, Lyrics ? Width + 11 : 0.);
		}
		for(int i = 0; i < 2; i++)
		{
			if(Orbit && V.m_aField[i])
			{
				auto &O = F.m_aOrbit[i];
				O = OrbitPose(V.m_Angle + (i ? 45 : 225), Ro, A, V.m_aField[i]);
				if(!V.m_Auto)
				{
					auto Box = O.Bounds();
					F.m_aSide[0] = std::max(F.m_aSide[0], -Box.x);
					F.m_aSide[1] = std::max(F.m_aSide[1], Box.x + Box.w);
				}
			}
			if(Sat)
				F.m_aSatellite[i] = SPoint{(i ? 1 : -1) * F.m_SatRadius, 0}.Rotate(V.m_Angle * PI / 180);
		}
		const double W = V.m_Width, H = V.m_Height, P = V.m_Phase;
		const double Overshoot = V.m_Spring ? 4 * 1.45 * 1.45 * 1.45 / (27 * 2.45 * 2.45) : 0;
		const double Peak = F.m_Expanded + std::max(5., Overshoot * (F.m_Expanded - std::min(F.m_aSide[0], F.m_aSide[1])));
		const double S = F.m_Scale = std::max(.001, std::min({V.m_Scale / 100. * std::clamp(H / 860., .84, 1.12), (W - 24) / (2 * Peak), (H - 30) / (195 + F.m_Pad + (V.m_LyricsEnabled ? 38 : 0))}));
		const double Compact = 2 * (A + F.m_Pad), Full = Compact + F.m_Footer;
		const double Limit = Orbit && Info ? Ro + 62 : 0;
		auto Clamp = [](double X, double L, double U) { return U < L ? (L + U) * .5 : std::clamp(X, L, U); };
		const double Cx = Clamp(W * V.m_X, 12 + S * std::max(F.m_aSide[0], Limit), W - 12 - S * std::max(F.m_aSide[1], Limit));
		const double Cy = Clamp(std::round(.047 * H) + V.m_Y * H, 10, H - 12 - S * Full);
		F.m_Anchor = {Cx, Cy};
		F.m_Editor = {Cx - F.m_aSide[0] * S, Cy, (F.m_aSide[0] + F.m_aSide[1]) * S, Full * S};
		auto Smooth = [&](double Start, double End) { return Ease((P - Start) / (End - Start)); };
		auto Spring = [&](double Start, double End) {
			double T = Unit((P - Start) / (End - Start)) - 1;
			return V.m_Spring ? 1 + T * T * (2.45 * T + 1.45) : Ease(T + 1);
		};
		const double Spread = F.m_Spread = Spring(0, .84);
		F.m_Meta = Smooth(Lyrics && (Detached || !V.m_aField[0]) ? .35 : .19, .54);
		F.m_Detail = Smooth(.37, .63);
		F.m_Fade = Smooth(0, Lyrics ? .15 : .26);
		const double WidthT = Lyrics && Detached ? Spring(.15, .77) : Spread;
		const double B = F.m_B = A + 3 * Spread, Middle = F.m_Pad + B;
		F.m_H = Blend(std::max(14., 18.5 * R), std::max(19., 26 * R), Spread);
		for(int i = 0; i < 2; i++)
		{
			F.m_aLength[i] = Blend(F.m_aSide[i], F.m_Expanded, WidthT);
			F.m_aReveal[i] = (Detached || !V.m_aField[i]) ? (Lyrics && Detached ? Smooth(.14, .37) : Smooth(0, .33)) : 1;
		}
		const double T = F.m_Straight = Smooth(.23, .60), Span = Radius * Tilt;
		F.m_Bottom = Blend(Bottom, B + 14, T);
		F.m_Span = Blend(Span, V.m_LyricSpan > 0 ? V.m_LyricSpan : Span, T);
		F.m_Theta = Blend(Tilt * Span / F.m_Span, .0001, T);
		F.m_LetterScale = Blend(std::clamp(11.5 / S, 10.5, 12.5) / 14, 1, T);
		const double Z = std::clamp(.9 * R, .76, 1.), Y = B + 31 * Z + (Lyrics ? 42 : 0);
		const double Dx = Clamp(Cx, 12 + S * F.m_Expanded, W - 12 - S * F.m_Expanded) - Cx;
		const double Dy = std::min(0., H - Cy - S * (2 * A + F.m_Pad + 74 + (Lyrics ? 32 : 0)) - 12);
		F.m_Hit = {-F.m_aLength[0], -Middle, F.m_aLength[0] + F.m_aLength[1], std::max(Blend(Full, Middle + Y + 28, Smooth(.28, .70)), Compact - Dy * Spread / S)};
		F.m_Reserve = {-F.m_aSide[0], -Middle, F.m_aSide[0] + F.m_aSide[1], Full};
		for(int i = 0; i < 2; i++)
			if(F.m_aReveal[i] > 0)
			{
				const double End = (i ? 1 : -1) * F.m_aLength[i] * F.m_aReveal[i];
				const double Offset = Orbit && !Lyrics ? (i ? 6 : -6) * Spread : 0;
				const double Lift = Shape == WINGS ? B * (.38 - .24 * Spread) : 0;
				F.m_Reserve.Include({End, Offset - F.m_H - Lift}, 0);
				F.m_Reserve.Include({End, Offset + F.m_H}, 0);
			}
		if(F.m_Meta > 0)
			F.m_Reserve.Include({-F.m_Origin - F.m_Slot, 0}, 0);
		if(F.m_Detail > 0)
			F.m_Reserve.Include({F.m_Origin + F.m_Slot, 0}, 0);
		F.m_Reserve.Include({0, 0}, Orbit && P > .2 ? B + 4 : B);
		if(Lyrics)
			F.m_Reserve.Include({0, F.m_Bottom + Blend(10, 13, T)}, 0);
		for(int i = 0; i < 3; i++)
		{
			const bool Central = i == 1;
			const double Delay = (Central ? .44 : .61) + (Lyrics ? .14 : 0), K = Spring(Delay, Central ? .94 : 1);
			auto &Btn = F.m_aButton[i];
			Btn = {{(i - 1) * 79 * Z, Blend(Lyrics ? B + 51 : F.m_H, Y - (Central ? 0 : 13 * Z), K)}, Z * (.62 + .38 * K), Smooth(Delay, Delay + .19), Delay};
			if(Btn.m_Opacity > 0)
				F.m_Reserve.Include(Btn.m_Pos, Btn.m_Scale * (Central ? 24 : 21));
		}
		const auto &Box = F.m_Reserve;
		F.m_Center = {Clamp(Cx + Dx * Spread, 12 - S * Box.x, W - 12 - S * (Box.x + Box.w)), Clamp(Cy + S * Middle + Dy * Spread, 10 - S * Box.y, H - 12 - S * (Box.y + Box.h))};
		return F;
	}
}
