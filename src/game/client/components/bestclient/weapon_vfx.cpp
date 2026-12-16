/* Copyright © 2026 BestProject Team */
#include "weapon_vfx.h"

#include <base/math.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>

#include <game/client/gameclient.h>
#include <game/collision.h>

#include <algorithm>
#include <cmath>

namespace
{
	ColorRGBA BlendCol(const ColorRGBA &A, const ColorRGBA &B, float T)
	{
		return ColorRGBA(mix(A.r, B.r, T), mix(A.g, B.g, T), mix(A.b, B.b, T), mix(A.a, B.a, T));
	}
}

void CWeaponVfx::OnInit()
{
	OnReset();
}

void CWeaponVfx::OnReset()
{
	for(auto &Shockwave : m_aShockwaves)
		Shockwave.m_Active = false;

	for(auto &Debris : m_aDebris)
		Debris.m_Active = false;

	for(auto &Flash : m_aFlashes)
		Flash.m_Active = false;

	for(auto &NukePuff : m_aNukePuffs)
		NukePuff.m_Active = false;

	for(auto &BlackHole : m_aBlackHoles)
		BlackHole.m_Active = false;

	for(auto &Quasar : m_aQuasars)
		Quasar.m_Active = false;

	for(auto &RecentExplosion : m_aRecentExplosions)
	{
		RecentExplosion.m_Pos = vec2(0.0f, 0.0f);
		RecentExplosion.m_TimeMs = 0;
	}
	m_RecentExplosionIndex = 0;
	m_ShakeIntensity = m_ShakeDuration = m_ShakeTimer = m_ShakeTime = 0.0f;
	m_EffectTime = 0.0;
	m_HadRocketVfx = false;
}

