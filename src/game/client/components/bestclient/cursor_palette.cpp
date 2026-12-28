/* Copyright © 2026 BestProject Team */
#include "cursor_palette.h"

#include <base/str.h>

#include <engine/storage.h>

#include <algorithm>
#include <array>

namespace BestClientCursor
{
	static SPalette s_Palette;

	const SPalette &Palette()
	{
		return s_Palette;
	}

	static SPalette Analyze(const CImageInfo &Image)
	{
		struct SBin
		{
			vec3 m_Sum{};
			float m_Weight = 0.0f;
			float m_Edge = 0.0f;

			vec3 Color() const { return m_Sum / m_Weight; }
		};

		if(!Image.m_pData || !Image.m_Width || !Image.m_Height)
			return {};

		constexpr int Levels = 8;
		constexpr float MinAlpha = 0.35f;
		std::array<SBin, Levels * Levels * Levels> aBins{};
		float EdgeWeight = 0.0f;
		const auto Level = [](float Value) { return round_to_int(Value * (Levels - 1)); };
		const size_t Step = std::max<size_t>(1, std::max(Image.m_Width, Image.m_Height) / 256);
		const auto Visible = [&](size_t X, size_t Y) {
			return Image.PixelColor(X, Y).a >= MinAlpha;
		};
		for(size_t Y = 0; Y < Image.m_Height; Y += Step)
		{
			for(size_t X = 0; X < Image.m_Width; X += Step)
			{
				const ColorRGBA Pixel = Image.PixelColor(X, Y);
				if(Pixel.a < MinAlpha)
					continue;
				SBin &Bin = aBins[(Level(Pixel.r) * Levels + Level(Pixel.g)) * Levels + Level(Pixel.b)];
				Bin.m_Sum += vec3(Pixel.r, Pixel.g, Pixel.b) * Pixel.a;
				Bin.m_Weight += Pixel.a;
				if(X < Step || Y < Step || X + Step >= Image.m_Width || Y + Step >= Image.m_Height ||
					!Visible(X - Step, Y) || !Visible(X + Step, Y) || !Visible(X, Y - Step) || !Visible(X, Y + Step))
				{
					Bin.m_Edge += Pixel.a;
					EdgeWeight += Pixel.a;
				}
			}
		}

		if(EdgeWeight == 0.0f)
			return {};

		const SBin &Edge = *std::max_element(aBins.begin(), aBins.end(), [](const SBin &A, const SBin &B) { return A.m_Edge < B.m_Edge; });
		const bool HasOutline = Edge.m_Edge > EdgeWeight * 0.6f;
		const vec3 EdgeColor = Edge.Color();
		const auto IsFill = [&](const SBin &Bin) {
			return Bin.m_Weight > 0.0f && (!HasOutline || distance(Bin.Color(), EdgeColor) > 0.25f);
		};
		const SBin *pFill = nullptr;
		for(const SBin &Bin : aBins)
		{
			if(IsFill(Bin) && (!pFill || Bin.m_Weight > pFill->m_Weight))
				pFill = &Bin;
		}

		const vec3 White(1.0f, 1.0f, 1.0f);
		const vec3 Black(0.0f, 0.0f, 0.0f);
		const auto Brightness = [](vec3 Color) { return dot(Color, vec3(0.299f, 0.587f, 0.114f)); };
		vec3 Tip = pFill ? pFill->Color() : EdgeColor;
		vec3 Base = Tip;
		float BestScore = 0.0f;
		for(const SBin &Bin : aBins)
		{
			if(!pFill || Bin.m_Weight < pFill->m_Weight * 0.15f || !IsFill(Bin))
				continue;
			const float Score = distance(Bin.Color(), Tip) * Bin.m_Weight;
			if(Score > BestScore)
			{
				Base = Bin.Color();
				BestScore = Score;
			}
		}
		if(Brightness(Base) > Brightness(Tip))
			std::swap(Base, Tip);
		const vec3 Contrast = Brightness(Tip) > 0.5f ? Black : White;
		const vec3 Outline = HasOutline && pFill ? EdgeColor : Contrast;
		if(distance(Tip, Base) < 0.12f)
			Base = mix(Tip, Outline, 0.22f);

		const auto Rgba = [](vec3 Color) { return ColorRGBA(Color.r, Color.g, Color.b); };
		return {Rgba(Outline), Rgba(Tip), Rgba(Base), Rgba(mix(Base, Tip, 0.5f)),
			Rgba(mix(Tip, White, 0.5f)), Rgba(mix(Base, Tip, 0.75f))};
	}

	IGraphics::CTextureHandle Load(IGraphics *pGraphics, const char *pName, bool AsDir, const char *pDefault)
	{
		s_Palette = {};
		if(!pName || !pName[0])
			return pGraphics->NullTexture();
		if(str_comp(pName, "default") == 0)
			return pGraphics->LoadTexture(pDefault, IStorage::TYPE_ALL);

		const auto TryLoad = [&](const char *pSuffix) {
			char aPath[IO_MAX_PATH_LENGTH];
			str_format(aPath, sizeof(aPath), "assets/cursor/%s%s", pName, pSuffix);
			CImageInfo Image;
			if(!pGraphics->LoadPng(Image, aPath, IStorage::TYPE_ALL))
				return pGraphics->NullTexture();
			const SPalette Colors = Analyze(Image);
			const auto Texture = pGraphics->LoadTextureRawMove(Image, 0, aPath);
			if(!Texture.IsValid() || Texture.IsNullTexture())
				return pGraphics->NullTexture();
			s_Palette = Colors;
			return Texture;
		};

		auto Texture = AsDir ? pGraphics->NullTexture() : TryLoad(".png");
		if(Texture.IsNullTexture())
			Texture = TryLoad("/gui_cursor.png");
		if(Texture.IsNullTexture())
			Texture = TryLoad("/cursor.png");
		return Texture;
	}
}
