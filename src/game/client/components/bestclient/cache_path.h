/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_CACHE_PATH_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_CACHE_PATH_H

class IStorage;

namespace BestClient
{
	bool IsSafeCachePath(IStorage *pStorage, int StorageType, const char *pPath, bool ForDownload);
}

#endif
