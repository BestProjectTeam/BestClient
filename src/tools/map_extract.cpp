// Adapted from TWMapImagesRecovery by Tardo: https://github.com/Tardo/TWMapImagesRecovery

#include <base/fs.h>
#include <base/io.h>
#include <base/logger.h>
#include <base/os.h>
#include <base/str.h>

#include <engine/gfx/image_loader.h>
#include <engine/map.h>
#include <engine/storage.h>

#include <game/mapitems.h>

static constexpr const char *const TOOL_NAME = "map_extract";

static void PrintMapInfo(IMap *pMap)
{
	// bestclient
	const int Index = pMap->FindItemIndex(MAPITEMTYPE_INFO, 0);
	if(Index >= 0 && pMap->GetItemSize(Index) >= (int)sizeof(CMapItemInfo))
	{
		const auto *pInfo = static_cast<const CMapItemInfo *>(pMap->GetItem(Index));
		// bestclient
		const char *pAuthor = pMap->GetDataString(pInfo->m_Author);
		log_info(TOOL_NAME, "author:  %s", pAuthor == nullptr ? "(error)" : pAuthor);
		const char *pMapVersion = pMap->GetDataString(pInfo->m_MapVersion);
		log_info(TOOL_NAME, "version: %s", pMapVersion == nullptr ? "(error)" : pMapVersion);
		const char *pCredits = pMap->GetDataString(pInfo->m_Credits);
		log_info(TOOL_NAME, "credits: %s", pCredits == nullptr ? "(error)" : pCredits);
		const char *pLicense = pMap->GetDataString(pInfo->m_License);
		log_info(TOOL_NAME, "license: %s", pLicense == nullptr ? "(error)" : pLicense);
	}
}

// bestclient
static bool FormatAssetPath(char (&aPath)[IO_MAX_PATH_LENGTH], const char *pDirectory, const char *pName, const char *pExtension)
{
	if(!pName || !pName[0] || (size_t)str_length(pDirectory) + str_length(pName) + str_length(pExtension) + 2 > sizeof(aPath))
		return false;
	char aFilename[IO_MAX_PATH_LENGTH];
	str_format(aFilename, sizeof(aFilename), "%s%s", pName, pExtension);
	if(!str_valid_filename(aFilename))
		return false;
	str_format(aPath, sizeof(aPath), "%s/%s", pDirectory, aFilename);
	return true;
}
// bestclient

static void ExtractMapImages(IMap *pMap, const char *pPathSave)
{
	int Start, Num;
	pMap->GetType(MAPITEMTYPE_IMAGE, &Start, &Num);
	for(int i = 0; i < Num; i++)
	{
		// bestclient
		const int ItemSize = pMap->GetItemSize(Start + i);
		if(ItemSize < (int)sizeof(CMapItemImage))
			continue;
		// bestclient
		const CMapItemImage_v2 *pItem = static_cast<CMapItemImage_v2 *>(pMap->GetItem(Start + i));
		if(pItem->m_External)
			continue;

		const char *pName = pMap->GetDataString(pItem->m_ImageName);
		// bestclient
		char aBuf[IO_MAX_PATH_LENGTH];
		if(!FormatAssetPath(aBuf, pPathSave, pName, ".png"))
		{
			log_error(TOOL_NAME, "Invalid name of image %d", i);
			continue;
		}
		// bestclient
		pMap->UnloadData(pItem->m_ImageName);

		// bestclient
		if(pItem->m_Version >= 2 && (ItemSize < (int)sizeof(*pItem) || pItem->m_MustBe1 != 1))
		{
			log_error(TOOL_NAME, "Ignoring image '%s' with invalid format", aBuf); // bestclient
			continue;
		}

		if(pItem->m_Width <= 0 || pItem->m_Height <= 0)
		{
			log_error(TOOL_NAME, "ignoring image '%s' with invalid dimensions %dx%d", aBuf, pItem->m_Width, pItem->m_Height);
			continue;
		}

		CImageInfo Image;
		Image.m_Width = pItem->m_Width;
		Image.m_Height = pItem->m_Height;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		Image.m_pData = static_cast<uint8_t *>(pMap->GetData(pItem->m_ImageData));

		// bestclient
		if(!Image.m_pData || pMap->GetDataSize(pItem->m_ImageData) / 4 / pItem->m_Width < pItem->m_Height)
		{
			log_error(TOOL_NAME, "Invalid image data for '%s'", aBuf);
			pMap->UnloadData(pItem->m_ImageData);
			continue;
		}
		// bestclient
		log_info(TOOL_NAME, "writing image: %s (%dx%d)", aBuf, pItem->m_Width, pItem->m_Height);
		if(!CImageLoader::SavePng(io_open(aBuf, IOFLAG_WRITE), aBuf, Image))
		{
			log_error(TOOL_NAME, "failed to write image file. filename='%s'", aBuf);
		}
		pMap->UnloadData(pItem->m_ImageData);
	}
}