void CWeaponVfx::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;
	if(GameClient()->OptimizerDisableParticles() || (g_Config.m_ClFocusMode && g_Config.m_ClFocusModeHideEffects))
	{
		OnReset();
		return;
	}
	const bool RocketVfx = g_Config.m_BcRocketGlow || g_Config.m_BcMemeNukeExplosion;
	if(!RocketVfx)
	{
		if(m_HadRocketVfx)
			OnReset();
		m_HadRocketVfx = false;
		return;
	}
	m_HadRocketVfx = true;
	if(!g_Config.m_BcMemeNukeExplosion)
	{
		for(auto &Puff : m_aNukePuffs)
			Puff.m_Active = false;
		for(auto &Hole : m_aBlackHoles)
			Hole.m_Active = false;
		for(auto &Quasar : m_aQuasars)
			Quasar.m_Active = false;
		for(auto &Explosion : m_aRecentExplosions)
			Explosion.m_TimeMs = 0;
		m_ShakeTimer = 0.0f;
	}
	const float Dt = Client()->RenderFrameTime() * GameClient()->GetAnimationPlaybackSpeed();
	m_EffectTime += Dt;
	UpdateSimulation(Dt);
	RenderActiveVfx();
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CWeaponVfx::UpdateSimulation(float Dt)
{
	if(Dt <= 0.0f)
		return;

	for(auto &Shockwave : m_aShockwaves)
	{
		if(!Shockwave.m_Active)
			continue;

		Shockwave.m_Life += Dt;
		if(Shockwave.m_Life >= Shockwave.m_MaxLife)
		{
			Shockwave.m_Active = false;
		}
	}

	for(auto &Flash : m_aFlashes)
	{
		if(!Flash.m_Active)
			continue;

		Flash.m_Life += Dt;
		if(Flash.m_Life >= Flash.m_MaxLife)
		{
			Flash.m_Active = false;
		}
	}

	for(auto &Debris : m_aDebris)
	{
		if(!Debris.m_Active)
			continue;

		Debris.m_Life += Dt;
		if(Debris.m_Life >= Debris.m_MaxLife)
		{
			Debris.m_Active = false;
			continue;
		}

		Debris.m_Vel.y += 820.0f * Dt;
		Debris.m_Vel *= std::pow(0.92f, Dt * 60.0f);
		Debris.m_Rot += Debris.m_RotSpeed * Dt;

		vec2 Pos = Debris.m_Pos;
		vec2 NewPos = Pos + Debris.m_Vel * Dt;

		if(Collision()->CheckPoint(NewPos))
		{
			const bool HitX = Collision()->CheckPoint(vec2(NewPos.x, Pos.y));
			const bool HitY = Collision()->CheckPoint(vec2(Pos.x, NewPos.y));

			if(HitX)
				Debris.m_Vel.x = -Debris.m_Vel.x * 0.55f;
			if(HitY)
				Debris.m_Vel.y = -Debris.m_Vel.y * 0.55f;
			if(!HitX && !HitY)
				Debris.m_Vel = -Debris.m_Vel * 0.55f;

			NewPos = Pos + Debris.m_Vel * Dt;
		}

		Debris.m_Pos = NewPos;
	}

	for(auto &NukePuff : m_aNukePuffs)
	{
		if(!NukePuff.m_Active)
			continue;

		NukePuff.m_Life += Dt;
		if(NukePuff.m_Life >= NukePuff.m_MaxLife)
		{
			NukePuff.m_Active = false;
			continue;
		}

		if(NukePuff.m_OrbitRadius > 0.0f)
		{
			NukePuff.m_OrbitAngle += NukePuff.m_OrbitSpeed * Dt;
			if(NukePuff.m_StackLevel == 3)
			{
				NukePuff.m_OrbitRadius = std::max(20.0f, NukePuff.m_OrbitRadius - 10.0f * Dt);
			}
			NukePuff.m_Pos = NukePuff.m_OriginPos + vec2(std::cos(NukePuff.m_OrbitAngle), std::sin(NukePuff.m_OrbitAngle)) * NukePuff.m_OrbitRadius;
		}
		else if(NukePuff.m_Layer == 3)
		{
			NukePuff.m_Vel.y += 620.0f * Dt;
			NukePuff.m_Vel *= std::pow(0.96f, Dt * 60.0f);
			NukePuff.m_Pos += NukePuff.m_Vel * Dt;
		}
		else
		{
			NukePuff.m_Vel.y -= 45.0f * Dt;
			NukePuff.m_Vel *= std::pow(0.92f, Dt * 60.0f);
			NukePuff.m_Pos += NukePuff.m_Vel * Dt;
		}

		NukePuff.m_Rot += NukePuff.m_RotSpeed * Dt;
	}

	for(auto &BlackHole : m_aBlackHoles)
	{
		if(!BlackHole.m_Active)
			continue;

		BlackHole.m_Life += Dt;
		BlackHole.m_SpinAngle += 2.2f * Dt;

		if(BlackHole.m_Life < BlackHole.m_MaxLife)
		{
			AddShake(3.0f * BlackHole.m_Scale * BlackHole.m_Alpha, 0.2f, BlackHole.m_Pos);
		}
		else
		{
			BlackHole.m_Active = false;

			CreateShockwave(BlackHole.m_Pos, 650.0f * BlackHole.m_Scale, 0.55f, ColorRGBA(0.95f, 0.35f, 1.0f, 0.90f * BlackHole.m_Alpha));
		}
	}

	for(auto &Quasar : m_aQuasars)
	{
		if(!Quasar.m_Active)
			continue;

		Quasar.m_Life += Dt;

		if(Quasar.m_Life < Quasar.m_MaxLife)
		{
			AddShake(5.5f * Quasar.m_Scale * Quasar.m_Alpha, 0.25f, Quasar.m_Pos);
		}
		else
		{
			Quasar.m_Active = false;
		}
	}
}

