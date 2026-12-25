#include "death_shatter.h"

#include <engine/shared/config.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>

#include <game/client/gameclient.h>
#include <game/collision.h>

#include <algorithm>
#include <cmath>

namespace
{
	vec2 Rotate(vec2 Point, vec2 Axis)
	{
		return vec2(Point.x * Axis.x - Point.y * Axis.y, Point.x * Axis.y + Point.y * Axis.x);
	}
}

void CDeathShatter::OnReset()
{
	m_vEffects.clear();
	for(auto &Pose : m_aPoses)
		Pose = {};
}

bool CDeathShatter::UsesSkin(const CSkin &Skin) const
{
	if(!g_Config.m_BcDeathShatter)
		return false;
	auto Matches = [&](IGraphics::CTextureHandle Texture) {
		return Texture.IsValid() && (Texture.Id() == Skin.m_OriginalSkin.m_Body.Id() ||
						    Texture.Id() == Skin.m_ColorableSkin.m_Body.Id() || Texture.Id() == Skin.m_OriginalSkin.m_Feet.Id());
	};
	for(const auto &Pose : m_aPoses)
	{
		if(Pose.m_Frame >= 0 && Pose.m_Frame + 1 >= m_Frame && (Matches(Pose.m_Info.m_OriginalRenderSkin.m_Body) || Matches(Pose.m_Info.m_ColorableRenderSkin.m_Body)))
			return true;
	}
	for(const auto &Effect : m_vEffects)
	{
		for(const auto &Layer : Effect.m_vLayers)
		{
			if(Matches(Layer.m_Texture))
				return true;
		}
	}
	return false;
}

void CDeathShatter::Capture(int ClientId, const CTeeRenderInfo &Info, const CAnimState &State, const SJellyTeeDeform &Deform, vec2 Direction, int Emote, float Alpha)
{
	m_aPoses[ClientId] = {Info, State, Deform, Direction, Emote, Alpha, m_Frame};
}

bool CDeathShatter::Spawn(vec2 Pos, int ClientId, float Alpha)
{
	if(!in_range(ClientId, MAX_CLIENTS - 1))
		return false;
	if(GameClient()->OptimizerDisableParticles() || GameClient()->GetAnimationPlaybackSpeed() == 0.0f)
		return true;

	SPose &Pose = m_aPoses[ClientId];
	if(Pose.m_Frame < 0 || Pose.m_Frame + 1 < m_Frame)
	{
		Pose.m_Info = GameClient()->m_BestClient.TeeRenderInfoForClient(ClientId);
		Pose.m_Info.m_Size = BestClientTeeRenderSize(GameClient(), ClientId);
		Pose.m_State = *CAnimState::GetIdle();
		Pose.m_Deform = {};
		Pose.m_Direction = vec2(1.0f, 0.0f);
		Pose.m_Emote = EMOTE_NORMAL;
		Pose.m_Alpha = 1.0f;
	}
	Pose.m_Frame = -1;
	const auto &Skin = Pose.m_Info.m_CustomColoredSkin ? Pose.m_Info.m_ColorableRenderSkin : Pose.m_Info.m_OriginalRenderSkin;
	if(!Skin.m_Body.IsValid() && !Pose.m_Info.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY).IsValid())
		return false;
	if(g_Config.m_TcWhiteFeet && Pose.m_Info.m_CustomColoredSkin && !Pose.m_Info.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY).IsValid())
	{
		const auto &WhiteFeet = GameClient()->m_Skins.Find(g_Config.m_TcWhiteFeetSkin)->m_OriginalSkin;
		Pose.m_Info.m_ColorableRenderSkin.m_Feet = WhiteFeet.m_Feet;
		Pose.m_Info.m_ColorableRenderSkin.m_FeetOutline = WhiteFeet.m_FeetOutline;
	}

	if(m_vEffects.size() >= MAX_CLIENTS)
		m_vEffects.erase(m_vEffects.begin());
	SEffect &Effect = m_vEffects.emplace_back();
	Effect.m_Pos = Pos;
	Effect.m_Alpha = Alpha * Pose.m_Alpha;
	Effect.m_Duration = g_Config.m_BcDeathShatterDuration / 10.0f;
	Effect.Build(Pose, ClientId == GameClient()->m_Snap.m_LocalClientId, *Collision());
	return true;
}

