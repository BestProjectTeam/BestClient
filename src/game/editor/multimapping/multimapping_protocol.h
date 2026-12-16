#ifndef GAME_EDITOR_MULTIMAPPING_MULTIMAPPING_PROTOCOL_H
#define GAME_EDITOR_MULTIMAPPING_MULTIMAPPING_PROTOCOL_H

#include <cstdint>
#include <cstring>
#include <vector>

namespace MultiMappingProtocol
{

	constexpr uint32_t MULTIMAPPING_MAGIC = 0x444D5031; // "DMP1"
	constexpr uint8_t MULTIMAPPING_VERSION = 4;
	constexpr int MULTIMAPPING_DEFAULT_PORT = 5555;
	constexpr int MULTIMAPPING_HEADER_SIZE = 6;
	constexpr int ROOM_CODE_LEN = 6;
	constexpr int SESSION_TOKEN_SIZE = 16;
	constexpr int HMAC_SIZE = 32;
	constexpr int MAX_PACKET_SIZE = 65535;
	constexpr int MAX_MULTIMAPPING_PLAYERS = 4;
	constexpr int MAX_NICKNAME_LEN = 16; // matches g_Config.m_PlayerName limit, config_variables.h

	enum EPacketType : uint8_t
	{
		PACKET_HELLO = 1,
		PACKET_HELLO_ACK = 2,
		PACKET_ROOM_STATE = 3,
		PACKET_START = 4,
		PACKET_HEARTBEAT = 5,
		PACKET_CURSOR = 6,
		PACKET_CURSOR_RELAY = 7,
		PACKET_TILE_EDIT = 8,
		PACKET_EVENT = 9,
		PACKET_GOODBYE = 10,
		PACKET_ERROR = 11,
		PACKET_SNAPSHOT = 12,
		PACKET_ACK = 13,
		PACKET_CAUGHT_UP = 14,
		PACKET_STRUCT_ADD_GROUP = 15, // InsertIdx(4): -1 = append, else insert at index
		PACKET_STRUCT_DEL_GROUP = 16, // GroupIdx(4)
		PACKET_STRUCT_ADD_LAYER = 17, // GroupIdx(4)+LayerIdx(4)+Type(1)+Name(2+N)
		PACKET_STRUCT_DEL_LAYER = 18, // GroupIdx(4)+LayerIdx(4)
		PACKET_STRUCT_SET_IMAGE = 19, // GroupIdx(4)+LayerIdx(4)+ImageIdx(4)
		PACKET_STRUCT_RENAME_GROUP = 20, // GroupIdx(4)+Name(2+N)
		PACKET_STRUCT_RENAME_LAYER = 21, // GroupIdx(4)+LayerIdx(4)+Name(2+N)
		PACKET_STRUCT_LAYER_PROP = 22, // GroupIdx(4)+LayerIdx(4)+PropId(1)+Value(4)
		PACKET_STRUCT_ADD_IMAGE = 23, // External(1)+Name(2+N)+RawData(4+N)
		PACKET_STRUCT_DEL_IMAGE = 24, // ImageIdx(4)
		PACKET_STRUCT_EMBED_IMAGE = 25, // ImageIdx(4)+RawData(4+N)  (externalв†’embedded)
		PACKET_STRUCT_EXTERN_IMAGE = 26, // ImageIdx(4)               (embeddedв†’external)
		// Quad sync
		PACKET_QUAD_ADD = 27, // GroupIdx(4)+LayerIdx(4)+QuadIdx(4)+QuadData(N)
		PACKET_QUAD_DEL = 28, // GroupIdx(4)+LayerIdx(4)+QuadIdx(4)
		PACKET_QUAD_POINTS = 29, // GroupIdx(4)+LayerIdx(4)+QuadIdx(4)+Points(5*8)
		PACKET_QUAD_COLORS = 30, // GroupIdx(4)+LayerIdx(4)+QuadIdx(4)+Colors(4*16)
		PACKET_QUAD_PROP = 31, // GroupIdx(4)+LayerIdx(4)+QuadIdx(4)+Prop(1)+Value(4)
		PACKET_QUAD_POINT_PROP = 32, // GroupIdx(4)+LayerIdx(4)+QuadIdx(4)+PointIdx(1)+Prop(1)+Value(4)
		PACKET_LAYER_FLAGS = 33, // GroupIdx(4)+LayerIdx(4)+Flags(4)
		PACKET_GROUP_PROP = 34, // GroupIdx(4)+PropId(1)+Value(4)
		PACKET_SETTING_ADD = 35,
		PACKET_SETTING_DEL = 36, // CmdIdx(4)
		PACKET_SETTING_EDIT = 37, // CmdIdx(4)+Command(2+N)
		PACKET_SETTING_MOVE = 38,
		PACKET_MAP_START = 39, // TotalSize(4)+NameLen(2)+Name(N)
		PACKET_MAP_CHUNK = 40, // Offset(4)+DataLen(2)+Data(N)
		PACKET_MAP_END = 41, // no payload
		PACKET_MAP_NEW = 42, // no payload вЂ” owner tells joiner to reset to empty map
		PACKET_EDITOR_SETTINGS = 43, // settings sync: BrushColor(1)+AllowUnused(1)+ShowInfo(1)+EnvPreview(1)+AlignQuads(1)+ShowQuadsRect(1)+AutoReload(1)+LayerSelector(1)+ShowIngame(1)
		PACKET_ACTIVITY = 44, // activity state(1) вЂ” what the user is currently doing
		PACKET_STRUCT_ADD_SOUND = 45, // Name(2+N)+DataSize(4)+Data(N)
		PACKET_STRUCT_DEL_SOUND = 46, // SoundIdx(4)
		PACKET_STRUCT_SET_SOUND = 47, // GroupIdx(4)+LayerIdx(4)+SoundIdx(4)
		PACKET_STRUCT_ADD_SOUND_SOURCE = 48, // GroupIdx(4)+LayerIdx(4)+SourceIdx(4)+SourceData
		PACKET_STRUCT_DEL_SOUND_SOURCE = 49, // GroupIdx(4)+LayerIdx(4)+SourceIdx(4)
		PACKET_STRUCT_EDIT_SOUND_SOURCE = 50, // GroupIdx(4)+LayerIdx(4)+SourceIdx(4)+PropId(1)+Value(4)
		// PropId values for EDIT_SOUND_SOURCE beyond ESoundProp:
		// 20 = shape type, 21 = shape width/radius, 22 = shape height
		PACKET_PING = 51, // no payload вЂ” forwarded to partner by server
		PACKET_PONG = 52, // no payload вЂ” reply to PING
		PACKET_ROSTER = 53,
		PACKET_LAYER_MOVE = 54,
		PACKET_SNAPSHOT_REQUEST = 55,
		PACKET_QUAD_BATCH = 56,
		PACKET_SHIFT = 57,
		PACKET_ENVELOPE = 58,
		PACKET_ENVELOPE_INSERT = 59,
		PACKET_ENVELOPE_DELETE = 60,
		PACKET_ENVELOPE_MOVE = 61,
		PACKET_HISTORY_BEGIN = 62,
		PACKET_HISTORY_END = 63,
	};

