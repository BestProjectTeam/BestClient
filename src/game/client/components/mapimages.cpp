/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "mapimages.h"

#include <base/bytes.h> // bestclient
#include <base/dbg.h>
#include <base/io.h> // bestclient
#include <base/log.h>
#include <base/math.h>
#include <base/mem.h>

#include <engine/engine.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/map.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/gameclient.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <condition_variable>
#include <cstdlib> // bestclient
#include <limits> // bestclient
#include <memory>
#include <mutex>
#include <vector>

CMapImages::CMapImages()
{
	m_Count = 0;
	std::fill(std::begin(m_aEntitiesIsLoaded), std::end(m_aEntitiesIsLoaded), false);
	m_SpeedupArrowIsLoaded = false;
	m_TuneColorsIsLoaded = false;

	str_copy(m_aEntitiesPath, "editor/entities_clear");

	static_assert(std::size(gs_apModEntitiesNames) == MAP_IMAGE_MOD_TYPE_COUNT, "Mod name string count is not equal to mod type count");
}

void CMapImages::OnInit()
{
	m_TextureScale = g_Config.m_ClTextEntitiesSize;
	InitOverlayTextures();

	if(str_comp(g_Config.m_ClAssetsEntities, "default") == 0)
		str_copy(m_aEntitiesPath, "editor/entities_clear");
	else
	{
		str_format(m_aEntitiesPath, sizeof(m_aEntitiesPath), "assets/entities/%s", g_Config.m_ClAssetsEntities);
	}

	Console()->Chain("cl_text_entities_size", ConchainClTextEntitiesSize, this);
}

void CMapImages::Unload()
{
	// unload all textures
	for(int i = 0; i < m_Count; i++)
	{
		Graphics()->UnloadTexture(&m_aTextures[i]);
		m_aTextures[i].Invalidate(); // bestclient
	}
}

namespace
{

	constexpr size_t MAX_PARALLEL_MAP_IMAGES = 4; // bestclient
	constexpr size_t MAP_IMAGE_BATCH_BUDGET = 64 * 1024 * 1024;
	constexpr size_t MAX_PNG_FILE_BYTES = 1024 * 1024 * 1024;

	struct SExternalImageTask
	{
		int m_Index = -1;
		int m_LoadFlag = 0;
		char m_aPath[IO_MAX_PATH_LENGTH]{};
		unsigned char m_aHeader[24]{};
		std::unique_ptr<void, decltype(&io_close)> m_pFile{nullptr, io_close};
		unsigned m_FileSize = 0;
		size_t m_EstimatedBytes = 0;
		CImageInfo m_ImageInfo;
		bool m_Success = false;

		bool Open(IStorage *pStorage)
		{
			m_pFile.reset(pStorage->OpenFile(m_aPath, IOFLAG_READ, IStorage::TYPE_ALL));
			if(!m_pFile)
				return false;

			const int64_t Size = io_length(m_pFile.get());
			if(Size < (int64_t)sizeof(m_aHeader) || Size >= (int64_t)MAX_PNG_FILE_BYTES ||
				io_read(m_pFile.get(), m_aHeader, sizeof(m_aHeader)) != sizeof(m_aHeader) ||
				mem_comp(m_aHeader, "\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16) != 0 ||
				io_seek(m_pFile.get(), 0, EIoSeekOrigin::START) != 0)
				return false;

			const size_t Width = bytes_be_to_uint(m_aHeader + 16);
			const size_t Height = bytes_be_to_uint(m_aHeader + 20);
			constexpr size_t BYTES_PER_PIXEL = 8;
			constexpr size_t ROW_OVERHEAD = sizeof(void *) + 32;
			constexpr size_t MAX_BYTES = std::numeric_limits<size_t>::max();
			if(Width == 0 || Height == 0 || Width > (MAX_BYTES - ROW_OVERHEAD) / BYTES_PER_PIXEL ||
				Height > (MAX_BYTES - (size_t)Size) / (Width * BYTES_PER_PIXEL + ROW_OVERHEAD))
				return false;

			m_FileSize = (unsigned)Size;
			m_EstimatedBytes = m_FileSize + Height * (Width * BYTES_PER_PIXEL + ROW_OVERHEAD);
			return true;
		}

		void Load(IGraphics *pGraphics)
		{
			std::unique_ptr<uint8_t, decltype(&free)> pBytes(static_cast<uint8_t *>(malloc(m_FileSize)), free);
			if(pBytes && io_read(m_pFile.get(), pBytes.get(), m_FileSize) == m_FileSize &&
				mem_comp(pBytes.get(), m_aHeader, sizeof(m_aHeader)) == 0 &&
				pGraphics->LoadPng(m_ImageInfo, pBytes.get(), m_FileSize, m_aPath))
			{
				m_Success = m_ImageInfo.m_pData && (m_ImageInfo.m_Format == CImageInfo::FORMAT_RGB || m_ImageInfo.m_Format == CImageInfo::FORMAT_RGBA);
			}
			m_pFile.reset();
			if(!m_Success)
				m_ImageInfo.Free();
		}
	};