void CDeathShatter::SEffect::AddLayer(IGraphics::CTextureHandle Texture, ColorRGBA Color, vec2 Center, vec2 Size, float Angle, int Sprite)
{
	if(!Texture.IsValid() || Size.x == 0.0f || Size.y == 0.0f)
		return;

	vec2 UvStart(0.0f, 0.0f);
	vec2 UvSize(1.0f, 1.0f);
	if(Sprite >= 0)
	{
		const auto &Data = client_data7::g_pData->m_aSprites[Sprite];
		const vec2 Grid(Data.m_pSet->m_Gridx, Data.m_pSet->m_Gridy);
		UvStart = vec2(Data.m_X, Data.m_Y) / Grid;
		UvSize = vec2(Data.m_W, Data.m_H) / Grid;
	}

	SLayer &Layer = m_vLayers.emplace_back();
	Layer.m_Texture = Texture;
	Layer.m_Color = Color;
	Layer.m_vVertices.reserve(8 * NUM_SHARDS);
	const vec2 Axis = direction(Angle);
	const vec2 X = Rotate(vec2(Size.x * 0.5f, 0.0f), Axis);
	const vec2 Y = Rotate(vec2(0.0f, Size.y * 0.5f), Axis);
	for(int i = 0; i < NUM_SHARDS; ++i)
	{
		const vec2 Origin = m_aShards[i].m_Center;
		std::array<vec2, 4 + NUM_SHARDS> aPolygon = {Center - X - Y, Center + X - Y, Center + X + Y, Center - X + Y};
		int Count = 4;
		for(const auto &Other : m_aShards)
		{
			if(&Other == &m_aShards[i])
				continue;
			const vec2 Normal = Other.m_Center - Origin;
			const vec2 Middle = (Other.m_Center + Origin) * 0.5f;
			decltype(aPolygon) aClipped;
			int Num = 0;
			vec2 Prev = aPolygon[Count - 1];
			float PrevDist = dot(Prev - Middle, Normal);
			for(int j = 0; j < Count; ++j)
			{
				const vec2 Cur = aPolygon[j];
				const float Dist = dot(Cur - Middle, Normal);
				if((PrevDist < 0.0f) != (Dist < 0.0f))
					aClipped[Num++] = mix(Prev, Cur, PrevDist / (PrevDist - Dist));
				if(Dist < 0.0f)
					aClipped[Num++] = Cur;
				Prev = Cur;
				PrevDist = Dist;
			}
			Count = Num;
			if(Count < 3)
				break;
			std::copy_n(aClipped.begin(), Count, aPolygon.begin());
		}
		for(int j = 1; j + 1 < Count; j += 2)
		{
			for(int Index : {0, j, std::min(j + 2, Count - 1), j + 1})
			{
				const vec2 Point = aPolygon[Index];
				const vec2 Uv = Rotate(Point - Center, vec2(Axis.x, -Axis.y)) / Size + vec2(0.5f, 0.5f);
				Layer.m_vVertices.push_back({Point - Origin, UvStart + Uv * UvSize, i});
			}
		}
	}
}

