/* Copyright © 2026 BestProject Team */
#include "vote_map_preview.h"

#include <base/math.h>
#include <base/str.h>

#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/http.h>
#include <engine/shared/jobs.h>

#include <game/client/gameclient.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>
#include <utility>

namespace
{
	constexpr size_t MAX_THUMBNAIL_BYTES = 1024 * 1024;
	constexpr unsigned MAX_THUMBNAIL_SIDE = 1024;

	bool IsBoundedPng(const unsigned char *pData, size_t Size)
	{
		static constexpr unsigned char aHeader[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
		if(pData == nullptr || Size < 33 || Size > MAX_THUMBNAIL_BYTES || std::memcmp(pData, aHeader, sizeof(aHeader)) != 0)
			return false;
		const auto ReadSize = [](const unsigned char *pBytes) {
			return (unsigned(pBytes[0]) << 24) | (unsigned(pBytes[1]) << 16) | (unsigned(pBytes[2]) << 8) | unsigned(pBytes[3]);
		};
		const unsigned Width = ReadSize(pData + 16);
		const unsigned Height = ReadSize(pData + 20);
		return Width > 0 && Width <= MAX_THUMBNAIL_SIDE && Height > 0 && Height <= MAX_THUMBNAIL_SIDE;
	}
}

class CVoteMapThumbnailJob : public IJob
{
	std::shared_ptr<IHttpRequest> m_pRequest;

	void Run() override
	{
		unsigned char *pBytes = nullptr;
		size_t Size = 0;
		m_pRequest->Result(&pBytes, &Size);
		if(!IsBoundedPng(pBytes, Size))
			return;
		CByteBufferReader Reader(pBytes, Size);
		int Incompatible = 0;
		if(!CImageLoader::LoadPng(Reader, "vote map preview", m_Image, Incompatible))
			m_Image.Free();
	}

public:
	CImageInfo m_Image;

