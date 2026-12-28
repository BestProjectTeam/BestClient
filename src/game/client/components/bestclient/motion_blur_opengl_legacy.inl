#include <game/client/components/bestclient/motion_blur.h>

void CCommandProcessorFragment_OpenGL::Cmd_BeforeSwap()
{
	if(!m_FrameTextureUsed && m_FrameTexture.m_Tex)
	{
		glDeleteTextures(1, &m_FrameTexture.m_Tex);
		m_FrameTexture = {};
	}
	m_FrameTextureUsed = false;
	m_FrameCaptured = false;
}

void CCommandProcessorFragment_OpenGL::Cmd_FrameEffect(const IGraphics::SFrameEffect &Effect)
{
#ifndef BACKEND_AS_OPENGL_ES
	using EMode = IGraphics::SFrameEffect::EMode;
	const bool Captured = m_FrameCaptured;
	m_FrameCaptured = false;
	if(!m_CanvasWidth || !m_CanvasHeight || Effect.m_Mode == EMode::SAVE_LOADING ||
		m_MaxTexSize <= 0 || m_CanvasWidth > (uint32_t)m_MaxTexSize || m_CanvasHeight > (uint32_t)m_MaxTexSize)
		return;
	if(Effect.m_Mode == EMode::OVERLAY && !Captured)
		return;
	const int Width = m_HasNPOTTextures ? (int)m_CanvasWidth : HighestBit(2 * m_CanvasWidth - 1);
	const int Height = m_HasNPOTTextures ? (int)m_CanvasHeight : HighestBit(2 * m_CanvasHeight - 1);
	if(Width > m_MaxTexSize || Height > m_MaxTexSize || glGetError() != GL_NO_ERROR)
		return;
	if(Effect.m_Mode == EMode::OVERLAY && (m_FrameTexture.m_Width != Width || m_FrameTexture.m_Height != Height))
		return;

	m_FrameTextureUsed = true;
	glPushAttrib(GL_ENABLE_BIT | GL_TEXTURE_BIT | GL_COLOR_BUFFER_BIT | GL_TRANSFORM_BIT | GL_CURRENT_BIT);
	if(glGetError() != GL_NO_ERROR)
		return;
	if(!m_FrameTexture.m_Tex)
		glGenTextures(1, &m_FrameTexture.m_Tex);
	if(!m_FrameTexture.m_Tex)
	{
		glPopAttrib();
		return;
	}
	glBindTexture(GL_TEXTURE_2D, m_FrameTexture.m_Tex);
	if(m_FrameTexture.m_Width != Width || m_FrameTexture.m_Height != Height)
	{
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, Width, Height, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
		if(glGetError() != GL_NO_ERROR)
		{
			glDeleteTextures(1, &m_FrameTexture.m_Tex);
			m_FrameTexture = {};
			glPopAttrib();
			return;
		}
		m_FrameTexture.m_Width = Width;
		m_FrameTexture.m_Height = Height;
	}
	if(Effect.m_Mode != IGraphics::SFrameEffect::EMode::OVERLAY)
		glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_ViewportX, m_ViewportY, m_CanvasWidth, m_CanvasHeight);
	if(glGetError() != GL_NO_ERROR)
	{
		glPopAttrib();
		return;
	}
	m_FrameCaptured = Effect.m_Mode == EMode::CAPTURE;
	if(!m_FrameCaptured)
	{
		glDisable(GL_SCISSOR_TEST);
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glEnable(GL_TEXTURE_2D);
		glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
		glMatrixMode(GL_PROJECTION);
		glPushMatrix();
		glLoadIdentity();
		glMatrixMode(GL_MODELVIEW);
		glPushMatrix();
		glLoadIdentity();
		TBcFrameVertices aVertices;
		const vec2 Size(m_CanvasWidth, m_CanvasHeight);
		const int Count = BcFrameVertices(aVertices, Effect, Size, Size / vec2(Width, Height), true);
		glBegin(GL_QUADS);
		for(int i = 0; i < Count * 4; ++i)
		{
			const auto &Vertex = aVertices[i];
			glColor4ub(255, 255, 255, Vertex.m_Color.a);
			glTexCoord2f(Vertex.m_Tex.x, Vertex.m_Tex.y);
			glVertex2f(Vertex.m_Pos.x, Vertex.m_Pos.y);
		}
		glEnd();
		glPopMatrix();
		glMatrixMode(GL_PROJECTION);
		glPopMatrix();
	}
	glPopAttrib();
#endif
}
