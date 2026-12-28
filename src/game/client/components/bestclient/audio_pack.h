#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_AUDIO_PACK_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_AUDIO_PACK_H

#include <base/log.h>
#include <base/str.h>

#include <engine/storage.h>

namespace BcAudioPack
{
	inline bool ReadDefault(IStorage *pStorage, const char *pFilename, int StorageType, void **ppData, unsigned *pSize)
	{
		const char *pName = str_startswith(pFilename, "audio/");
		if(StorageType == IStorage::TYPE_ALL && pName && !str_find(pName, "/") && !str_find(pName, "\\"))
		{
			char aRelative[IO_MAX_PATH_LENGTH];
			char aPath[IO_MAX_PATH_LENGTH];
			str_format(aRelative, sizeof(aRelative), "data/%s", pFilename);
			pStorage->GetBinaryPath(aRelative, aPath, sizeof(aPath));
			if(pStorage->ReadFile(aPath, IStorage::TYPE_ABSOLUTE, ppData, pSize))
				return true;
		}
		return pStorage->ReadFile(pFilename, StorageType, ppData, pSize);
	}

	inline bool ReadFile(IStorage *pStorage, const char *pPack, const char *pFilename, int StorageType, void **ppData, unsigned *pSize)
	{
		if(pPack[0] && str_comp(pPack, "default") != 0)
		{
			char aPackDir[IO_MAX_PATH_LENGTH];
			char aAssetDir[IO_MAX_PATH_LENGTH];
			str_format(aPackDir, sizeof(aPackDir), "audio/%s", pPack);
			str_format(aAssetDir, sizeof(aAssetDir), "assets/audio/%s", pPack);
			if(pStorage->FolderExists(aAssetDir, IStorage::TYPE_ALL) || pStorage->FolderExists(aPackDir, IStorage::TYPE_ALL))
			{
				auto TryRead = [&](const char *pDir, const char *pName) {
					char aPath[IO_MAX_PATH_LENGTH];
					str_format(aPath, sizeof(aPath), "%s/%s", pDir, pName);
					return pStorage->ReadFile(aPath, StorageType, ppData, pSize);
				};
				if(TryRead(aPackDir, pFilename) || TryRead(aAssetDir, pFilename))
					return true;
				const char *pName = str_startswith(pFilename, "audio/");
				return pName && (TryRead(aPackDir, pName) || TryRead(aAssetDir, pName));
			}
		}

		if(ReadDefault(pStorage, pFilename, StorageType, ppData, pSize))
			return true;
		log_error("sound", "Failed to open file. Filename='%s'", pFilename);
		return false;
	}
}

#endif