	struct SJobSync
	{
		size_t m_Remaining;
		std::mutex m_Mutex;
		std::condition_variable m_Cv;
	};

	class CMapImageLoadJob : public IJob
	{
		IGraphics *m_pGraphics;
		std::shared_ptr<SExternalImageTask> m_pTask;
		std::shared_ptr<SJobSync> m_pSync;

	public:
		CMapImageLoadJob(IGraphics *pGraphics, std::shared_ptr<SExternalImageTask> pTask, std::shared_ptr<SJobSync> pSync) :
			m_pGraphics(pGraphics), m_pTask(std::move(pTask)), m_pSync(std::move(pSync))
		{
		}

		~CMapImageLoadJob() override
		{
			const std::lock_guard<std::mutex> Lock(m_pSync->m_Mutex);
			if(--m_pSync->m_Remaining == 0)
				m_pSync->m_Cv.notify_one();
		}

		void Run() override
		{
			m_pTask->Load(m_pGraphics);
		}
	}; // bestclient

} // namespace

void CMapImages::OnMapLoadImpl(class CLayers *pLayers, IMap *pMap)
{
	Unload();

	int Start;
	pMap->GetType(MAPITEMTYPE_IMAGE, &Start, &m_Count);
	m_Count = std::clamp<int>(m_Count, 0, MAX_MAPIMAGES);

	unsigned char aTextureUsedByTileOrQuadLayerFlag[MAX_MAPIMAGES] = {0}; // 0: nothing, 1(as flag): tile layer, 2(as flag): quad layer
	for(int GroupIndex = 0; GroupIndex < pLayers->NumGroups(); GroupIndex++)
	{
		const CMapItemGroup *pGroup = pLayers->GetGroup(GroupIndex);
		if(!pGroup)
		{
			continue;
		}

		for(int LayerIndex = 0; LayerIndex < pGroup->m_NumLayers; LayerIndex++)
		{
			const CMapItemLayer *pLayer = pLayers->GetLayer(pGroup->m_StartLayer + LayerIndex);
			if(!pLayer)
			{
				continue;
			}

			if(pLayer->m_Type == LAYERTYPE_TILES)
			{
				const CMapItemLayerTilemap *pLayerTilemap = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer);
				if(pLayerTilemap->m_Image >= 0 && pLayerTilemap->m_Image < m_Count)
				{
					aTextureUsedByTileOrQuadLayerFlag[pLayerTilemap->m_Image] |= 1;
				}
			}
			else if(pLayer->m_Type == LAYERTYPE_QUADS)
			{
				const CMapItemLayerQuads *pLayerQuads = reinterpret_cast<const CMapItemLayerQuads *>(pLayer);
				if(pLayerQuads->m_Image >= 0 && pLayerQuads->m_Image < m_Count)
				{
					aTextureUsedByTileOrQuadLayerFlag[pLayerQuads->m_Image] |= 2;
				}
			}
		}
	}

