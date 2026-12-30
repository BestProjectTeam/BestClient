#ifndef ENGINE_CLIENT_FRAME_GENERATION_H
#define ENGINE_CLIENT_FRAME_GENERATION_H

#include <engine/client/graphics_threaded.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <type_traits>
#include <vector>

// Predict screen translations on the graphics thread. Both corners move by
// the same amount so zoom, rotation and the original game state stay intact.
class CFrameGenerator
{
public:
	using TClock = std::chrono::steady_clock;

private:
	using TBuffer = CCommandBuffer;
	struct SView
	{
		unsigned m_Command;
		int m_Texture;
		int m_Container;
		vec2 m_Origin;
		vec2 m_Size;
		vec2 m_First;
		vec2 m_Last;
		unsigned m_Primitives;
	};
	struct SMotion
	{
		TBuffer::SState *m_pState;
		vec2 m_TopLeft;
		vec2 m_BottomRight;
		vec2 m_Delta;
	};

	std::unique_ptr<TBuffer> m_pReplay;
	std::vector<SView> m_vViews;
	std::vector<SMotion> m_vMotion;
	TClock::time_point m_Last{};
	TClock::duration m_Interval{};
	TClock::duration m_Step{};
	int m_Next = 0;
	int m_Count = 0;
	double m_Carry = 0;
	size_t m_Index = 0;

	template<typename T>
	bool CopyDraw(const TBuffer::SCommand *pCommand, int Container)
	{
		if(!m_pReplay->AddCommandUnsafe(*static_cast<const T *>(pCommand)))
			return false;
		auto &State = static_cast<T *>(m_pReplay->Tail())->m_State;
		SView View{pCommand->m_Cmd, State.m_Texture, Container, State.m_ScreenTL, State.m_ScreenBR - State.m_ScreenTL, {}, {}, 0};
		// Legacy GL submits translated sprites as vertices instead of shifted
		// projections. Only move a batch when both ends translate together.
		if constexpr(std::is_same_v<T, TBuffer::SCommand_Render> || std::is_same_v<T, TBuffer::SCommand_RenderTex3D>)
		{
			const auto &Draw = *static_cast<const T *>(pCommand);
			if(Draw.m_PrimCount)
			{
				unsigned Width = 3;
				if(Draw.m_PrimType == EPrimitiveType::LINES)
					Width = 2;
				else if(Draw.m_PrimType == EPrimitiveType::QUADS)
					Width = 4;
				if(!Draw.m_pVertices || Draw.m_PrimCount > TBuffer::MAX_VERTICES / Width)
					return false;
				View.m_Primitives = Draw.m_PrimCount;
				View.m_First = Draw.m_pVertices[0].m_Pos;
				View.m_Last = Draw.m_pVertices[Draw.m_PrimCount * Width - 1].m_Pos;
			}
		}
		if(m_Index == m_vViews.size())
			m_vViews.push_back(View);
		else
		{
			const auto &Old = m_vViews[m_Index];
			vec2 Delta = View.m_Origin - Old.m_Origin;
			if(View.m_Primitives && View.m_Primitives == Old.m_Primitives)
			{
				const vec2 Offset = View.m_First - Old.m_First;
				if(length(Offset - (View.m_Last - Old.m_Last)) < 0.01f)
					Delta -= Offset;
			}
			// Drop discontinuities, changed batches and fixed UI projections.
			if(Old.m_Command == View.m_Command && Old.m_Texture == View.m_Texture && Old.m_Container == Container &&
				std::abs(Old.m_Size.x - View.m_Size.x) < 0.01f && std::abs(Old.m_Size.y - View.m_Size.y) < 0.01f &&
				(Delta.x != 0 || Delta.y != 0) && std::abs(Delta.x) < std::abs(View.m_Size.x) * 0.08f &&
				std::abs(Delta.y) < std::abs(View.m_Size.y) * 0.08f)
				m_vMotion.push_back({&State, State.m_ScreenTL, State.m_ScreenBR, Delta});
			m_vViews[m_Index] = View;
		}
		++m_Index;
		return true;
	}

	template<typename T>
	bool CopyLayer(const TBuffer::SCommand *pCommand)
	{
		return CopyDraw<T>(pCommand, static_cast<const T *>(pCommand)->m_BufferContainerIndex);
	}

