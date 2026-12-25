#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_MUSIC_PLAYER_MODERN_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_MUSIC_PLAYER_MODERN_LAYOUT_H

#include <algorithm>
#include <array>
#include <cmath>

namespace MusicModern
{
	constexpr double PI = 3.14159265358979323846;

	enum EShape
	{
		ORBIT,
		WINGS,
		SPECTRUM,
		SATELLITES,
		COMET
	};
	enum EField
	{
		NONE,
		TIMER,
		MAP,
		CLOCK,
		FPS,
		PING
	};

	struct SPoint
	{
		double x = 0, y = 0;
		SPoint operator+(SPoint P) const { return {x + P.x, y + P.y}; }
		SPoint operator-(SPoint P) const { return {x - P.x, y - P.y}; }
		SPoint operator*(double K) const { return {x * K, y * K}; }
		double Length() const { return std::hypot(x, y); }
		SPoint Rotate(double A) const { return {x * cos(A) - y * sin(A), y * cos(A) + x * sin(A)}; }
		bool operator==(const SPoint &) const = default;
	};

	struct SRect
	{
		double x, y, w, h;
		bool Contains(SPoint P) const { return P.x >= x && P.y >= y && P.x <= x + w && P.y <= y + h; }
		void Include(SPoint P, double R);
	};

	double Unit(double T);
	double Ease(double T);
	double Blend(double A, double B, double T);
	double CssEase(double X, double X1 = .25, double Y1 = .1, double X2 = .25, double Y2 = 1);
	double PhaseDuration(bool Spring, bool Open, double From);

	struct SOrbit
	{
		SPoint m_Center;
		double m_Radius, m_Tilt, m_Bend, m_Turn, m_Span, m_Font, m_Offset;
		bool m_Rigid = false;
		double Limit(double Span) const;
		SPoint Point(double D, double Offset) const;
		double Tangent(double D) const;
		SRect Bounds() const;
	};
	SOrbit OrbitPose(double Degrees, double Radius, double Half, int Field, bool Flip = true);

	struct SParams
	{
		int m_Shape = SPECTRUM;
		int m_aField[2] = {TIMER, FPS};
		int m_Size = 100, m_Scale = 100;
		bool m_OrbitFlip = true, m_Lines = true, m_Spring = true;
		bool m_TailRight = true, m_Meter = false;
		int m_MeterSize = 100;
		double m_Auto = 0, m_Lower = 0;
		double m_StatWidth = 0;
		double m_Angle = 0, m_Phase = 0, m_FieldsWidth = 0, m_LyricSpan = 0;
		double m_Width = 1440, m_Height = 900, m_X = .5, m_Y = 0;
		bool operator==(const SParams &) const = default;
	};

	struct SButton
	{
		SPoint m_Pos;
		double m_Scale, m_Opacity, m_Delay;
	};

	struct SArc
	{
		double m_Offset, m_Span, m_Theta, m_Padding, m_X = 0;
		double Radius() const { return m_Theta ? m_Span / m_Theta : 0; }
		double Depth() const { return m_Offset + m_Padding; }
		double Scale(double B, double Amount) const;
	};

	struct SLayout
	{
		SParams m_Params;
		double m_R, m_FontScale, m_Half, m_Origin, m_Slot, m_Expanded;
		double m_SatScale;
		double m_aSide[2], m_aLength[2], m_aReveal[2];
		SPoint m_aSatellite[2];
		SOrbit m_aOrbit[2];
		double m_Spread, m_H, m_B, m_Fade, m_Meta, m_Detail;
		double m_LetterScale, m_Scale;
		SArc m_LowerArc;
		double m_Meter, m_BarHeight, m_Tail, m_SecondWing, m_Gap, m_Info, m_Row;
		SPoint m_Disc;
		SPoint m_Anchor, m_Center;
		SRect m_Hit, m_Editor, m_Reserve;
		SButton m_aButton[3];
		SPoint Local(SPoint P) const { return (P - m_Center) * (1 / m_Scale); }
		SPoint Screen(SPoint P) const { return m_Center + P * m_Scale; }
		SRect Screen(SRect Rect) const;
		int ButtonAt(SPoint P) const;
	};

	constexpr double TOP_MARGIN = 2. / 300;
	SLayout Layout(const SParams &Params);
}
#endif
