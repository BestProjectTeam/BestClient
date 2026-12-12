#ifndef GAME_EDITOR_BESTCLIENT_MULTIMAPPING_ROOM_H
#define GAME_EDITOR_BESTCLIENT_MULTIMAPPING_ROOM_H

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct _json_value;

namespace Multimapping
{
	std::string EncodeMapDelta(std::string_view Basis, std::string_view Target);
	std::string DecodeMapDelta(std::string_view Basis, std::string_view Delta);

	constexpr int SIDE = 64;
	constexpr int MAX_BATCH = 256;
	constexpr int MAX_HISTORY_CELLS = 4096;
	constexpr int MAX_HISTORY_PACKET = 768 * 1024;
	constexpr int MAX_REVISION = 24000;

	struct SGroup
	{
		int m_Id;
		int m_Version;
		std::string m_Name;
	};

	struct SLayer
	{
		int m_Id;
		int m_Group;
		int m_Version;
		std::string m_Name;
		std::array<uint8_t, SIDE * SIDE> m_aTiles{};
	};

	struct SCell
	{
		int m_X;
		int m_Y;
		int m_Tile;
		int m_Flags = 0;
	};

	struct STileValue
	{
		int m_Tile = 0, m_Flags = 0, m_Aux = 0;
		bool operator==(const STileValue &) const = default;
	};

	struct SPatchCell
	{
		int m_Layer, m_X, m_Y;
		STileValue m_Value, m_Before;
	};

	struct SOperation
	{
		std::string m_Kind;
		int m_Id = 0;
		int m_Group = 0;
		int m_Gesture = 0;
		int m_Version = 0;
		std::string m_Name, m_ObjectsHash;
		std::vector<SCell> m_vCells;
		std::vector<SPatchCell> m_vPatch;
		bool Empty() const { return m_vCells.empty() && m_vPatch.empty(); }

		std::string Encode(int Sequence) const;
	};

	struct SRecord
	{
		int m_Revision;
		int m_Sequence;
		std::string m_Member;
		SOperation m_Operation;
	};

	class CRoom
	{
	public:
		int m_Revision = 0;
		std::vector<SGroup> m_vGroups;
		std::vector<SLayer> m_vLayers;

		const SGroup *Group(int Id) const;
		const SLayer *Layer(int Id) const;
		bool ReadSnapshot(const _json_value &Json, int &NextSequence);
		bool Apply(const SRecord &Record);
		static bool ReadRecord(const _json_value &Json, SRecord &Record);
		static bool IsToken(const std::string &Value, int Length);
	};
}

#endif
