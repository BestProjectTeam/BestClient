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

	SOrbit OrbitPose(double Degrees, double Radius, double Half, int Field, bool Flip)
	{
		const double A = Degrees * PI / 180, X = cos(A), Y = sin(A);
		const double Turn = Y < 0 ? 1. : -1., Bend = Flip ? Ease((std::abs(Y) - .08) / .63) : 1.;
		const double Tilt = atan2(Turn * X, std::abs(Y)) * Bend;
		const double D = Radius + 25 * (1 - Bend) + 7 * sin(PI * Bend);
		const double Font = std::clamp(Radius * .27, 10., 13.);
		SOrbit O = {{D * X, D * Y}, Radius, Tilt, Bend, Turn, Blend(22, (Half + 14) * .77, Bend), Font, Font * .36};
		O.m_Rigid = !Flip;
		O.m_Font = std::min(Font, 2 * O.Limit(O.m_Span + 7) * (1 - Turn * O.m_Offset * Bend / Radius) / (Field == FPS ? 4.7 : 3.85));
		return O;
	}
	double SOrbit::Limit(double Span) const
	{
		return !m_Rigid && m_Bend > 0 ? std::min(Span, (1.43 - std::abs(m_Tilt)) * m_Radius / m_Bend) : Span;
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
		{
			for(int i = -1; i <= 1; i++)
				Box.Include(Point(std::clamp((i * PI / 2 - m_Tilt) * m_Radius / (m_Bend * m_Turn), -End, End), 0), 11);
		}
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

	double SArc::Scale(double B, double Amount) const
	{
		const double Width = Radius() * sin(m_Theta);
		const double EndY = m_Offset - Radius() * (1 - cos(m_Theta));
		return Blend(B / std::max(hypot(Width, EndY) + m_Padding, Depth()), 1, Amount);
	}

	SLayout Layout(const SParams &V)
	{
		SLayout F{};
		F.m_Params = V;
		const int Shape = V.m_Shape;
		const bool Orbit = Shape == ORBIT, Sat = Shape == SATELLITES, Detached = Orbit || Sat;
		const bool Info = V.m_aField[0] || V.m_aField[1];
		const double Lower = V.m_Lower, Upper = V.m_Upper;
		const double R = F.m_R = V.m_Size / 123., A = F.m_Half = 33 * R;
		F.m_FontScale = std::clamp(V.m_Size / 105., .72, 1.);
		const double Bottom = A + (Detached ? 10 : 14), Width = A + (Detached ? 10 : 18);
		const double Tilt = Detached ? .97 : (Shape == WINGS ? .71 : .8), Radius = Width / sin(Tilt);
		F.m_SatScale = .65 * A / 30;
		F.m_Origin = A + (Sat ? 32 : (Orbit ? 21 : 16));
		F.m_Slot = std::max(116., std::round(V.m_FieldsWidth) + 2);
		F.m_Expanded = F.m_Origin + F.m_Slot + (Shape == WINGS ? 32 : (Sat ? 23 : 19));
		const double TimerOffset = 6.5, TimerPadding = V.m_Lines ? 10 : 8;
		const double TimerDepth = TimerOffset + TimerPadding;
		double Top = A + TimerDepth * Upper, Base = A + Blend(Bottom + 10 - A, TimerDepth, V.m_TimerMix) * Lower;
		const double Side = A + std::max(TimerDepth * Upper, Blend(Width + 11 - A, TimerDepth, V.m_TimerMix) * Lower);
		for(int i = 0; i < 2; i++)
		{
			const int Field = V.m_aField[i];
			double End = A;
			if(!Detached && Field)
				End += (Field == FPS ? 119 : 105) + (Shape == WINGS ? 10 : 0);
			F.m_aSide[i] = std::max(Side, End);
		}
		if(Detached && Info)
		{
			const double EndY = Bottom - Radius * (1 - cos(Tilt));
			const double Reach = hypot(Width, EndY) + 10 - A;
			const double Down = Lower * Blend(Reach, TimerDepth, V.m_TimerMix);
			const double Up = Upper * TimerDepth;
			const double Ball = 30 * F.m_SatScale;
			const double SatelliteRadius = std::max(A * 1.82, A + Ball + 3);
			for(int i = 0; i < 2; i++)
			{
				if(!V.m_aField[i])
					continue;
				const double Degrees = V.m_Angle + (i ? 0 : 180) + (Orbit ? 45 : 0);
				const SPoint Dir = SPoint{1, 0}.Rotate(Degrees * PI / 180);
				SRect Box;
				if(Orbit)
				{
					const double Start = V.m_OrbitFlip ? -.33 : -.98;
					const double End = V.m_OrbitFlip ? .24 : -.23;
					auto Lift = [&](double Y) { return Ease((Y - Start) / (End - Start)); };
					const double Both = std::min(Down, Up);
					const double Facing = Down >= Up ? Dir.y : -Dir.y;
					const double LiftAmount = Both + std::abs(Down - Up) * Lift(Facing);
					const double Shoulder = std::max(0., 24 - EndY) * Ease((Facing + 1) / .32) * (1 - Ease((Facing + .44) / .55));
					const double Clearance = LiftAmount + Shoulder * std::abs(Down - Up) / Reach;
					auto &O = F.m_aOrbit[i];
					O = OrbitPose(Degrees, A + 14 + Clearance, A, V.m_aField[i], V.m_OrbitFlip);
					Box = O.Bounds();
				}
				else
				{
					auto Lift = [&](double Y) {
						const double Support = Y > cos(Tilt) ? Radius + (Bottom - Radius) * Y : Width * std::abs(Dir.x) + EndY * Y;
						const double Delta = Support + 10 - A;
						return std::max(0., Delta) + 1.5 * pow(Unit(1 - std::abs(Delta) / 6), 2);
					};
					const double Below = Blend(Lift(Dir.y), TimerDepth * Ease((Dir.y + .5) / .95), V.m_TimerMix);
					const double Clearance = std::max(Lower * Below, Up * Ease((.5 - Dir.y) / .95));
					const auto C = F.m_aSatellite[i] = Dir * (SatelliteRadius + Clearance);
					Box = {C.x - Ball, C.y - Ball, Ball * 2, Ball * 2};
				}
				F.m_aSide[0] = std::max(F.m_aSide[0], -Box.x);
				F.m_aSide[1] = std::max(F.m_aSide[1], Box.x + Box.w);
				Top = std::max(Top, -Box.y);
				Base = std::max(Base, Box.y + Box.h);
			}
			const double Sweep = Orbit ? A + (V.m_OrbitFlip ? 26.5 : 25.) : SatelliteRadius + Ball;
			const double Guard = Orbit ? (V.m_OrbitFlip ? std::max(0., 24 - EndY) : 14 + std::max(0., 24 - EndY)) : 0;
			const double Horizontal = Orbit && V.m_OrbitFlip ? A + 73 : Sweep;
			const double Envelope = Horizontal + std::max(Up, Down) + (Orbit && !V.m_OrbitFlip ? std::max(0., 24 - EndY) * std::abs(Down - Up) / Reach : 0);
			for(double &Extent : F.m_aSide)
				Extent = Blend(Extent, std::max(Extent, Envelope), V.m_Auto);
			Top = Blend(Top, std::max(Top, Sweep + Up + Guard / Reach * std::max(0., Down - Up)), V.m_Auto);
			Base = Blend(Base, std::max(Base, Sweep + Down + Guard / Reach * std::max(0., Up - Down)), V.m_Auto);
		}
		const double W = V.m_Width, H = V.m_Height, P = V.m_Phase;
		const double Overshoot = V.m_Spring ? 4 * 1.45 * 1.45 * 1.45 / (27 * 2.45 * 2.45) : 0;
		const double Peak = F.m_Expanded + std::max(5., Overshoot * (F.m_Expanded - A));
		const double Full = Top + Base;
		const double S = F.m_Scale = std::max(.001, std::min({V.m_Scale / 100. * std::clamp(H / 860., .84, 1.12), (W - 24) / (2 * Peak), (H - 16) / std::max(Full + 8, Top + A + 100 + 42 * Lower)}));
		auto Clamp = [](double X, double L, double U) { return U < L ? (L + U) * .5 : std::clamp(X, L, U); };
		const double Cx = Clamp(W * V.m_X, 12 + S * F.m_aSide[0], W - 12 - S * F.m_aSide[1]);
		const double Cy = Clamp((TOP_MARGIN + V.m_Y) * H, 2, H - 12 - S * Full);
		F.m_Anchor = {Cx, Cy};
		F.m_Editor = {Cx - F.m_aSide[0] * S, Cy, (F.m_aSide[0] + F.m_aSide[1]) * S, Full * S};
		auto Smooth = [&](double Start, double End) { return Ease((P - Start) / (End - Start)); };
		auto Spring = [&](double Start, double End) {
			double T = Unit((P - Start) / (End - Start)) - 1;
			return V.m_Spring ? 1 + T * T * (2.45 * T + 1.45) : Ease(T + 1);
		};
		const double Spread = F.m_Spread = Spring(0, .84);
		F.m_Meta = Smooth(.19 + ((Detached || !V.m_aField[0]) ? .16 * Lower : 0), .54);
		F.m_Detail = Smooth(.37, .63);
		F.m_Fade = Smooth(0, Blend(.26, .15, Lower));
		const double WidthT = Detached ? Blend(Spread, Spring(.15, .77), Lower) : Spread;
		const double B = F.m_B = A + 3 * Spread, Middle = Top + B - A;
		F.m_H = Blend(std::max(14., 18.5 * R), std::max(19., 26 * R), Spread);
		for(int i = 0; i < 2; i++)
		{
			F.m_aLength[i] = Blend(F.m_aSide[i], F.m_Expanded, WidthT);
			F.m_aReveal[i] = (Detached || !V.m_aField[i]) ? (Detached ? Blend(Smooth(0, .33), Smooth(.14, .37), Lower) : Smooth(0, .33)) : 1;
		}
		const double T = F.m_Straight = Smooth(.23, .60), Span = Radius * Tilt;
		const double LyricSpan = Blend(Span, V.m_LyricSpan > 0 ? V.m_LyricSpan : Span, T);
		const double LyricTheta = Blend(Tilt * Span / LyricSpan, .0001, T);
		F.m_TimerSize = Blend(std::clamp(15.5 / S, 14.5, 16.), 16, T);
		const double TimerRadius = Blend(A + TimerOffset, B + 9, T);
		const double TimerSpan = std::min(V.m_TimerWidth * F.m_TimerSize * .5 + 2, Blend(TimerRadius * 1.02, 76, T));
		const double TimerTheta = Blend(TimerSpan / TimerRadius, .0001, T);
		F.m_UpperArc = {TimerRadius, TimerSpan, TimerTheta, Blend(TimerPadding, 11, T), 1};
		const double Mix = V.m_TimerMix;
		F.m_LowerArc = {Blend(Blend(Bottom, B + 14, T), TimerRadius, Mix), Blend(LyricSpan, TimerSpan, Mix),
			Blend(LyricTheta, TimerTheta, Mix), Blend(Blend(10, 13, T), F.m_UpperArc.m_Padding, Mix), Mix};
		F.m_LetterScale = Blend(std::clamp(11.5 / S, 10.5, 12.5) / 14, 1, T);
		const double Z = std::clamp(.9 * R, .76, 1.), Y = B + 31 * Z + 42 * Lower;
		const double Dx = Clamp(Cx, 12 + S * F.m_Expanded, W - 12 - S * F.m_Expanded) - Cx;
		const double Dy = std::min(0., H - Cy - S * (A + Top + 74 + 32 * Lower) - 12);
		F.m_Hit = {-F.m_aLength[0], -Middle, F.m_aLength[0] + F.m_aLength[1], std::max(Blend(Full, Middle + Y + 28, Smooth(.28, .70)), Full - Dy * Spread / S)};
		F.m_Reserve = {-F.m_aSide[0], -Middle, F.m_aSide[0] + F.m_aSide[1], Full};
		for(int i = 0; i < 2; i++)
			if(F.m_aReveal[i] > 0)
			{
				const double End = (i ? 1 : -1) * F.m_aLength[i] * F.m_aReveal[i];
				const double Offset = Orbit ? (i ? 6 : -6) * Spread * (1 - Lower) : 0;
				const double Lift = Shape == WINGS ? B * (.38 - .24 * Spread) : 0;
				F.m_Reserve.Include({End, Offset - F.m_H - Lift}, 0);
				F.m_Reserve.Include({End, Offset + F.m_H}, 0);
			}
		if(F.m_Meta > 0)
			F.m_Reserve.Include({-F.m_Origin - F.m_Slot, 0}, 0);
		if(F.m_Detail > 0)
			F.m_Reserve.Include({F.m_Origin + F.m_Slot, 0}, 0);
		F.m_Reserve.Include({0, 0}, B);
		for(int Sign : {-1, 1})
		{
			const double Amount = Sign < 0 ? Upper : Lower;
			if(Amount <= 0)
				continue;
			const auto &Arc = F.Arc(Sign);
			const double Scale = Arc.Scale(B, Amount);
			const double Edge = (Arc.Radius() + Arc.m_Padding) * sin(Arc.m_Theta);
			F.m_Reserve.Include({0, Sign * Arc.Depth() * Scale}, 0);
			for(int i = 0; i < 2; i++)
				F.m_Reserve.Include({(i ? 1 : -1) * (Edge + 24) * Scale * T, 0}, 0);
		}
		for(int i = 0; i < 3; i++)
		{
			const bool Central = i == 1;
			const double Delay = (Central ? .44 : .61) + .14 * Lower, K = Spring(Delay, Central ? .94 : 1);
			auto &Btn = F.m_aButton[i];
			Btn = {{(i - 1) * 79 * Z, Blend(Blend(F.m_H, B + 51, Lower), Y - (Central ? 0 : 13 * Z), K)}, Z * (.62 + .38 * K), Smooth(Delay, Delay + .19), Delay};
			if(Btn.m_Opacity > 0)
				F.m_Reserve.Include(Btn.m_Pos, Btn.m_Scale * (Central ? 24 : 21));
		}
		const auto &Box = F.m_Reserve;
		F.m_Center = {Clamp(Cx + Dx * Spread, 12 - S * Box.x, W - 12 - S * (Box.x + Box.w)), Clamp(Cy + S * Middle + Dy * Spread, 2 - S * Box.y, H - 12 - S * (Box.y + Box.h))};
		return F;
	}
}
