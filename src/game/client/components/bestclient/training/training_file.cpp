/* Copyright © 2026 BestProject Team */
#include "training_map.h"

#include <base/fs.h>
#include <base/io.h>
#include <base/str.h>

#include <engine/map.h>
#include <engine/shared/datafile.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>

#include <cstring>
#include <limits>
#include <memory>

#if defined(CONF_FAMILY_WINDOWS)
#include <base/windows.h>

#include <windows.h>
#endif

namespace
{
	constexpr int VERSION = 1;
	constexpr int MAGIC = 0x54485542;
	constexpr int MAX_MAP_BYTES = 64 * 1024 * 1024;
	constexpr int MAX_JSON_BYTES = 512 * 1024;

	struct SHeader
	{
		int m_Magic;
		int m_Version;
		int m_MapIndex;
		int m_MapSize;
		int m_JsonIndex;
		int m_JsonSize;
	};

	bool ValidName(const std::string &Name)
	{
		return Name.size() < MAX_MAP_LENGTH && Name.size() == std::strlen(Name.c_str()) &&
		       str_utf8_check(Name.c_str()) && str_valid_filename(Name.c_str());
	}

	bool ReadInt(const json_value &Value, int &Result)
	{
		if(Value.type != json_integer || Value.u.integer < std::numeric_limits<int>::min() || Value.u.integer > std::numeric_limits<int>::max())
			return false;
		Result = Value.u.integer;
		return true;
	}

	bool ReadBool(const json_value &Value, bool &Result)
	{
		if(Value.type != json_boolean)
			return false;
		Result = Value.u.boolean;
		return true;
	}

	bool ReadPoint(const json_value &Value, STrainingPoint &Point)
	{
		return Value.type == json_array && Value.u.array.length == 2 && ReadInt(Value[0], Point.m_X) && ReadInt(Value[1], Point.m_Y);
	}

	bool ReadRect(const json_value &Value, STrainingRect &Rect)
	{
		return Value.type == json_array && Value.u.array.length == 4 &&
		       ReadInt(Value[0], Rect.m_X) && ReadInt(Value[1], Rect.m_Y) && ReadInt(Value[2], Rect.m_Width) && ReadInt(Value[3], Rect.m_Height);
	}

	bool BoundedHeader(IOHANDLE File, int64_t Size, bool Container)
	{
		unsigned char aHeader[36];
		if(Size < (int)sizeof(aHeader) || Size > (Container ? MAX_MAP_BYTES + 2 * MAX_JSON_BYTES : MAX_MAP_BYTES) ||
			io_read(File, aHeader, sizeof(aHeader)) != sizeof(aHeader) || io_seek(File, 0, EIoSeekOrigin::START) != 0)
			return false;
		auto Field = [&](int Offset) {
			const unsigned char *p = aHeader + Offset;
			return p[0] | (p[1] << 8) | (p[2] << 16) | (unsigned(p[3]) << 24);
		};
		if(Container)
			return Field(16) == 1 && Field(20) == 1 && Field(24) == 2 && Field(28) == sizeof(SHeader) + 8;
		return Field(16) <= 4096 && Field(20) <= 65536 && Field(24) <= 65536 && Field(28) <= 16 * 1024 * 1024;
	}

