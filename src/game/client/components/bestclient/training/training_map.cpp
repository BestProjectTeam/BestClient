/* Copyright © 2026 BestProject Team */
#include "training_map.h"

#include <base/str.h>

#include <engine/map.h>
#include <engine/shared/datafile.h>

#include <game/gamecore.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <set>
#include <sstream>
#include <string_view>

namespace
{
	constexpr STrainingPoint DIRECTIONS[] = {{0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}};

	STrainingPoint Neighbor(STrainingPoint Point, int Direction)
	{
		return {Point.m_X + DIRECTIONS[Direction].m_X, Point.m_Y + DIRECTIONS[Direction].m_Y};
	}

	template<typename F>
	bool TraceDoor(STrainingPoint Start, int Direction, int Length, F Visit)
	{
		const vec2 Delta(std::sin(pi / 4 * Direction), std::cos(pi / 4 * Direction));
		STrainingPoint Last;
		for(int Step = 0; Step <= Length * 32; ++Step)
		{
			const vec2 Pos = vec2(Start.m_X * 32 + 16, Start.m_Y * 32 + 16) + Delta * Step;
			if(Pos.x <= -0.5f || Pos.y <= -0.5f)
				return false;
			const STrainingPoint Tile{round_to_int(Pos.x) / 32, round_to_int(Pos.y) / 32};
			if(Tile != Last && !Visit(Tile))
				return false;
			Last = Tile;
		}
		return true;
	}

	bool IsLaser(int Tile)
	{
		return Tile >= ENTITY_OFFSET + ENTITY_LASER_SHORT && Tile <= ENTITY_OFFSET + ENTITY_LASER_LONG;
	}

	bool BlocksLaser(int Tile)
	{
		return Tile == TILE_SOLID || Tile == TILE_NOHOOK || Tile == TILE_NOLASER;
	}

	bool IsFreeze(int Tile)
	{
		return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
	}

	bool IsNumber(std::string_view Value, int &Number)
	{
		const auto Result = std::from_chars(Value.data(), Value.data() + Value.size(), Number);
		return Result.ec == std::errc() && Result.ptr == Value.data() + Value.size();
	}