	enum EActivity : uint8_t
	{
		ACTIVITY_MAPPING = 0,
		ACTIVITY_DIALOG = 1,
		ACTIVITY_ENVELOPES = 2,
		ACTIVITY_SETTINGS = 3,
		ACTIVITY_TESTING = 4,
		ACTIVITY_AWAY = 5,
		ACTIVITY_PICKER = 6,
	};

	enum EErrorCode : uint8_t
	{
		ERROR_ROOM_FULL = 1,
		ERROR_ROOM_NOT_FOUND = 2,
		ERROR_AUTH_FAILED = 3,
		ERROR_RATE_LIMITED = 4,
		ERROR_REPLAY_DETECTED = 5,
		ERROR_BAD_MAP = 6,
	};

	inline void WriteU8(std::vector<uint8_t> &v, uint8_t val) { v.push_back(val); }

	inline void WriteU16(std::vector<uint8_t> &v, uint16_t val)
	{
		v.push_back((val >> 8) & 0xFF);
		v.push_back(val & 0xFF);
	}

	inline void WriteU32(std::vector<uint8_t> &v, uint32_t val)
	{
		v.push_back((val >> 24) & 0xFF);
		v.push_back((val >> 16) & 0xFF);
		v.push_back((val >> 8) & 0xFF);
		v.push_back(val & 0xFF);
	}

	inline void WriteS32(std::vector<uint8_t> &v, int32_t val)
	{
		WriteU32(v, static_cast<uint32_t>(val));
	}

	inline void WriteU64(std::vector<uint8_t> &v, uint64_t val)
	{
		WriteU32(v, static_cast<uint32_t>(val >> 32));
		WriteU32(v, static_cast<uint32_t>(val & 0xFFFFFFFF));
	}

