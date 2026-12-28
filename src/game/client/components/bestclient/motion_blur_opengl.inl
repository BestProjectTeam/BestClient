/* Copyright © 2026 BestProject Team */
#include <game/client/components/bestclient/motion_blur.h>

#include <cmath>

bool CCommandProcessorFragment_OpenGL3_3::EnsureMotionBlurTexture(int Count)
{
	SBcMotionBlurOpenGLState &State = m_MotionBlur;
	if(State.m_TexWidth != m_CanvasWidth || State.m_TexHeight != m_CanvasHeight)
		DestroyMotionBlurTexture();
	if(m_MaxTexSize <= 0 || m_CanvasWidth > (uint32_t)m_MaxTexSize || m_CanvasHeight > (uint32_t)m_MaxTexSize)
		return false;

	State.m_TexWidth = m_CanvasWidth;
	State.m_TexHeight = m_CanvasHeight;
	for(int i = 0; i < Count; ++i)
	{
		TWGLuint &Texture = State.m_aTexture[i];
		if(Texture)
			continue;
		if(glGetError() != GL_NO_ERROR)
			return false;
		glGenTextures(1, &Texture);
		if(!Texture)
			return false;
		glBindTexture(GL_TEXTURE_2D, Texture);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, State.m_TexWidth, State.m_TexHeight, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
		glBindTexture(GL_TEXTURE_2D, 0);
		if(glGetError() != GL_NO_ERROR)
		{
			DestroyMotionBlurTexture();
			return false;
		}
	}
	return true;
}

void CCommandProcessorFragment_OpenGL3_3::DestroyMotionBlurTexture()
{
	SBcMotionBlurOpenGLState &State = m_MotionBlur;
	for(TWGLuint &Texture : State.m_aTexture)
	{
		if(Texture != 0)
			glDeleteTextures(1, &Texture);
		Texture = 0;
	}
	State.m_FrameCaptured = false;
	State.m_TexWidth = 0;
	State.m_TexHeight = 0;
	State.m_ReadIndex = 0;
	State.m_HistoryValid = false;
	State.m_LastTime = 0;
}

void CCommandProcessorFragment_OpenGL3_3::RenderMotionBlurGL()
{
	SBcMotionBlurOpenGLState &State = m_MotionBlur;
	const int ReadIndex = State.m_ReadIndex;
	const int WriteIndex = 1 - ReadIndex;

	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, State.m_aTexture[ReadIndex]);

	if(!State.m_HistoryValid)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, State.m_TexWidth, State.m_TexHeight);
		glBindTexture(GL_TEXTURE_2D, State.m_aTexture[WriteIndex]);
		glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, State.m_TexWidth, State.m_TexHeight);
		glBindTexture(GL_TEXTURE_2D, 0);
		State.m_HistoryValid = true;
		return;
	}

	const float StrengthT = g_Config.m_BcMotionBlurStrength / 95.0f;
	const float RefAlpha60 = StrengthT * StrengthT * 0.58f;
	const float FrameTime = BcMotionBlurAdvanceFrameTime(State.m_LastTime);
	const float BlendAlpha = BcMotionBlurPersistence(RefAlpha60, FrameTime);
	if(BlendAlpha <= 0.0f)
		return;

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, m_CanvasWidth, m_CanvasHeight);

	DrawFrameTexture(State.m_aTexture[ReadIndex], {IGraphics::SFrameEffect::EMode::OVERLAY, BlendAlpha});

	glBindTexture(GL_TEXTURE_2D, State.m_aTexture[WriteIndex]);
	glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, State.m_TexWidth, State.m_TexHeight);
	glBindTexture(GL_TEXTURE_2D, 0);
	State.m_ReadIndex = WriteIndex;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_FrameEffect(const IGraphics::SFrameEffect &Effect)
{
	using EMode = IGraphics::SFrameEffect::EMode;
	const bool Captured = m_MotionBlur.m_FrameCaptured;
	m_MotionBlur.m_FrameCaptured = false;
	if(!m_CanvasWidth || !m_CanvasHeight || Effect.m_Mode == EMode::SAVE_LOADING)
		return;

	glActiveTexture(GL_TEXTURE0);
	if(Effect.m_Mode == EMode::OVERLAY)
	{
		if(!Captured || m_MotionBlur.m_TexWidth != m_CanvasWidth || m_MotionBlur.m_TexHeight != m_CanvasHeight)
			return;
	}
	else if(!EnsureMotionBlurTexture(1))
		return;

	m_MotionBlur.m_FrameEffect = true;
	const TWGLuint Texture = m_MotionBlur.m_aTexture[0];
	if(Effect.m_Mode != EMode::OVERLAY)
	{
		glBindTexture(GL_TEXTURE_2D, Texture);
		glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_ViewportX, m_ViewportY, m_CanvasWidth, m_CanvasHeight);
		if(glGetError() != GL_NO_ERROR)
		{
			glBindTexture(GL_TEXTURE_2D, 0);
			return;
		}
		m_MotionBlur.m_FrameCaptured = Effect.m_Mode == EMode::CAPTURE;
	}
	if(Effect.m_Mode != EMode::CAPTURE)
		DrawFrameTexture(Texture, Effect);
	glBindTexture(GL_TEXTURE_2D, 0);
}