void CDeathShatter::SEffect::Build(const SPose &Pose, bool Local, const CCollision &Collision)
{
	const CTeeRenderInfo &Info = Pose.m_Info;
	const auto &Skin = Info.m_CustomColoredSkin ? Info.m_ColorableRenderSkin : Info.m_OriginalRenderSkin;
	const auto &Parts = Info.m_aSixup[g_Config.m_ClDummy];
	const bool Sixup = Parts.PartTexture(protocol7::SKINPART_BODY).IsValid();
	const bool Tiny = g_Config.m_TcTinyTees && (Local || g_Config.m_TcTinyTeesOthers);
	const float TinyScale = g_Config.m_TcTinyTeeSize / 100.0f;
	const float Base = Info.m_Size * (Tiny ? 0.7f * TinyScale : 1.0f);
	const float Feet = Info.m_Size * (Tiny ? 0.85f * TinyScale : 1.0f);
	const auto &Body = *Pose.m_State.GetBody();
	const vec2 Center = vec2(Body.m_X, Body.m_Y) * (Base / 64.0f);
	const vec2 Size = Pose.m_Deform.m_BodyScale * (Base * (!Sixup && g_Config.m_ClFatSkins ? 1.3f : 1.0f));
	const float Angle = Body.m_Angle * 2.0f * pi + Pose.m_Deform.m_BodyAngle;
	const ColorRGBA White(1.0f, 1.0f, 1.0f);

	const float Start = random_angle();
	for(int i = 0; i < NUM_SHARDS; ++i)
	{
		const bool Inner = i < 4;
		const float Step = Inner ? i / 4.0f : (i - 4) / 9.0f;
		const vec2 Dir = direction(Start + Step * 2.0f * pi + random_float(-0.2f, 0.2f));
		auto &Shard = m_aShards[i];
		Shard.m_Center = Center + Dir * Size * (Inner ? random_float(0.06f, 0.15f) : random_float(0.26f, 0.37f));
		Shard.m_Velocity = Dir * (Inner ? random_float(95.0f, 175.0f) : random_float(170.0f, 290.0f));
		Shard.m_Velocity.y -= random_float(45.0f, 110.0f);
		Shard.m_Spin = random_float(3.0f, 10.0f) * (random_float() < 0.5f ? -1.0f : 1.0f);
	}

	auto AddFoot = [&](const CAnimKeyframe &Foot, bool Outline) {
		const vec2 Pos = vec2(Foot.m_X, Foot.m_Y) * (Info.m_Size / 64.0f);
		const float Rotation = Foot.m_Angle * 2.0f * pi + Pose.m_Deform.m_FeetAngle;
		ColorRGBA Color = Sixup ? Parts.m_aColors[protocol7::SKINPART_FEET] : Info.m_ColorFeet;
		if(!Outline && !Info.m_GotAirJump && g_Config.m_ClAirjumpindicator)
			Color = Color.Multiply(0.5f).WithAlpha(Color.a);
		if(Sixup)
			AddLayer(Parts.PartTexture(protocol7::SKINPART_FEET), Outline ? White : Color, Pos, Pose.m_Deform.m_FeetScale * (Feet / 2.1f), Rotation, Outline ? client_data7::SPRITE_TEE_FOOT_OUTLINE : client_data7::SPRITE_TEE_FOOT);
		else
		{
			const bool Flip = Info.m_FeetFlipped && Pose.m_Direction.x < 0.0f;
			AddLayer(Outline ? Skin.m_FeetOutline : Skin.m_Feet, Color, Pos, Pose.m_Deform.m_FeetScale * vec2(Flip ? -Feet : Feet, Feet * 0.5f), Rotation);
		}
	};

	for(bool Outline : {true, false})
	{
		AddFoot(*Pose.m_State.GetBackFoot(), Outline);
		if(Sixup)
		{
			AddLayer(Parts.PartTexture(protocol7::SKINPART_DECORATION), Parts.m_aColors[protocol7::SKINPART_DECORATION], Center, Size, Angle, Outline ? client_data7::SPRITE_TEE_DECORATION_OUTLINE : client_data7::SPRITE_TEE_DECORATION);
			AddLayer(Parts.PartTexture(protocol7::SKINPART_BODY), Outline ? White : Parts.m_aColors[protocol7::SKINPART_BODY], Center, Size, Angle, Outline ? client_data7::SPRITE_TEE_BODY_OUTLINE : client_data7::SPRITE_TEE_BODY);
			if(!Outline)
			{
				const auto Marking = Parts.m_aColors[protocol7::SKINPART_MARKING];
				AddLayer(Parts.PartTexture(protocol7::SKINPART_MARKING), Marking.Multiply(Marking.a).WithAlpha(Marking.a), Center, Size, Angle, client_data7::SPRITE_TEE_MARKING);
			}
		}
		else
			AddLayer(Outline ? Skin.m_BodyOutline : Skin.m_Body, Info.m_ColorBody, Center, Size, Angle);

		if(!Outline)
		{
			m_AnimatedTexture = Info.m_AnimatedSkinTexture;
			AddLayer(m_AnimatedTexture, White, Center, Size, Angle);
			if(Sixup)
			{
				AddLayer(Parts.PartTexture(protocol7::SKINPART_BODY), White, Center, Size, Angle, client_data7::SPRITE_TEE_BODY_SHADOW);
				AddLayer(Parts.PartTexture(protocol7::SKINPART_BODY), White, Center, Size, Angle, client_data7::SPRITE_TEE_BODY_UPPER_OUTLINE);
			}
			if(!Info.m_AnimatedSkinHideEyes)
			{
				const vec2 Dir = Pose.m_Direction;
				const vec2 Scale = Pose.m_Deform.m_BodyScale * Base;
				const vec2 Eyes = Center + vec2(Dir.x * 0.125f, -0.05f + Dir.y * 0.1f) * Scale;
				const bool Blink = Pose.m_Emote == EMOTE_BLINK;
				int Eye = SPRITE_TEE_EYE_NORMAL;
				switch(Pose.m_Emote)
				{
				case EMOTE_ANGRY: Eye = SPRITE_TEE_EYE_ANGRY; break;
				case EMOTE_PAIN: Eye = SPRITE_TEE_EYE_PAIN; break;
				case EMOTE_HAPPY: Eye = SPRITE_TEE_EYE_HAPPY; break;
				case EMOTE_SURPRISE: Eye = SPRITE_TEE_EYE_SURPRISE; break;
				}
				const int EyeIndex = Eye - SPRITE_TEE_EYE_NORMAL;
				if(Sixup)
				{
					const int Sprite = Pose.m_Emote == EMOTE_SURPRISE ? client_data7::SPRITE_TEE_EYES_SURPRISE : client_data7::SPRITE_TEE_EYES_NORMAL + EyeIndex;
					AddLayer(Parts.PartTexture(protocol7::SKINPART_EYES), Parts.m_aColors[protocol7::SKINPART_EYES], Eyes, vec2(0.6f, Blink ? 0.075f : 0.3f) * Scale, Angle, Sprite);
				}
				else
				{
					const float Separation = (0.075f - 0.010f * absolute(Dir.x)) * Scale.x;
					for(float Side : {-1.0f, 1.0f})
						AddLayer(Skin.m_aEyes[EyeIndex], Info.m_ColorBody, Eyes + vec2(Side * Separation, 0.0f), vec2(-Side * 0.4f, Blink ? 0.15f : 0.4f) * Scale, Angle);
				}
			}
		}
		AddFoot(*Pose.m_State.GetFrontFoot(), Outline);
	}

	const auto BodyTexture = Sixup ? Parts.PartTexture(protocol7::SKINPART_BODY) : Skin.m_Body;
	std::array<float, NUM_SHARDS> aAreas{};
	for(const auto &Layer : m_vLayers)
	{
		if(Layer.m_Texture.Id() != BodyTexture.Id())
			continue;
		for(size_t i = 0; i < Layer.m_vVertices.size(); i += 4)
		{
			const SVertex *pQuad = &Layer.m_vVertices[i];
			const vec2 A = pQuad[3].m_Pos - pQuad[0].m_Pos;
			const vec2 B = pQuad[2].m_Pos - pQuad[1].m_Pos;
			aAreas[pQuad->m_Shard] += 0.5f * absolute(A.x * B.y - A.y * B.x);
		}
		break;
	}
	const float MeanArea = std::max(Size.x * Size.y / NUM_SHARDS, 1.0f);
	for(int i = 0; i < NUM_SHARDS; ++i)
	{
		auto &Shard = m_aShards[i];
		const float RelativeArea = aAreas[i] / MeanArea;
		Shard.m_Drag = std::clamp(1.0f / std::max(RelativeArea, 0.1f), 0.55f, 2.2f);
		const float Side = std::clamp(std::sqrt(aAreas[i]) * 0.65f, 5.0f, 14.0f);
		Shard.m_Size = vec2(Side, Side);
		vec2 Offset = Shard.m_Center;
		Shard.m_Center = m_Pos;
		Collision.MoveBox(&Shard.m_Center, &Offset, Shard.m_Size, vec2(0.0f, 0.0f));
	}
}

