#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_DEATH_SHATTER_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_DEATH_SHATTER_H

#include "jelly_tee.h"

#include <game/client/animstate.h>
#include <game/client/render.h>

#include <array>
#include <vector>

class CAnimatedSkin;
class CCollision;

class CDeathShatter : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnReset() override;
	void OnRender() override;
	void Capture(int ClientId, const CTeeRenderInfo &Info, const CAnimState &State, const SJellyTeeDeform &Deform, vec2 Direction, int Emote, float Alpha);
	bool Spawn(vec2 Pos, int ClientId, float Alpha);
	bool UsesSkin(const CSkin &Skin) const;

private:
	struct SPose
	{
		CTeeRenderInfo m_Info;
		CAnimState m_State;
		SJellyTeeDeform m_Deform;
		vec2 m_Direction;
		int m_Emote;
		float m_Alpha;
		int m_Frame = -1;
	};

	struct SShard
	{
		vec2 m_Center;
		vec2 m_PrevCenter;
		vec2 m_Velocity;
		vec2 m_Size;
		float m_Drag;
		float m_Spin;
		float m_Angle = 0.0f;
		float m_PrevAngle = 0.0f;

		void Step(const CCollision &Collision, float Delta);
	};

	struct SVertex
	{
		vec2 m_Pos;
		vec2 m_Uv;
		int m_Shard;
	};

	struct SLayer
	{
		IGraphics::CTextureHandle m_Texture;
		ColorRGBA m_Color;
		std::vector<SVertex> m_vVertices;
	};

	struct SEffect
	{
		static constexpr int NUM_SHARDS = 13;
		vec2 m_Pos;
		float m_Alpha;
		float m_Duration;
		float m_Time = 0.0f;
		int m_Step = 0;
		std::array<SShard, NUM_SHARDS> m_aShards;
		IGraphics::CTextureHandle m_AnimatedTexture;
		std::vector<SLayer> m_vLayers;

		void AddLayer(IGraphics::CTextureHandle Texture, ColorRGBA Color, vec2 Center, vec2 Size, float Angle, int Sprite = -1);
		void Build(const SPose &Pose, bool Local, const CCollision &Collision);
		void Render(IGraphics *pGraphics, const CAnimatedSkin &AnimatedSkin, const CCollision &Collision);
	};

	int m_Frame = 0;
	std::array<SPose, MAX_CLIENTS> m_aPoses;
	std::vector<SEffect> m_vEffects;
};

#endif
