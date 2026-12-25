#include "music_player_modern.h"

#include <base/str.h>
#include <base/time.h>

#include <engine/image.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/gameclient.h>
#include <game/localization.h>

namespace MusicModern
{
	CUIRect ToHud(IGraphics *pGraphics, SRect Rect)
	{
		const double X = 300. * pGraphics->ScreenAspect() / std::max(1, pGraphics->ScreenWidth()), Y = 300. / std::max(1, pGraphics->ScreenHeight());
		return {(float)(Rect.x * X), (float)(Rect.y * Y), (float)(Rect.w * X), (float)(Rect.h * Y)};
	}

	static double NowMs() { return (double)time_get() * 1000 / time_freq(); }

	static SParams Settings(IGraphics *pGraphics)
	{
		SParams V;
		V.m_Width = std::max(1, pGraphics->ScreenWidth());
		V.m_Height = std::max(1, pGraphics->ScreenHeight());
		V.m_X = g_Config.m_BcMusicPlayerModernAnchorX / 500000.;
		V.m_Y = g_Config.m_BcMusicPlayerModernAnchorY / 300000.;
		V.m_Shape = g_Config.m_BcMusicPlayerModernShape;
		V.m_Size = g_Config.m_BcMusicPlayerModernSize;
		V.m_Scale = g_Config.m_BcMusicPlayerModernScale;
		V.m_Spring = g_Config.m_BcMusicPlayerModernMotion != 0;
		V.m_TailRight = g_Config.m_BcMusicPlayerModernTailRight != 0;
		V.m_Meter = g_Config.m_BcMusicPlayerModernMeter != 0;
		V.m_MeterSize = g_Config.m_BcMusicPlayerModernMeterSize;
		V.m_Lines = g_Config.m_BcMusicPlayerModernLines != 0;
		V.m_OrbitFlip = g_Config.m_BcMusicPlayerModernOrbitFlip != 0;
		V.m_aField[0] = g_Config.m_BcMusicPlayerModernPrimary;
		V.m_aField[1] = g_Config.m_BcMusicPlayerModernSecondary;
		V.m_Auto = V.m_Shape == ORBIT ? g_Config.m_BcMusicPlayerModernOrbitAuto != 0 : g_Config.m_BcMusicPlayerModernSatAuto != 0;
		V.m_Angle = V.m_Shape == ORBIT ? g_Config.m_BcMusicPlayerModernOrbitAngle : g_Config.m_BcMusicPlayerModernSatAngle;
		return V;
	}
	CPlayer::CPlayer(ITextRender *pText) : m_Renderer(pText, [](void *p, int C, FT_FaceRec_ **ppFace) { return static_cast<ITextRender *>(p)->ResolveFontGlyph(C, ppFace); })
	{
		for(auto &Zoom : m_aZoom)
			Zoom.m_From = Zoom.m_To = 1;
	}
	void CPlayer::Release(IGraphics *pGraphics)
	{
		if(m_Texture.IsValid())
			pGraphics->UnloadTexture(&m_Texture);
		m_TexWidth = m_TexHeight = 0;
	}
	void CPlayer::ResetAngles()
	{
		m_Orbit = {};
		m_Sat = {};
		m_Rotating = false;
	}
	void CPlayer::SRotation::Tick(int &Angle, bool Auto, int Speed, int Direction, bool Advance, bool Drag, double Dt)
	{
		if(m_Saved < 0)
			m_Phase = Angle;
		if(Angle != m_Saved || (Drag && !m_Auto))
			m_Adjusting = true;
		else if(m_Auto && !Auto)
		{
			Angle = (int)std::round(m_Phase) % 360;
			m_Adjusting = true;
		}
		if(m_Adjusting)
		{
			const double Delta = std::remainder(Angle - m_Phase, 360.);
			m_Phase += Delta * (1 - exp(-Dt / 52));
			if(std::abs(Delta) < .02)
			{
				m_Phase = Angle;
				m_Adjusting = false;
			}
		}
		else if(Auto && Advance && !Drag)
			m_Phase += Dt * Speed * (Direction ? -1 : 1) / 1000;
		m_Phase = fmod(fmod(m_Phase, 360.) + 360, 360.);
		m_Auto = Auto;
		m_Saved = Angle;
	}
	double CPlayer::STween::Tick(double Target, double Now, double Duration, bool Linear)
	{
		double T = Unit((Now - m_Start) / Duration);
		const double Value = Blend(m_From, m_To, Linear ? T : CssEase(T));
		if(Target != m_To)
		{
			m_Start = Now;
			m_From = Value;
			m_To = Target;
		}
		return Value;
	}
	static constexpr double LYRIC_HIDE_MS = 90;