	explicit CVoteMapThumbnailJob(std::shared_ptr<IHttpRequest> pRequest) :
		m_pRequest(std::move(pRequest))
	{
		Abortable(true);
	}
};

void CVoteMapPreview::Reset(IGraphics *pGraphics)
{
	Cancel(pGraphics);
	m_State = EState::INITIAL;
	m_Name.clear();
	m_Mapper.clear();
	m_Stars = -1;
}

void CVoteMapPreview::Cancel(IGraphics *pGraphics)
{
	if(m_State == EState::INITIAL || m_State == EState::UNAVAILABLE)
		return;
	if(m_pRequest)
		m_pRequest->Abort();
	m_pRequest.reset();
	if(m_pDecode)
		m_pDecode->Abort();
	m_pDecode.reset();
	if(m_Texture.IsValid() && !m_Texture.IsNullTexture())
		pGraphics->UnloadTexture(&m_Texture);
	m_State = EState::UNAVAILABLE;
}

void CVoteMapPreview::Suspend(IGraphics *pGraphics)
{
	if(m_State == EState::CATALOG || m_State == EState::REQUEST || m_State == EState::DECODE)
		Reset(pGraphics);
}

bool CVoteMapPreview::ParseDescription(const char *pDescription, const char *pReason)
{
	if(str_has_cc(pDescription))
		return false;
	const std::string_view Description(pDescription);
	if(Description.empty() || Description.front() == ' ' || Description.back() == ' ')
		return false;
	for(const std::string_view Prefix : {"Map: ", "Change map to "})
	{
		if(Description.starts_with(Prefix))
		{
			const auto Name = Description.substr(Prefix.size());
			if(Name.empty() || Name.front() == ' ')
				return false;
			m_Name = Name;
			return true;
		}
	}
	if(str_comp(pReason, "/map") == 0)
	{
		m_Name = Description;
		return true;
	}
	const size_t Separator = Description.rfind(" | ");
	if(Separator == std::string_view::npos)
		return false;
	const auto Rating = Description.substr(Separator + 3);
	if(Rating.size() != sizeof("0/5 ★") - 1 || Rating.front() < '0' || Rating.front() > '5' || Rating.substr(1) != "/5 ★")
		return false;
	const auto MapAndMapper = Description.substr(0, Separator);
	const size_t MapperAt = MapAndMapper.rfind(" by ");
	if(MapperAt == std::string_view::npos || MapperAt == 0 || MapperAt + 4 >= MapAndMapper.size())
		return false;
	m_Name = MapAndMapper.substr(0, MapperAt);
	m_Mapper = MapAndMapper.substr(MapperAt + 4);
	m_Stars = Rating.front() - '0';
	return true;
}

void CVoteMapPreview::Update(CGameClient *pClient, const char *pDescription, const char *pReason)
{
	if(m_State == EState::INITIAL)
		m_State = ParseDescription(pDescription, pReason) ? EState::CATALOG : EState::UNAVAILABLE;
	if(m_State == EState::CATALOG)
	{
		std::string Url;
		if(!pClient->m_Menus.ServerMapPreview().ResolveVoteThumbnail(m_Name.c_str(), m_Mapper.c_str(), m_Stars, Url))
			return;
		m_State = EState::UNAVAILABLE;
		if(Url.empty())
			return;
		m_pRequest = HttpGet(Url.c_str());
		m_pRequest->MaxResponseSize(MAX_THUMBNAIL_BYTES);
		m_pRequest->Timeout(CTimeout{4000, 8000, 128, 4});
		m_pRequest->LogProgress(HTTPLOG::NONE);
		m_pRequest->FollowRedirects(false);
		pClient->Http()->Run(m_pRequest);
		m_State = EState::REQUEST;
	}
	if(m_State == EState::REQUEST && m_pRequest->Done())
	{
		if(m_pRequest->State() != EHttpState::DONE || m_pRequest->StatusCode() != 200)
		{
			Cancel(pClient->Graphics());
			return;
		}
		m_pDecode = std::make_shared<CVoteMapThumbnailJob>(std::move(m_pRequest));
		pClient->Engine()->AddJob(m_pDecode);
		m_State = EState::DECODE;
	}
	if(m_State == EState::DECODE && m_pDecode->Done())
	{
		m_State = EState::UNAVAILABLE;
		if(m_pDecode->State() == IJob::STATE_DONE && m_pDecode->m_Image.m_pData != nullptr)
		{
			CImageInfo &Image = m_pDecode->m_Image;
			m_Aspect = float(Image.m_Width) / float(Image.m_Height);
			m_Texture = pClient->Graphics()->LoadTextureRawMove(Image, 0, "vote map preview");
			if(m_Texture.IsValid() && !m_Texture.IsNullTexture())
				m_State = EState::READY;
		}
		m_pDecode.reset();
	}
}

bool CVoteMapPreview::Render(CGameClient *pClient, const char *pDescription, const char *pReason, const CUIRect &Rect, int Corners, float Rounding, float Alpha)
{
#if defined(CONF_PLATFORM_EMSCRIPTEN)
	return false;
#else
	if(Alpha <= 0.0f)
		return false;
	Update(pClient, pDescription, pReason);
	if(m_State != EState::READY)
		return false;
	Draw(pClient->Graphics(), Rect, Corners, Rounding, Alpha);
	return true;
#endif
}

void CVoteMapPreview::Draw(IGraphics *pGraphics, const CUIRect &Rect, int Corners, float Rounding, float Alpha) const
{
	const float Radius = std::min(Rounding, std::min(Rect.w, Rect.h) * 0.5f);
	const float Aspect = Rect.w / Rect.h;
	const float SpanU = std::min(1.0f, Aspect / m_Aspect);
	const float SpanV = std::min(1.0f, m_Aspect / Aspect);
	const auto U = [&](float X) { return 0.5f + (X / Rect.w - 0.5f) * SpanU; };
	const auto V = [&](float Y) { return 0.5f + (Y / Rect.h - 0.5f) * SpanV; };
	const auto Tint = [&](float Y) {
		const float Brightness = mix(0.44f, 0.31f, Y / Rect.h);
		return ColorRGBA(Brightness, Brightness, Brightness, Alpha);
	};
	const auto Inset = [&](float X, int Left, int Right) {
		float Offset = 0.0f;
		if((Corners & Left) && X < Radius)
			Offset = Radius - X;
		else if((Corners & Right) && X > Rect.w - Radius)
			Offset = X - (Rect.w - Radius);
		return Radius - std::sqrt(std::max(0.0f, Radius * Radius - Offset * Offset));
	};
	const auto Strip = [&](float Left, float Right) {
		if(Right <= Left)
			return;
		const float LT = Inset(Left, IGraphics::CORNER_TL, IGraphics::CORNER_TR);
		const float RT = Inset(Right, IGraphics::CORNER_TL, IGraphics::CORNER_TR);
		const float LB = Rect.h - Inset(Left, IGraphics::CORNER_BL, IGraphics::CORNER_BR);
		const float RB = Rect.h - Inset(Right, IGraphics::CORNER_BL, IGraphics::CORNER_BR);
		pGraphics->QuadsSetSubsetFree(U(Left), V(LT), U(Right), V(RT), U(Left), V(LB), U(Right), V(RB));
		pGraphics->SetColor4(Tint(LT), Tint(RT), Tint(RB), Tint(LB));
		const IGraphics::CFreeformItem Quad(Rect.x + Left, Rect.y + LT, Rect.x + Right, Rect.y + RT,
			Rect.x + Left, Rect.y + LB, Rect.x + Right, Rect.y + RB);
		pGraphics->QuadsDrawFreeform(&Quad, 1);
	};
	constexpr int Segments = 6;
	pGraphics->WrapClamp();
	pGraphics->TextureSet(m_Texture);
	pGraphics->QuadsBegin();
	for(int I = 0; I < Segments; ++I)
		Strip(Radius * I / Segments, Radius * (I + 1) / Segments);
	Strip(Radius, Rect.w - Radius);
	for(int I = 0; I < Segments; ++I)
		Strip(Rect.w - Radius + Radius * I / Segments, Rect.w - Radius + Radius * (I + 1) / Segments);
	pGraphics->QuadsEnd();
	pGraphics->TextureClear();
	pGraphics->WrapNormal();
}