	bool AllowedSetting(const std::string &Line, std::bitset<256> &Switches)
	{
		if(Line.size() > 256 || Line.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_ .-") != std::string::npos)
			return false;
		std::istringstream Input(Line);
		std::string Command, Key, Value, Extra;
		if(!(Input >> Command >> Key))
			return false;
		int Number;
		if(Command == "switch_open")
		{
			if(!IsNumber(Key, Number) || Number < 1 || Number > 255 || (Input >> Extra))
				return false;
			Switches.set(Number);
			return true;
		}
		if(Command == "tune_zone")
		{
			if(!IsNumber(Key, Number) || Number < 0 || Number > 255 || !(Input >> Key))
				return false;
		}
		else if(Command != "tune")
		{
			return (Command == "sv_old_laser" || Command == "sv_endless_drag" ||
				       Command == "sv_hit" || Command == "sv_solo_server") &&
			       (Key == "0" || Key == "1") && !(Input >> Extra);
		}
		if(!(Input >> Value) || (Input >> Extra))
			return false;
		const std::string_view Digits = std::string_view(Value).substr(Value.front() == '-' ? 1 : 0);
		const size_t Dot = Digits.find('.');
		if(Digits.find_first_not_of("0123456789.") != std::string_view::npos || Digits.empty() || Digits == "." ||
			(Dot != std::string_view::npos && Digits.find('.', Dot + 1) != std::string_view::npos))
			return false;

		std::istringstream NumberStream(Value);
		NumberStream.imbue(std::locale::classic());
		float Amount;
		return (NumberStream >> Amount) && NumberStream.eof() && std::isfinite(Amount) && std::abs(Amount) <= 100000 &&
		       (Amount != 0.0f || Digits.find_first_of("123456789") == std::string_view::npos) &&
		       Key.find_first_not_of("abcdefghijklmnopqrstuvwxyz_0123456789") == std::string::npos;
	}
}

bool STrainingRect::Contains(STrainingPoint Point) const
{
	return Point.m_X >= m_X && Point.m_Y >= m_Y && Point.m_X < int64_t(m_X) + m_Width && Point.m_Y < int64_t(m_Y) + m_Height;
}

bool STrainingRect::Contains(STrainingRect Rect) const
{
	return Rect.m_Width > 0 && Rect.m_Height > 0 && Rect.m_X >= m_X && Rect.m_Y >= m_Y &&
	       int64_t(Rect.m_X) + Rect.m_Width <= int64_t(m_X) + m_Width && int64_t(Rect.m_Y) + Rect.m_Height <= int64_t(m_Y) + m_Height;
}

bool STrainingRect::Intersects(STrainingRect Rect) const
{
	return m_X < int64_t(Rect.m_X) + Rect.m_Width && m_Y < int64_t(Rect.m_Y) + Rect.m_Height &&
	       Rect.m_X < int64_t(m_X) + m_Width && Rect.m_Y < int64_t(m_Y) + m_Height;
}

const char *CTrainingMap::ReadSettings(IMap &Map)
{
	const int Info = Map.FindItemIndex(MAPITEMTYPE_INFO, 0);
	if(Info == -1 || Map.GetItemSize(Info) < (int)sizeof(CMapItemInfo))
		return nullptr;
	const auto *pInfo = static_cast<const CMapItemInfo *>(Map.GetItem(Info));
	auto Metadata = [&](int Data) -> std::string {
		if(Data < 0 || Data >= Map.NumData() || Map.GetDataSize(Data) > 1024)
			return {};
		const char *pText = Map.GetDataString(Data);
		return pText ? pText : "";
	};
	m_Author = Metadata(pInfo->m_Author);
	m_Version = Metadata(pInfo->m_MapVersion);
	if(Map.GetItemSize(Info) < (int)sizeof(CMapItemInfoSettings))
		return nullptr;
	const int Index = static_cast<const CMapItemInfoSettings *>(Map.GetItem(Info))->m_Settings;
	if(Index == -1)
		return nullptr;
	const int Size = Map.GetDataSize(Index);
	if(Size <= 0 || Size > 1024 * 1024)
		return "Invalid map settings size";
	const auto *pData = static_cast<const char *>(Map.GetData(Index));
	if(!pData || pData[Size - 1] != 0)
		return "Invalid map settings";
	for(const char *pLine = pData; pLine < pData + Size; pLine += str_length(pLine) + 1)
	{
		if(AllowedSetting(pLine, m_Switches))
			m_Settings.append(pLine, str_length(pLine) + 1);
	}
	return nullptr;
}

const char *CTrainingMap::ReadLayers(IMap &Map)
{
	int Start, Count;
	Map.GetType(MAPITEMTYPE_LAYER, &Start, &Count);
	std::set<int> Flags;
	std::vector<const CMapItemLayerTilemap *> vpLayers;
	for(int Index = Start; Index < Start + Count; ++Index)
	{
		const auto *pLayer = static_cast<const CMapItemLayerTilemap *>(Map.GetItem(Index));
		if(pLayer->m_Layer.m_Type != LAYERTYPE_TILES)
			continue;
		if(Map.GetItemSize(Index) < (int)sizeof(*pLayer))
			return "Incomplete tile layer";
		if(pLayer->m_Flags == 0)
		{
			m_HasDesignTiles = true;
			continue;
		}
		if(!Flags.insert(pLayer->m_Flags).second)
			return "Duplicate physics layer";
		vpLayers.push_back(pLayer);
		if(pLayer->m_Flags == TILESLAYERFLAG_GAME)
		{
			m_Width = pLayer->m_Width;
			m_Height = pLayer->m_Height;
		}
	}
	if(!Flags.contains(TILESLAYERFLAG_GAME))
		return "Missing game layer";
	m_vCells.resize(size_t(m_Width) * m_Height);
	for(const auto *pLayer : vpLayers)
	{
		if(pLayer->m_Width != m_Width || pLayer->m_Height != m_Height)
			return "Physics layer dimensions differ";
		int Data;
		switch(pLayer->m_Flags)
		{
		case TILESLAYERFLAG_GAME: Data = pLayer->m_Data; break;
		case TILESLAYERFLAG_FRONT: Data = pLayer->m_Front; break;
		case TILESLAYERFLAG_SWITCH: Data = pLayer->m_Switch; break;
		case TILESLAYERFLAG_TELE: Data = pLayer->m_Tele; break;
		case TILESLAYERFLAG_SPEEDUP: Data = pLayer->m_Speedup; break;
		case TILESLAYERFLAG_TUNE: Data = pLayer->m_Tune; break;
		default: return "Unsupported physics layer";
		}
		const void *pData = Map.GetData(Data);
		if(!pData)
			return "Invalid physics layer data";
		for(size_t Index = 0; Index < m_vCells.size(); ++Index)
		{
			auto &Cell = m_vCells[Index];
			switch(pLayer->m_Flags)
			{
			case TILESLAYERFLAG_GAME:
				Cell.m_Game = static_cast<const CTile *>(pData)[Index].m_Index;
				Cell.m_GameFlags = static_cast<const CTile *>(pData)[Index].m_Flags;
				break;
			case TILESLAYERFLAG_FRONT:
				Cell.m_Front = static_cast<const CTile *>(pData)[Index].m_Index;
				Cell.m_FrontFlags = static_cast<const CTile *>(pData)[Index].m_Flags;
				break;
			case TILESLAYERFLAG_SWITCH:
			{
				const auto &Tile = static_cast<const CSwitchTile *>(pData)[Index];
				if(Tile.m_Type)
					Cell.m_Extra = Tile.m_Type;
				m_Switches.set(Tile.m_Number);
				Cell.m_Switch = Tile.m_Type;
				Cell.m_SwitchUsed = Tile.m_Number != 0 || Tile.m_Type != 0 || Tile.m_Delay != 0 || Tile.m_Flags != 0;
				break;
			}
			case TILESLAYERFLAG_TELE:
			{
				const auto &Tile = static_cast<const CTeleTile *>(pData)[Index];
				if(Tile.m_Type)
					Cell.m_Extra = Tile.m_Type;
				Cell.m_Tele = Tile.m_Type == TILE_TELEIN || Tile.m_Type == TILE_TELEINEVIL || Tile.m_Type == TILE_TELECHECKIN || Tile.m_Type == TILE_TELECHECKINEVIL;
				Cell.m_Occupied |= Tile.m_Type != 0 || Tile.m_Number != 0;
				break;
			}
			case TILESLAYERFLAG_SPEEDUP:
			{
				const auto &Tile = static_cast<const CSpeedupTile *>(pData)[Index];
				if(Tile.m_Type)
					Cell.m_Extra = Tile.m_Type;
				Cell.m_Occupied |= Tile.m_Force != 0 || Tile.m_Type != 0;
				break;
			}
			case TILESLAYERFLAG_TUNE:
			{
				const auto &Tile = static_cast<const CTuneTile *>(pData)[Index];
				if(Tile.m_Type)
					Cell.m_Extra = Tile.m_Type;
				Cell.m_Occupied |= Tile.m_Type != 0 || Tile.m_Number != 0;
				break;
			}
			}
		}
	}
	const STrainingRect Bounds{0, 0, m_Width, m_Height};
	for(int Index = 0; Index < m_Width * m_Height; ++Index)
	{
		const auto &Cell = m_vCells[Index];
		for(auto Field : {&SCell::m_Game, &SCell::m_Front, &SCell::m_Switch})
		{
			if(Cell.*Field != ENTITY_OFFSET + ENTITY_DOOR)
				continue;
			STrainingPoint StartPoint{Index % m_Width, Index / m_Width};
			for(int Direction = 0; Direction < 8; ++Direction)
			{
				const auto Next = Neighbor(StartPoint, Direction);
				if(!Bounds.Contains(Next))
					continue;
				const int Tile = m_vCells[Next.m_Y * m_Width + Next.m_X].*Field;
				if(IsLaser(Tile))
					TraceDoor(StartPoint, Direction, 3 * (Tile - ENTITY_OFFSET - ENTITY_LASER_SHORT + 1), [&](STrainingPoint Point) {
						if(!Bounds.Contains(Point))
							return false;
						auto &Current = m_vCells[Point.m_Y * m_Width + Point.m_X];
						Current.m_Door = true;
						return !BlocksLaser(Current.m_Game);
					});
			}
		}
	}
	return nullptr;
}

const char *CTrainingMap::Validate(const STrainingScene &Scene, std::vector<int> *pvNumbers, bool Complete) const
{
	const STrainingRect Bounds{0, 0, m_Width, m_Height};
	const auto &Area = Scene.m_Area;
	if(!Bounds.Contains(Area))
		return "Select a valid training area";
	auto IndexOf = [&](STrainingPoint Point) { return Point.m_Y * m_Width + Point.m_X; };
	auto CanSpawn = [&](STrainingPoint Point, bool Held) {
		if(!Area.Contains(Point))
			return false;
		const auto &Cell = m_vCells[IndexOf(Point)];
		return Cell.m_Game != TILE_SOLID && Cell.m_Game != TILE_NOHOOK && Cell.m_Game != TILE_DEATH && Cell.m_Front != TILE_DEATH && !(Held && Cell.m_Tele);
	};
	if((Complete || Scene.m_Player != STrainingPoint{}) && !CanSpawn(Scene.m_Player, false))
		return "Place the player at a valid start";
	if((Complete || Scene.m_Finish != STrainingRect{}) && !Area.Contains(Scene.m_Finish))
		return "Place a finish inside the area";
	if(Scene.m_RetrySeconds < 0 || Scene.m_RetrySeconds > 5)
		return "Invalid freeze delay";
	if(Scene.m_Dummy)
	{
		const auto &Dummy = *Scene.m_Dummy;
		if(!CanSpawn(Dummy.m_Position, Dummy.m_Hold) || Dummy.m_Position == Scene.m_Player || Dummy.m_Seconds < 1 || Dummy.m_Seconds > 30)
			return "Invalid dummy position or timer";
	}
	else if(Complete && Scene.m_FinishBoth)
		return "This finish requires a dummy";
	if(Scene.m_vDoors.size() > MAX_DOORS || Scene.m_vPlatforms.size() > MAX_PLATFORMS)
		return "Too many training objects";

	std::set<int> DoorIds, Colors, Lines;
	std::vector<int> vNumbers;
	int Number = 1;
	for(const auto &Door : Scene.m_vDoors)
	{
		if(Door.m_Id <= 0 || !DoorIds.insert(Door.m_Id).second || Door.m_Color < 0 || Door.m_Color > 0xffffff || !Colors.insert(Door.m_Color).second)
			return "Invalid or repeated door ID or color";
		if(!Area.Contains(Door.m_Start) || !Area.Contains(Door.m_Zone) || Door.m_Direction < 0 || Door.m_Direction >= 8 ||
			Door.m_Length < 1 || Door.m_Length > std::max(m_Width, m_Height) * 2)
			return "Invalid door geometry";
		while(Number <= MAX_DOORS && m_Switches.test(Number))
			++Number;
		if(Number > MAX_DOORS)
			return "No free switch numbers";
		vNumbers.push_back(Number++);
		const int Base = IndexOf(Door.m_Start);
		if(m_vCells[Base].m_Game == TILE_DEATH || m_vCells[Base].m_Front == TILE_DEATH)
			return "Invalid door start";
		for(int Side = 0; Side < 8; ++Side)
		{
			const auto Adjacent = Neighbor(Door.m_Start, Side);
			if(Bounds.Contains(Adjacent) && IsLaser(m_vCells[IndexOf(Adjacent)].m_Switch))
				return "Door is too close to another laser";
		}
		const char *pReason = "Door leaves the training area";
		if(!TraceDoor(Door.m_Start, Door.m_Direction, Door.m_Length, [&](STrainingPoint Point) {
			   if(!Area.Contains(Point))
				   return false;
			   const int Index = IndexOf(Point);
			   const auto &Cell = m_vCells[Index];
			   if(BlocksLaser(Cell.m_Game) || BlocksLaser(Cell.m_Front))
				   pReason = "Door crosses a wall or NoLaser tile";
			   else if(Cell.m_SwitchUsed)
				   pReason = "Door crosses an occupied switch tile";
			   else if(Cell.m_Door || !Lines.insert(Index).second)
				   pReason = "Door overlaps another door";
			   else
				   return true;
			   return false;
		   }))
			return pReason;
	}

	std::set<int> PlatformIds;
	for(const auto &Platform : Scene.m_vPlatforms)
	{
		const auto &Rect = Platform.m_Rect;
		if(Platform.m_Id <= 0 || !PlatformIds.insert(Platform.m_Id).second || !Area.Contains(Rect))
			return "Invalid platform ID or area";
		if(Rect.Contains(Scene.m_Player) || (Scene.m_Dummy && Rect.Contains(Scene.m_Dummy->m_Position)) || Rect.Intersects(Scene.m_Finish))
			return "Platform overlaps a start or finish";
		for(const auto &Door : Scene.m_vDoors)
			if(Rect.Intersects(Door.m_Zone))
				return "Platform overlaps a door zone";
		for(const auto &Other : Scene.m_vPlatforms)
		{
			if(&Other == &Platform)
				break;
			if(Rect.Intersects(Other.m_Rect))
				return "Platforms overlap";
		}
		for(int Y = Rect.m_Y; Y < Rect.m_Y + Rect.m_Height; ++Y)
			for(int X = Rect.m_X; X < Rect.m_X + Rect.m_Width; ++X)
			{
				const int Index = Y * m_Width + X;
				const auto &Cell = m_vCells[Index];
				if((Cell.m_Game != TILE_AIR && !IsFreeze(Cell.m_Game)) || (Cell.m_Front != TILE_AIR && !IsFreeze(Cell.m_Front)) ||
					(Cell.m_SwitchUsed && !IsFreeze(Cell.m_Switch)) || Cell.m_Occupied || Cell.m_Door || Lines.contains(Index))
					return "Platform requires air or freeze";
			}
	}
	if(pvNumbers)
		pvNumbers->swap(vNumbers);
	return nullptr;
}

const char *CTrainingMap::WriteMap(IMap &Map, IStorage *pStorage, const char *pPath, const STrainingScene &Scene, const std::vector<int> &vNumbers) const
{
	int LayersStart, NumLayers, GroupsStart, NumGroups;
	Map.GetType(MAPITEMTYPE_LAYER, &LayersStart, &NumLayers);
	Map.GetType(MAPITEMTYPE_GROUP, &GroupsStart, &NumGroups);
	int Game = -1;
	int Front = -1;
	int Switch = -1;
	int GameIndex = -1;
	for(int Index = LayersStart; Index < LayersStart + NumLayers; ++Index)
	{
		auto *pLayer = static_cast<CMapItemLayerTilemap *>(Map.GetItem(Index));
		if(pLayer->m_Layer.m_Type != LAYERTYPE_TILES)
			continue;
		if(pLayer->m_Flags == TILESLAYERFLAG_GAME)
		{
			Game = pLayer->m_Data;
			GameIndex = Index - LayersStart;
		}
		if(pLayer->m_Flags == TILESLAYERFLAG_FRONT)
			Front = pLayer->m_Front;
		if(pLayer->m_Flags == TILESLAYERFLAG_SWITCH)
			Switch = pLayer->m_Switch;
	}

	auto *pFront = Front >= 0 ? static_cast<CTile *>(Map.GetData(Front)) : nullptr;
	auto *pSourceSwitch = Switch >= 0 ? static_cast<CSwitchTile *>(Map.GetData(Switch)) : nullptr;
	auto *pGame = static_cast<CTile *>(Map.GetData(Game));
	if(!pGame)
		return "Missing game tile data";
	for(const auto &Platform : Scene.m_vPlatforms)
	{
		const auto &Rect = Platform.m_Rect;
		for(int Y = Rect.m_Y; Y < Rect.m_Y + Rect.m_Height; ++Y)
		{
			const int Offset = Y * m_Width + Rect.m_X;
			std::fill_n(pGame + Offset, Rect.m_Width, CTile{TILE_SOLID, 0, 0, 0});
			if(pFront)
				std::fill_n(pFront + Offset, Rect.m_Width, CTile{});
			if(pSourceSwitch)
			{
				for(int Index = Offset; Index < Offset + Rect.m_Width; ++Index)
					if(IsFreeze(pSourceSwitch[Index].m_Type))
						pSourceSwitch[Index] = {pSourceSwitch[Index].m_Number, TILE_AIR, 0, 0};
			}
		}
	}

	const bool AddSwitch = Switch == -1 && !Scene.m_vDoors.empty();
	std::vector<CSwitchTile> vSwitch;
	if(AddSwitch)
		vSwitch.resize(m_vCells.size());
	auto *pSwitch = Switch >= 0 ? pSourceSwitch : vSwitch.data();
	if(!Scene.m_vDoors.empty() && !pSwitch)
		return "Missing switch tile data";
	for(size_t Index = 0; Index < Scene.m_vDoors.size(); ++Index)
	{
		const auto &Door = Scene.m_vDoors[Index];
		const unsigned char Number = vNumbers[Index];
		pSwitch[Door.m_Start.m_Y * m_Width + Door.m_Start.m_X] = {Number, TILE_AIR, 0, 0};
	}

	CDataFileWriter Writer;
	if(!Writer.Open(pStorage, pPath))
		return "Could not write working map";
	for(int Index = 0; Index < Map.NumData(); ++Index)
	{
		const void *pData = Map.GetData(Index);
		if(!pData)
			return "Corrupt source data block";
		Writer.AddData(Map.GetDataSize(Index), pData);
		Map.UnloadData(Index);
	}

	int InsertAfter = -1;
	CMapItemLayerTilemap NewLayer{};
	if(AddSwitch)
	{
		for(int Index = GroupsStart; Index < GroupsStart + NumGroups; ++Index)
		{
			auto *pGroup = static_cast<CMapItemGroup_v1 *>(Map.GetItem(Index));
			if(pGroup->m_StartLayer <= GameIndex && GameIndex < pGroup->m_StartLayer + pGroup->m_NumLayers)
			{
				InsertAfter = LayersStart + pGroup->m_StartLayer + pGroup->m_NumLayers - 1;
				++pGroup->m_NumLayers;
			}
			else if(pGroup->m_StartLayer > GameIndex)
				++pGroup->m_StartLayer;
		}
		if(InsertAfter < 0 || NumLayers >= 65535)
			return "Could not insert switch layer";
		NewLayer.m_Layer.m_Type = LAYERTYPE_TILES;
		NewLayer.m_Version = 3;
		NewLayer.m_Width = m_Width;
		NewLayer.m_Height = m_Height;
		NewLayer.m_Flags = TILESLAYERFLAG_SWITCH;
		NewLayer.m_Color = {255, 255, 255, 255};
		NewLayer.m_ColorEnv = NewLayer.m_Image = -1;
		NewLayer.m_Tele = NewLayer.m_Speedup = NewLayer.m_Front = NewLayer.m_Tune = -1;
		StrToInts(NewLayer.m_aName, std::size(NewLayer.m_aName), "Switch");
		std::vector<CTile> vEmpty(m_vCells.size());
		NewLayer.m_Data = Writer.AddData(vEmpty.size() * sizeof(CTile), vEmpty.data());
		NewLayer.m_Switch = Writer.AddData(vSwitch.size() * sizeof(CSwitchTile), vSwitch.data());
	}
	for(int Index = 0; Index < Map.NumItems(); ++Index)
	{
		int Type, Id;
		CUuid Uuid;
		void *pItem = Map.GetItem(Index, &Type, &Id, &Uuid);
		if(Type == ITEMTYPE_EX)
			continue;
		if(Type == MAPITEMTYPE_INFO && Map.GetItemSize(Index) >= (int)sizeof(CMapItemInfoSettings))
		{
			auto *pInfo = static_cast<CMapItemInfoSettings *>(pItem);
			pInfo->m_Settings = Id == 0 && !m_Settings.empty() ? Writer.AddData(m_Settings.size(), m_Settings.data()) : -1;
		}
		if(Type == MAPITEMTYPE_LAYER)
		{
			if(static_cast<CMapItemLayer *>(pItem)->m_Type == LAYERTYPE_TILES)
				static_cast<CMapItemLayerTilemap *>(pItem)->m_Version = 3;
			if(AddSwitch)
				Id = Index - LayersStart + (Index > InsertAfter);
		}
		Writer.AddItem(Type, Id, Map.GetItemSize(Index), pItem, &Uuid);
		if(Index == InsertAfter)
			Writer.AddItem(MAPITEMTYPE_LAYER, Id + 1, sizeof(NewLayer), &NewLayer);
	}
	Writer.Finish();
	return nullptr;
}
