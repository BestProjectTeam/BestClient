/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_MOTION_BLUR_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_MOTION_BLUR_H

#include <base/time.h>

#include <engine/client/graphics_threaded.h>
#include <engine/shared/config.h>

#include <algorithm>
#include <array>
#include <cmath>

inline bool BcMotionBlurEnabled()
{
	return g_Config.m_BcMotionBlur != 0 && g_Config.m_BcMotionBlurStrength > 0;
}

inline float BcMotionBlurAdvanceFrameTime(int64_t &LastTime)
{
	const int64_t Now = time_get();
	float FrameTime = 1.0f / 60.0f;
	if(LastTime != 0)
		FrameTime = (Now - LastTime) / (float)time_freq();
	LastTime = Now;
	return std::clamp(FrameTime, 0.001f, 0.1f);
}

inline float BcMotionBlurPersistence(float RefAlpha60, float FrameTime)
{
	RefAlpha60 = std::clamp(RefAlpha60, 0.0f, 0.999f);
	if(RefAlpha60 <= 0.0f)
		return 0.0f;
	return std::pow(RefAlpha60, FrameTime * 60.0f);
}

using TBcFrameVertices = std::array<CCommandBuffer::SVertex, 20>;

inline int BcFrameVertices(TBcFrameVertices &aVertices, const IGraphics::SFrameEffect &Effect, vec2 Size, vec2 TextureScale, bool OpenGL)
{
	const vec2 Step = Effect.m_SampleOffset;
	const vec2 aOffsets[] = {{0, 0}, Step, -Step, {-Step.y, Step.x}, {Step.y, -Step.x}};
	const vec2 aCorners[] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
	const int Count = Step == vec2(0, 0) ? 1 : 5;
	const int First = OpenGL && Count > 1 && Effect.m_Zoom == 1.0f && Effect.m_OffsetY == 0.0f && Effect.m_Opacity == 1.0f ? 1 : 0;
	const vec2 Center(0.5f, 0.5f);
	const vec2 Shift(0, OpenGL ? Effect.m_OffsetY : -Effect.m_OffsetY);
	for(int i = First; i < Count; ++i)
	{
		const float Alpha = i == 0 ? Effect.m_Opacity : 1.0f / (i + 2);
		for(int j = 0; j < 4; ++j)
		{
			auto &Vertex = aVertices[4 * (i - First) + j];
			const vec2 Corner = aCorners[j];
			Vertex.m_Pos = OpenGL ? (Corner - Center) * 2.0f : Corner * Size;
			Vertex.m_Tex = (Center + (Corner - Center + Shift) / Effect.m_Zoom + aOffsets[i] / Size) * TextureScale;
			Vertex.m_Color = {255, 255, 255, (uint8_t)std::round(Alpha * 255.0f)};
		}
	}
	return Count - First;
}

#endif