	// load new textures
	bool ShowWarning = false;
	std::vector<std::shared_ptr<SExternalImageTask>> vBatch; // bestclient
	size_t BatchBytes = 0;
	const auto Upload = [&](int Index, IGraphics::CTextureHandle Texture, const char *pName) {
		if(!Texture.IsValid() || Texture.IsNullTexture())
		{
			log_error("mapimages", "Failed to upload map image %d '%s'.", Index, pName);
			ShowWarning = true;
			return;
		}
		m_aTextures[Index] = Texture;
	};
	const auto LoadBatch = [&]() {
		if(vBatch.empty())
			return;

		if(vBatch.size() > 1 && Engine())
		{
			auto pSync = std::make_shared<SJobSync>();
			pSync->m_Remaining = vBatch.size();
			for(const auto &pTask : vBatch)
				Engine()->AddJob(std::make_shared<CMapImageLoadJob>(Graphics(), pTask, pSync));

			std::unique_lock<std::mutex> Lock(pSync->m_Mutex);
			pSync->m_Cv.wait(Lock, [&]() { return pSync->m_Remaining == 0; });
		}
		else
		{
			for(const auto &pTask : vBatch)
				pTask->Load(Graphics());
		}

		bool Uploaded = false;
		for(const auto &pTask : vBatch)
		{
			if(pTask->m_Success)
			{
				Upload(pTask->m_Index, Graphics()->LoadTextureRawMove(pTask->m_ImageInfo, pTask->m_LoadFlag, pTask->m_aPath), pTask->m_aPath);
				Uploaded = true;
			}
			else
			{
				log_error("mapimages", "Failed to load map image %d '%s'.", pTask->m_Index, pTask->m_aPath);
				ShowWarning = true;
			}
		}
		vBatch.clear();
		BatchBytes = 0;
		if(Uploaded)
		{
			Graphics()->SubmitCommands();
			Graphics()->WaitForIdle();
		}
	}; // bestclient

	for(int i = 0; i < m_Count; i++)
	{
		if(aTextureUsedByTileOrQuadLayerFlag[i] == 0)
		{
			// skip loading unused images
			continue;
		}

		const int LoadFlag = (((aTextureUsedByTileOrQuadLayerFlag[i] & 1) != 0) ? Graphics()->TextureLoadFlags() : 0) | (((aTextureUsedByTileOrQuadLayerFlag[i] & 2) != 0) ? 0 : (Graphics()->HasTextureArraysSupport() ? IGraphics::TEXLOAD_NO_2D_TEXTURE : 0));
		m_aTextures[i] = Graphics()->NullTexture(); // bestclient
		const int ItemSize = pMap->GetItemSize(Start + i);
		const auto *pImg = static_cast<const CMapItemImage_v2 *>(pMap->GetItem(Start + i));
		if(!pImg || ItemSize < (int)sizeof(CMapItemImage_v1) ||
			(pImg->m_Version > 1 && (ItemSize < (int)sizeof(*pImg) || pImg->m_MustBe1 != 1)))
		{
			log_error("mapimages", "Failed to load map image %d: invalid map image type.", i);
			ShowWarning = true;
			continue;
		}

		char aName[IO_MAX_PATH_LENGTH];
		const bool NameWasLoaded = pMap->IsDataLoaded(pImg->m_ImageName);
		const char *pName = pMap->GetDataString(pImg->m_ImageName);
		str_copy(aName, pName ? pName : "");
		if(!NameWasLoaded)
			pMap->UnloadData(pImg->m_ImageName);
		if(pImg->m_External && aName[0] == '\0')
		{
			log_error("mapimages", "Failed to load map image %d: failed to load name.", i);
			ShowWarning = true;
			continue;
		} // bestclient

		if(pImg->m_External)
		{
			bool Translated = false;
			if(Client()->IsSixup())
			{
				Translated = // bestclient
					!str_comp(aName, "grass_doodads") ||
					!str_comp(aName, "grass_main") ||
					!str_comp(aName, "winter_main") ||
					!str_comp(aName, "generic_shadows") ||
					!str_comp(aName, "generic_unhookable") ||
					!str_comp(aName, "easter"); // bestclient
			}

			auto pTask = std::make_shared<SExternalImageTask>(); // bestclient
			pTask->m_Index = i;
			pTask->m_LoadFlag = LoadFlag;
			str_format(pTask->m_aPath, sizeof(pTask->m_aPath), "mapres/%s%s.png", aName, Translated ? "_0.7" : "");
			if(!pTask->Open(Storage()))
			{
				log_error("mapimages", "Failed to open map image %d '%s' or read its PNG header.", i, pTask->m_aPath);
				ShowWarning = true;
				continue;
			}

			if(!vBatch.empty() && (vBatch.size() == MAX_PARALLEL_MAP_IMAGES || pTask->m_EstimatedBytes > MAP_IMAGE_BATCH_BUDGET - BatchBytes))
				LoadBatch();
			BatchBytes += pTask->m_EstimatedBytes;
			vBatch.push_back(std::move(pTask));
			if(BatchBytes >= MAP_IMAGE_BATCH_BUDGET)
				LoadBatch(); // bestclient
		}
		else
		{
			pName = aName[0] != '\0' ? aName : "(error)"; // bestclient
			if(pImg->m_Width <= 0 || pImg->m_Height <= 0)
			{
				log_error("mapimages", "Failed to load map image %d '%s': invalid image dimensions.", i, pName);
				ShowWarning = true;
				continue;
			}

			const bool ImageWasLoaded = pMap->IsDataLoaded(pImg->m_ImageData); // bestclient

			CImageInfo ImageInfo;
			ImageInfo.m_Width = pImg->m_Width;
			ImageInfo.m_Height = pImg->m_Height;
			ImageInfo.m_Format = CImageInfo::FORMAT_RGBA;
			ImageInfo.m_pData = static_cast<uint8_t *>(pMap->GetData(pImg->m_ImageData));
			if(ImageInfo.m_pData && pMap->GetDataSize(pImg->m_ImageData) / 4 / pImg->m_Width >= pImg->m_Height) // bestclient
			{
				char aTexName[IO_MAX_PATH_LENGTH];
				str_format(aTexName, sizeof(aTexName), "embedded: %s", pName);
				Upload(i, Graphics()->LoadTextureRaw(ImageInfo, LoadFlag, aTexName), aTexName); // bestclient
			}
			else
			{
				log_error("mapimages", "Failed to load map image %d '%s': failed to load data.", i, pName); // bestclient
				ShowWarning = true;
			}
			if(!ImageWasLoaded) // bestclient
				pMap->UnloadData(pImg->m_ImageData); // bestclient
		}
	}