static void ExtractMapSounds(IMap *pMap, const char *pPathSave)
{
	int Start, Num;
	pMap->GetType(MAPITEMTYPE_SOUND, &Start, &Num);
	for(int i = 0; i < Num; i++)
	{
		// bestclient
		if(pMap->GetItemSize(Start + i) < (int)sizeof(CMapItemSound))
			continue;
		// bestclient
		const CMapItemSound *pItem = static_cast<CMapItemSound *>(pMap->GetItem(Start + i));
		if(pItem->m_External)
			continue;

		const char *pName = pMap->GetDataString(pItem->m_SoundName);
		// bestclient
		char aBuf[IO_MAX_PATH_LENGTH];
		if(!FormatAssetPath(aBuf, pPathSave, pName, ".opus"))
		{
			log_error(TOOL_NAME, "Invalid name of sound %d", i);
			continue;
		}
		// bestclient
		pMap->UnloadData(pItem->m_SoundName);

		// bestclient
		const void *pData = pMap->GetData(pItem->m_SoundData);
		const int SoundDataSize = pMap->GetDataSize(pItem->m_SoundData);
		if(!pData || SoundDataSize <= 0)
		{
			log_error(TOOL_NAME, "Invalid sound data for '%s'", aBuf);
			continue;
		}
		// bestclient
		IOHANDLE Opus = io_open(aBuf, IOFLAG_WRITE);
		if(Opus)
		{
			log_info(TOOL_NAME, "writing sound: %s (%d B)", aBuf, SoundDataSize);
			// bestclient
			io_write(Opus, pData, SoundDataSize);
			// bestclient
			io_close(Opus);
			pMap->UnloadData(pItem->m_SoundData);
		}
		else
		{
			log_error(TOOL_NAME, "failed to open sound file for writing. filename='%s'", aBuf);
		}
	}
}

static bool ExtractMap(IStorage *pStorage, const char *pMapName, const char *pPathSave)
{
	std::shared_ptr<IMap> pMap = CreateMap();
	if(!pMap->Load(pStorage, pMapName, IStorage::TYPE_ABSOLUTE))
	{
		log_error(TOOL_NAME, "error opening map '%s'", pMapName);
		return false;
	}

	log_info(TOOL_NAME, "Make sure you have the permission to use these images and sounds in your own maps");

	PrintMapInfo(pMap.get());
	ExtractMapImages(pMap.get(), pPathSave);
	ExtractMapSounds(pMap.get(), pPathSave);

	pMap->Unload();
	return true;
}

int main(int argc, const char *argv[])
{
	CCmdlineFix CmdlineFix(&argc, &argv);
	log_set_global_logger_default();

	std::unique_ptr<IStorage> pStorage = CreateLocalStorage();
	if(!pStorage)
	{
		log_error(TOOL_NAME, "Error creating local storage");
		return -1;
	}

	const char *pDir;
	if(argc == 2)
	{
		pDir = ".";
	}
	else if(argc == 3)
	{
		pDir = argv[2];
	}
	else
	{
		log_error(TOOL_NAME, "Usage: %s <map> [directory]", argc > 0 ? argv[0] : TOOL_NAME);
		return -1;
	}

	if(!fs_is_dir(pDir))
	{
		log_error(TOOL_NAME, "directory '%s' does not exist", pDir);
		return -1;
	}

	return ExtractMap(pStorage.get(), argv[1], pDir) ? 0 : 1;
}