void CCommandProcessorFragment_OpenGL3_3::DrawFrameTexture(TWGLuint Texture, const IGraphics::SFrameEffect &Effect)
{
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	if(m_LastClipEnable)
	{
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}

	UseProgram(m_pPrimitiveProgramTextured);
	const float aIdentityPos[8] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
	glUniformMatrix4x2fv(m_pPrimitiveProgramTextured->m_LocPos, 1, true, aIdentityPos);
	m_pPrimitiveProgramTextured->m_LastScreenTL = vec2(0.0f, 0.0f);
	m_pPrimitiveProgramTextured->m_LastScreenBR = vec2(0.0f, 0.0f);

	glBindSampler(0, 0);
	glBindTexture(GL_TEXTURE_2D, Texture);
	glUniform1i(m_pPrimitiveProgramTextured->m_LocTextureSampler, 0);
	m_pPrimitiveProgramTextured->m_LastTextureSampler = -1;

	TBcFrameVertices aVertices;
	const int Count = BcFrameVertices(aVertices, Effect, vec2(m_CanvasWidth, m_CanvasHeight), vec2(1, 1), true);
	UploadStreamBufferData(EPrimitiveType::QUADS, aVertices.data(), sizeof(CCommandBuffer::SVertex), Count);
	glBindVertexArray(m_aPrimitiveDrawVertexId[m_LastStreamBuffer]);
	if(m_aLastIndexBufferBound[m_LastStreamBuffer] != m_QuadDrawIndexBufferId)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		m_aLastIndexBufferBound[m_LastStreamBuffer] = m_QuadDrawIndexBufferId;
	}
	glDrawElements(GL_TRIANGLES, 6 * Count, GL_UNSIGNED_INT, nullptr);
	m_LastStreamBuffer = (m_LastStreamBuffer + 1 >= MAX_STREAM_BUFFER_COUNT ? 0 : m_LastStreamBuffer + 1);

	m_LastBlendMode = EBlendMode::NONE;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_BeforeSwap()
{
	SBcMotionBlurOpenGLState &State = m_MotionBlur;
	State.m_FrameCaptured = false;
	if(State.m_FrameEffect)
	{
		State.m_FrameEffect = false;
		State.m_HistoryValid = false;
		State.m_LastTime = 0;
		return;
	}
	const bool Enabled = BcMotionBlurEnabled();
	if(!Enabled && State.m_aTexture[0] != 0)
		DestroyMotionBlurTexture();
	if(Enabled != State.m_EnabledLastFrame)
	{
		State.m_HistoryValid = false;
		State.m_LastTime = 0;
		State.m_EnabledLastFrame = Enabled;
	}
	if(!Enabled || m_CanvasWidth == 0 || m_CanvasHeight == 0)
		return;

	if(EnsureMotionBlurTexture(2))
		RenderMotionBlurGL();
}