	LoadBatch(); // bestclient

	if(ShowWarning)
	{
		Client()->AddWarning(SWarning(Localize("Some map images could not be loaded. Check the local console for details.")));
	}
}

void CMapImages::OnMapLoad()
{
	OnMapLoadImpl(GameClient()->Layers(), GameClient()->Map());
}

void CMapImages::LoadBackground(class CLayers *pLayers, class IMap *pMap)
{
	OnMapLoadImpl(pLayers, pMap);
}

static EMapImageModType GetEntitiesModType(const CGameInfo &GameInfo)
{
	if(GameInfo.m_EntitiesFDDrace)
		return MAP_IMAGE_MOD_TYPE_FDDRACE;
	else if(GameInfo.m_EntitiesDDNet)
		return MAP_IMAGE_MOD_TYPE_DDNET;
	else if(GameInfo.m_EntitiesDDRace)
		return MAP_IMAGE_MOD_TYPE_DDRACE;
	else if(GameInfo.m_EntitiesRace)
		return MAP_IMAGE_MOD_TYPE_RACE;
	else if(GameInfo.m_EntitiesBW)
		return MAP_IMAGE_MOD_TYPE_BLOCKWORLDS;
	else if(GameInfo.m_EntitiesFNG)
		return MAP_IMAGE_MOD_TYPE_FNG;
	else if(GameInfo.m_EntitiesVanilla)
		return MAP_IMAGE_MOD_TYPE_VANILLA;
	else
		return MAP_IMAGE_MOD_TYPE_DDNET;
}

static bool IsValidTile(int LayerType, bool EntitiesAreMasked, EMapImageModType EntitiesModType, int TileIndex)
{
	if(TileIndex == TILE_AIR)
		return false;
	if(!EntitiesAreMasked)
		return true;

	if(EntitiesModType == MAP_IMAGE_MOD_TYPE_DDNET || EntitiesModType == MAP_IMAGE_MOD_TYPE_DDRACE)
	{
		if(EntitiesModType == MAP_IMAGE_MOD_TYPE_DDNET || TileIndex != TILE_SPEED_BOOST_OLD)
		{
			if(LayerType == MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH &&
				!IsValidGameTile(TileIndex) &&
				!IsValidFrontTile(TileIndex) &&
				!IsValidSpeedupTile(TileIndex) &&
				!IsValidTeleTile(TileIndex) &&
				!IsValidTuneTile(TileIndex))
			{
				return false;
			}
			else if(LayerType == MAP_IMAGE_ENTITY_LAYER_TYPE_SWITCH &&
				!IsValidSwitchTile(TileIndex))
			{
				return false;
			}
		}
	}
	else if(EntitiesModType == MAP_IMAGE_MOD_TYPE_RACE && IsCreditsTile(TileIndex))
	{
		return false;
	}
	else if(EntitiesModType == MAP_IMAGE_MOD_TYPE_FNG && IsCreditsTile(TileIndex))
	{
		return false;
	}
	else if(EntitiesModType == MAP_IMAGE_MOD_TYPE_VANILLA && IsCreditsTile(TileIndex))
	{
		return false;
	}
	return true;
}

