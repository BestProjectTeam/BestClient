#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_CATALOG_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_CATALOG_H

#include "training_map.h"

#include <base/fs.h>
#include <base/io.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/storage.h>

#include <algorithm>

class CTrainingCatalog
{
public:
#if defined(CONF_FAMILY_WINDOWS)
	static std::optional<std::string> ChooseFile();
#endif

	struct SEntry
	{
		std::string m_Name;
		std::string m_Path;
		int m_Type;
		bool m_Dir;
		bool m_Training;
		int64_t m_Size;
		time_t m_Date;
	};
	std::string m_Folder = "maps";
	int m_Source = IStorage::TYPE_ALL;
	std::vector<SEntry> m_vEntries;
	std::vector<size_t> m_vRows;
	int m_Column = 0;
	bool m_Descending = false;
	bool m_Refresh = true;
	int m_Index = -1;
	int64_t m_PreviewAt = 0;
	CTrainingMap m_Map;
	STrainingScene m_Scene;
	std::string m_Error;

	void Change(std::string Folder, int Source)
	{
		m_Folder = std::move(Folder);
		m_Source = Source;
		m_Refresh = true;
	}

	void Select(int Index)
	{
		m_Index = Index;
		m_Map = {};
		m_Scene = {};
		m_Error.clear();
		m_PreviewAt = time_get() + time_freq() / 6;
	}

	const SEntry *Selected() const
	{
		return m_Index >= 0 && m_Index < (int)m_vRows.size() ? &m_vEntries[m_vRows[m_Index]] : nullptr;
	}

	void Read(IStorage *pStorage)
	{
		m_vEntries.clear();
		if(m_Folder == "maps")
			m_vEntries.push_back({"downloadedmaps", "downloadedmaps", IStorage::TYPE_ALL, true, false, 0, 0});
		auto Callback = [](const CFsFileInfo *pInfo, int Dir, int Type, void *pUser) {
			auto &Self = *static_cast<CTrainingCatalog *>(pUser);
			const char *pName = pInfo->m_pName;
			const bool Training = !Dir && str_endswith_nocase(pName, ".tmap");
			if(pName[0] == '.' || (!Dir && !Training && !str_endswith_nocase(pName, ".map")))
				return 0;
			const std::string Path = Self.m_Folder + "/" + pName;
			if(str_comp_nocase(Path.c_str(), "maps/traning/tmp"))
				Self.m_vEntries.push_back({pName, Path, Type, Dir != 0, Training, 0, pInfo->m_TimeModified});
			return 0;
		};
		if(m_Source == IStorage::TYPE_ABSOLUTE)
			fs_listdir_fileinfo(m_Folder.c_str(), Callback, m_Source, this);
		else if(m_Source == IStorage::TYPE_ALL)
		{
			for(int Type = 0; Type < pStorage->NumPaths(); ++Type)
				pStorage->ListDirectoryInfo(Type, m_Folder.c_str(), Callback, this);
		}
		else
			pStorage->ListDirectoryInfo(m_Source, m_Folder.c_str(), Callback, this);
		for(auto &Entry : m_vEntries)
		{
			if(!Entry.m_Dir)
			{
				IOHANDLE File = pStorage->OpenFile(Entry.m_Path.c_str(), IOFLAG_READ, Entry.m_Type);
				if(File)
				{
					Entry.m_Size = io_length(File);
					io_close(File);
				}
			}
		}
		m_Refresh = false;
	}

	void Filter(const char *pSearch)
	{
		m_vRows.clear();
		for(size_t Index = 0; Index < m_vEntries.size(); ++Index)
			if(!*pSearch || str_utf8_find_nocase(m_vEntries[Index].m_Name.c_str(), pSearch))
				m_vRows.push_back(Index);
		std::sort(m_vRows.begin(), m_vRows.end(), [&](size_t A, size_t B) {
			const auto &Left = m_vEntries[A];
			const auto &Right = m_vEntries[B];
			if(Left.m_Dir != Right.m_Dir)
				return Left.m_Dir;
			if(m_Column == 1 && Left.m_Size != Right.m_Size)
				return m_Descending ? Left.m_Size > Right.m_Size : Left.m_Size < Right.m_Size;
			if(m_Column == 2 && Left.m_Date != Right.m_Date)
				return m_Descending ? Left.m_Date > Right.m_Date : Left.m_Date < Right.m_Date;
			const int Order = str_comp_filenames(Left.m_Name.c_str(), Right.m_Name.c_str());
			return Order ? (m_Descending ? Order > 0 : Order < 0) : Left.m_Type < Right.m_Type;
		});
		Select(m_vRows.empty() ? -1 : 0);
	}
};

#endif