	const char *ReadContainer(IStorage *pStorage, const char *pPath, int StorageType, std::vector<unsigned char> &vSource, std::string &Json)
	{
		CDataFileReader Reader;
		if(!Reader.Open(pStorage, pPath, StorageType) || Reader.NumItems() != 1 || Reader.NumData() != 2 ||
			Reader.GetItemSize(0) != sizeof(SHeader) || Reader.FindItemIndex(0, 0) != 0)
			return "Invalid training file";
		const auto &Header = *static_cast<const SHeader *>(Reader.GetItem(0));
		if(Header.m_Magic != MAGIC || Header.m_Version != VERSION)
			return "Unsupported training file version";
		if(Header.m_MapIndex != 0 || Header.m_JsonIndex != 1 ||
			Header.m_MapSize < 36 || Header.m_MapSize > MAX_MAP_BYTES || Reader.GetDataSize(0) != Header.m_MapSize ||
			Header.m_JsonSize <= 0 || Header.m_JsonSize > MAX_JSON_BYTES || Reader.GetDataSize(1) != Header.m_JsonSize)
			return "Invalid training block size";
		const auto *pJson = static_cast<const char *>(Reader.GetData(1));
		const auto *pMap = static_cast<const unsigned char *>(Reader.GetData(0));
		if(!pJson || !pMap || std::memchr(pJson, 0, Header.m_JsonSize))
			return "Corrupt training data";
		Json.assign(pJson, Header.m_JsonSize);
		vSource.assign(pMap, pMap + Header.m_MapSize);
		return nullptr;
	}
}

std::string CTrainingMap::Serialize(const STrainingScene &Scene) const
{
	CJsonStringWriter Writer;
	auto Int = [&](const char *pKey, int Value) {
		Writer.WriteAttribute(pKey);
		Writer.WriteIntValue(Value);
	};
	auto Bool = [&](const char *pKey, bool Value) {
		Writer.WriteAttribute(pKey);
		Writer.WriteBoolValue(Value);
	};
	auto Array = [&](const char *pKey, std::initializer_list<int> Values) {
		Writer.WriteAttribute(pKey);
		Writer.BeginArray();
		for(int Value : Values)
			Writer.WriteIntValue(Value);
		Writer.EndArray();
	};
	auto Rect = [&](const char *pKey, STrainingRect Value) {
		Array(pKey, {Value.m_X, Value.m_Y, Value.m_Width, Value.m_Height});
	};
	Writer.BeginObject();
	Int("version", VERSION);
	Writer.WriteAttribute("map");
	Writer.WriteStrValue(Name());
	char aHash[SHA256_MAXSTRSIZE];
	sha256_str(m_Hash, aHash, sizeof(aHash));
	Writer.WriteAttribute("sha256");
	Writer.WriteStrValue(aHash);
	Int("width", Width());
	Int("height", Height());
	Rect("area", Scene.m_Area);
	Array("player", {Scene.m_Player.m_X, Scene.m_Player.m_Y});
	Bool("retryOnFreeze", Scene.m_RetryOnFreeze);
	Int("retrySeconds", Scene.m_RetrySeconds);
	Rect("finish", Scene.m_Finish);
	Bool("finishBoth", Scene.m_FinishBoth);
	Writer.WriteAttribute("dummy");
	if(Scene.m_Dummy)
	{
		const auto &Dummy = *Scene.m_Dummy;
		Writer.BeginObject();
		Array("position", {Dummy.m_Position.m_X, Dummy.m_Position.m_Y});
		Bool("hold", Dummy.m_Hold);
		Bool("timed", Dummy.m_Timed);
		Int("seconds", Dummy.m_Seconds);
		Writer.EndObject();
	}
	else
		Writer.WriteNullValue();
	Writer.WriteAttribute("doors");
	Writer.BeginArray();
	for(const auto &Door : Scene.m_vDoors)
	{
		Writer.BeginObject();
		Int("id", Door.m_Id);
		Int("color", Door.m_Color);
		Array("start", {Door.m_Start.m_X, Door.m_Start.m_Y});
		Int("direction", Door.m_Direction);
		Int("length", Door.m_Length);
		Rect("zone", Door.m_Zone);
		Bool("close", Door.m_Close);
		Writer.EndObject();
	}
	Writer.EndArray();
	Writer.WriteAttribute("platforms");
	Writer.BeginArray();
	for(const auto &Platform : Scene.m_vPlatforms)
	{
		Writer.BeginObject();
		Int("id", Platform.m_Id);
		Rect("rect", Platform.m_Rect);
		Writer.EndObject();
	}
	Writer.EndArray();
	Writer.EndObject();
	return Writer.GetOutputString();
}

