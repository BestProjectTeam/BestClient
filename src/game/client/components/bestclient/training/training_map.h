/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_MAP_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_MAP_H

#include <game/mapbugs.h>
#include <game/mapitems.h>

#include <bitset>
#include <optional>
#include <string>
#include <vector>

class IMap;
class IStorage;

struct STrainingPoint
{
	int m_X = -1;
	int m_Y = -1;
	bool operator==(const STrainingPoint &) const = default;
};

struct STrainingRect
{
	int m_X = 0;
	int m_Y = 0;
	int m_Width = 0;
	int m_Height = 0;
	bool Contains(STrainingPoint Point) const;
	bool Contains(STrainingRect Rect) const;
	bool Intersects(STrainingRect Rect) const;
	bool operator==(const STrainingRect &) const = default;
};

struct STrainingDummy
{
	STrainingPoint m_Position;
	bool m_Hold = false;
	bool m_Timed = false;
	int m_Seconds = 10;
	bool operator==(const STrainingDummy &) const = default;
};

struct STrainingDoor
{
	int m_Id;
	int m_Color;
	STrainingPoint m_Start;
	int m_Direction;
	int m_Length;
	STrainingRect m_Zone;
	bool m_Close;
	bool operator==(const STrainingDoor &) const = default;
};

struct STrainingPlatform
{
	int m_Id;
	STrainingRect m_Rect;
	bool operator==(const STrainingPlatform &) const = default;
};

struct STrainingScene
{
	STrainingRect m_Area;
	STrainingPoint m_Player;
	bool m_RetryOnFreeze = false;
	int m_RetrySeconds = 3;
	std::optional<STrainingDummy> m_Dummy;
	STrainingRect m_Finish;
	bool m_FinishBoth = false;
	std::vector<STrainingDoor> m_vDoors;
	std::vector<STrainingPlatform> m_vPlatforms;
	bool operator==(const STrainingScene &) const = default;
};

class CTrainingFile
{
	friend class CTrainingMap;
	friend class CTrainingClient;
	IStorage *m_pStorage = nullptr;
	std::string m_Path;
	std::string m_Part;
	void Swap(CTrainingFile &Other);
	bool Create(IStorage *pStorage, const char *pSuffix);
	bool WriteSource(IStorage *pStorage, const std::vector<unsigned char> &vSource);

public:
	CTrainingFile() = default;
	CTrainingFile(const CTrainingFile &) = delete;
	CTrainingFile &operator=(const CTrainingFile &) = delete;
	~CTrainingFile();
	const char *Path() const { return m_Path.c_str(); }
};

class CTrainingMap
{
	friend class CTrainingClient;

	struct SCell
	{
		unsigned char m_Game = 0;
		unsigned char m_Front = 0;
		unsigned char m_GameFlags = 0;
		unsigned char m_FrontFlags = 0;
		unsigned char m_Extra = 0;
		unsigned char m_Switch = 0;
		bool m_SwitchUsed = false;
		bool m_Occupied = false;
		bool m_Tele = false;
		bool m_Door = false;
	};

	std::string m_Name;
	std::string m_SavePath;
	std::string m_Author;
	std::string m_Version;
	SHA256_DIGEST m_Hash{};
	bool m_HasDesignTiles = false;
	int m_Width = 0;
	int m_Height = 0;
	std::vector<unsigned char> m_vSource;
	std::vector<SCell> m_vCells;
	std::bitset<256> m_Switches;
	std::string m_Settings;

	const char *SaveTo(IStorage *pStorage, const std::string &Path, const STrainingScene &Scene, bool Replace) const;
	const char *ReadSource(IStorage *pStorage);
	const char *ReadLayers(IMap &Map);
	const char *ReadSettings(IMap &Map);
	std::string Serialize(const STrainingScene &Scene) const;
	bool Deserialize(const char *pJson, int Size, STrainingScene &Scene);
	const char *WriteMap(IMap &Map, IStorage *pStorage, const char *pPath, const STrainingScene &Scene, const std::vector<int> &vNumbers) const;

public:
	static constexpr int MAX_PLATFORMS = 1024;
	static constexpr int MAX_DOORS = 255;
	const char *Name() const { return m_Name.c_str(); }
	int GameTile(int X, int Y) const { return m_vCells[Y * m_Width + X].m_Game; }
	int FrontTile(int X, int Y) const { return m_vCells[Y * m_Width + X].m_Front; }
	int ExtraTile(int X, int Y) const { return m_vCells[Y * m_Width + X].m_Extra; }
	int TileFlags(int X, int Y, bool Front) const
	{
		const auto &Cell = m_vCells[Y * m_Width + X];
		return Front ? Cell.m_FrontFlags : Cell.m_GameFlags;
	}
	const char *Author() const { return m_Author.c_str(); }
	const char *Version() const { return m_Version.c_str(); }
	int Width() const { return m_Width; }
	int Height() const { return m_Height; }
	CMapBugs OriginalBugs() const { return CMapBugs::Create(Name(), m_vSource.size(), m_Hash); }

	const char *Open(IStorage *pStorage, const char *pPath, int StorageType, STrainingScene &Scene);
	const char *Validate(const STrainingScene &Scene, std::vector<int> *pvNumbers = nullptr, bool Complete = true) const;
	bool HasSavePath() const { return !m_SavePath.empty(); }
	const char *SaveCurrent(IStorage *pStorage, const STrainingScene &Scene) const;
	const char *Save(IStorage *pStorage, const char *pName, const STrainingScene &Scene, bool Replace);
	const char *Prepare(IStorage *pStorage, const STrainingScene &Scene, CTrainingFile &File, std::vector<int> &vNumbers) const;
};

#endif