IGraphics::CTextureHandle CMapImages::GetEntities(EMapImageEntityLayerType EntityLayerType)
{
	// bestclient
	return EntitiesForMod(EntityLayerType, GetEntitiesModType(GameClient()->m_GameInfo), !GameClient()->m_GameInfo.m_DontMaskEntities);
}

IGraphics::CTextureHandle CMapImages::EntitiesForMod(EMapImageEntityLayerType EntityLayerType, EMapImageModType EntitiesModType, bool EntitiesAreMasked)
{
	// bestclient

	if(!m_aEntitiesIsLoaded[(EntitiesModType * 2) + (int)EntitiesAreMasked])
	{
		m_aEntitiesIsLoaded[(EntitiesModType * 2) + (int)EntitiesAreMasked] = true;

		int TextureLoadFlag = 0;
		if(Graphics()->HasTextureArraysSupport())
			TextureLoadFlag = Graphics()->TextureLoadFlags() | IGraphics::TEXLOAD_NO_2D_TEXTURE;

		CImageInfo ImgInfo;
		char aPath[IO_MAX_PATH_LENGTH];
		str_format(aPath, sizeof(aPath), "%s/%s.png", m_aEntitiesPath, gs_apModEntitiesNames[EntitiesModType]);
		Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);

		// try as single ddnet replacement
		if(ImgInfo.m_pData == nullptr && EntitiesModType == MAP_IMAGE_MOD_TYPE_DDNET)
		{
			str_format(aPath, sizeof(aPath), "%s.png", m_aEntitiesPath);
			Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);
		}

		// try default
		if(ImgInfo.m_pData == nullptr)
		{
			str_format(aPath, sizeof(aPath), "editor/entities_clear/%s.png", gs_apModEntitiesNames[EntitiesModType]);
			Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);
		}

		if(ImgInfo.m_pData != nullptr)
		{
			CImageInfo BuildImageInfo;
			BuildImageInfo.m_Width = ImgInfo.m_Width;
			BuildImageInfo.m_Height = ImgInfo.m_Height;
			BuildImageInfo.m_Format = ImgInfo.m_Format;
			BuildImageInfo.Allocate(); // allocate already transparent image

			// convert tune tile to gray
			const size_t CopyWidth = ImgInfo.m_Width / 16;
			const size_t CopyHeight = ImgInfo.m_Height / 16;
			const size_t TuneTileX = static_cast<size_t>(TILE_TUNE % 16) * CopyWidth;
			const size_t TuneTileY = static_cast<size_t>(TILE_TUNE / 16) * CopyHeight;

			ConvertToGrayscaleRect(ImgInfo, TuneTileX, TuneTileY, CopyWidth, CopyHeight);

			// build game layer
			for(int LayerType = 0; LayerType < MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT; ++LayerType)
			{
				dbg_assert(!m_aaEntitiesTextures[(EntitiesModType * 2) + (int)EntitiesAreMasked][LayerType].IsValid(), "entities texture already loaded when it should not be");

				// set everything transparent
				mem_zero(BuildImageInfo.m_pData, BuildImageInfo.DataSize());

				for(int i = 0; i < 256; ++i)
				{
					int TileIndex = i;
					if(IsValidTile(LayerType, EntitiesAreMasked, EntitiesModType, TileIndex))
					{
						if(LayerType == MAP_IMAGE_ENTITY_LAYER_TYPE_SWITCH && TileIndex == TILE_SWITCHTIMEDOPEN)
						{
							TileIndex = 8;
						}

						const size_t OffsetX = (size_t)(TileIndex % 16) * CopyWidth;
						const size_t OffsetY = (size_t)(TileIndex / 16) * CopyHeight;
						BuildImageInfo.CopyRectFrom(ImgInfo, OffsetX, OffsetY, CopyWidth, CopyHeight, OffsetX, OffsetY);
					}
				}

				m_aaEntitiesTextures[(EntitiesModType * 2) + (int)EntitiesAreMasked][LayerType] = Graphics()->LoadTextureRaw(BuildImageInfo, TextureLoadFlag, aPath);
			}

			BuildImageInfo.Free();

			// build tune map from the tune tile
			if(Graphics()->HasTextureArraysSupport())
			{
				CImageInfo TuneMapInfo;
				TuneMapInfo.m_Width = ImgInfo.m_Width;
				TuneMapInfo.m_Height = ImgInfo.m_Height;
				TuneMapInfo.m_Format = ImgInfo.m_Format;
				TuneMapInfo.AllocateFillZero();

				for(int TileIndex = 1; TileIndex < 256; ++TileIndex)
				{
					size_t StartX = CopyWidth * (TileIndex % 16);
					size_t StartY = CopyHeight * (TileIndex / 16);
					TuneMapInfo.CopyRectFrom(ImgInfo, TuneTileX, TuneTileY, CopyWidth, CopyHeight, StartX, StartY);
					float Hue = std::fmod((TileIndex - 1) * normalized_golden_angle, 1.0f);
					ColorizeWithHueRect(TuneMapInfo, Hue, 0.75f, StartX, StartY, CopyWidth, CopyHeight);
				}
				m_TuneColorMapTexture = Graphics()->LoadTextureRawMove(TuneMapInfo, TextureLoadFlag);
				m_TuneColorsIsLoaded = true;
			}

			ImgInfo.Free();
		}
	}

	return m_aaEntitiesTextures[(EntitiesModType * 2) + (int)EntitiesAreMasked][EntityLayerType];
}