	inline void WriteBytes(std::vector<uint8_t> &v, const uint8_t *pData, int Size)
	{
		v.insert(v.end(), pData, pData + Size);
	}

	inline void WriteString(std::vector<uint8_t> &v, const char *pStr, int Len)
	{
		WriteU16(v, static_cast<uint16_t>(Len));
		v.insert(v.end(), reinterpret_cast<const uint8_t *>(pStr), reinterpret_cast<const uint8_t *>(pStr) + Len);
	}

	inline void WriteHeader(std::vector<uint8_t> &v, EPacketType Type)
	{
		WriteU32(v, MULTIMAPPING_MAGIC);
		WriteU8(v, static_cast<uint8_t>(Type));
		WriteU8(v, MULTIMAPPING_VERSION);
	}

	inline bool IsEnvelope(int Type)
	{
		return Type >= PACKET_ENVELOPE && Type <= PACKET_ENVELOPE_MOVE;
	}

	inline bool IsSetting(int Type)
	{
		return Type >= PACKET_SETTING_ADD && Type <= PACKET_SETTING_MOVE;
	}

	inline bool IsEdit(uint8_t Type)
	{
		return Type == PACKET_TILE_EDIT || (Type >= PACKET_STRUCT_ADD_GROUP && Type <= PACKET_SETTING_MOVE) ||
		       Type == PACKET_MAP_NEW || Type == PACKET_EDITOR_SETTINGS || (Type >= PACKET_STRUCT_ADD_SOUND && Type <= PACKET_STRUCT_EDIT_SOUND_SOURCE) || Type == PACKET_LAYER_MOVE || Type == PACKET_QUAD_BATCH || Type == PACKET_SHIFT || IsEnvelope(Type);
	}

