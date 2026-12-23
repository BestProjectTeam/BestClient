/* Copyright © 2026 BestProject Team */
#include "cache_path.h"

#include <base/io.h>
#include <base/str.h>
#include <base/windows.h>

#include <engine/storage.h>

#include <cstring>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#else
#include <sys/stat.h>

#include <cerrno>
#endif

namespace
{
	bool IsSafeComponent(const char *pPath, bool Directory, bool AllowMissing)
	{
#if defined(CONF_FAMILY_WINDOWS)
		const auto WidePath = windows_utf8_to_wide(pPath);
		const DWORD Attributes = GetFileAttributesW(WidePath.c_str());
		if(Attributes == INVALID_FILE_ATTRIBUTES)
			return AllowMissing && GetLastError() == ERROR_FILE_NOT_FOUND;
		return !(Attributes & FILE_ATTRIBUTE_REPARSE_POINT) && ((Attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == Directory;
#else
		struct stat Stat;
		if(lstat(pPath, &Stat) != 0)
			return AllowMissing && errno == ENOENT;
		return Directory ? S_ISDIR(Stat.st_mode) : S_ISREG(Stat.st_mode);
#endif
	}
}

bool BestClient::IsSafeCachePath(IStorage *pStorage, int StorageType, const char *pPath, bool ForDownload)
{
	const char *pSeparator = std::strchr(pPath, '/');
	if(!pSeparator || !str_valid_filename(pSeparator + 1))
		return false;
	char aDirectory[32];
	if((size_t)(pSeparator - pPath) >= sizeof(aDirectory))
		return false;
	str_truncate(aDirectory, sizeof(aDirectory), pPath, pSeparator - pPath);
	if(!str_valid_filename(aDirectory))
		return false;

	char aFullPath[IO_MAX_PATH_LENGTH];
	pStorage->GetCompletePath(StorageType, aDirectory, aFullPath, sizeof(aFullPath));
	const int DirectoryLength = str_length(aFullPath);
	if(DirectoryLength + str_length(pSeparator) >= (int)sizeof(aFullPath) || !IsSafeComponent(aFullPath, true, false))
		return false;
	str_append(aFullPath, pSeparator);
	if(!IsSafeComponent(aFullPath, false, ForDownload))
		return false;
	if(!ForDownload)
		return true;

	char aSuffix[32];
	IStorage::FormatTmpPath(aSuffix, sizeof(aSuffix), "");
	if(str_length(aFullPath) + str_length(aSuffix) >= (int)sizeof(aFullPath))
		return false;
	str_append(aFullPath, aSuffix);
	return IsSafeComponent(aFullPath, false, true);
}