IGraphics::CTextureHandle CMapImages::GetSpeedupArrow()
{
	if(!m_SpeedupArrowIsLoaded)
	{
		int TextureLoadFlag = Graphics()->TextureLoadFlags() | IGraphics::TEXLOAD_NO_2D_TEXTURE;
		m_SpeedupArrowTexture = Graphics()->LoadTexture("editor/speed_arrow_array.png", IStorage::TYPE_ALL, TextureLoadFlag);
		m_SpeedupArrowIsLoaded = true;
	}
	return m_SpeedupArrowTexture;
}

IGraphics::CTextureHandle CMapImages::GetTuneColors()
{
	if(Graphics()->HasTextureArraysSupport())
	{
		if(!m_TuneColorsIsLoaded)
		{
			// load entities, this also loads the tune map
			GetEntities(EMapImageEntityLayerType::MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH);
			dbg_assert(m_TuneColorsIsLoaded, "Entities did not load the tune color map");
		}
		return m_TuneColorMapTexture;
	}
	else
	{
		return GetEntities(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH);
	}
}

IGraphics::CTextureHandle CMapImages::GetOverlayBottom()
{
	return m_OverlayBottomTexture;
}

IGraphics::CTextureHandle CMapImages::GetOverlayTop()
{
	return m_OverlayTopTexture;
}

IGraphics::CTextureHandle CMapImages::GetOverlayCenter()
{
	return m_OverlayCenterTexture;
}

void CMapImages::ChangeEntitiesPath(const char *pPath)
{
	if(str_comp(pPath, "default") == 0)
		str_copy(m_aEntitiesPath, "editor/entities_clear");
	else
	{
		str_format(m_aEntitiesPath, sizeof(m_aEntitiesPath), "assets/entities/%s", pPath);
	}

	for(int ModType = 0; ModType < MAP_IMAGE_MOD_TYPE_COUNT * 2; ++ModType)
	{
		if(m_aEntitiesIsLoaded[ModType])
		{
			for(int LayerType = 0; LayerType < MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT; ++LayerType)
			{
				Graphics()->UnloadTexture(&m_aaEntitiesTextures[ModType][LayerType]);
			}
			m_aEntitiesIsLoaded[ModType] = false;
		}
	}
}

void CMapImages::ConchainClTextEntitiesSize(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
	{
		CMapImages *pThis = static_cast<CMapImages *>(pUserData);
		pThis->SetTextureScale(g_Config.m_ClTextEntitiesSize);
	}
}