	void CPlayer::Move(bool Open, double Now)
	{
		if(m_Open == Open)
			return;
		m_Open = Open;
		m_From = m_Phase;
		m_Started = Now + (Open ? LYRIC_HIDE_MS * m_LineVisibility : 0);
		m_Duration = PhaseDuration(g_Config.m_BcMusicPlayerModernMotion != 0, Open, m_From);
		if(Open)
			m_TitleStart = Now;
	}
	SLayout CPlayer::Compact(IGraphics *pGraphics) const
	{
		auto V = Settings(pGraphics);
		V.m_Angle = m_Frame.m_Params.m_Angle;
		V.m_Auto = m_Frame.m_Params.m_Auto;
		V.m_Lower = m_Frame.m_Params.m_Lower;
		for(int i = 0; i < 2; i++)
			V.m_aStat[i] = m_Frame.m_Params.m_aStat[i];
		V.m_FieldsWidth = m_Frame.m_Params.m_FieldsWidth;
		V.m_LyricSpan = m_Span;
		return Layout(V);
	}
	static std::string TrackTime(int64_t Ms)
	{
		const int Seconds = (int)(Ms / 1000);
		char aBuf[48];
		str_format(aBuf, sizeof(aBuf), "%d:%02d", Seconds / 60, Seconds % 60);
		return aBuf;
	}
	static void FillFields(CGameClient *pGame, const SParams &V, SMedia &Media)
	{
		auto &D = Media.m_Display;
		for(int i = 0; i < 2; i++)
		{
			auto &Value = D.m_aValue[i];
			auto &Tag = D.m_aTag[i];
			switch(V.m_aField[i])
			{
			case TIMER:
				Tag = BcLocalize("TIME");
				Value = Media.m_Timer.empty() ? "—" : Media.m_Timer;
				break;
			case CLOCK:
			{
				Tag = BcLocalize("CLOCK");
				char aTime[32];
				str_timestamp_format(aTime, sizeof(aTime), "%H:%M");
				Value = aTime;
				break;
			}
			case FPS:
				Tag = "FPS";
				Value = std::to_string(pGame->m_BestClient.HudFramesPerSecond(std::max(.00001f, pGame->Client()->FrameTimeAverage())));
				break;
			case MAP:
				Tag = BcLocalize("MAP");
				Value = Media.m_MapProgress < 0 ? "—" : std::to_string(Media.m_MapProgress >= 1 ? 100 : std::min(99, (int)std::round(100 * Media.m_MapProgress))) + "%";
				break;
			case PING:
			{
				Tag = BcLocalize("PING");
				int Id = pGame->m_Snap.m_LocalClientId;
				auto *pInfo = Id >= 0 && Id < MAX_CLIENTS ? pGame->m_Snap.m_apPlayerInfos[Id] : nullptr;
				Value = pInfo ? std::to_string(std::clamp(pInfo->m_Latency, 0, 999)) : "—";
				break;
			}
			}
		}
		if(Media.m_Valid)
		{
			D.m_Time = TrackTime(Media.m_Position);
			if(Media.m_Duration > 0)
				D.m_Time += " / " + TrackTime(Media.m_Duration);
		}
		else
			D.m_Title = BcLocalize("No media");
	}
	int CPlayer::Update(CGameClient *pGame, SMedia Media, bool Interactive, SRect Preview)
	{
		auto *pGraphics = pGame->Graphics();
		auto *pUi = pGame->Ui();
		const bool InMenu = Preview.w > 0;
		const bool Editor = !InMenu && pGame->m_HudEditor.IsActive();
		const double Now = NowMs(), Dt = m_Last ? std::max(0., Now - m_Last) : 0;
		if(!m_Last)
			m_Since = Now;
		auto V = Settings(pGraphics);
		if(InMenu)
		{
			V.m_Width = Preview.w;
			V.m_Height = Preview.h;
			const double Fit = std::min(Preview.w / 580., Preview.h / 245.);
			V.m_Scale = (int)std::round(V.m_Scale * Fit / std::clamp(Preview.h / 860., .84, 1.12));
			V.m_X = .5;
			V.m_Y = 0;
		}
		auto &D = Media.m_Display;
		const bool NewTrack = Media.m_TrackKey != m_Media.m_TrackKey;
		const bool NewArt = Media.m_ArtKey != m_Media.m_ArtKey;
		FillFields(pGame, V, Media);
		if(InMenu)
			for(int i = 0; i < 2; i++)
				if(V.m_aField[i] == PING && D.m_aValue[i] == "—")
					D.m_aValue[i] = "57";
		D.m_Ring = g_Config.m_BcMusicPlayerModernRing;
		int OrbitAngle = g_Config.m_BcMusicPlayerModernOrbitAngle;
		int SatAngle = g_Config.m_BcMusicPlayerModernSatAngle;
		m_Orbit.Tick(InMenu ? OrbitAngle : g_Config.m_BcMusicPlayerModernOrbitAngle, g_Config.m_BcMusicPlayerModernOrbitAuto != 0, g_Config.m_BcMusicPlayerModernOrbitSpeed, g_Config.m_BcMusicPlayerModernOrbitDirection, V.m_Shape == ORBIT, (m_Rotating && V.m_Shape == ORBIT) || pUi->ActiveItem() == &g_Config.m_BcMusicPlayerModernOrbitAngle, Dt);
		m_Sat.Tick(InMenu ? SatAngle : g_Config.m_BcMusicPlayerModernSatAngle, g_Config.m_BcMusicPlayerModernSatAuto != 0, g_Config.m_BcMusicPlayerModernSatSpeed, g_Config.m_BcMusicPlayerModernSatDirection, V.m_Shape == SATELLITES, (m_Rotating && V.m_Shape == SATELLITES) || pUi->ActiveItem() == &g_Config.m_BcMusicPlayerModernSatAngle, Dt);
		V.m_Angle = V.m_Shape == ORBIT ? m_Orbit.m_Phase : (V.m_Shape == SATELLITES ? m_Sat.m_Phase : 0);
		if(!V.m_OrbitFlip && V.m_Shape == ORBIT && m_Last && m_Frame.m_Params.m_Shape == ORBIT)
		{
			const double Delta = std::abs(std::remainder(V.m_Angle - m_Frame.m_Params.m_Angle, 360.));
			const double Distance = std::abs(std::remainder(V.m_Angle + 45, 180.));
			const double FadeRange = std::min(24., Delta * 190 / std::max(.01, Dt));
			const double Target = FadeRange > 0 ? Ease(Distance / FadeRange) : 1;
			const double Previous = m_Media.m_Display.m_OrbitAlpha;
			D.m_OrbitAlpha = std::clamp(Target, Previous - Dt / 85, Previous + Dt / 160);
		}
		m_Phase = Blend(m_From, m_Open ? 1 : 0, Unit((Now - m_Started) / m_Duration));
		if(InMenu)
			Move(Interactive, Now);
		else if(!Interactive)
		{
			m_Pinned = false;
			m_CloseAt = 0;
			m_Pressed = -1;
			Move(false, Now);
			if(Editor)
				m_Phase = m_From = 0;
		}
		V.m_Phase = m_Phase;
		const bool HasLine = !D.m_Line.empty();
		if(!m_Last || m_Frame.m_Params.m_Shape != V.m_Shape)
			m_AutoSpace = {V.m_Auto, V.m_Auto, Now};
		V.m_Auto = m_AutoSpace.Tick(V.m_Auto, Now, 320);
		if(m_Open)
			m_LineVisibility = Unit((m_Started - Now) / LYRIC_HIDE_MS);
		else if(m_Phase > 0)
			m_LineVisibility = 0;
		else
			m_LineVisibility = Unit(m_LineVisibility + (HasLine ? 1 : -1) * Dt / 230);
		const double Lyrics = V.m_Lower = Ease(m_LineVisibility);
		V.m_FieldsWidth = m_Renderer.FieldsWidth(V, D);
		if(HasLine)
		{
			if(NewTrack || D.m_Line != m_Media.m_Display.m_Line)
				m_LineStart = Now;
			D.m_LineAlpha *= Ease((Now - m_LineStart) / 170) * Ease((Lyrics - .52) / .48);
		}
		else if(Lyrics > 0 && !NewTrack)
		{
			D.m_Line = m_Media.m_Display.m_Line;
			D.m_Progress = m_Media.m_Display.m_Progress;
			D.m_LineAlpha = std::min(m_Media.m_Display.m_LineAlpha * exp(-Dt / 90), Ease((Lyrics - .52) / .48));
		}
		if(NewTrack)
		{
			m_Track = {};
			m_MetaStart = m_TitleStart = Now;
			m_MetaDirection = m_Step;
			m_Step = 1;
		}
		if(NewArt)
		{
			m_ArtStart = Now;
			m_ArtAngle = m_Return = 0;
		}
		const bool Spin = g_Config.m_BcMusicPlayerModernSpin != 0;
		if(!Spin && m_Spin)
		{
			m_Return = fmod(m_ArtAngle + 540, 360.) - 180;
			m_ReturnStart = Now;
		}
		if(Spin && D.m_Playing && !NewArt)
			m_ArtAngle = fmod(m_ArtAngle + Dt * .024, 360.);
		if(!Spin)
			m_ArtAngle = m_Return * (1 - Ease((Now - m_ReturnStart) / 380));
		m_Spin = Spin;
		if(!m_Last)
			m_ToneFrom = m_ToneTarget = D.m_Tone;
		if(D.m_Tone != m_ToneTarget)
		{
			m_ToneFrom = m_Media.m_Display.m_Tone;
			m_ToneTarget = D.m_Tone;
			m_ToneStart = Now;
		}
		D.m_Tone = Mix(m_ToneFrom, m_ToneTarget, CssEase((Now - m_ToneStart) / 350));
		const double Track = Media.m_Duration > 0 ? Unit((double)Media.m_Position / Media.m_Duration) : 0;
		if(Track <= 0 || !Media.m_Valid)
			m_Track = {};
		if(Media.m_MapProgress <= 0 || Media.m_MapProgress < m_Media.m_MapProgress)
			m_Map = {Unit(Media.m_MapProgress), Unit(Media.m_MapProgress), Now};
		D.m_Track = m_Track.Tick(Track, Now, 160, true);
		D.m_Map = m_Map.Tick(Unit(Media.m_MapProgress), Now, 160, true);
		D.m_MetaAlpha = Unit((Now - m_MetaStart) / 240);
		D.m_MetaShift = (1 - D.m_MetaAlpha) * 10 * m_MetaDirection;
		if(Lyrics > 0 && (HasLine || !m_Span) && V.m_Shape != ORBIT && V.m_Shape != SATELLITES)
		{
			const double Target = std::clamp(m_Renderer.Measure(D.m_Line, 14, true) * .5 + 2, 12., 144.);
			m_Span = !m_Span || std::abs(m_Span - Target) < .05 ? Target : Blend(m_Span, Target, 1 - exp(-Dt / 68));
		}
		if(!Lyrics)
		{
			m_Span = 0;
			D.m_Line.clear();
			D.m_LineAlpha = D.m_Progress = 0;
		}
		V.m_LyricSpan = m_Span;
		m_Frame = Layout(V);
		if(InMenu)
		{
			const auto &F = m_Frame;
			const double Top = F.m_Center.y - F.m_Anchor.y;
			const double Bottom = F.m_Editor.h - Top;
			const double OpenBottom = (F.m_Half + 62) * F.m_Scale;
			const double Y = (Preview.h + Top - Blend(Bottom, OpenBottom, Ease(m_Phase))) * .5;
			const double Offset = (F.m_aLength[0] - F.m_aLength[1]) * .5 * F.m_Scale;
			m_Frame.m_Center = {Preview.x + Preview.w * .5 + Offset, Preview.y + Y};
			Interactive = false;
		}
		if(D.m_Ring == 0)
			D.m_Map = 0;
		if(D.m_Ring == 1)
			D.m_Track = 0;
		const double Circumference = 2 * PI * 37 * 61 / 80 * m_Frame.m_R * m_Frame.m_Scale;
		if(D.m_Track > 0 && D.m_Track != Track && std::abs(D.m_Track - m_Painted.m_Track) * Circumference < 1. / 32)
			D.m_Track = m_Painted.m_Track;
		const auto Mouse = pUi->UpdatedMousePos();
		const auto Point = m_Frame.Local({Mouse.x * V.m_Width / std::max(1, pGraphics->WindowWidth()), Mouse.y * V.m_Height / std::max(1, pGraphics->WindowHeight())});
		const int Button = Interactive && m_Open ? m_Frame.ButtonAt(Point) : -1;
		const bool Hover = Interactive && (Button >= 0 || m_Frame.m_Hit.Contains(Point));
		const bool Down = pGame->Input()->KeyIsPressed(KEY_MOUSE_1);
		int Command = -1;
		if(Hover)
		{
			m_CloseAt = 0;
			Move(true, Now);
			if(!pGame->m_Chat.IsActive() && pGame->Input()->KeyPress(KEY_RETURN))
				m_Pinned = !m_Pinned;
			if(Down && !m_Down)
			{
				if(Button < 0)
					m_Pinned = !m_Pinned;
				else if(D.m_aEnabled[Button])
					m_Pressed = Button;
			}
			if(!Down && m_Down && Button >= 0 && m_Pressed == Button && D.m_aEnabled[Button])
			{
				Command = Button;
				if(Button != 1)
					m_Step = Button - 1;
			}
		}
		else if(Interactive)
		{
			if(Down && !m_Down)
				m_Pinned = false;
			if(!m_CloseAt)
				m_CloseAt = Now + 305;
			if(Now >= m_CloseAt && !m_Pinned)
				Move(false, Now);
		}
		if(Interactive && !pGame->m_Chat.IsActive() && pGame->Input()->KeyPress(KEY_ESCAPE))
		{
			m_Pinned = false;
			m_Pressed = -1;
			Move(false, Now);
		}
		m_Down = Down;
		if(!Down)
			m_Pressed = -1;
		for(int i = 0; i < 3; i++)
		{
			const bool Hot = m_Open && Button == i && D.m_aEnabled[i];
			D.m_aHover[i] = m_aHover[i].Tick(Hot, Now, i == 1 ? 180 : 160);
			D.m_aZoom[i] = m_aZoom[i].Tick(Hot ? (m_Pressed == i ? .84 : 1.14) : 1, Now, 150);
		}
		const double Overflow = std::max(0., m_Renderer.Measure(D.m_Title, (V.m_Shape == SPECTRUM ? 14 : 15.1) * m_Frame.m_FontScale) - m_Frame.m_Slot);
		if(Overflow != m_Overflow)
		{
			m_TitleStart = Now;
			m_Overflow = Overflow;
		}
		if(Overflow > 0 && m_Phase > 0)
		{
			double Travel = std::max(1400., Overflow * 1000 / 18), Period = Travel + 650;
			double T = fmod(Now - m_TitleStart, 2 * Period);
			double Position = CssEase((fmod(T, Period) - 650) / Travel, .65, 0, .35, 1);
			D.m_TitleOffset = Overflow * (T >= Period ? 1 - Position : Position);
		}
		m_Media = std::move(Media);
		m_Last = Now;
		return Command;
	}