void CDeathShatter::SShard::Step(const CCollision &Collision, float Delta)
{
	m_PrevCenter = m_Center;
	m_PrevAngle = m_Angle;
	if(m_Velocity == vec2(0.0f, 0.0f))
		return;

	constexpr float Gravity = 610.0f;
	const float Travel = -std::expm1(-m_Drag * Delta) / m_Drag;
	const vec2 Movement = m_Velocity * Travel + vec2(0.0f, Gravity * (Delta - Travel) / m_Drag);
	m_Velocity += (vec2(0.0f, Gravity) - m_Velocity * m_Drag) * Travel;
	const float SpinDrag = m_Drag * 0.5f;
	const float Rotation = -m_Spin * std::expm1(-SpinDrag * Delta) / SpinDrag;
	m_Angle += Rotation;
	m_Spin -= Rotation * SpinDrag;

	const float Bounce = 0.32f + 0.14f * m_Drag;
	vec2 Reflected = Movement;
	Collision.MoveBox(&m_Center, &Reflected, m_Size, vec2(Bounce, Bounce));
	const bool HitWall = Reflected.x != Movement.x;
	const bool HitVertical = Reflected.y != Movement.y;
	if(!HitWall && !HitVertical)
		return;

	m_Velocity.x *= HitWall ? -Bounce : 0.78f;
	m_Velocity.y *= HitVertical ? -Bounce : 0.85f;
	m_Spin *= -0.65f;
	if(HitVertical && Movement.y > 0.0f && absolute(m_Velocity.y) < 24.0f)
	{
		m_Velocity.y = 0.0f;
		m_Spin = m_Velocity.x / m_Size.x;
		if(absolute(m_Velocity.x) < 8.0f)
		{
			m_Velocity.x = 0.0f;
			m_Spin = 0.0f;
		}
	}
}

