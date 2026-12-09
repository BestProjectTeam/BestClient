/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_VOTE_MAP_PREVIEW_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_VOTE_MAP_PREVIEW_H

#include <engine/graphics.h>

#include <memory>
#include <string>

class CGameClient;
class CVoteMapThumbnailJob;
class IHttpRequest;
class CUIRect;

class CVoteMapPreview
{
	enum class EState
	{
		INITIAL,
		CATALOG,
		REQUEST,
		DECODE,
		READY,
		UNAVAILABLE,
	};

	EState m_State = EState::INITIAL;
	std::string m_Name;
	std::string m_Mapper;
	int m_Stars = -1;
	std::shared_ptr<IHttpRequest> m_pRequest;
	std::shared_ptr<CVoteMapThumbnailJob> m_pDecode;
	IGraphics::CTextureHandle m_Texture;
	float m_Aspect = 1.0f;

	void Update(CGameClient *pClient, const char *pDescription, const char *pReason);
	bool ParseDescription(const char *pDescription, const char *pReason);
	void Draw(IGraphics *pGraphics, const CUIRect &Rect, int Corners, float Rounding, float Alpha) const;

public:
	void Reset(IGraphics *pGraphics);
	void Cancel(IGraphics *pGraphics);
	void Suspend(IGraphics *pGraphics);
	bool Render(CGameClient *pClient, const char *pDescription, const char *pReason, const CUIRect &Rect, int Corners, float Rounding, float Alpha);
};

#endif