	void CPlayer::DrawArt(IGraphics *pGraphics, const SLayout &Frame, double Alpha)
	{
		const auto &Media = m_Media;
		if(!Media.m_Texture.IsValid())
			return;
		const auto C = Frame.Screen(Frame.m_Disc);
		const double Appear = CssEase((m_Last - m_ArtStart) / 270, 0, 0, .58, 1);
		const double Scale = Frame.m_Scale * Blend(.76, 1, Appear);
		const double R = (Media.m_Display.m_Ring == 2 ? 22.5 : 25) * Frame.m_R * Scale;
		const double Rotation = -m_ArtAngle * PI / 180;
		const double U = .5 * std::min(1., (double)std::max(1, Media.m_ArtHeight) / std::max(1, Media.m_ArtWidth));
		const double V = .5 * std::min(1., (double)std::max(1, Media.m_ArtWidth) / std::max(1, Media.m_ArtHeight));
		const float A = (float)(Alpha * Appear);
		const int Count = std::max(32, (int)ceil(PI * sqrt(R / .20)));
		auto Vertex = [](SPoint P) { return vec2((float)P.x, (float)P.y); };
		auto Quad = [&](SPoint P, SPoint Q, SPoint T, SPoint B) {
			IGraphics::CFreeformItem Item(Vertex(P), Vertex(Q), Vertex(T), Vertex(B));
			pGraphics->QuadsDrawFreeform(&Item, 1);
		};
		auto UV = [&](SPoint P) {
			P = P.Rotate(Rotation);
			return vec2((float)Unit(.5 + P.x * U), (float)Unit(.5 + P.y * V));
		};
		const ColorRGBA White(1, 1, 1, A), Clear(1, 1, 1, 0);
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		auto Rim = [&](double Inner, double Outer, ColorRGBA In, ColorRGBA Out) {
			pGraphics->SetColor4(In, In, Out, Out);
			SPoint P{1, 0};
			for(int i = 1; i <= Count; i++)
			{
				SPoint Q = SPoint{1, 0}.Rotate(2 * PI * i / Count);
				Quad(C + P * Inner, C + Q * Inner, C + P * Outer, C + Q * Outer);
				P = Q;
			}
		};
		Rim(R, R + 7 * Scale, {0, 0, 0, A * .133f}, {0, 0, 0, A * .04f});
		Rim(R + 7 * Scale, R + 14 * Scale, {0, 0, 0, A * .04f}, {0, 0, 0, 0});
		Rim(R - .5, R + Scale + .5, {1, 1, 1, A * .26f}, Clear);
		pGraphics->QuadsEnd();
		pGraphics->WrapClamp();
		pGraphics->TextureSet(Media.m_Texture);
		pGraphics->QuadsBegin();
		SPoint P{1, 0};
		for(int i = 1; i <= Count; i++)
		{
			SPoint Q = SPoint{1, 0}.Rotate(2 * PI * i / Count);
			vec2 L = UV(P), Right = UV(Q);
			pGraphics->QuadsSetSubsetFree(.5f, .5f, .5f, .5f, L.x, L.y, Right.x, Right.y);
			pGraphics->SetColor(White);
			Quad(C, C, C + P * (R - .5), C + Q * (R - .5));
			pGraphics->QuadsSetSubsetFree(L.x, L.y, Right.x, Right.y, L.x, L.y, Right.x, Right.y);
			pGraphics->SetColor4(White, White, Clear, Clear);
			Quad(C + P * (R - .5), C + Q * (R - .5), C + P * (R + .5), C + Q * (R + .5));
			P = Q;
		}
		pGraphics->QuadsEnd();
		pGraphics->WrapNormal();
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		const SPoint Direction{.5, std::sqrt(.75)};
		const double Length = 2 * (Direction.x + Direction.y);
		const double Stop = (.45 - .5) * Length;
		const double Split = std::acos(Stop);
		const auto Pivot = C + Direction * (R * Stop);
		auto Gradient = [&](double Start, double End, float Value, double Opacity) {
			auto Tint = [&](double Angle) {
				const double Distance = std::abs(std::cos(Angle) - Stop) / Length;
				return ColorRGBA(Value, Value, Value, A * (float)(Opacity * Distance));
			};
			const int Segments = (int)std::ceil(Count * (End - Start) / (2 * PI));
			const ColorRGBA Transparent(Value, Value, Value, 0);
			auto Prev = Direction.Rotate(Start);
			auto Color = Tint(Start);
			for(int i = 1; i <= Segments; ++i)
			{
				const double Angle = Blend(Start, End, (double)i / Segments);
				const auto Next = Direction.Rotate(Angle);
				const auto NextColor = Tint(Angle);
				pGraphics->SetColor4(Transparent, Transparent, Color, NextColor);
				Quad(Pivot, Pivot, C + Prev * R, C + Next * R);
				Prev = Next;
				Color = NextColor;
			}
		};
		Gradient(-Split, Split, 0, (34. / 255) / .55);
		Gradient(Split, 2 * PI - Split, 1, (54. / 255) / .45);
		pGraphics->QuadsEnd();
	}