void CDeathShatter::SEffect::Render(IGraphics *pGraphics, const CAnimatedSkin &AnimatedSkin, const CCollision &Collision)
{
	const float T = mix(0.02f, 1.0f, m_Time / m_Duration);
	const float Fade = std::clamp((1.0f - T) / 0.45f, 0.0f, 1.0f);
	const float Alpha = m_Alpha * Fade * Fade * (3.0f - 2.0f * Fade);
	constexpr int Steps = 120;
	const float Target = T * Steps;
	while(m_Step < Target)
	{
		for(auto &Shard : m_aShards)
			Shard.Step(Collision, 1.0f / Steps);
		++m_Step;
	}
	const float Blend = Target - (m_Step - 1);
	std::array<vec2, NUM_SHARDS> aPositions, aAxes;
	for(size_t i = 0; i < m_aShards.size(); ++i)
	{
		const auto &Shard = m_aShards[i];
		aPositions[i] = mix(Shard.m_PrevCenter, Shard.m_Center, Blend);
		aAxes[i] = direction(mix(Shard.m_PrevAngle, Shard.m_Angle, Blend));
	}

	for(const SLayer &Layer : m_vLayers)
	{
		if(Layer.m_Texture.Id() == m_AnimatedTexture.Id() && !AnimatedSkin.HasTexture(m_AnimatedTexture))
			continue;
		pGraphics->TextureSet(Layer.m_Texture);
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Layer.m_Color.WithAlpha(Alpha * Layer.m_Color.a));
		for(size_t i = 0; i < Layer.m_vVertices.size(); i += 4)
		{
			const SVertex *pQuad = &Layer.m_vVertices[i];
			const int Shard = pQuad->m_Shard;
			auto Point = [&](int Index) {
				return aPositions[Shard] + Rotate(pQuad[Index].m_Pos, aAxes[Shard]);
			};
			pGraphics->QuadsSetSubsetFree(pQuad[0].m_Uv.x, pQuad[0].m_Uv.y, pQuad[1].m_Uv.x, pQuad[1].m_Uv.y,
				pQuad[2].m_Uv.x, pQuad[2].m_Uv.y, pQuad[3].m_Uv.x, pQuad[3].m_Uv.y);
			IGraphics::CFreeformItem Item(Point(0), Point(1), Point(2), Point(3));
			pGraphics->QuadsDrawFreeform(&Item, 1);
		}
		pGraphics->QuadsEnd();
	}
}

void CDeathShatter::OnRender()
{
	++m_Frame;
	if(m_vEffects.empty())
		return;
	if(!g_Config.m_BcDeathShatter || GameClient()->OptimizerDisableParticles())
	{
		OnReset();
		return;
	}
	CScreenRect Screen = Graphics()->GetScreen();
	Screen.Expand(480.0f);
	const float Delta = Client()->RenderFrameTime() * GameClient()->GetAnimationPlaybackSpeed();
	for(auto &Effect : m_vEffects)
	{
		if(Screen.Inside(Effect.m_Pos))
			Effect.Render(Graphics(), GameClient()->m_BestClient.AnimatedSkin(), *Collision());
		Effect.m_Time += Delta;
	}
	std::erase_if(m_vEffects, [](const SEffect &Effect) { return Effect.m_Time >= Effect.m_Duration; });
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	Graphics()->TextureClear();
}