bool CTrainingMap::Deserialize(const char *pJson, int Size, STrainingScene &Scene)
{
	json_settings Settings{};
	Settings.max_memory = 8 * 1024 * 1024;
	std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParseEx(&Settings, pJson, Size, nullptr), json_value_free);
	if(!pRoot || pRoot->type != json_object || pRoot->u.object.length != 14)
		return false;
	const auto &Root = *pRoot;
	const auto &NameValue = Root["map"];
	const auto &Hash = Root["sha256"];
	int Version;
	if(!ReadInt(Root["version"], Version) || Version != VERSION || NameValue.type != json_string || NameValue.u.string.length >= MAX_MAP_LENGTH ||
		Hash.type != json_string || Hash.u.string.length != SHA256_MAXSTRSIZE - 1 || sha256_from_str(&m_Hash, Hash.u.string.ptr) != 0 ||
		!ReadInt(Root["width"], m_Width) || !ReadInt(Root["height"], m_Height) || !ReadRect(Root["area"], Scene.m_Area) ||
		!ReadPoint(Root["player"], Scene.m_Player) || !ReadBool(Root["retryOnFreeze"], Scene.m_RetryOnFreeze) ||
		!ReadInt(Root["retrySeconds"], Scene.m_RetrySeconds) || !ReadRect(Root["finish"], Scene.m_Finish) ||
		!ReadBool(Root["finishBoth"], Scene.m_FinishBoth))
		return false;
	m_Name.assign(NameValue.u.string.ptr, NameValue.u.string.length);
	const auto &Dummy = Root["dummy"];
	if(Dummy.type != json_null)
	{
		auto &Data = Scene.m_Dummy.emplace();
		if(Dummy.type != json_object || Dummy.u.object.length != 4 || !ReadPoint(Dummy["position"], Data.m_Position) || !ReadBool(Dummy["hold"], Data.m_Hold) ||
			!ReadBool(Dummy["timed"], Data.m_Timed) || !ReadInt(Dummy["seconds"], Data.m_Seconds))
			return false;
	}
	const auto &Doors = Root["doors"];
	const auto &Platforms = Root["platforms"];
	if(Doors.type != json_array || Doors.u.array.length > MAX_DOORS || Platforms.type != json_array || Platforms.u.array.length > MAX_PLATFORMS)
		return false;
	for(int Index = 0; Index < (int)Doors.u.array.length; ++Index)
	{
		const auto &Item = Doors[Index];
		auto &Door = Scene.m_vDoors.emplace_back();
		if(Item.type != json_object || Item.u.object.length != 7 || !ReadInt(Item["id"], Door.m_Id) || !ReadInt(Item["color"], Door.m_Color) ||
			!ReadPoint(Item["start"], Door.m_Start) || !ReadInt(Item["direction"], Door.m_Direction) ||
			!ReadInt(Item["length"], Door.m_Length) || !ReadRect(Item["zone"], Door.m_Zone) || !ReadBool(Item["close"], Door.m_Close))
			return false;
	}
	for(int Index = 0; Index < (int)Platforms.u.array.length; ++Index)
	{
		const auto &Item = Platforms[Index];
		auto &Platform = Scene.m_vPlatforms.emplace_back();
		if(Item.type != json_object || Item.u.object.length != 2 || !ReadInt(Item["id"], Platform.m_Id) || !ReadRect(Item["rect"], Platform.m_Rect))
			return false;
	}
	return true;
}

CTrainingFile::~CTrainingFile()
{
	if(m_pStorage && !m_Part.empty())
		m_pStorage->RemoveFile(m_Part.c_str(), IStorage::TYPE_SAVE);
	if(m_pStorage && !m_Path.empty())
		m_pStorage->RemoveFile(Path(), IStorage::TYPE_SAVE);
}