	void CPlayer::Render(IGraphics *pGraphics, bool Editor, float Alpha)
	{
		const SLayout Frame = Editor ? Compact(pGraphics) : m_Frame;
		if(!m_Last || Frame.m_Scale <= 0)
			return;
		const auto &D = m_Media.m_Display;
		const double Now = NowMs();
		if(!Editor)
			Alpha *= (float)CssEase((Now - m_Since) / 200);
		auto V = Frame.m_Params;
		if((Frame.m_Fade == 1 && V.m_Auto == 1) || (!V.m_aField[0] && !V.m_aField[1]))
			V.m_Angle = 0;
		const bool Motion = V.m_Phase > 0 && V.m_Phase < 1;
		const bool Changed = V != m_PaintedParams || D != m_Painted || m_Renderer.m_vPixels.empty();
		if(!m_Texture.IsValid() || (Changed && (Editor || Motion || V != m_PaintedParams || Now - m_LastPaint >= 1000. / 240)))
		{
			m_Renderer.Paint(Frame, D);
			m_PaintedParams = V;
			m_Painted = D;
			int Width = m_Renderer.m_Width, Height = m_Renderer.m_Height;
			if(Width > m_TexWidth || Height > m_TexHeight || !m_Texture.IsValid())
			{
				const int NewWidth = std::max(m_TexWidth, (Width + 255) / 256 * 256);
				const int NewHeight = std::max(m_TexHeight, (Height + 127) / 128 * 128);
				Release(pGraphics);
				CImageInfo Image;
				Image.m_Format = CImageInfo::FORMAT_RGBA;
				Image.m_Width = m_TexWidth = NewWidth;
				Image.m_Height = m_TexHeight = NewHeight;
				Image.AllocateFillZero();
				m_Texture = pGraphics->LoadTextureRawMove(Image, IGraphics::TEXLOAD_NO_MIPMAPS, "music_player_modern");
			}
			pGraphics->UpdateTextureRaw(m_Texture, 0, 0, Width, Height, (uint8_t *)m_Renderer.m_vPixels.data(), false);
			m_LastPaint = Now;
		}
		if(!m_Texture.IsValid())
			return;
		const auto Prev = pGraphics->GetScreen();
		pGraphics->MapScreenToSize((float)pGraphics->ScreenWidth(), (float)pGraphics->ScreenHeight());
		pGraphics->TextureSet(m_Texture);
		pGraphics->QuadsBegin();
		pGraphics->SetColor(1, 1, 1, Alpha);
		pGraphics->QuadsSetSubset(0, 0, (float)m_Renderer.m_Width / m_TexWidth, (float)m_Renderer.m_Height / m_TexHeight);
		const auto Center = Frame.m_Center;
		IGraphics::CQuadItem Rect((float)(std::round(Center.x) + m_Renderer.m_Left), (float)(std::round(Center.y) + m_Renderer.m_Top), (float)m_Renderer.m_Width, (float)m_Renderer.m_Height);
		pGraphics->QuadsDrawTL(&Rect, 1);
		pGraphics->QuadsEnd();
		DrawArt(pGraphics, Frame, Alpha);
		pGraphics->TextureClear();
		pGraphics->SetColor(1, 1, 1, 1);
		pGraphics->MapScreen(Prev);
	}
}