void CMapImages::SetTextureScale(int Scale)
{
	if(m_TextureScale == Scale)
		return;

	m_TextureScale = Scale;

	if(Graphics() && m_OverlayCenterTexture.IsValid()) // check if component was initialized
	{
		// reinitialize component
		Graphics()->UnloadTexture(&m_OverlayBottomTexture);
		Graphics()->UnloadTexture(&m_OverlayTopTexture);
		Graphics()->UnloadTexture(&m_OverlayCenterTexture);

		InitOverlayTextures();
	}
}

int CMapImages::GetTextureScale() const
{
	return m_TextureScale;
}

IGraphics::CTextureHandle CMapImages::UploadEntityLayerText(int TextureSize, int MaxWidth, int YOffset)
{
	CImageInfo TextImage;
	TextImage.m_Width = 1024;
	TextImage.m_Height = 1024;
	TextImage.m_Format = CImageInfo::FORMAT_RGBA;
	TextImage.AllocateFillZero();

	UpdateEntityLayerText(TextImage, TextureSize, MaxWidth, YOffset, 0);
	UpdateEntityLayerText(TextImage, TextureSize, MaxWidth, YOffset, 1);
	UpdateEntityLayerText(TextImage, TextureSize, MaxWidth, YOffset, 2, 255);

	const int TextureLoadFlag = Graphics()->TextureLoadFlags() | IGraphics::TEXLOAD_NO_2D_TEXTURE;
	return Graphics()->LoadTextureRawMove(TextImage, TextureLoadFlag);
}

void CMapImages::UpdateEntityLayerText(CImageInfo &TextImage, int TextureSize, int MaxWidth, int YOffset, int NumbersPower, int MaxNumber)
{
	char aBuf[4];
	int DigitsCount = NumbersPower + 1;

	int CurrentNumber = std::pow(10, NumbersPower);

	if(MaxNumber == -1)
		MaxNumber = CurrentNumber * 10 - 1;

	str_format(aBuf, sizeof(aBuf), "%d", CurrentNumber);

	int CurrentNumberSuitableFontSize = TextRender()->AdjustFontSize(aBuf, DigitsCount, TextureSize, MaxWidth);
	int UniversalSuitableFontSize = CurrentNumberSuitableFontSize * 0.92f; // should be smoothed enough to fit any digits combination

	YOffset += ((TextureSize - UniversalSuitableFontSize) / 2);

	for(; CurrentNumber <= MaxNumber; ++CurrentNumber)
	{
		str_format(aBuf, sizeof(aBuf), "%d", CurrentNumber);

		float x = (CurrentNumber % 16) * 64;
		float y = (CurrentNumber / 16) * 64;

		int ApproximateTextWidth = TextRender()->CalculateTextWidth(aBuf, DigitsCount, 0, UniversalSuitableFontSize);
		int XOffSet = (MaxWidth - std::clamp(ApproximateTextWidth, 0, MaxWidth)) / 2;

		TextRender()->UploadEntityLayerText(TextImage, (TextImage.m_Width / 16) - XOffSet, (TextImage.m_Height / 16) - YOffset, aBuf, DigitsCount, x + XOffSet, y + YOffset, UniversalSuitableFontSize);
	}
}

void CMapImages::InitOverlayTextures()
{
	int TextureSize = 64 * m_TextureScale / 100;
	TextureSize = std::clamp(TextureSize, 2, 64);
	int TextureToVerticalCenterOffset = (64 - TextureSize) / 2 + TextureSize * 0.1f; // should be used to move texture to the center of 64 pixels area

	if(!m_OverlayBottomTexture.IsValid())
	{
		m_OverlayBottomTexture = UploadEntityLayerText(TextureSize / 2, 64, 32 + TextureToVerticalCenterOffset / 2);
	}

	if(!m_OverlayTopTexture.IsValid())
	{
		m_OverlayTopTexture = UploadEntityLayerText(TextureSize / 2, 64, TextureToVerticalCenterOffset / 2);
	}

	if(!m_OverlayCenterTexture.IsValid())
	{
		m_OverlayCenterTexture = UploadEntityLayerText(TextureSize, 64, TextureToVerticalCenterOffset);
	}
}