void CTrainingFile::Swap(CTrainingFile &Other)
{
	std::swap(m_pStorage, Other.m_pStorage);
	m_Path.swap(Other.m_Path);
	m_Part.swap(Other.m_Part);
}

bool CTrainingFile::Create(IStorage *pStorage, const char *pSuffix)
{
	if(m_pStorage || !pStorage->CreateFolder("maps", IStorage::TYPE_SAVE) ||
		!pStorage->CreateFolder("maps/traning", IStorage::TYPE_SAVE) ||
		!pStorage->CreateFolder("maps/traning/tmp", IStorage::TYPE_SAVE))
		return false;
	char aUuid[UUID_MAXSTRSIZE];
	FormatUuid(RandomUuid(), aUuid, sizeof(aUuid));
	m_Path = std::string("maps/traning/tmp/") + aUuid + pSuffix;
	m_pStorage = pStorage;
	return true;
}

const char *CTrainingMap::Open(IStorage *pStorage, const char *pPath, int StorageType, STrainingScene &Scene)
{
	const bool Container = str_endswith_nocase(pPath, ".tmap");
	if(!Container && !str_endswith_nocase(pPath, ".map"))
		return "Expected a .map or .tmap file";
	char aResolvedPath[IO_MAX_PATH_LENGTH];
	IOHANDLE File = pStorage->OpenFile(pPath, IOFLAG_READ, StorageType, aResolvedPath, sizeof(aResolvedPath));
	if(!File)
		return "Could not open map";
	const int64_t Size = io_length(File);
	const bool Valid = BoundedHeader(File, Size, Container);
	CTrainingMap Next;
	if(Valid && !Container)
	{
		Next.m_vSource.resize(Size);
		if(io_read(File, Next.m_vSource.data(), Size) != Size)
			Next.m_vSource.clear();
	}
	io_close(File);
	if(!Valid)
		return "Invalid or oversized map file";
	STrainingScene Draft;
	if(Container)
	{
		std::string Json;
		if(const char *pError = ReadContainer(pStorage, pPath, StorageType, Next.m_vSource, Json))
			return pError;
		if(!Next.Deserialize(Json.data(), Json.size(), Draft))
			return "Invalid training description";
		if(Next.m_Hash != sha256(Next.m_vSource.data(), Next.m_vSource.size()))
			return "Training map checksum mismatch";
	}
	else
	{
		if(Next.m_vSource.empty())
			return "Could not read map";
		Next.m_Name = fs_filename(pPath);
		Next.m_Name.resize(Next.m_Name.size() - 4);
		Next.m_Hash = sha256(Next.m_vSource.data(), Next.m_vSource.size());
	}
	if(!ValidName(Next.m_Name))
		return "Invalid map name";
	const int Width = Next.Width();
	const int Height = Next.Height();
	if(const char *pError = Next.ReadSource(pStorage))
		return pError;
	if(Container)
	{
		if(Width != Next.Width() || Height != Next.Height())
			return "Training map dimensions do not match";
		if(const char *pError = Next.Validate(Draft))
			return pError;
		Next.m_SavePath = aResolvedPath;
	}
	else
		Draft.m_Area = {0, 0, Next.Width(), Next.Height()};
	*this = std::move(Next);
	Scene = std::move(Draft);
	return nullptr;
}

bool CTrainingFile::WriteSource(IStorage *pStorage, const std::vector<unsigned char> &vSource)
{
	if(!Create(pStorage, ".source"))
		return false;
	IOHANDLE Handle = pStorage->OpenFile(Path(), IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!Handle)
		return false;
	const unsigned Written = io_write(Handle, vSource.data(), vSource.size());
	return io_close(Handle) == 0 && Written == vSource.size();
}

