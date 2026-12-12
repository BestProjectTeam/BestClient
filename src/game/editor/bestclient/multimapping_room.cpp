#include "multimapping_room.h"

#include <engine/external/json-parser/json.h>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Multimapping
{
	namespace
	{
		bool Integer(const json_value &Value, int Min, int Max, int &Result)
		{
			if(Value.type != json_integer || Value.u.integer < Min || Value.u.integer > Max)
				return false;
			Result = static_cast<int>(Value.u.integer);
			return true;
		}

		bool String(const json_value &Value, int Max, std::string &Result)
		{
			if(Value.type != json_string || Value.u.string.length == 0 || Value.u.string.length > static_cast<unsigned>(Max))
				return false;
			std::string Temp(Value.u.string.ptr, Value.u.string.length);
			if(std::any_of(Temp.begin(), Temp.end(), [](unsigned char C) { return C < 32 || C == 127; }))
				return false;
			Result = std::move(Temp);
			return true;
		}

		bool Name(const json_value &Value, std::string &Result)
		{
			return String(Value, 32, Result);
		}

		std::string EncodeString(std::string_view Value)
		{
			std::string Result = "\"";
			for(char C : Value)
			{
				if(C == '"' || C == '\\')
					Result.push_back('\\');
				if(static_cast<unsigned char>(C) >= 32)
					Result.push_back(C);
			}
			Result.push_back('"');
			return Result;
		}
	}

	namespace
	{
		constexpr size_t DELTA_BLOCK = 512;
		constexpr unsigned DELTA_OPS = 16384;
		constexpr size_t DELTA_MAX = (8 * 1024 + 256) * 1024 + 4;
		constexpr uint64_t DELTA_FACTOR = 257;

		void PutU32(std::string &Out, uint32_t Value)
		{
			for(int Shift = 24; Shift >= 0; Shift -= 8)
				Out.push_back(static_cast<char>((Value >> Shift) & 255));
		}

		bool GetU32(std::string_view &Input, uint32_t &Value)
		{
			if(Input.size() < 4)
				return false;
			Value = 0;
			for(int i = 0; i < 4; ++i)
				Value = (Value << 8) | static_cast<unsigned char>(Input[i]);
			Input.remove_prefix(4);
			return true;
		}

		uint64_t BlockHash(std::string_view Block)
		{
			uint64_t Hash = 0;
			for(unsigned char C : Block)
				Hash = Hash * DELTA_FACTOR + C;
			return Hash;
		}
	}

	std::string EncodeMapDelta(std::string_view Basis, std::string_view Target)
	{
		if(Basis.size() < DELTA_BLOCK || Basis.size() > DELTA_MAX || Target.size() < DELTA_BLOCK || Target.size() > DELTA_MAX)
			return {};
		std::unordered_map<uint64_t, size_t> Blocks;
		Blocks.reserve(Basis.size() / DELTA_BLOCK);
		for(size_t i = 0; i + DELTA_BLOCK <= Basis.size(); i += DELTA_BLOCK)
			Blocks.try_emplace(BlockHash(Basis.substr(i, DELTA_BLOCK)), i);

		uint64_t LeadingFactor = 1;
		for(size_t i = 1; i < DELTA_BLOCK; ++i)
			LeadingFactor *= DELTA_FACTOR;
		std::string Out = "MMD1";
		PutU32(Out, Target.size());
		unsigned Operations = 0;
		size_t LiteralStart = 0;
		const auto FlushLiteral = [&](size_t End) {
			if(End == LiteralStart)
				return;
			++Operations;
			Out.push_back(0);
			PutU32(Out, End - LiteralStart);
			Out.append(Target.substr(LiteralStart, End - LiteralStart));
		};
		uint64_t Hash = BlockHash(Target.substr(0, DELTA_BLOCK));
		for(size_t i = 0; i + DELTA_BLOCK <= Target.size();)
		{
			const auto Match = Blocks.find(Hash);
			if(Match != Blocks.end() && Basis.substr(Match->second, DELTA_BLOCK) == Target.substr(i, DELTA_BLOCK))
			{
				const size_t Offset = Match->second;
				size_t Count = DELTA_BLOCK;
				const size_t MaxCount = std::min(Basis.size() - Offset, Target.size() - i);
				while(Count < MaxCount && Basis[Offset + Count] == Target[i + Count])
					++Count;
				FlushLiteral(i);
				++Operations;
				Out.push_back(1);
				PutU32(Out, Offset);
				PutU32(Out, Count);
				if(Operations > DELTA_OPS || Out.size() >= Target.size())
					return {};
				i += Count;
				LiteralStart = i;
				Hash = BlockHash(Target.substr(i, DELTA_BLOCK));
			}
			else
			{
				if(i + DELTA_BLOCK < Target.size())
					Hash = (Hash - static_cast<unsigned char>(Target[i]) * LeadingFactor) * DELTA_FACTOR + static_cast<unsigned char>(Target[i + DELTA_BLOCK]);
				++i;
			}
		}
		FlushLiteral(Target.size());
		return Operations <= DELTA_OPS && Out.size() < Target.size() ? std::move(Out) : std::string();
	}

	std::string DecodeMapDelta(std::string_view Basis, std::string_view Delta)
	{
		if(Delta.size() > DELTA_MAX || !Delta.starts_with("MMD1"))
			return {};
		Delta.remove_prefix(4);
		uint32_t Size;
		if(!GetU32(Delta, Size) || Size == 0 || Size > DELTA_MAX)
			return {};
		std::string Out;
		Out.reserve(Size);
		for(unsigned Operations = 0; !Delta.empty(); ++Operations)
		{
			if(Operations == DELTA_OPS)
				return {};
			const char Kind = Delta.front();
			Delta.remove_prefix(1);
			uint32_t Offset = 0;
			uint32_t Count;
			if((Kind != 0 && Kind != 1) || (Kind == 1 && !GetU32(Delta, Offset)) ||
				!GetU32(Delta, Count) || Count == 0 || Count > Size - Out.size())
				return {};
			const auto Source = Kind == 1 ? Basis : Delta;
			if(Offset > Source.size() || Count > Source.size() - Offset)
				return {};
			Out.append(Source.substr(Offset, Count));
			if(Kind == 0)
				Delta.remove_prefix(Count);
		}
		return Out.size() == Size ? std::move(Out) : std::string();
	}

	bool CRoom::IsToken(const std::string &Value, int Length)
	{
		return Value.size() == static_cast<size_t>(Length) && std::all_of(Value.begin(), Value.end(), [](char C) {
			return (C >= '0' && C <= '9') || (C >= 'a' && C <= 'f');
		});
	}

	const SGroup *CRoom::Group(int Id) const
	{
		const auto It = std::find_if(m_vGroups.begin(), m_vGroups.end(), [Id](const SGroup &Group) { return Group.m_Id == Id; });
		return It == m_vGroups.end() ? nullptr : &*It;
	}

	const SLayer *CRoom::Layer(int Id) const
	{
		const auto It = std::find_if(m_vLayers.begin(), m_vLayers.end(), [Id](const SLayer &Layer) { return Layer.m_Id == Id; });
		return It == m_vLayers.end() ? nullptr : &*It;
	}

	bool CRoom::ReadSnapshot(const json_value &Json, int &NextSequence)
	{
		CRoom New;
		int Width, Height, Sequence;
		std::string Hash;
		const auto &Groups = Json["doc"]["groups"];
		const auto &Layers = Json["doc"]["layers"];
		if(!Integer(Json["rev"], 0, MAX_REVISION, New.m_Revision) ||
			!Integer(Json["width"], SIDE, SIDE, Width) || !Integer(Json["height"], SIDE, SIDE, Height) ||
			!Integer(Json["next_seq"], 1, MAX_REVISION + 1, Sequence) ||
			!String(Json["hash"], 64, Hash) || !IsToken(Hash, 64) ||
			Groups.type != json_array || Groups.u.array.length < 1 || Groups.u.array.length > 8 ||
			Layers.type != json_array || Layers.u.array.length < 1 || Layers.u.array.length > 16)
			return false;
		for(const auto *pJson : Groups.u.array)
		{
			SGroup Group;
			if(!Integer((*pJson)["id"], 1, New.m_Revision + 2, Group.m_Id) || New.Group(Group.m_Id) ||
				!Integer((*pJson)["version"], 1, New.m_Revision + 1, Group.m_Version) || !Name((*pJson)["name"], Group.m_Name))
				return false;
			New.m_vGroups.push_back(std::move(Group));
		}
		for(const auto *pJson : Layers.u.array)
		{
			SLayer Layer;
			const auto &Tiles = (*pJson)["tiles"];
			if(!Integer((*pJson)["id"], 1, New.m_Revision + 2, Layer.m_Id) || New.Group(Layer.m_Id) || New.Layer(Layer.m_Id) ||
				!Integer((*pJson)["group"], 1, New.m_Revision + 2, Layer.m_Group) || !New.Group(Layer.m_Group) ||
				!Integer((*pJson)["version"], 1, New.m_Revision + 1, Layer.m_Version) || !Name((*pJson)["name"], Layer.m_Name) ||
				Tiles.type != json_array || Tiles.u.array.length != Layer.m_aTiles.size())
				return false;
			for(int Index = 0; Index < SIDE * SIDE; ++Index)
			{
				int Tile;
				if(!Integer(Tiles[Index], 0, 255, Tile))
					return false;
				Layer.m_aTiles[Index] = static_cast<uint8_t>(Tile);
			}
			New.m_vLayers.push_back(std::move(Layer));
		}
		*this = std::move(New);
		NextSequence = Sequence;
		return true;
	}

	bool CRoom::ReadRecord(const json_value &Json, SRecord &Record)
	{
		auto &Op = Record.m_Operation;
		const auto &Data = Json["op"];
		if(!Integer(Json["rev"], 1, MAX_REVISION, Record.m_Revision) ||
			!Integer(Json["seq"], 1, Record.m_Revision, Record.m_Sequence) ||
			!String(Json["member"], 64, Record.m_Member) || !IsToken(Record.m_Member, 64) ||
			!String(Data["kind"], 24, Op.m_Kind) || !Integer(Data["id"], 1, std::max(128, Record.m_Revision + 2), Op.m_Id))
			return false;
		if(Op.m_Kind == "native_checkpoint")
			return Op.m_Id == 1 && ((Record.m_Revision == 1 && Data["version"].type == json_none) || Integer(Data["version"], Record.m_Revision - 1, Record.m_Revision - 1, Op.m_Version)) &&
			       String(Data["name"], 64, Op.m_Name) && IsToken(Op.m_Name, 64) &&
			       (Data["objects_hash"].type == json_none ||
				       (String(Data["objects_hash"], 64, Op.m_ObjectsHash) && IsToken(Op.m_ObjectsHash, 64)));
		const bool History = Op.m_Kind == "native_undo" || Op.m_Kind == "native_redo";
		if(Op.m_Kind == "native_patch" || History)
		{
			const auto &Patch = Data["patch"];
			const bool ValidBase = (!History && Data["version"].type == json_none) ||
					       Integer(Data["version"], History ? 1 : 0, Record.m_Revision - 1, Op.m_Version);
			const auto &Gesture = Data["gesture"];
			if(Op.m_Id != 1 || !ValidBase ||
				(Gesture.type != json_none && !Integer(Gesture, 1, (1 << 30) - 1, Op.m_Gesture)) ||
				Patch.type != json_array || Patch.u.array.length < 1 || Patch.u.array.length > static_cast<unsigned>(History ? MAX_HISTORY_CELLS : MAX_BATCH))
				return false;
			const auto Optional = [&](const json_value &V, int Max, int &Out) {
				return V.type == json_none || Integer(V, 0, Max, Out);
			};
			std::unordered_set<int> Seen;
			for(const auto *pEntry : Patch.u.array)
			{
				SPatchCell Cell{};
				const auto &Entry = *pEntry;
				if(!Integer(Entry["layer"], 1, 128, Cell.m_Layer) || !Integer(Entry["x"], 0, 2047, Cell.m_X) ||
					!Integer(Entry["y"], 0, 2047, Cell.m_Y) || !Integer(Entry["tile"], 0, 255, Cell.m_Value.m_Tile) ||
					!Integer(Entry["before"], 0, 255, Cell.m_Before.m_Tile) ||
					!Optional(Entry["flags"], 11, Cell.m_Value.m_Flags) || !Optional(Entry["before_flags"], 11, Cell.m_Before.m_Flags) ||
					!Optional(Entry["aux"], 0x1ffffff, Cell.m_Value.m_Aux) || !Optional(Entry["before_aux"], 0x1ffffff, Cell.m_Before.m_Aux) ||
					(Cell.m_Value.m_Flags & ~11) || (Cell.m_Before.m_Flags & ~11) ||
					!Seen.insert((Cell.m_Layer << 22) | (Cell.m_Y << 11) | Cell.m_X).second)
					return false;
				Op.m_vPatch.push_back(Cell);
			}
			return true;
		}
		if(Op.m_Kind == "paint" || Op.m_Kind == "native_paint")
		{
			const int Side = Op.m_Kind == "paint" ? SIDE : 2048;
			const auto &Cells = Data["cells"];
			if(Cells.type != json_array || Cells.u.array.length < 1 || Cells.u.array.length > MAX_BATCH)
				return false;
			std::vector<int> vSeen;
			vSeen.reserve(Cells.u.array.length);
			for(const auto *pCell : Cells.u.array)
			{
				SCell Cell;
				if(!Integer((*pCell)["x"], 0, Side - 1, Cell.m_X) || !Integer((*pCell)["y"], 0, Side - 1, Cell.m_Y) ||
					!Integer((*pCell)["tile"], 0, 255, Cell.m_Tile))
					return false;
				const auto &Flags = (*pCell)["flags"];
				if(Flags.type != json_none && (Op.m_Kind != "native_paint" || !Integer(Flags, 0, 11, Cell.m_Flags) || (Cell.m_Flags & ~11)))
					return false;
				const int Index = Cell.m_Y * Side + Cell.m_X;
				if(std::find(vSeen.begin(), vSeen.end(), Index) != vSeen.end())
					return false;
				vSeen.push_back(Index);
				Op.m_vCells.push_back(Cell);
			}
			return true;
		}
		if(Op.m_Kind == "add_group")
			return Name(Data["name"], Op.m_Name);
		if(!Integer(Data["version"], 1, Record.m_Revision, Op.m_Version))
			return false;
		if(Op.m_Kind == "add_layer")
			return Integer(Data["group"], 1, Record.m_Revision + 2, Op.m_Group) && Name(Data["name"], Op.m_Name);
		if(Op.m_Kind == "rename_group" || Op.m_Kind == "rename_layer")
			return Name(Data["name"], Op.m_Name);
		return Op.m_Kind == "remove_group" || Op.m_Kind == "remove_layer";
	}

	bool CRoom::Apply(const SRecord &Record)
	{
		if(Record.m_Revision != m_Revision + 1)
			return false;
		const auto &Op = Record.m_Operation;
		const auto GroupIt = std::find_if(m_vGroups.begin(), m_vGroups.end(), [&](const SGroup &Group) { return Group.m_Id == Op.m_Id; });
		const auto LayerIt = std::find_if(m_vLayers.begin(), m_vLayers.end(), [&](const SLayer &Layer) { return Layer.m_Id == Op.m_Id; });
		if(Op.m_Kind == "paint")
		{
			if(LayerIt == m_vLayers.end())
				return false;
			for(const auto &Cell : Op.m_vCells)
				LayerIt->m_aTiles[Cell.m_Y * SIDE + Cell.m_X] = Cell.m_Tile;
		}
		else if(Op.m_Kind == "add_group" || Op.m_Kind == "add_layer")
		{
			if(Op.m_Id != Record.m_Revision + 2 || GroupIt != m_vGroups.end() || LayerIt != m_vLayers.end())
				return false;
			if(Op.m_Kind == "add_group")
			{
				if(m_vGroups.size() >= 8)
					return false;
				m_vGroups.push_back({Op.m_Id, 1, Op.m_Name});
			}
			else
			{
				const auto ParentIt = std::find_if(m_vGroups.begin(), m_vGroups.end(), [&](const SGroup &Group) { return Group.m_Id == Op.m_Group; });
				if(m_vLayers.size() >= 16 || ParentIt == m_vGroups.end() || ParentIt->m_Version != Op.m_Version)
					return false;
				++ParentIt->m_Version;
				m_vLayers.push_back({Op.m_Id, Op.m_Group, 1, Op.m_Name});
			}
		}
		else if(Op.m_Kind == "rename_group" || Op.m_Kind == "remove_group")
		{
			if(GroupIt == m_vGroups.end() || GroupIt->m_Version != Op.m_Version)
				return false;
			if(Op.m_Kind == "rename_group")
			{
				GroupIt->m_Name = Op.m_Name;
				++GroupIt->m_Version;
			}
			else
			{
				if(m_vGroups.size() < 2 || std::any_of(m_vLayers.begin(), m_vLayers.end(), [&](const SLayer &Layer) { return Layer.m_Group == Op.m_Id; }))
					return false;
				m_vGroups.erase(GroupIt);
			}
		}
		else if(Op.m_Kind == "rename_layer" || Op.m_Kind == "remove_layer")
		{
			if(LayerIt == m_vLayers.end() || LayerIt->m_Version != Op.m_Version)
				return false;
			if(Op.m_Kind == "rename_layer")
			{
				LayerIt->m_Name = Op.m_Name;
				++LayerIt->m_Version;
			}
			else
			{
				const auto ParentIt = std::find_if(m_vGroups.begin(), m_vGroups.end(), [&](const SGroup &Group) { return Group.m_Id == LayerIt->m_Group; });
				if(m_vLayers.size() < 2 || ParentIt == m_vGroups.end())
					return false;
				++ParentIt->m_Version;
				m_vLayers.erase(LayerIt);
			}
		}
		else
			return false;
		m_Revision = Record.m_Revision;
		return true;
	}

	std::string SOperation::Encode(int Sequence) const
	{
		std::string Out = "{\"seq\":" + std::to_string(Sequence) + ",\"op\":{\"kind\":" + EncodeString(m_Kind);
		Out += ",\"id\":" + std::to_string(m_Id) + ",\"group\":" + std::to_string(m_Group) + ",\"version\":" + std::to_string(m_Version);
		if(m_Gesture)
			Out += ",\"gesture\":" + std::to_string(m_Gesture);
		Out += ",\"name\":" + EncodeString(m_Name) + ",\"cells\":[";
		for(size_t i = 0; i < m_vCells.size(); ++i)
		{
			const auto &Cell = m_vCells[i];
			if(i != 0)
				Out += ',';
			Out += "{\"x\":" + std::to_string(Cell.m_X) + ",\"y\":" + std::to_string(Cell.m_Y) + ",\"tile\":" + std::to_string(Cell.m_Tile);
			if(Cell.m_Flags)
				Out += ",\"flags\":" + std::to_string(Cell.m_Flags);
			Out += '}';
		}
		Out += "]";
		if(!m_vPatch.empty())
		{
			Out += ",\"patch\":[";
			for(size_t i = 0; i < m_vPatch.size(); ++i)
			{
				const auto &c = m_vPatch[i];
				if(i)
					Out += ',';
				Out += "{\"layer\":" + std::to_string(c.m_Layer) + ",\"x\":" + std::to_string(c.m_X) + ",\"y\":" + std::to_string(c.m_Y) +
				       ",\"tile\":" + std::to_string(c.m_Value.m_Tile) + ",\"before\":" + std::to_string(c.m_Before.m_Tile);
				if(c.m_Value.m_Flags)
					Out += ",\"flags\":" + std::to_string(c.m_Value.m_Flags);
				if(c.m_Before.m_Flags)
					Out += ",\"before_flags\":" + std::to_string(c.m_Before.m_Flags);
				if(c.m_Value.m_Aux)
					Out += ",\"aux\":" + std::to_string(c.m_Value.m_Aux);
				if(c.m_Before.m_Aux)
					Out += ",\"before_aux\":" + std::to_string(c.m_Before.m_Aux);
				Out += '}';
			}
			Out += ']';
		}
		return Out + "}}";
	}
}