	inline int IndexAt(const uint8_t *p)
	{
		return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]);
	}

	inline void SetIndex(uint8_t *p, int Value)
	{
		for(int i = 0; i < 4; ++i)
			p[i] = ((uint32_t)Value >> (24 - 8 * i)) & 255;
	}

	inline bool ChangesIndices(const uint8_t *p)
	{
		switch(p[4])
		{
		case PACKET_SETTING_ADD:
		case PACKET_SETTING_DEL:
		case PACKET_SETTING_MOVE:
		case PACKET_ENVELOPE_INSERT:
		case PACKET_ENVELOPE_DELETE:
		case PACKET_ENVELOPE_MOVE:
		case PACKET_STRUCT_ADD_GROUP:
		case PACKET_STRUCT_DEL_GROUP:
		case PACKET_STRUCT_ADD_LAYER:
		case PACKET_STRUCT_DEL_LAYER:
		case PACKET_STRUCT_ADD_SOUND_SOURCE:
		case PACKET_STRUCT_DEL_SOUND_SOURCE:
		case PACKET_QUAD_ADD:
		case PACKET_QUAD_DEL:
		case PACKET_LAYER_MOVE:
		case PACKET_MAP_NEW:
			return true;
		case PACKET_GROUP_PROP: return p[10] == 0;
		case PACKET_QUAD_PROP: return p[18] == 0;
		case PACKET_QUAD_BATCH: return p[12] == PACKET_QUAD_ADD || p[12] == PACKET_QUAD_DEL;
		default: return false;
		}
	}

	inline bool RemapIndex(uint8_t *pValue, int At, bool Add, bool Inserting, bool Later)
	{
		const int Index = IndexAt(pValue);
		if(Index == At && !Inserting && !Add)
			return false;
		if(Index > At || (Index == At && Add && (!Inserting || Later)))
			SetIndex(pValue, Index + (Add ? 1 : -1));
		return true;
	}

	inline bool RemapEdit(uint8_t *pEdit, const uint8_t *pChange, int ChangeSize, bool Later)
	{
		const int Type = pEdit[4];
		const int Change = pChange[4];
		if(Change == PACKET_MAP_NEW)
			return false;
		if(IsSetting(Change) || IsEnvelope(Change))
		{
			const int At = IndexAt(pChange + 6);
			const bool Add = Change == PACKET_SETTING_ADD || Change == PACKET_ENVELOPE_INSERT;
			const bool Move = Change == PACKET_SETTING_MOVE || Change == PACKET_ENVELOPE_MOVE;
			const bool Rotate = Change == PACKET_ENVELOPE_MOVE;
			auto Remap = [&](uint8_t *pIndex, bool Inserting = false) {
				if(!Move)
					return RemapIndex(pIndex, At, Add, Inserting, Later);
				const int Other = IndexAt(pChange + 10);
				const int I = IndexAt(pIndex);
				if(Inserting)
					return true;
				if(!Rotate)
					SetIndex(pIndex, I == At ? Other : I == Other ? At :
											I);
				else if(I == At)
					SetIndex(pIndex, Other);
				else if(At < Other && I > At && I <= Other)
					SetIndex(pIndex, I - 1);
				else if(Other < At && I < At && I >= Other)
					SetIndex(pIndex, I + 1);
				return true;
			};
			if((IsSetting(Change) && IsSetting(Type)) || (IsEnvelope(Change) && IsEnvelope(Type)))
			{
				if(Type == PACKET_SETTING_MOVE || Type == PACKET_ENVELOPE_MOVE)
					return (Move && !Later) || (Remap(pEdit + 6) && Remap(pEdit + 10));
				return Remap(pEdit + 6, Type == PACKET_SETTING_ADD || Type == PACKET_ENVELOPE_INSERT);
			}
			if(IsEnvelope(Change))
			{
				auto Reference = [&](uint8_t *pIndex) {
					if(!Remap(pIndex))
						SetIndex(pIndex, -1);
				};
				if(Type == PACKET_QUAD_ADD || Type == PACKET_STRUCT_ADD_SOUND_SOURCE)
				{
					auto *pPos = pEdit + 18 + (Type == PACKET_QUAD_ADD ? 136 : 24);
					Reference(pPos);
					Reference(pPos + 8);
				}
				else if(Type == PACKET_STRUCT_LAYER_PROP && pEdit[14] == 6)
					Reference(pEdit + 15);
				else if((Type == PACKET_QUAD_PROP && (pEdit[18] == 3 || pEdit[18] == 6)) ||
					(Type == PACKET_STRUCT_EDIT_SOUND_SOURCE && (pEdit[18] == 6 || pEdit[18] == 8)))
					Reference(pEdit + 19);
			}
			return true;
		}
		const bool Quad = Type >= PACKET_QUAD_ADD && Type <= PACKET_QUAD_POINT_PROP;
		const bool Sound = Type >= PACKET_STRUCT_ADD_SOUND_SOURCE && Type <= PACKET_STRUCT_EDIT_SOUND_SOURCE;
		const bool Layer = Quad || Sound || Type == PACKET_TILE_EDIT || Type == PACKET_LAYER_FLAGS || Type == PACKET_SHIFT ||
				   Type == PACKET_STRUCT_SET_SOUND || Type == PACKET_STRUCT_ADD_LAYER || Type == PACKET_STRUCT_DEL_LAYER ||
				   Type == PACKET_STRUCT_RENAME_LAYER || Type == PACKET_STRUCT_LAYER_PROP || Type == PACKET_STRUCT_SET_IMAGE;
		const bool Group = Layer || Type == PACKET_GROUP_PROP || Type == PACKET_STRUCT_RENAME_GROUP || Type == PACKET_LAYER_MOVE ||
				   Type == PACKET_STRUCT_ADD_GROUP || Type == PACKET_STRUCT_DEL_GROUP;
		if(!Group)
			return true;
		auto *p = pEdit + 6;
		const auto *q = pChange + 6;
		const int From = IndexAt(q);
		const int G = IndexAt(p);
		if(Change == PACKET_STRUCT_ADD_GROUP || Change == PACKET_STRUCT_DEL_GROUP)
		{
			const bool Add = Change == PACKET_STRUCT_ADD_GROUP;
			if(Type == PACKET_LAYER_MOVE && !RemapIndex(p + 4, From, Add, false, Later))
				return false;
			if(Type == PACKET_GROUP_PROP && p[4] == 0 && !RemapIndex(p + 5, From, Add, true, Later))
				return false;
			return RemapIndex(p, From, Add, Type == PACKET_STRUCT_ADD_GROUP, Later);
		}
		if(Change == PACKET_GROUP_PROP)
		{
			const int To = IndexAt(q + 5);
			if(G == From)
				SetIndex(p, To);
			else if(G > From && G <= To)
				SetIndex(p, G - 1);
			else if(G < From && G >= To)
				SetIndex(p, G + 1);
			return true;
		}
		if(!Layer)
			return true;
		const int L = IndexAt(p + 4);
		const int At = IndexAt(q + 4);
		if(Change == PACKET_LAYER_MOVE)
		{
			int Dest = L;
			for(int i = 14; i + 8 <= ChangeSize; i += 8)
			{
				const int Source = IndexAt(pChange + i);
				const int Target = IndexAt(pChange + i + 4);
				if(G == From && L == Source && Type != PACKET_STRUCT_ADD_LAYER)
				{
					SetIndex(p, At);
					SetIndex(p + 4, Target);
					return true;
				}
				if(G == From && L > Source)
					--Dest;
			}
			if(G == At)
				for(int i = 18; i + 4 <= ChangeSize; i += 8)
					if(Dest >= IndexAt(pChange + i))
						++Dest;
			SetIndex(p + 4, Dest);
			return true;
		}
		if(G != From)
			return true;
		if(Change == PACKET_STRUCT_ADD_LAYER || Change == PACKET_STRUCT_DEL_LAYER)
			return RemapIndex(p + 4, At, Change == PACKET_STRUCT_ADD_LAYER, Type == PACKET_STRUCT_ADD_LAYER, Later);
		if(L != At)
			return true;
		if(Quad && Change == PACKET_QUAD_PROP)
		{
			const int A = IndexAt(q + 8);
			const int B = IndexAt(q + 13);
			const int I = IndexAt(p + 8);
			SetIndex(p + 8, I == A ? B : I == B ? A :
							      I);
		}
		if((Quad && (Change == PACKET_QUAD_ADD || Change == PACKET_QUAD_DEL)) ||
			(Sound && (Change == PACKET_STRUCT_ADD_SOUND_SOURCE || Change == PACKET_STRUCT_DEL_SOUND_SOURCE)))
			return RemapIndex(p + 8, IndexAt(q + 8), Change == PACKET_QUAD_ADD || Change == PACKET_STRUCT_ADD_SOUND_SOURCE,
				Type == PACKET_QUAD_ADD || Type == PACKET_STRUCT_ADD_SOUND_SOURCE, Later);
		return true;
	}

	inline void RebaseEdits(std::vector<uint8_t> &vLocal, std::vector<uint8_t> &vRemote)
	{
		if(vLocal.empty() || vRemote.empty())
			return;
		const bool LocalStructure = ChangesIndices(vLocal.data());
		const bool RemoteStructure = ChangesIndices(vRemote.data());
		if(!LocalStructure && !RemoteStructure)
			return;
		const bool LocalBatch = vLocal[4] == PACKET_QUAD_BATCH;
		const bool RemoteBatch = vRemote[4] == PACKET_QUAD_BATCH;
		for(size_t R = RemoteBatch ? 6 : 0; R < vRemote.size();)
		{
			const int RemoteLength = RemoteBatch ? 2 + vRemote[R] * 256 + vRemote[R + 1] : (int)vRemote.size();
			auto *pRemote = vRemote.data() + R + (RemoteBatch ? 2 : 0);
			bool KeepRemote = true;
			for(size_t L = LocalBatch ? 6 : 0; L < vLocal.size() && KeepRemote;)
			{
				const int LocalLength = LocalBatch ? 2 + vLocal[L] * 256 + vLocal[L + 1] : (int)vLocal.size();
				auto *pLocal = vLocal.data() + L + (LocalBatch ? 2 : 0);
				uint8_t aOriginal[24];
				if(LocalStructure)
					memcpy(aOriginal, pLocal, (LocalLength - (LocalBatch ? 2 : 0)) < 24 ? LocalLength - (LocalBatch ? 2 : 0) : 24);
				const bool KeepLocal = !RemoteStructure || RemapEdit(pLocal, pRemote, RemoteLength - (RemoteBatch ? 2 : 0), true);
				if(LocalStructure)
					KeepRemote = RemapEdit(pRemote, pLocal[4] == PACKET_LAYER_MOVE ? pLocal : aOriginal, LocalLength - (LocalBatch ? 2 : 0), false);
				if(KeepLocal)
					L += LocalLength;
				else
					vLocal.erase(vLocal.begin() + L, vLocal.begin() + L + LocalLength);
			}
			if(KeepRemote)
				R += RemoteLength;
			else
				vRemote.erase(vRemote.begin() + R, vRemote.begin() + R + RemoteLength);
		}
		if(LocalBatch && vLocal.size() == 6)
			vLocal.clear();
		if(RemoteBatch && vRemote.size() == 6)
			vRemote.clear();
	}

	class CTileBatch
	{
		std::vector<uint8_t> m_vData;
		int m_Group = -1;
		int m_Layer = -1;
		int m_NextX = 0;
		int m_Y = 0;
		int m_Count = 0;
		int m_Run = 0;
		int m_LengthOffset = 0;
		bool m_Repeat = false;

	public:
		bool Accepts(int Group, int Layer, int Kind) const
		{
			return !m_Count || (m_Group == Group && m_Layer == Layer && m_vData[14] == Kind && m_Count < 4096 && m_vData.size() + 17 <= MAX_PACKET_SIZE);
		}

		void Append(int Group, int Layer, int X, int Y, int Kind, const uint8_t *pTile, int Stride)
		{
			if(!m_Count)
			{
				m_Group = Group;
				m_Layer = Layer;
				WriteHeader(m_vData, PACKET_TILE_EDIT);
				WriteS32(m_vData, Group);
				WriteS32(m_vData, Layer);
				WriteU8(m_vData, Kind);
			}
			bool Extend = m_Count && m_NextX == X && m_Y == Y;
			if(Extend && (m_Run == 1 || m_Repeat))
			{
				const bool Equal = memcmp(m_vData.data() + m_vData.size() - Stride, pTile, Stride) == 0;
				Extend = !m_Repeat || Equal;
				m_Repeat = Equal;
			}
			if(!Extend)
			{
				WriteU32(m_vData, X);
				WriteU32(m_vData, Y);
				m_LengthOffset = (int)m_vData.size();
				WriteU16(m_vData, 0);
				m_Run = 0;
				m_Repeat = false;
			}
			if(!m_Repeat)
				WriteBytes(m_vData, pTile, Stride);
			const int Length = ++m_Run | (m_Repeat ? 0x8000 : 0);
			m_vData[m_LengthOffset] = Length >> 8;
			m_vData[m_LengthOffset + 1] = Length & 255;
			m_NextX = X + 1;
			m_Y = Y;
			++m_Count;
		}

		const std::vector<uint8_t> &Data() const { return m_vData; }
		void Clear()
		{
			m_Count = 0;
			m_vData.clear();
		}
	};

	class CPacketReader
	{
		const uint8_t *m_pData;
		int m_Size;
		int m_Offset;

	public:
		CPacketReader(const uint8_t *pData, int Size) :
			m_pData(pData), m_Size(Size), m_Offset(0) {}

		bool HasBytes(int n) const { return n >= 0 && (uint32_t)m_Offset + (uint32_t)n <= (uint32_t)m_Size; }
		void Skip(int Size)
		{
			if(HasBytes(Size))
				m_Offset += Size;
		}
		int Remaining() const { return m_Size - m_Offset; }

		uint8_t ReadU8()
		{
			if(!HasBytes(1))
				return 0;
			return m_pData[m_Offset++];
		}

		uint16_t ReadU16()
		{
			if(!HasBytes(2))
				return 0;
			uint16_t val = (static_cast<uint16_t>(m_pData[m_Offset]) << 8) | m_pData[m_Offset + 1];
			m_Offset += 2;
			return val;
		}

		uint32_t ReadU32()
		{
			if(!HasBytes(4))
				return 0;
			uint32_t val = (static_cast<uint32_t>(m_pData[m_Offset]) << 24) |
				       (static_cast<uint32_t>(m_pData[m_Offset + 1]) << 16) |
				       (static_cast<uint32_t>(m_pData[m_Offset + 2]) << 8) |
				       m_pData[m_Offset + 3];
			m_Offset += 4;
			return val;
		}

		int32_t ReadS32() { return static_cast<int32_t>(ReadU32()); }

		uint64_t ReadU64()
		{
			uint64_t hi = ReadU32();
			uint64_t lo = ReadU32();
			return (hi << 32) | lo;
		}

		bool ReadBytes(uint8_t *pOut, int Size)
		{
			if(!HasBytes(Size))
				return false;
			memcpy(pOut, m_pData + m_Offset, Size);
			m_Offset += Size;
			return true;
		}

		bool ValidateHeader(EPacketType *pType)
		{
			if(!HasBytes(MULTIMAPPING_HEADER_SIZE))
				return false;
			uint32_t Magic = ReadU32();
			if(Magic != MULTIMAPPING_MAGIC)
				return false;
			*pType = static_cast<EPacketType>(ReadU8());
			uint8_t Version = ReadU8();
			return Version == MULTIMAPPING_VERSION;
		}
	};

} // namespace MultiMappingProtocol

#endif // GAME_EDITOR_MULTIMAPPING_MULTIMAPPING_PROTOCOL_H