static const char *CheckResources(IMap &Map, IStorage *pStorage)
{
	int Start, Count, ImagesStart, NumImages;
	Map.GetType(MAPITEMTYPE_IMAGE, &ImagesStart, &NumImages);
	Map.GetType(MAPITEMTYPE_LAYER, &Start, &Count);
	std::vector<bool> vUsed(NumImages);
	for(int Index = Start; Index < Start + Count; ++Index)
	{
		const auto *pLayer = static_cast<const CMapItemLayer *>(Map.GetItem(Index));
		int Image = -1;
		if(pLayer->m_Type == LAYERTYPE_TILES)
			Image = static_cast<const CMapItemLayerTilemap *>(Map.GetItem(Index))->m_Image;
		else if(pLayer->m_Type == LAYERTYPE_QUADS)
		{
			const auto *pQuads = static_cast<const CMapItemLayerQuads *>(Map.GetItem(Index));
			if(Map.GetItemSize(Index) < 7 * (int)sizeof(int) || pQuads->m_NumQuads < 0 ||
				pQuads->m_NumQuads > Map.GetDataSize(pQuads->m_Data) / (int)sizeof(CQuad))
				return "Invalid quad layer";
			Image = pQuads->m_Image;
		}
		else if(pLayer->m_Type == LAYERTYPE_SOUNDS)
		{
			const auto *pSounds = static_cast<const CMapItemLayerSounds *>(Map.GetItem(Index));
			if(Map.GetItemSize(Index) < 7 * (int)sizeof(int) || pSounds->m_NumSources < 0 ||
				pSounds->m_NumSources > Map.GetDataSize(pSounds->m_Data) / (int)sizeof(CSoundSource))
				return "Invalid sound layer";
		}
		if(Image < -1 || Image >= NumImages)
			return "Invalid map image index";
		if(Image != -1)
			vUsed[Image] = true;
	}
	for(int Index = 0; Index < NumImages; ++Index)
	{
		if(!vUsed[Index])
			continue;
		const auto *pImage = static_cast<const CMapItemImage_v2 *>(Map.GetItem(ImagesStart + Index));
		const int Size = Map.GetItemSize(ImagesStart + Index);
		if(Size < (int)sizeof(CMapItemImage_v1) || (pImage->m_Version > 1 && (Size < (int)sizeof(*pImage) || pImage->m_MustBe1 != 1)))
			return "Invalid map image";
		if(!pImage->m_External)
		{
			if(pImage->m_Width <= 0 || pImage->m_Height <= 0 || int64_t(pImage->m_Width) * pImage->m_Height > Map.GetDataSize(pImage->m_ImageData) / 4)
				return "Invalid embedded image";
			continue;
		}
		const char *pName = Map.GetDataString(pImage->m_ImageName);
		if(!pName || !ValidName(pName))
			return "Invalid external image name";
		const std::string Path = std::string("mapres/") + pName + ".png";
		bool Bundled = false;
		for(int Storage = 1; Storage < pStorage->NumPaths(); ++Storage)
			Bundled |= pStorage->FileExists(Path.c_str(), Storage);
		if(!Bundled)
			return "Missing external image. Embed it in the original map first";
	}
	Map.GetType(MAPITEMTYPE_SOUND, &Start, &Count);
	for(int Index = Start; Index < Start + Count; ++Index)
	{
		const auto *pSound = static_cast<const CMapItemSound *>(Map.GetItem(Index));
		if(Map.GetItemSize(Index) < (int)sizeof(*pSound) || pSound->m_External || Map.GetDataSize(pSound->m_SoundData) <= 0)
			return "Invalid or external sound. Embed it in the original map first";
	}
	return nullptr;
}