void CWeaponVfx::RenderActiveVfx() const
{
	const float GlobalTime = (float)m_EffectTime;

	for(const auto &Ring : m_aShockwaves)
	{
		if(!Ring.m_Active)
			continue;

		const float t = std::clamp(Ring.m_Life / Ring.m_MaxLife, 0.0f, 1.0f);
		if(t >= 1.0f)
			continue;

		const float InvT = 1.0f - t;
		const float BaseRadius = Ring.m_MaxRadius * (1.0f - InvT * InvT * InvT);
		const float Thickness = Ring.m_Thickness * (1.0f - t * 0.72f);
		const float Alpha = Ring.m_Color.a * (1.0f - t);

		if(Alpha <= 0.001f || BaseRadius <= 0.5f || !GameClient()->OptimizerAllowRenderPos(Ring.m_Pos))
			continue;

		Graphics()->TextureClear();
		Graphics()->BlendAdditive();
		Graphics()->QuadsBegin();

		const int Segments = 48;
		const float Step = 2.0f * pi / (float)Segments;

		switch(Ring.m_Mode)
		{
		case MODE_PRISM:
		{
			const float aRadiiMultipliers[3] = {1.05f, 0.98f, 0.91f};
			const ColorRGBA aChromaticCols[3] = {
				ColorRGBA(1.0f, 0.15f, 0.15f, 1.0f),
				ColorRGBA(0.15f, 1.0f, 0.20f, 1.0f),
				ColorRGBA(0.15f, 0.40f, 1.0f, 1.0f)};

			for(int c = 0; c < 3; ++c)
			{
				const float CurR = BaseRadius * aRadiiMultipliers[c];
				const float RIn = std::max(0.1f, CurR - Thickness * 0.45f);
				const float ROut = CurR + Thickness * 0.45f;
				Graphics()->SetColor(aChromaticCols[c].WithAlpha(Alpha * 0.75f));

				for(int i = 0; i < Segments; ++i)
				{
					const float a0 = i * Step;
					const float a1 = (i + 1) * Step;
					const vec2 P0In = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * RIn;
					const vec2 P0Out = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * ROut;
					const vec2 P1In = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * RIn;
					const vec2 P1Out = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * ROut;

					IGraphics::CFreeformItem Freeform(P0In, P0Out, P1In, P1Out);
					Graphics()->QuadsDrawFreeform(&Freeform, 1);
				}
			}
			break;
		}
		case MODE_PULSE:
		{
			const float RIn = std::max(0.1f, BaseRadius - Thickness * 0.5f);
			const float ROut = BaseRadius + Thickness * 0.5f;
			Graphics()->SetColor(Ring.m_Color.WithAlpha(Alpha));

			for(int i = 0; i < Segments; ++i)
			{
				const float a0 = i * Step;
				const float a1 = (i + 1) * Step;
				const vec2 P0In = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * RIn;
				const vec2 P0Out = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * ROut;
				const vec2 P1In = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * RIn;
				const vec2 P1Out = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * ROut;

				IGraphics::CFreeformItem Freeform(P0In, P0Out, P1In, P1Out);
				Graphics()->QuadsDrawFreeform(&Freeform, 1);
			}

			const int NumSpikes = 8;
			const float SpikeAlpha = Alpha * (1.0f - t);
			if(SpikeAlpha > 0.01f)
			{
				Graphics()->SetColor(ColorRGBA(0.85f, 1.0f, 1.0f, SpikeAlpha));
				for(int k = 0; k < NumSpikes; ++k)
				{
					const float BaseAngle = (float)k * (2.0f * pi / (float)NumSpikes) + GlobalTime * 2.5f;
					const vec2 Origin = Ring.m_Pos + vec2(std::cos(BaseAngle), std::sin(BaseAngle)) * BaseRadius;
					const float RayLen = Thickness * 2.8f * (1.0f - t);
					const vec2 RayDir = vec2(std::cos(BaseAngle), std::sin(BaseAngle));
					const vec2 RayNorm = vec2(-RayDir.y, RayDir.x) * 1.5f;

					IGraphics::CFreeformItem Spike(
						Origin - RayNorm, Origin + RayNorm,
						Origin + RayDir * RayLen - RayNorm * 0.2f,
						Origin + RayDir * RayLen + RayNorm * 0.2f);
					Graphics()->QuadsDrawFreeform(&Spike, 1);
				}
			}
			break;
		}
		case MODE_CRYSTAL:
		{
			const int PolySides = 10;
			const float PolyStep = 2.0f * pi / (float)PolySides;
			const float RIn = std::max(0.1f, BaseRadius - Thickness * 0.6f);
			const float ROut = BaseRadius + Thickness * 0.6f;
			Graphics()->SetColor(Ring.m_Color.WithAlpha(Alpha * 0.90f));

			for(int i = 0; i < PolySides; ++i)
			{
				const float a0 = i * PolyStep;
				const float a1 = (i + 1) * PolyStep;
				const vec2 P0In = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * RIn;
				const vec2 P0Out = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * ROut;
				const vec2 P1In = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * RIn;
				const vec2 P1Out = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * ROut;

				IGraphics::CFreeformItem Freeform(P0In, P0Out, P1In, P1Out);
				Graphics()->QuadsDrawFreeform(&Freeform, 1);
			}
			break;
		}
		default:
		{
			const float RIn = std::max(0.1f, BaseRadius - Thickness * 0.5f);
			const float ROut = BaseRadius + Thickness * 0.5f;
			Graphics()->SetColor(Ring.m_Color.WithAlpha(Alpha));

			for(int i = 0; i < Segments; ++i)
			{
				const float a0 = i * Step;
				const float a1 = (i + 1) * Step;
				const vec2 P0In = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * RIn;
				const vec2 P0Out = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * ROut;
				const vec2 P1In = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * RIn;
				const vec2 P1Out = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * ROut;

				IGraphics::CFreeformItem Freeform(P0In, P0Out, P1In, P1Out);
				Graphics()->QuadsDrawFreeform(&Freeform, 1);
			}

			const float ROut2 = BaseRadius + Thickness * 1.35f;
			Graphics()->SetColor(Ring.m_Color.WithAlpha(Alpha * 0.35f));
			for(int i = 0; i < Segments; ++i)
			{
				const float a0 = i * Step;
				const float a1 = (i + 1) * Step;
				const vec2 P0In = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * ROut;
				const vec2 P0Out = Ring.m_Pos + vec2(std::cos(a0), std::sin(a0)) * ROut2;
				const vec2 P1In = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * ROut;
				const vec2 P1Out = Ring.m_Pos + vec2(std::cos(a1), std::sin(a1)) * ROut2;

				IGraphics::CFreeformItem Freeform(P0In, P0Out, P1In, P1Out);
				Graphics()->QuadsDrawFreeform(&Freeform, 1);
			}
			break;
		}
		}

		Graphics()->QuadsEnd();
		Graphics()->BlendNormal();
	}

	for(const auto &Flash : m_aFlashes)
	{
		if(!Flash.m_Active || !GameClient()->OptimizerAllowRenderPos(Flash.m_Pos))
			continue;

		const float t = std::clamp(Flash.m_Life / Flash.m_MaxLife, 0.0f, 1.0f);
		const float Alpha = Flash.m_Color.a * (1.0f - t);
		const float Size = Flash.m_Size * (1.0f + t * 0.35f);

		if(Alpha <= 0.001f)
			continue;

		if(GameClient()->m_ParticlesSkin.m_Loaded)
			Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_SpriteParticleBall);
		else
			Graphics()->TextureClear();
		Graphics()->BlendAdditive();
		Graphics()->QuadsBegin();

		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
		IGraphics::CQuadItem CoreQuad(Flash.m_Pos.x - Size * 0.5f, Flash.m_Pos.y - Size * 0.5f, Size, Size);
		Graphics()->QuadsDrawTL(&CoreQuad, 1);

		Graphics()->SetColor(Flash.m_Color.WithAlpha(Alpha * 0.65f));
		IGraphics::CQuadItem FlareQuad(Flash.m_Pos.x - Size, Flash.m_Pos.y - Size, Size * 2.0f, Size * 2.0f);
		Graphics()->QuadsDrawTL(&FlareQuad, 1);

		Graphics()->QuadsEnd();
		Graphics()->BlendNormal();
	}

	const bool HasActiveDebris = std::any_of(std::begin(m_aDebris), std::end(m_aDebris), [](const auto &Effect) { return Effect.m_Active; });

	if(HasActiveDebris)
	{
		Graphics()->TextureClear();
		Graphics()->BlendAdditive();
		Graphics()->QuadsBegin();

		for(const auto &Debris : m_aDebris)
		{
			if(!Debris.m_Active || !GameClient()->OptimizerAllowRenderPos(Debris.m_Pos))
				continue;

			const float Progress = Debris.m_Life / Debris.m_MaxLife;
			const float Fade = 1.0f - Progress;
			const float Alpha = Debris.m_Color.a * Fade;
			if(Alpha <= 0.001f)
				continue;

			const vec2 Center = Debris.m_Pos;
			Graphics()->SetColor(Debris.m_Color.WithAlpha(Alpha));

			if(Debris.m_ShapeType == 1)
			{
				const float Size = Debris.m_Size * Fade;
				const float Angle = Debris.m_Rot;
				const vec2 Dir = vec2(std::cos(Angle), std::sin(Angle));
				const vec2 Norm = vec2(-Dir.y, Dir.x);

				IGraphics::CFreeformItem Rhombus(
					Center - Dir * (Size * 1.5f),
					Center + Norm * (Size * 0.85f),
					Center - Norm * (Size * 0.85f),
					Center + Dir * (Size * 1.5f));
				Graphics()->QuadsDrawFreeform(&Rhombus, 1);
			}
			else
			{
				const float Speed = length(Debris.m_Vel);
				if(Speed <= 0.5f)
					continue;

				const vec2 Dir = Debris.m_Vel / Speed;
				const vec2 Norm = vec2(-Dir.y, Dir.x);
				const float StretchLen = std::clamp(Speed * 0.035f, Debris.m_Size * 0.8f, Debris.m_Size * 3.0f);
				const float HalfThick = Debris.m_Size * 0.40f * Fade;

				IGraphics::CFreeformItem StretchQuad(
					Center - Dir * StretchLen - Norm * HalfThick,
					Center - Dir * StretchLen + Norm * HalfThick,
					Center + Dir * StretchLen - Norm * HalfThick,
					Center + Dir * StretchLen + Norm * HalfThick);
				Graphics()->QuadsDrawFreeform(&StretchQuad, 1);
			}
		}

		Graphics()->QuadsEnd();
		Graphics()->BlendNormal();
	}

	const bool HasNukePuffs = std::any_of(std::begin(m_aNukePuffs), std::end(m_aNukePuffs), [](const auto &Effect) { return Effect.m_Active; });

	if(HasNukePuffs || std::any_of(std::begin(m_aBlackHoles), std::end(m_aBlackHoles), [](const auto &Effect) { return Effect.m_Active; }) ||
		std::any_of(std::begin(m_aQuasars), std::end(m_aQuasars), [](const auto &Effect) { return Effect.m_Active; }))
	{
		const bool HasPartSkin = GameClient()->m_ParticlesSkin.m_Loaded;
		const bool HasExtraSkin = GameClient()->m_ExtrasSkin.m_Loaded;

		Graphics()->BlendNormal();

		const auto RenderPuffLayer = [this](int Layer, IGraphics::CTextureHandle Texture, float SizeScale) {
			Graphics()->TextureSet(Texture);
			Graphics()->QuadsBegin();
			for(const auto &Puff : m_aNukePuffs)
			{
				if(!Puff.m_Active || Puff.m_Layer != Layer)
					continue;
				const float Progress = Puff.m_Life / Puff.m_MaxLife;
				const float Size = mix(Puff.m_StartSize, Puff.m_EndSize, Layer < 2 ? std::sqrt(Progress) : Progress) * SizeScale;
				const ColorRGBA Col = BlendCol(Puff.m_StartColor, Puff.m_EndColor, Progress);
				const float Alpha = Col.a * (1.0f - (Layer < 2 ? Progress * Progress : Progress));
				if(Alpha <= 0.001f)
					continue;
				Graphics()->SetColor(Col.WithAlpha(Alpha));
				Graphics()->QuadsSetRotation(Puff.m_Rot);
				IGraphics::CQuadItem Quad(Puff.m_Pos.x, Puff.m_Pos.y, Size, Size);
				Graphics()->QuadsDraw(&Quad, 1);
			}
			Graphics()->QuadsEnd();
		};
		if(HasPartSkin)
		{
			RenderPuffLayer(0, GameClient()->m_ParticlesSkin.m_SpriteParticleSmoke, 2.0f);
			RenderPuffLayer(1, GameClient()->m_ParticlesSkin.m_SpriteParticleSmoke, 2.0f);
		}

		if(HasPartSkin)
		{
			Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_SpriteParticleBall);
			Graphics()->QuadsBegin();

			for(const auto &BlackHole : m_aBlackHoles)
			{
				if(!BlackHole.m_Active)
					continue;

				const float Progress = BlackHole.m_Life / BlackHole.m_MaxLife;
				const float Fade = ((Progress < 0.06f) ? (Progress / 0.06f) : ((Progress > 0.94f) ? ((1.0f - Progress) / 0.06f) : 1.0f));
				const float VoidDiameter = 80.0f * BlackHole.m_Scale * Fade;
				const vec2 Center = BlackHole.m_Pos;

				Graphics()->SetColor(ColorRGBA(0.0f, 0.0f, 0.0f, BlackHole.m_Alpha));
				Graphics()->QuadsSetRotation(0.0f);
				IGraphics::CQuadItem VoidQuad(Center.x, Center.y, VoidDiameter, VoidDiameter);
				Graphics()->QuadsDraw(&VoidQuad, 1);
			}
			Graphics()->QuadsEnd();
		}

		Graphics()->BlendAdditive();

		if(HasPartSkin)
		{
			RenderPuffLayer(2, GameClient()->m_ParticlesSkin.m_SpriteParticleExpl, 2.2f);
			RenderPuffLayer(3, GameClient()->m_ParticlesSkin.m_SpriteParticleExpl, 2.5f);
		}
		if(HasExtraSkin)
			RenderPuffLayer(4, GameClient()->m_ExtrasSkin.m_SpriteParticleSparkle, 2.6f);

		if(HasPartSkin)
		{
			Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_SpriteParticleAirJump);
			Graphics()->QuadsBegin();
			for(const auto &BlackHole : m_aBlackHoles)
			{
				if(!BlackHole.m_Active)
					continue;

				const float Progress = BlackHole.m_Life / BlackHole.m_MaxLife;
				const float Fade = ((Progress < 0.06f) ? (Progress / 0.06f) : ((Progress > 0.94f) ? ((1.0f - Progress) / 0.06f) : 1.0f));
				const vec2 Center = BlackHole.m_Pos;
				const float Scale = BlackHole.m_Scale;
				const float Pulse = 1.0f + 0.08f * std::sin(GlobalTime * 14.0f);

				Graphics()->SetColor(ColorRGBA(0.95f, 0.30f, 1.0f, 0.90f * Fade * BlackHole.m_Alpha));
				Graphics()->QuadsSetRotation(BlackHole.m_SpinAngle);
				IGraphics::CQuadItem RingQuad(Center.x, Center.y, 110.0f * Scale * Pulse * Fade, 110.0f * Scale * Pulse * Fade);
				Graphics()->QuadsDraw(&RingQuad, 1);
			}
			Graphics()->QuadsEnd();

			Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_SpriteParticleBall);
			Graphics()->QuadsBegin();
			for(const auto &BlackHole : m_aBlackHoles)
			{
				if(!BlackHole.m_Active)
					continue;

				const float Progress = BlackHole.m_Life / BlackHole.m_MaxLife;
				const float Fade = ((Progress < 0.06f) ? (Progress / 0.06f) : ((Progress > 0.94f) ? ((1.0f - Progress) / 0.06f) : 1.0f));
				const vec2 Center = BlackHole.m_Pos;
				const float Scale = BlackHole.m_Scale;

				Graphics()->SetColor(ColorRGBA(0.70f, 0.15f, 1.0f, 0.65f * Fade * BlackHole.m_Alpha));
				Graphics()->QuadsSetRotation(0.0f);
				IGraphics::CQuadItem HaloQuad(Center.x, Center.y, 160.0f * Scale * Fade, 160.0f * Scale * Fade);
				Graphics()->QuadsDraw(&HaloQuad, 1);
			}
			Graphics()->QuadsEnd();
		}

		if(HasPartSkin)
		{
			Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_SpriteParticleBall);
			Graphics()->QuadsBegin();

			for(const auto &Quasar : m_aQuasars)
			{
				if(!Quasar.m_Active)
					continue;

				const float Progress = Quasar.m_Life / Quasar.m_MaxLife;
				const float Fade = ((Progress < 0.08f) ? (Progress / 0.08f) : ((Progress > 0.85f) ? ((1.0f - Progress) / 0.15f) : 1.0f));
				const vec2 Center = Quasar.m_Pos;
				const float Scale = Quasar.m_Scale;
				const vec2 JetDir = normalize(vec2(0.18f, -0.98f));

				const int JetNodes = 28;
				const float TotalJetLen = 1500.0f * Scale * Fade;
				for(int n = 0; n < JetNodes; ++n)
				{
					const float Dist = ((float)n / (float)JetNodes) * TotalJetLen;
					const vec2 NodePos = Center + JetDir * Dist;
					const float NodeDiam = (45.0f + 25.0f * (float)n / (float)JetNodes) * Scale * Fade;

					Graphics()->SetColor(ColorRGBA(0.15f, 0.85f, 1.0f, 0.45f * (1.0f - (float)n / (float)JetNodes * 0.5f) * Fade * Quasar.m_Alpha));
					Graphics()->QuadsSetRotation(0.0f);
					IGraphics::CQuadItem SheathQuad(NodePos.x, NodePos.y, NodeDiam * 1.8f, NodeDiam * 1.8f);
					Graphics()->QuadsDraw(&SheathQuad, 1);

					Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 0.85f * (1.0f - (float)n / (float)JetNodes * 0.4f) * Fade * Quasar.m_Alpha));
					IGraphics::CQuadItem CoreQuad(NodePos.x, NodePos.y, NodeDiam * 0.8f, NodeDiam * 0.8f);
					Graphics()->QuadsDraw(&CoreQuad, 1);
				}

				const int OppNodes = 14;
				const float OppJetLen = TotalJetLen * 0.55f;
				for(int n = 0; n < OppNodes; ++n)
				{
					const float Dist = ((float)n / (float)OppNodes) * OppJetLen;
					const vec2 NodePos = Center - JetDir * Dist;
					const float NodeDiam = (40.0f + 20.0f * (float)n / (float)OppNodes) * Scale * Fade;

					Graphics()->SetColor(ColorRGBA(0.20f, 0.80f, 1.0f, 0.35f * Fade * Quasar.m_Alpha));
					IGraphics::CQuadItem OppQuad(NodePos.x, NodePos.y, NodeDiam * 1.5f, NodeDiam * 1.5f);
					Graphics()->QuadsDraw(&OppQuad, 1);
				}

				Graphics()->SetColor(ColorRGBA(0.85f, 0.95f, 1.0f, 0.95f * Fade * Quasar.m_Alpha));
				IGraphics::CQuadItem CentralCore(Center.x, Center.y, 220.0f * Scale * Fade, 220.0f * Scale * Fade);
				Graphics()->QuadsDraw(&CentralCore, 1);
			}
			Graphics()->QuadsEnd();

			if(HasExtraSkin)
			{
				Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpriteParticleSparkle);
				Graphics()->QuadsBegin();
				for(const auto &Quasar : m_aQuasars)
				{
					if(!Quasar.m_Active)
						continue;

					const float Progress = Quasar.m_Life / Quasar.m_MaxLife;
					const float Fade = ((Progress < 0.08f) ? (Progress / 0.08f) : ((Progress > 0.85f) ? ((1.0f - Progress) / 0.15f) : 1.0f));
					const vec2 Center = Quasar.m_Pos;
					const float Scale = Quasar.m_Scale;

					Graphics()->SetColor(ColorRGBA(0.50f, 0.88f, 1.0f, 0.95f * Fade * Quasar.m_Alpha));
					Graphics()->QuadsSetRotation(0.0f);
					IGraphics::CQuadItem StarCore(Center.x, Center.y, 350.0f * Scale * Fade, 80.0f * Scale * Fade);
					Graphics()->QuadsDraw(&StarCore, 1);
				}
				Graphics()->QuadsEnd();
			}
		}

		Graphics()->BlendNormal();
	}
}