	bool Prepare(TBuffer &Source)
	{
		if(!m_pReplay)
			m_pReplay = std::make_unique<TBuffer>(CMD_BUFFER_CMD_BUFFER_SIZE, 0);
		m_pReplay->Reset();
		m_pReplay->AddRenderCalls(Source.m_RenderCallCount);
		m_vMotion.clear();
		m_Index = 0;
		bool Cleared = false;
		int TempBuffer = -1;
		int TempContainer = -1;
		for(auto *pCmd = Source.Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			bool Ok;
			switch(pCmd->m_Cmd)
			{
			case TBuffer::CMD_CLEAR:
				Cleared = true;
				Ok = m_pReplay->AddCommandUnsafe(*static_cast<TBuffer::SCommand_Clear *>(pCmd));
				break;
			case TBuffer::CMD_FRAME_EFFECT:
				Ok = m_pReplay->AddCommandUnsafe(*static_cast<TBuffer::SCommand_FrameEffect *>(pCmd));
				break;
			case TBuffer::CMD_RENDER: Ok = CopyDraw<TBuffer::SCommand_Render>(pCmd, -1); break;
			case TBuffer::CMD_RENDER_TEX3D: Ok = CopyDraw<TBuffer::SCommand_RenderTex3D>(pCmd, -1); break;
			case TBuffer::CMD_RENDER_TILE_LAYER: Ok = CopyLayer<TBuffer::SCommand_RenderTileLayer>(pCmd); break;
			case TBuffer::CMD_RENDER_BORDER_TILE: Ok = CopyLayer<TBuffer::SCommand_RenderBorderTile>(pCmd); break;
			case TBuffer::CMD_RENDER_QUAD_LAYER:
			case TBuffer::CMD_RENDER_QUAD_LAYER_GROUPED: Ok = CopyLayer<TBuffer::SCommand_RenderQuadLayer>(pCmd); break;
			case TBuffer::CMD_RENDER_TEXT: Ok = CopyLayer<TBuffer::SCommand_RenderText>(pCmd); break;
			case TBuffer::CMD_RENDER_QUAD_CONTAINER: Ok = CopyLayer<TBuffer::SCommand_RenderQuadContainer>(pCmd); break;
			case TBuffer::CMD_RENDER_QUAD_CONTAINER_EX: Ok = CopyLayer<TBuffer::SCommand_RenderQuadContainerEx>(pCmd); break;
			case TBuffer::CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE: Ok = CopyLayer<TBuffer::SCommand_RenderQuadContainerAsSpriteMultiple>(pCmd); break;

			// Single-use text uploads live in the source arena. Rebuild only
			// complete create/draw/destroy sequences, never persistent objects.
			case TBuffer::CMD_CREATE_BUFFER_OBJECT:
			{
				auto &Cmd = *static_cast<TBuffer::SCommand_CreateBufferObject *>(pCmd);
				if(TempBuffer != -1 || Cmd.m_DeletePointer || !Cmd.m_pUploadData ||
					!(Cmd.m_Flags & IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT))
					return false;
				TempBuffer = Cmd.m_BufferIndex;
				Ok = m_pReplay->AddCommandUnsafe(Cmd);
				break;
			}
			case TBuffer::CMD_CREATE_BUFFER_CONTAINER:
			{
				auto &Cmd = *static_cast<TBuffer::SCommand_CreateBufferContainer *>(pCmd);
				if(TempBuffer == -1 || TempContainer != -1 || Cmd.m_VertBufferBindingIndex != TempBuffer)
					return false;
				TempContainer = Cmd.m_BufferContainerIndex;
				Ok = m_pReplay->AddCommandUnsafe(Cmd);
				break;
			}
			case TBuffer::CMD_DELETE_BUFFER_CONTAINER:
			{
				auto &Cmd = *static_cast<TBuffer::SCommand_DeleteBufferContainer *>(pCmd);
				if(TempContainer == -1 || Cmd.m_BufferContainerIndex != TempContainer || !Cmd.m_DestroyAllBO)
					return false;
				TempContainer = TempBuffer = -1;
				Ok = m_pReplay->AddCommandUnsafe(Cmd);
				break;
			}
			case TBuffer::CMD_INDICES_REQUIRED_NUM_NOTIFY:
			case TBuffer::CMD_TEXT_TEXTURE_UPDATE:
				continue;
			case TBuffer::CMD_SWAP:
				m_vViews.resize(m_Index);
				return Cleared && TempBuffer == -1 && !pCmd->m_pNext && m_pReplay->AddCommandUnsafe(TBuffer::SCommand_Swap{});
			default:
				// Skip split frames, readbacks, window events and resource mutations.
				return false;
			}
			if(!Ok)
				return false;
		}
		return false;
	}

public:
	void Reset()
	{
		m_Next = 0;
		m_Last = {};
		m_Carry = 0;
		m_vViews.clear();
	}

	bool Pending() const { return m_Next != 0; }
	TClock::time_point Deadline() const { return m_Last + m_Step * m_Next; }

	void Capture(TBuffer &Source, TClock::time_point Now)
	{
		auto *pTail = Source.Tail();
		auto *pSwap = pTail && pTail->m_Cmd == TBuffer::CMD_SWAP ? static_cast<TBuffer::SCommand_Swap *>(pTail) : nullptr;
		if(!pSwap || !pSwap->m_FrameMultiplier || !Prepare(Source))
		{
			Reset();
			return;
		}
		m_Interval = Now - m_Last;
		m_Last = Now;
		m_Next = 0;
		if(m_vMotion.empty() || m_Interval < std::chrono::milliseconds(1) || m_Interval > std::chrono::milliseconds(100))
			return;
		// Distribute fractional ratios (e.g. 60 to 140 FPS) across native
		// frames. Space the chosen number of presents evenly in this interval.
		m_Count = pSwap->m_FrameMultiplier;
		if(pSwap->m_FrameTarget)
		{
			const double Ratio = std::chrono::duration<double>(m_Interval).count() * pSwap->m_FrameTarget;
			const double Budget = std::clamp(Ratio, 1.0, 4.0) + m_Carry;
			m_Count = static_cast<int>(Budget);
			m_Carry = Budget - m_Count;
		}
		else
			m_Carry = 0;
		m_Step = m_Interval / m_Count;
		if(m_Count > 1)
			m_Next = 1;
	}

	TBuffer *Generate(TClock::time_point Now)
	{
		if(!Pending() || Now < Deadline())
			return nullptr;
		const auto Elapsed = Now - m_Last;
		if(Elapsed >= m_Interval)
		{
			m_Next = 0;
			return nullptr;
		}
		const float Fraction = std::chrono::duration<float>(Elapsed) / m_Interval;
		for(auto &Motion : m_vMotion)
		{
			Motion.m_pState->m_ScreenTL = Motion.m_TopLeft + Motion.m_Delta * Fraction;
			Motion.m_pState->m_ScreenBR = Motion.m_BottomRight + Motion.m_Delta * Fraction;
		}
		// Never burst missed slots after the renderer stalls.
		++m_Next;
		if(m_Next >= m_Count || Deadline() <= Now)
			m_Next = 0;
		return m_pReplay.get();
	}
};

#endif