const char *CTrainingMap::ReadSource(IStorage *pStorage)
{
	CTrainingFile File;
	if(!File.WriteSource(pStorage, m_vSource))
		return "Could not stage source map";
	IOHANDLE Handle = pStorage->OpenFile(File.Path(), IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!Handle)
		return "Could not read source map";
	const bool Valid = BoundedHeader(Handle, m_vSource.size(), false);
	io_close(Handle);
	CDataFileReader Reader;
	if(!Valid || !Reader.Open(pStorage, File.Path(), IStorage::TYPE_SAVE) || Reader.Sha256() != m_Hash)
		return "Invalid source map";
	int64_t Bytes = 0;
	for(int Index = 0; Index < Reader.NumData(); ++Index)
	{
		const int Size = Reader.GetDataSize(Index);
		if(Size <= 0 || Size > MAX_MAP_BYTES || (Bytes += Size) > 256 * 1024 * 1024)
			return "Invalid or oversized map data";
	}
	int Start, Count;
	Reader.GetType(MAPITEMTYPE_LAYER, &Start, &Count);
	int64_t Tiles = 0;
	for(int Index = Start; Index < Start + Count; ++Index)
	{
		if(Reader.GetItemSize(Index) < (int)sizeof(CMapItemLayer))
			return "Invalid map layer";
		const auto *pLayer = static_cast<const CMapItemLayerTilemap_v2 *>(Reader.GetItem(Index));
		if(pLayer->m_Layer.m_Type != LAYERTYPE_TILES)
			continue;
		if(Reader.GetItemSize(Index) < (int)sizeof(*pLayer) || pLayer->m_Width < 2 || pLayer->m_Height < 2 ||
			pLayer->m_Width > 65536 || pLayer->m_Height > 65536)
			return "Invalid tile layer dimensions";
		const int64_t Cells = int64_t(pLayer->m_Width) * pLayer->m_Height;
		if(Cells > 8 * 1024 * 1024 || (Tiles += Cells) > 64 * 1024 * 1024)
			return "Map has too many tiles";
	}
	Reader.Close();
	auto pMap = CreateMap();
	if(!pMap->Load(pStorage, File.Path(), IStorage::TYPE_SAVE))
		return "Invalid DDNet map";
	int GroupsStart, NumGroups;
	pMap->GetType(MAPITEMTYPE_GROUP, &GroupsStart, &NumGroups);
	int GroupedLayers = 0;
	for(int Index = GroupsStart; Index < GroupsStart + NumGroups; ++Index)
	{
		const auto *pGroup = static_cast<const CMapItemGroup *>(pMap->GetItem(Index));
		if(pGroup->m_Version >= 2 && pMap->GetItemSize(Index) < 12 * (int)sizeof(int))
			return "Invalid map group";
		GroupedLayers += pGroup->m_NumLayers;
	}
	if(GroupedLayers != Count)
		return "Unassigned map layers";
	if(const char *pError = CheckResources(*pMap, pStorage))
		return pError;
	if(const char *pError = ReadSettings(*pMap))
		return pError;
	if(const char *pError = ReadLayers(*pMap))
		return pError;
	for(int Index = 0; Index < pMap->NumData(); ++Index)
	{
		if(!pMap->GetData(Index))
			return "Corrupt source data block";
		pMap->UnloadData(Index);
	}
	return nullptr;
}

const char *CTrainingMap::SaveCurrent(IStorage *pStorage, const STrainingScene &Scene) const
{
	if(!HasSavePath())
		return "Invalid training name";
	if(const char *pError = Validate(Scene))
		return pError;
	return SaveTo(pStorage, m_SavePath, Scene, true);
}

const char *CTrainingMap::Save(IStorage *pStorage, const char *pName, const STrainingScene &Scene, bool Replace)
{
	if(const char *pError = Validate(Scene))
		return pError;
	std::string Base = pName;
	if(str_endswith_nocase(pName, ".tmap"))
		Base.resize(Base.size() - 5);
	if(!ValidName(Base) || str_endswith_nocase(Base.c_str(), ".tmap"))
		return "Invalid training name";
	char aPath[IO_MAX_PATH_LENGTH];
	pStorage->GetCompletePath(IStorage::TYPE_SAVE, ("maps/traning/" + Base + ".tmap").c_str(), aPath, sizeof(aPath));
	if(const char *pError = SaveTo(pStorage, aPath, Scene, Replace))
		return pError;
	m_SavePath = aPath;
	return nullptr;
}

const char *CTrainingMap::SaveTo(IStorage *pStorage, const std::string &Path, const STrainingScene &Scene, bool Replace) const
{
	if(!Replace && pStorage->FileExists(Path.c_str(), IStorage::TYPE_ABSOLUTE))
		return "Training already exists";
	const std::string Json = Serialize(Scene);
	if(Json.size() > MAX_JSON_BYTES)
		return "Training description is too large";
	char aUuid[UUID_MAXSTRSIZE];
	FormatUuid(RandomUuid(), aUuid, sizeof(aUuid));
	const std::string Temp = Path.substr(0, fs_filename(Path.c_str()) - Path.c_str()) + aUuid + ".tmp";
	if(Temp.size() >= IO_MAX_PATH_LENGTH)
		return "Could not write training file";
	CDataFileWriter Writer;
	if(!Writer.Open(pStorage, Temp.c_str(), IStorage::TYPE_ABSOLUTE))
		return "Could not write training file";
	const SHeader Header{MAGIC, VERSION, 0, (int)m_vSource.size(), 1, (int)Json.size()};
	Writer.AddItem(0, 0, sizeof(Header), &Header);
	Writer.AddData(m_vSource.size(), m_vSource.data());
	Writer.AddData(Json.size(), Json.data());
	Writer.Finish();
	std::vector<unsigned char> vSource;
	std::string Description;
	if(!ReadContainer(pStorage, Temp.c_str(), IStorage::TYPE_ABSOLUTE, vSource, Description) && Description == Json && vSource == m_vSource &&
		(Replace || !pStorage->FileExists(Path.c_str(), IStorage::TYPE_ABSOLUTE)))
	{
#if defined(CONF_FAMILY_WINDOWS)
		if(MoveFileExW(windows_utf8_to_wide(Temp.c_str()).c_str(), windows_utf8_to_wide(Path.c_str()).c_str(), Replace ? MOVEFILE_REPLACE_EXISTING : 0))
#else
		if(fs_rename(Temp.c_str(), Path.c_str()) == 0)
#endif
			return nullptr;
	}
	pStorage->RemoveFile(Temp.c_str(), IStorage::TYPE_ABSOLUTE);
	return "Could not verify or replace training file";
}

const char *CTrainingMap::Prepare(IStorage *pStorage, const STrainingScene &Scene, CTrainingFile &File, std::vector<int> &vNumbers) const
{
	std::vector<int> vNewNumbers;
	if(const char *pError = Validate(Scene, &vNewNumbers))
		return pError;
	CTrainingFile Source;
	CTrainingFile Output;
	auto pMap = CreateMap();
	if(!Source.WriteSource(pStorage, m_vSource) || !pMap->Load(pStorage, Source.Path(), IStorage::TYPE_SAVE) ||
		pMap->Sha256() != m_Hash || !Output.Create(pStorage, ".map"))
		return "Could not prepare source map";
	if(const char *pError = WriteMap(*pMap, pStorage, Output.Path(), Scene, vNewNumbers))
		return pError;
	if(!pMap->Load(pStorage, Output.Path(), IStorage::TYPE_SAVE))
		return "Could not verify working map";
	const std::string Part = Output.m_Path.substr(0, Output.m_Path.size() - 4) + ".tmap";
	char aPartPath[IO_MAX_PATH_LENGTH];
	pStorage->GetCompletePath(IStorage::TYPE_SAVE, Part.c_str(), aPartPath, sizeof(aPartPath));
	if(const char *pError = SaveTo(pStorage, aPartPath, Scene, false))
		return pError;
	Output.m_Part = Part;
	File.Swap(Output);
	vNumbers.swap(vNewNumbers);
	return nullptr;
}
