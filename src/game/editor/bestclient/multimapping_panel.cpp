#include "multimapping_panel.h"

#include <base/hash.h>
#include <base/io.h>
#include <base/secure.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/engine.h>
#include <engine/external/json-parser/json.h>
#include <engine/http.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/shared/datafile.h>
#include <engine/shared/jobs.h>
#include <engine/sound.h>
#include <engine/storage.h>

#include <game/editor/editor.h>
#include <game/editor/mapitems/image.h>
#include <game/editor/mapitems/sound.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace Multimapping
{
	namespace
	{
		constexpr int MAX_PENDING = 8;
		constexpr int BRUSH_STEP = 1024;
		constexpr int MAX_CURSOR_COORD = 40000000;
		constexpr float CURSOR_SCALE = 4.0f;
		constexpr std::array<ColorRGBA, 8> PEER_COLORS{
			ColorRGBA{0.20f, 0.80f, 1.00f, 0.85f}, ColorRGBA{1.00f, 0.55f, 0.10f, 0.85f},
			ColorRGBA{1.00f, 0.25f, 0.75f, 0.85f}, ColorRGBA{0.35f, 0.90f, 0.25f, 0.85f},
			ColorRGBA{1.00f, 0.90f, 0.15f, 0.85f}, ColorRGBA{0.65f, 0.35f, 1.00f, 0.85f},
			ColorRGBA{1.00f, 0.25f, 0.25f, 0.85f}, ColorRGBA{0.90f, 0.90f, 0.90f, 0.85f}};
		enum EActivity
		{
			ACTIVITY_MAPPING,
			ACTIVITY_PICKER,
			ACTIVITY_ROOM_MENU,
			ACTIVITY_SYNC,
			ACTIVITY_DISCONNECTED,
			ACTIVITY_DIALOG,
			ACTIVITY_ENVELOPES,
			ACTIVITY_SETTINGS,
			ACTIVITY_AWAY,
			ACTIVITY_TESTING,
		};
		constexpr int MANIFEST_LIMIT = 256 * 1024;
		constexpr int LEGACY_MANIFEST_LIMIT = 16 * 1024;
		constexpr int MAP_LIMIT = 8 * 1024 * 1024;
		constexpr int DECODE_LIMIT = 64 * 1024 * 1024;
		constexpr int MAX_MAP_CELLS = 4 * 1024 * 1024;
		constexpr int MAX_SIDE = 2048;
		constexpr int MAX_LAYERS = 128;
		constexpr int ROTATION_FLAGS = TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE;
		constexpr const char *SERVER_ORIGIN = "https://mapping.bestclient.fun";
		constexpr const char *SERVER_PING_PATH = "/healthz";
		constexpr const char *MAP_FOLDER = "maps/multimapping";
		using CJson = std::unique_ptr<json_value, decltype(&json_value_free)>;

		int Status(const std::shared_ptr<IHttpRequest> &pRequest)
		{
			return pRequest->State() == EHttpState::DONE ? pRequest->StatusCode() : 0;
		}

		bool RetryRequest(int Code, bool RetryConflict, int &Attempts, int64_t &Next)
		{
			if(Attempts >= 4 || !(Code == 0 || Code == 429 || Code == 502 || Code == 503 || Code == 504 || (RetryConflict && Code == 409)))
				return false;
			Next = time_get() + (time_freq() << Attempts) / 4;
			++Attempts;
			return true;
		}

		bool ReadInteger(const json_value &Value, int Min, int Max, int &Dest)
		{
			if(Value.type != json_integer || Value.u.integer < Min || Value.u.integer > Max)
				return false;
			Dest = static_cast<int>(Value.u.integer);
			return true;
		}

		std::string NormalizeJoinCode(std::string_view Code)
		{
			if(Code.size() == 32 && CRoom::IsToken(std::string(Code), 32))
				return std::string(Code);
			constexpr std::string_view ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
			while(!Code.empty() && (Code.front() == ' ' || Code.front() == '\t'))
				Code.remove_prefix(1);
			while(!Code.empty() && (Code.back() == ' ' || Code.back() == '\t'))
				Code.remove_suffix(1);
			if(Code.size() != 6)
				return {};
			std::string Result;
			for(char C : Code)
			{
				if(C >= 'a' && C <= 'z')
					C = C - 'a' + 'A';
				if(C == 'O')
					C = '0';
				else if(C == 'I' || C == 'L')
					C = '1';
				if(ALPHABET.find(C) == std::string_view::npos)
					return {};
				Result += C;
			}
			return Result;
		}

		std::string Token()
		{
			static constexpr char aDigits[] = "0123456789abcdef";
			std::array<unsigned char, 16> aRandom;
			secure_random_fill(aRandom.data(), aRandom.size());
			std::string Result;
			for(unsigned char Byte : aRandom)
			{
				Result += aDigits[Byte >> 4];
				Result += aDigits[Byte & 15];
			}
			return Result;
		}

		std::string JsonString(std::string_view Value)
		{
			std::string Result = "\"";
			for(char c : Value)
			{
				if(static_cast<unsigned char>(c) < 32 || c == 127)
					continue;
				if(c == '\\' || c == '"')
					Result += '\\';
				Result += c;
			}
			return Result + '"';
		}

		const char *ActivityLabel(int Activity)
		{
			switch(Activity)
			{
			case ACTIVITY_PICKER: return Localize("Selecting tileset…");
			case ACTIVITY_ROOM_MENU: return Localize("Room menu");
			case ACTIVITY_SYNC: return Localize("Synchronizing…");
			case ACTIVITY_DISCONNECTED: return Localize("Disconnected");
			case ACTIVITY_DIALOG: return Localize("Dialog");
			case ACTIVITY_ENVELOPES: return Localize("Envelopes");
			case ACTIVITY_SETTINGS: return Localize("Server settings");
			case ACTIVITY_AWAY: return Localize("Away");
			case ACTIVITY_TESTING: return Localize("Testing locally");
			default: return Localize("Mapping");
			}
		}

		std::string Hash(std::string_view Data)
		{
			char aHash[SHA256_MAXSTRSIZE];
			sha256_str(sha256(Data.data(), Data.size()), aHash, sizeof(aHash));
			return aHash;
		}

		std::string RequestBody(std::string_view Manifest, std::string_view Map)
		{
			const size_t Size = Manifest.size();
			std::string Result;
			Result.reserve(4 + Size + Map.size());
			for(int i = 24; i >= 0; i -= 8)
				Result += static_cast<char>((Size >> i) & 255);
			Result.append(Manifest);
			Result.append(Map);
			return Result;
		}

		bool ReadMap(IStorage &Storage, const std::string &Path, std::string &Result)
		{
			const auto File = Storage.OpenFile(Path.c_str(), IOFLAG_READ, IStorage::TYPE_SAVE);
			if(!File)
				return false;
			const int64_t Size = io_length(File);
			if(Size > 0 && Size <= MAP_LIMIT)
			{
				Result.resize(Size);
				if(io_read(File, Result.data(), Result.size()) != Result.size())
					Result.clear();
			}
			io_close(File);
			return !Result.empty();
		}

		enum
		{
			DECORATIVE,
			GAME,
			FRONT,
			TELE,
			SPEEDUP,
			SWITCH,
			TUNE,
		};

		int LayerKind(const CLayerTiles &L)
		{
			return L.m_HasGame ? GAME : L.m_HasFront ? FRONT :
					    L.m_HasTele          ? TELE :
					    L.m_HasSpeedup       ? SPEEDUP :
					    L.m_HasSwitch        ? SWITCH :
					    L.m_HasTune          ? TUNE :
								   DECORATIVE;
		}

		STileValue ReadTile(const CLayerTiles &L, int X, int Y, bool Brush = false)
		{
			const CTile T = L.CLayerTiles::GetTile(X, Y);
			const int I = Y * L.m_Width + X;
			STileValue Value{T.m_Index, T.m_Flags & ROTATION_FLAGS, 0};
			if(!T.m_Index)
				return Value;
			if(L.m_HasTele)
				Value.m_Aux = static_cast<const CLayerTele &>(L).m_pTeleTile[I].m_Number;
			else if(L.m_HasSpeedup)
			{
				const auto &S = static_cast<const CLayerSpeedup &>(L).m_pSpeedupTile[I];
				Value.m_Aux = S.m_Force | (S.m_MaxSpeed << 8) | (((S.m_Angle % 360 + 360) % 360) << 16);
			}
			else if(L.m_HasSwitch)
			{
				const auto &S = static_cast<const CLayerSwitch &>(L).m_pSwitchTile[I];
				Value.m_Aux = S.m_Number | (S.m_Delay << 8);
				if(!Brush)
					Value.m_Flags = S.m_Flags & ROTATION_FLAGS;
			}
			else if(L.m_HasTune)
				Value.m_Aux = static_cast<const CLayerTune &>(L).m_pTuneTile[I].m_Number;
			return Value;
		}

		void WriteTile(CLayerTiles &L, int X, int Y, const STileValue &V)
		{
			const int I = Y * L.m_Width + X;
			const auto T = static_cast<unsigned char>(V.m_Tile);
			const auto F = static_cast<unsigned char>(V.m_Flags);
			const auto A = static_cast<unsigned char>(V.m_Aux);
			const auto B = static_cast<unsigned char>(V.m_Aux >> 8);
			L.SetTileIgnoreHistory(X, Y, {T, F, 0, 0});
			if(L.m_HasTele)
				static_cast<CLayerTele &>(L).m_pTeleTile[I] = {A, T};
			else if(L.m_HasSpeedup)
				static_cast<CLayerSpeedup &>(L).m_pSpeedupTile[I] = {A, B, T, 0, static_cast<short>(V.m_Aux >> 16)};
			else if(L.m_HasSwitch)
				static_cast<CLayerSwitch &>(L).m_pSwitchTile[I] = {A, T, F, B};
			else if(L.m_HasTune)
				static_cast<CLayerTune &>(L).m_pTuneTile[I] = {A, T};
		}

		std::function<STileValue(STileValue)> FillSettings(const CLayerTiles &Brush)
		{
			const CEditor &Editor = *Brush.Editor();
			const auto Pick = [](int Value, int Current, int Original) { return Value && Current == Original ? Value : Current; };
			if(Brush.m_HasTele)
			{
				const auto &Tele = static_cast<const CLayerTele &>(Brush);
				return [=, Number = Editor.m_TeleNumber, Checkpoint = Editor.m_TeleCheckpointNumber,
					       OldNumber = Tele.m_TeleNumber, OldCheckpoint = Tele.m_TeleCheckpointNumber](STileValue Tile) {
					if(IsTeleTileCheckpoint(Tile.m_Tile))
						Tile.m_Aux = Pick(Tile.m_Aux, Checkpoint, OldCheckpoint);
					else if(IsTeleTileNumberUsed(Tile.m_Tile, false))
						Tile.m_Aux = Pick(Tile.m_Aux, Number, OldNumber);
					else
						Tile.m_Aux = 255;
					return Tile;
				};
			}
			if(Brush.m_HasSpeedup)
			{
				const auto &Speedup = static_cast<const CLayerSpeedup &>(Brush);
				return [=, Force = Editor.m_SpeedupForce, MaxSpeed = Editor.m_SpeedupMaxSpeed, Angle = Editor.m_SpeedupAngle,
					       OldForce = Speedup.m_SpeedupForce, OldMaxSpeed = Speedup.m_SpeedupMaxSpeed, OldAngle = Speedup.m_SpeedupAngle](STileValue Tile) {
					const int NewForce = Pick(Tile.m_Aux & 255, Force, OldForce);
					const int NewMaxSpeed = Pick((Tile.m_Aux >> 8) & 255, MaxSpeed, OldMaxSpeed);
					const int NewAngle = Pick(Tile.m_Aux >> 16, Angle, OldAngle);
					Tile.m_Aux = NewForce | (NewMaxSpeed << 8) | (((NewAngle % 360 + 360) % 360) << 16);
					return Tile;
				};
			}
			if(Brush.m_HasSwitch)
			{
				const auto &Switch = static_cast<const CLayerSwitch &>(Brush);
				return [=, Number = Editor.m_SwitchNumber, Delay = Editor.m_SwitchDelay,
					       OldNumber = Switch.m_SwitchNumber, OldDelay = Switch.m_SwitchDelay](STileValue Tile) {
					const int NewNumber = IsSwitchTileNumberUsed(Tile.m_Tile) ? Pick(Tile.m_Aux & 255, Number, OldNumber) : 0;
					const int NewDelay = IsSwitchTileDelayUsed(Tile.m_Tile) ? Pick(Tile.m_Aux >> 8, Delay, OldDelay) : 0;
					Tile.m_Aux = NewNumber | (NewDelay << 8);
					if(!IsSwitchTileFlagsUsed(Tile.m_Tile))
						Tile.m_Flags = 0;
					return Tile;
				};
			}
			if(Brush.m_HasTune)
			{
				const auto &Tune = static_cast<const CLayerTune &>(Brush);
				return [=, Number = Editor.m_TuningNumber, OldNumber = Tune.m_TuningNumber](STileValue Tile) {
					Tile.m_Aux = Pick(Tile.m_Aux, Number, OldNumber);
					return Tile;
				};
			}
			return {};
		}

		bool ValidTile(int Kind, const STileValue &V)
		{
			if(V.m_Tile == TILE_AIR)
				return V.m_Aux == 0;
			switch(Kind)
			{
			case GAME: return IsValidGameTile(V.m_Tile) || V.m_Tile == TILE_THROUGH_CUT;
			case FRONT: return IsValidFrontTile(V.m_Tile) || V.m_Tile == TILE_THROUGH_CUT;
			case TELE: return V.m_Aux <= 255 && IsValidTeleTile(V.m_Tile);
			case SPEEDUP: return (V.m_Aux & 255) != 0 && (V.m_Aux >> 16) < 360 && IsValidSpeedupTile(V.m_Tile);
			case SWITCH: return V.m_Aux <= 65535 && IsValidSwitchTile(V.m_Tile);
			case TUNE: return V.m_Aux <= 255 && IsValidTuneTile(V.m_Tile);
			default: return V.m_Aux == 0;
			}
		}

		std::string LayerJson(int Id, int W, int H, int Kind)
		{
			std::string Result = "{\"id\":" + std::to_string(Id) + ",\"width\":" + std::to_string(W) + ",\"height\":" + std::to_string(H);
			if(Kind != DECORATIVE)
				Result += ",\"kind\":" + std::to_string(Kind);
			return Result + '}';
		}

		bool CheckMap(IStorage *pStorage, const char *pFile, std::string *pStatusText)
		{
			CDataFileReader Reader;
			if(!Reader.Open(pStorage, pFile, IStorage::TYPE_SAVE) || Reader.NumItems() > 4096 || Reader.NumData() > 4096)
				return false;
			int64_t DecodeSize = 0;
			for(int i = 0; i < Reader.NumData(); ++i)
			{
				const int Size = Reader.GetDataSize(i);
				if(Size < 0 || (DecodeSize += Size) > DECODE_LIMIT)
					return false;
			}
			int Start, Count;
			Reader.GetType(MAPITEMTYPE_INFO, &Start, &Count);
			for(int i = Start; i < Start + Count; ++i)
			{
				const int Size = Reader.GetItemSize(i);
				if(Size < static_cast<int>(sizeof(CMapItemInfo)))
					return false;
				const auto *pInfo = static_cast<const CMapItemInfoSettings *>(Reader.GetItem(i));
				if(Size >= static_cast<int>(sizeof(CMapItemInfoSettings)) && pInfo->m_Settings >= 0)
				{
					const auto *pSettings = static_cast<const char *>(Reader.GetData(pInfo->m_Settings));
					const int Length = Reader.GetDataSize(pInfo->m_Settings);
					if(!pSettings || Length <= 0 || Length > 65536 || pSettings[Length - 1] != '\0')
						return false;
				}
			}
			int LayerStart, LayerCount;
			Reader.GetType(MAPITEMTYPE_LAYER, &LayerStart, &LayerCount);
			Reader.GetType(MAPITEMTYPE_GROUP, &Start, &Count);
			int NextLayer = 0;
			for(int i = Start; i < Start + Count; ++i)
			{
				if(Reader.GetItemSize(i) < static_cast<int>(sizeof(CMapItemGroup)))
					return false;
				const auto *pGroup = static_cast<const CMapItemGroup *>(Reader.GetItem(i));
				if(pGroup->m_Version != 3 || pGroup->m_StartLayer != NextLayer || pGroup->m_NumLayers < 0 || pGroup->m_NumLayers > LayerCount - NextLayer)
					return false;
				NextLayer += pGroup->m_NumLayers;
			}
			if(NextLayer != LayerCount)
				return false;
			Reader.GetType(MAPITEMTYPE_ENVELOPE, &Start, &Count);
			int64_t Points = 0;
			for(int i = Start; i < Start + Count; ++i)
			{
				if(Reader.GetItemSize(i) < static_cast<int>(sizeof(CMapItemEnvelope)))
					return false;
				const auto *pEnvelope = static_cast<const CMapItemEnvelope *>(Reader.GetItem(i));
				if(pEnvelope->m_StartPoint < 0 || pEnvelope->m_NumPoints < 0 ||
					(Points += pEnvelope->m_NumPoints) > 131072 || int64_t(pEnvelope->m_StartPoint) + pEnvelope->m_NumPoints > 131072)
					return false;
			}
			Reader.GetType(MAPITEMTYPE_IMAGE, &Start, &Count);
			if(Count > 64)
				return false;
			int64_t ImageBytes = 0;
			for(int i = Start; i < Start + Count; ++i)
			{
				const int Size = Reader.GetItemSize(i);
				if(Size < static_cast<int>(sizeof(CMapItemImage_v1)))
					return false;
				const auto *pImage = static_cast<const CMapItemImage_v1 *>(Reader.GetItem(i));
				const int NameSize = Reader.GetDataSize(pImage->m_ImageName);
				if(NameSize <= 1 || NameSize > 128)
					return false;
				const char *pName = Reader.GetDataString(pImage->m_ImageName);
				if(!pName || str_find(pName, "/") || str_find(pName, "\\") || str_find(pName, ":"))
					return false;
				if(pImage->m_External || pImage->m_Version != 1)
				{
					if(pStatusText)
						*pStatusText = Localize("Embed external images before starting a room.");
					return false;
				}
				if(pImage->m_Width <= 0 || pImage->m_Width > 4096 || pImage->m_Height <= 0 || pImage->m_Height > 4096 ||
					(ImageBytes += int64_t(pImage->m_Width) * pImage->m_Height * 4) > DECODE_LIMIT)
					return false;
			}
			Reader.GetType(MAPITEMTYPE_SOUND, &Start, &Count);
			for(int i = Start; i < Start + Count; ++i)
			{
				if(Reader.GetItemSize(i) < static_cast<int>(sizeof(CMapItemSound)))
					return false;
				const auto *pSound = static_cast<const CMapItemSound *>(Reader.GetItem(i));
				if(pSound->m_External)
				{
					if(pStatusText)
						*pStatusText = Localize("Embed external sounds before starting a room.");
					return false;
				}
			}
			int64_t Cells = 0;
			for(int i = LayerStart; i < LayerStart + LayerCount; ++i)
			{
				const int Size = Reader.GetItemSize(i);
				if(Size < static_cast<int>(sizeof(CMapItemLayer)))
					return false;
				const auto *pLayer = static_cast<const CMapItemLayer *>(Reader.GetItem(i));
				if((pLayer->m_Type == LAYERTYPE_QUADS && Size < static_cast<int>(sizeof(CMapItemLayerQuads))) ||
					((pLayer->m_Type == LAYERTYPE_SOUNDS || pLayer->m_Type == LAYERTYPE_SOUNDS_DEPRECATED) && Size < static_cast<int>(sizeof(CMapItemLayerSounds))))
					return false;
				if(pLayer->m_Type != LAYERTYPE_TILES)
					continue;
				if(Size < static_cast<int>(sizeof(CMapItemLayerTilemap)))
					return false;
				const auto *pTiles = static_cast<const CMapItemLayerTilemap *>(Reader.GetItem(i));
				if(pTiles->m_Width <= 0 || pTiles->m_Width > MAX_SIDE || pTiles->m_Height <= 0 || pTiles->m_Height > MAX_SIDE ||
					(Cells += int64_t(pTiles->m_Width) * pTiles->m_Height) > MAX_MAP_CELLS)
					return false;
			}
			return true;
		}
	}

	class CStructuralUpload : public IJob
	{
		IStorage &m_Storage;
		std::string m_Path, m_Manifest, m_BasisMeta;
		std::shared_ptr<const std::string> m_pBasis;
		bool m_AllowDelta;

		void Run() override
		{
			std::string Map;
			if(!ReadMap(m_Storage, m_Path, Map))
				return;
			m_Unchanged = m_pBasis && Map == *m_pBasis && m_BasisMeta == m_Manifest;
			if(m_Unchanged)
				return;
			m_Hash = Hash(Map);
			std::string Full = RequestBody(m_Manifest, Map);
			if(m_AllowDelta && m_pBasis)
				m_Body = EncodeMapDelta(*m_pBasis, Full);
			m_Delta = !m_Body.empty();
			if(!m_Delta)
				m_Body = std::move(Full);
		}

	public:
		std::string m_Body, m_Hash;
		bool m_Delta = false;
		bool m_Unchanged = false;

		CStructuralUpload(IStorage &Storage, std::string Path, std::string Manifest, std::string BasisMeta, std::shared_ptr<const std::string> pBasis, bool AllowDelta) :
			m_Storage(Storage),
			m_Path(std::move(Path)),
			m_Manifest(std::move(Manifest)),
			m_BasisMeta(std::move(BasisMeta)),
			m_pBasis(std::move(pBasis)),
			m_AllowDelta(AllowDelta)
		{
		}

		~CStructuralUpload() override
		{
			if(!m_Path.empty())
				m_Storage.RemoveFile(m_Path.c_str(), IStorage::TYPE_SAVE);
		}

		std::string PreserveDraft()
		{
			if(State() != STATE_DONE || m_Path.empty())
				return {};
			const std::string Draft = std::string(MAP_FOLDER) + "/conflict-" + Token().substr(0, 16) + ".map";
			if(m_Storage.FileExists(Draft.c_str(), IStorage::TYPE_SAVE) ||
				!m_Storage.RenameFile(m_Path.c_str(), Draft.c_str(), IStorage::TYPE_SAVE))
				return {};
			m_Path.clear();
			return Draft;
		}
	};

	class CCheckpointPreparation : public IJob
	{
		IStorage &m_Storage;
		std::shared_ptr<IHttpRequest> m_pRequest;
		std::shared_ptr<const std::string> m_pBasis;
		std::string m_Digest;
		bool m_LoadMap;

		void Run() override
		{
			unsigned char *pData;
			size_t Size;
			m_pRequest->Result(&pData, &Size);
			std::string_view Body{reinterpret_cast<const char *>(pData), Size};
			if(Body.starts_with("MMD1"))
			{
				if(!m_pBasis)
					return;
				m_Reconstructed = DecodeMapDelta(*m_pBasis, Body);
				Body = m_Reconstructed;
			}
			if(Body.size() < 4)
				return;
			size_t MetaSize = 0;
			for(int i = 0; i < 4; ++i)
				MetaSize = (MetaSize << 8) | static_cast<unsigned char>(Body[i]);
			if(MetaSize == 0 || MetaSize > MANIFEST_LIMIT || MetaSize > Body.size() - 4)
				return;
			m_Manifest = Body.substr(4, MetaSize);
			m_Bytes = Body.substr(4 + MetaSize);
			if(State() == STATE_ABORTED || m_Bytes.empty() || m_Bytes.size() > MAP_LIMIT || Hash(m_Bytes) != m_Digest)
				return;
			if(m_LoadMap)
			{
				auto File = m_Storage.OpenFile(m_Path.c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE);
				if(!File)
					return;
				const bool Wrote = io_write(File, m_Bytes.data(), m_Bytes.size()) == m_Bytes.size();
				const bool Closed = io_close(File) == 0;
				if(!Wrote || !Closed || !CheckMap(&m_Storage, m_Path.c_str(), nullptr))
					return;
				auto pMap = CreateMap();
				if(!pMap->Load(&m_Storage, m_Path.c_str(), IStorage::TYPE_SAVE))
					return;
				int Start, Count;
				pMap->GetType(MAPITEMTYPE_IMAGE, &Start, &Count);
				for(int i = Start; i < Start + Count; ++i)
				{
					const auto *pImage = static_cast<const CMapItemImage_v1 *>(pMap->GetItem(i));
					const int Index = pImage->m_ImageData;
					const int Expected = pImage->m_Width * pImage->m_Height * 4;
					if(State() == STATE_ABORTED || pMap->GetDataSize(Index) != Expected || !pMap->GetData(Index))
						return;
				}
				m_pMap = std::move(pMap);
			}
			m_Ready = true;
		}

	public:
		std::string m_Reconstructed, m_Path;
		std::string_view m_Manifest, m_Bytes;
		std::unique_ptr<IMap> m_pMap;
		bool m_Ready = false;

		CCheckpointPreparation(IStorage &Storage, std::shared_ptr<IHttpRequest> pRequest, std::shared_ptr<const std::string> pBasis, std::string Digest, bool LoadMap) :
			m_Storage(Storage),
			m_pRequest(std::move(pRequest)),
			m_pBasis(std::move(pBasis)),
			m_Digest(std::move(Digest)),
			m_LoadMap(LoadMap),
			m_Path(LoadMap ? std::string(MAP_FOLDER) + "/.load-" + Token() + ".map" : std::string())
		{
			Abortable(true);
		}

		~CCheckpointPreparation() override
		{
			m_pMap.reset();
			if(!m_Path.empty())
				m_Storage.RemoveFile(m_Path.c_str(), IStorage::TYPE_SAVE);
		}
	};

	namespace
	{
		std::string LayersManifest(std::string_view Meta)
		{
			const auto Offset = Meta.find(",\"objects\":");
			if(Offset == std::string_view::npos)
				return std::string(Meta);
			return std::string(Meta.substr(0, Offset)) + '}';
		}
	}

	bool CPanel::IsSynthetic(const CLayer &Object) const
	{
		return std::any_of(m_vLayers.begin(), m_vLayers.end(), [&](const SNativeLayer &Layer) {
			return Layer.m_pTiles == &Object && Layer.m_Added && Layer.m_Nonempty == 0;
		});
	}

	std::string_view CPanel::ObjectId(const CMapObject &Object) const
	{
		const auto Found = m_ObjectIds.find(&Object);
		if(Found == m_ObjectIds.end() || Found->second.first.expired())
			return {};
		return Found->second.second;
	}

	std::string CPanel::RememberObject(const std::shared_ptr<const CMapObject> &pObject)
	{
		const auto Existing = ObjectId(*pObject);
		if(!Existing.empty())
			return std::string(Existing);
		std::string Id = Token();
		m_ObjectIds[pObject.get()] = {pObject, Id};
		return Id;
	}

	void CPanel::InitializeObjectIds(std::string_view Digest)
	{
		m_ObjectIds.clear();
		m_ExtendedObjectIds = false;
		for(size_t g = 0; g < m_pMap->m_vpGroups.size(); ++g)
		{
			const auto &pGroup = m_pMap->m_vpGroups[g];
			const auto Group = Hash(std::string(Digest) + "/group/" + std::to_string(g)).substr(0, 32);
			m_ObjectIds[pGroup.get()] = {pGroup, Group};
			for(size_t l = 0; l < pGroup->m_vpLayers.size(); ++l)
			{
				const auto &pLayer = pGroup->m_vpLayers[l];
				const auto Id = IsSynthetic(*pLayer) ? Hash(Group + "/physics/" + std::to_string(LayerKind(static_cast<const CLayerTiles &>(*pLayer)))).substr(0, 32) :
								       Hash(Group + "/layer/" + std::to_string(l)).substr(0, 32);
				m_ObjectIds[pLayer.get()] = {pLayer, Id};
			}
		}
	}

	std::string CPanel::AppendObjects(std::string Manifest, const CEditorMap &Map)
	{
		std::erase_if(m_ObjectIds, [](const auto &Entry) { return Entry.second.first.expired(); });
		Manifest.pop_back();
		Manifest += ",\"objects\":[";
		bool FirstGroup = true;
		for(const auto &pGroup : Map.m_vpGroups)
		{
			if(!FirstGroup)
				Manifest += ',';
			FirstGroup = false;
			Manifest += "{\"group\":\"" + RememberObject(pGroup) + "\",\"layers\":[";
			bool FirstLayer = true;
			for(const auto &pLayer : pGroup->m_vpLayers)
			{
				if(IsSynthetic(*pLayer))
					continue;
				if(!FirstLayer)
					Manifest += ',';
				FirstLayer = false;
				Manifest += '\"' + RememberObject(pLayer) + '\"';
			}
			Manifest += "]}";
		}
		Manifest += "]}";
		return Manifest;
	}

	bool CPanel::ReadObjectIds(std::string_view Meta, std::string_view Digest)
	{
		if(Digest.empty())
			return Meta.size() <= LEGACY_MANIFEST_LIMIT && Meta.find(",\"objects\":") == std::string_view::npos;
		if(!CRoom::IsToken(std::string(Digest), 64) || Hash(Meta) != Digest)
			return false;
		json_settings Settings{};
		Settings.max_memory = 8 * 1024 * 1024;
		CJson pMeta(json_parse_ex(&Settings, Meta.data(), Meta.size(), nullptr), &json_value_free);
		if(!pMeta)
			return false;
		const auto &Groups = (*pMeta)["objects"];
		if(Groups.type != json_array || Groups.u.array.length != m_pMap->m_vpGroups.size())
			return false;
		decltype(m_ObjectIds) Objects;
		std::unordered_set<std::string> Used;
		const auto ReadId = [&](const json_value &Value, std::string &Id) {
			if(Value.type != json_string || Value.u.string.length != 32)
				return false;
			Id.assign(Value.u.string.ptr, Value.u.string.length);
			return CRoom::IsToken(Id, 32) && Id.find_first_not_of('0') != std::string::npos && Used.insert(Id).second;
		};
		for(size_t g = 0; g < m_pMap->m_vpGroups.size(); ++g)
		{
			const auto &pGroup = m_pMap->m_vpGroups[g];
			const auto &Group = *Groups.u.array.values[g];
			const auto &Layers = Group["layers"];
			std::string GroupId;
			if(!ReadId(Group["group"], GroupId) || Layers.type != json_array)
				return false;
			Objects.emplace(pGroup.get(), std::make_pair(pGroup, GroupId));
			unsigned Index = 0;
			for(const auto &pLayer : pGroup->m_vpLayers)
			{
				std::string Id;
				if(IsSynthetic(*pLayer))
				{
					const int Kind = LayerKind(static_cast<const CLayerTiles &>(*pLayer));
					Id = Hash(GroupId + "/physics/" + std::to_string(Kind)).substr(0, 32);
					if(!Used.insert(Id).second)
						return false;
				}
				else
				{
					if(Index >= Layers.u.array.length || !ReadId(*Layers.u.array.values[Index++], Id))
						return false;
				}
				Objects.emplace(pLayer.get(), std::make_pair(pLayer, std::move(Id)));
			}
			if(Index != Layers.u.array.length)
				return false;
		}
		if(m_StructuralAccepted)
		{
			for(const auto &[pObject, Identity] : m_ObjectIds)
				if(!Identity.first.expired() && !Used.contains(Identity.second))
					Objects.try_emplace(pObject, Identity);
		}
		m_ObjectIds = std::move(Objects);
		m_ExtendedObjectIds = true;
		return true;
	}

	CPanel::CPanel() = default;
	CPanel::~CPanel()
	{
		Disconnect("");
	}

	std::shared_ptr<IHttpRequest> CPanel::Request(CEditor &Editor, const std::string &Path, const char *pJson, int Limit, std::string_view Binary)
	{
		auto *pHttp = Editor.Kernel()->RequestInterface<IHttp>();
		if(!pHttp)
			return nullptr;
		const bool IsPing = Path == SERVER_PING_PATH;
		const std::string Url = std::string(SERVER_ORIGIN) + (IsPing ? "" : "/v2/native-rooms") + Path +
					(IsPing ? "" : Path.find('?') == std::string::npos ? "?history=2" :
											     "&history=2");
		std::shared_ptr<IHttpRequest> pRequest = !Binary.empty() ? HttpPost(Url.c_str(), reinterpret_cast<const unsigned char *>(Binary.data()), Binary.size()) :
							 pJson           ? HttpPostJson(Url.c_str(), pJson) :
									   HttpGet(Url.c_str());
		pRequest->FollowRedirects(false);
		pRequest->DirectConnection(true);
		pRequest->FailOnErrorStatus(false);
		pRequest->LogProgress(HTTPLOG::NONE);
		pRequest->Timeout({1000, IsPing ? 3000 : (!Binary.empty() || Limit >= MAP_LIMIT) ? 40000 :
												   7000,
			0, 0});
		pRequest->MaxResponseSize(Limit);
		if(IsPing)
			pRequest->Header("Cache-Control: no-cache");
		else
			pRequest->HeaderString("Authorization", ("Bearer " + m_Secret).c_str());
		pHttp->Run(pRequest);
		return pRequest;
	}

	std::string CPanel::Path(const char *pSuffix) const
	{
		return "/" + m_RoomCode + "/" + pSuffix;
	}

	void CPanel::Connect(CEditor &Editor, EConnect Action)
	{
		if(m_pConnect || m_pMapRequest || !m_StageFile.empty())
			return;
		if((Action == EConnect::JOIN && m_JoinCode.empty()) || (Action == EConnect::RESUME && !CRoom::IsToken(m_RoomCode, 32)))
		{
			m_Status = Localize("Enter a valid room code.");
			return;
		}
		if(m_Secret.empty())
		{
			m_Secret = Token();
			m_Member = Hash(m_Secret);
		}
		m_ConfirmForget = false;
		if(Action != EConnect::RESUME)
			m_Creator = Action == EConnect::CREATE;
		m_Connect = Action;
		if(Action == EConnect::CREATE)
		{
			int64_t ImageBytes = 0;
			for(const auto &pImage : Editor.Map()->m_vpImages)
			{
				if(!pImage->m_pData || pImage->m_Format != CImageInfo::FORMAT_RGBA ||
					pImage->m_Width == 0 || pImage->m_Width > 4096 || pImage->m_Height == 0 || pImage->m_Height > 4096)
				{
					m_Status = Localize("Replace missing or unsupported images before starting a room.");
					return;
				}
				ImageBytes += int64_t(pImage->m_Width) * pImage->m_Height * 4;
				if(ImageBytes > DECODE_LIMIT)
				{
					m_Status = Localize("The room map is too large.");
					return;
				}
			}
			Editor.Storage()->CreateFolder(MAP_FOLDER, IStorage::TYPE_SAVE);
			m_StageFile = std::string(MAP_FOLDER) + "/.seed-" + Token() + ".map";
			if(!Editor.Map()->Save(m_StageFile.c_str(), [&](const char *pError) { m_Status = pError; }, CEditorMap::EImageSaveMode::EMBED))
				m_StageFile.clear();
			else
				m_Status = Localize("Preparing a copy of this map…");
			return;
		}
		const std::string Target = Action == EConnect::JOIN ? "/" + m_JoinCode + "/join" : Path("resume?after=") + std::to_string(m_Revision);
		m_pConnect = Request(Editor, Target, "{}", 32 * 1024);
		m_Status = m_pConnect ? Localize("Connecting…") : Localize("HTTP is unavailable.");
	}

	void CPanel::Disconnect(const char *pReason)
	{
		for(auto *pSlot : {&m_pConnect, &m_pMapRequest, &m_pPoll, &m_pSubmit, &m_pCheckpoint, &m_pStructuralPost, &m_pPresencePoll, &m_pPresencePost, &m_pPing})
		{
			if(*pSlot)
				(*pSlot)->Abort();
			pSlot->reset();
		}
		m_CheckpointEvent.reset();
		if(m_pCheckpointPreparation)
			m_pCheckpointPreparation->Abort();
		m_pCheckpointPreparation.reset();
		m_PollRetries = m_CheckpointRetries = m_OpRetries = 0;
		m_NextPollRetry = m_NextCheckpointRetry = m_NextOpRetry = 0;
		m_StructuralAccepted = false;
		m_StructuralRebasing = false;
		m_vPeers.clear();
		m_LocalCursor.reset();
		m_SentCursor.reset();
		m_PresenceVersion = m_PingMs = m_LastActivity = -1;
		m_VisualVersion = -1;
		m_VisualMask = m_VisualValue = 0;
		m_VisualPendingMask = m_VisualPendingValue = m_VisualPostedMask = m_VisualPostedValue = 0;
		m_NextPresence = m_NextPresencePost = m_NextPresencePoll = m_NextPing = m_LastPresence = 0;
		m_Online = false;
		m_Accepted = false;
		m_ConfirmForget = false;
		m_Status = pReason;
	}

	void CPanel::Pause(CEditor &Editor, bool Notify)
	{
		if(!m_Open && !m_pConnect && !m_pMapRequest && m_StageFile.empty() && !m_pPresencePoll && !m_pPresencePost)
			return;
		if(!m_StageFile.empty())
			m_Connect = EConnect::CANCELLED;
		if(m_Open)
			ResetSoundPreview(Editor, m_pMap.get());
		if(m_Online && Notify)
			PostPresence(Editor, ACTIVITY_DISCONNECTED, std::nullopt);
		Editor.Ui()->ClosePopupMenu(&m_Menu);
		m_CodeInput.Deactivate();
		if(Editor.m_pContainerPanned == Editor.MapView())
			Editor.m_pContainerPanned = nullptr;
		if(Editor.Ui()->CheckActiveItem(Editor.MapView()))
			Editor.Ui()->SetActiveItem(nullptr);
		if(m_pMap)
			m_pMap->m_MapViewState.m_ActiveOp = CMapView::EActiveOp::NONE;
		if(m_Rendering)
			Editor.m_ShowPicker = Editor.m_ShowPickerToggle = false;
		else
			m_Picker = m_PickerToggle = false;
		FlushStroke();
		Disconnect(Localize("Room paused. Reconnect to continue."));
		Editor.Ui()->ClosePopupMenus();
		if(Editor.m_Dialog != DIALOG_NONE && m_Open)
			Editor.OnDialogClose();
		m_Open = false;
	}

	void CPanel::Forget()
	{
		Disconnect("");
		m_RoomCode.clear();
		m_JoinCode.clear();
		m_InviteCode.clear();
		m_Secret.clear();
		m_ActivitySerial = 0;
		m_Member.clear();
		m_MapHash.clear();
		m_Manifest.clear();
		m_pStructuralBasis.reset();
		m_pConflictingUpload.reset();
		m_RecoveryDraft.clear();
		m_StructuralBasisMeta.clear();
		m_ObjectIds.clear();
		m_ExtendedObjectIds = false;
		m_StructuralBasisRevision = 0;
		m_StructuralBasisSequence = 1;
		m_RoomMode = MODE_LAYERS;
		m_StructuralDirty = false;
		m_StructuralAccepted = false;
		m_ReplacingMap = false;
		m_StructuralRebasing = false;
		m_StructuralRebaseCount = 0;
		m_CodeInput.Clear();
		m_vLayers.clear();
		m_aSavedBrushes = {};
		m_pBrush.reset();
		m_pMap.reset();
		m_Preview.clear();
		m_vUndo.clear();
		m_vRedo.clear();
		m_History2 = false;
		m_ActiveGesture = m_LastGesture = 0;
		m_GameId = m_FrontId = 0;
		m_Pending.clear();
		m_Stroke = {};
		ClearBrushWork();
		m_Revision = m_Catchup = 0;
		m_RoomExtraEditor = CEditor::EXTRAEDITOR_NONE;
		m_NextSequence = 1;
	}

	bool CPanel::LoadSeed(CEditor &Editor, std::string_view Data, IMap *pPrepared)
	{
		IStorage &Storage = *Editor.Storage();
		if(Data.empty() || Data.size() > MAP_LIMIT)
			return false;
		const bool Host = m_Connect == EConnect::CREATE;
		const std::string Digest = Hash(Data);
		if(!Host && m_MapHash != Digest)
			return false;
		m_Status = Localize("This map cannot be opened in a room.");
		auto pMap = std::make_unique<CEditorMap>(&Editor);
		bool Warning = false;
		const auto OnWarning = [&](const char *pError) {
			m_Status = pError;
			Warning = true;
		};
		bool Loaded = false;
		if(pPrepared)
			Loaded = pMap->LoadPrepared(*pPrepared, OnWarning);
		else
		{
			Storage.CreateFolder(MAP_FOLDER, IStorage::TYPE_SAVE);
			const std::string Path = std::string(MAP_FOLDER) + "/.load-" + Token() + ".map";
			auto File = Storage.OpenFile(Path.c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE);
			if(!File)
				return false;
			const bool Wrote = io_write(File, Data.data(), Data.size()) == Data.size();
			const bool Closed = io_close(File) == 0;
			Loaded = Wrote && Closed && CheckMap(&Storage, Path.c_str(), &m_Status) &&
				 pMap->Load(Path.c_str(), IStorage::TYPE_SAVE, OnWarning);
			Storage.RemoveFile(Path.c_str(), IStorage::TYPE_SAVE);
		}
		if(!Loaded || Warning || !pMap->m_pGameLayer || !pMap->m_pGameGroup)
			return false;

		const int GameW = pMap->m_pGameLayer->m_Width;
		const int GameH = pMap->m_pGameLayer->m_Height;
		std::vector<SNativeLayer> vLayers;
		std::array<bool, 7> aPresent{};
		std::string Manifest = "{\"layers\":[";
		int64_t Cells = 0;
		int GameId = 0, FrontId = 0;
		const auto Add = [&](int g, int l, CLayerTiles *pTiles, bool Added) {
			const int Kind = LayerKind(*pTiles);
			if(vLayers.size() >= MAX_LAYERS || (Kind != DECORATIVE && aPresent[Kind]))
				return false;
			aPresent[Kind] = true;
			if(!vLayers.empty())
				Manifest += ',';
			vLayers.push_back({g, l, Kind, Added, 0, pTiles});
			const int Id = vLayers.size();
			if(Kind == GAME)
				GameId = Id;
			else if(Kind == FRONT)
				FrontId = Id;
			Manifest += LayerJson(Id, pTiles->m_Width, pTiles->m_Height, Kind);
			return true;
		};
		int GameGroup = 0;
		for(size_t g = 0; g < pMap->m_vpGroups.size(); ++g)
		{
			const auto &Group = *pMap->m_vpGroups[g];
			if(&Group == pMap->m_pGameGroup.get())
				GameGroup = g;
			for(size_t l = 0; l < Group.m_vpLayers.size(); ++l)
			{
				auto *pLayer = Group.m_vpLayers[l].get();
				if(pLayer->m_Type != LAYERTYPE_TILES)
					continue;
				auto *pTiles = static_cast<CLayerTiles *>(pLayer);
				Cells += int64_t(pTiles->m_Width) * pTiles->m_Height;
				const int Kind = LayerKind(*pTiles);
				if(Kind == DECORATIVE && (pTiles->m_Image < 0 || pTiles->m_AutoAutomapper))
					continue;
				if(Kind != DECORATIVE && (pTiles->m_Width != GameW || pTiles->m_Height != GameH))
					return false;
				if(!Add(g, l, pTiles, false))
					return false;
			}
		}
		const auto AddMissing = [&](int Kind, auto Create) {
			if(aPresent[Kind])
				return true;
			Cells += int64_t(GameW) * GameH;
			if(Cells > MAX_MAP_CELLS)
				return false;
			const auto Layer = Create();
			Layer->m_Visible = false;
			const int Idx = pMap->m_pGameGroup->m_vpLayers.size();
			pMap->m_pGameGroup->AddLayer(Layer);
			return Add(GameGroup, Idx, Layer.get(), true);
		};
		if(!GameId ||
			!AddMissing(FRONT, [&] { auto P = std::make_shared<CLayerFront>(pMap.get(), GameW, GameH); pMap->MakeFrontLayer(P); return P; }) ||
			!AddMissing(TELE, [&] { auto P = std::make_shared<CLayerTele>(pMap.get(), GameW, GameH); pMap->MakeTeleLayer(P); return P; }) ||
			!AddMissing(SPEEDUP, [&] { auto P = std::make_shared<CLayerSpeedup>(pMap.get(), GameW, GameH); pMap->MakeSpeedupLayer(P); return P; }) ||
			!AddMissing(SWITCH, [&] { auto P = std::make_shared<CLayerSwitch>(pMap.get(), GameW, GameH); pMap->MakeSwitchLayer(P); return P; }) ||
			!AddMissing(TUNE, [&] { auto P = std::make_shared<CLayerTune>(pMap.get(), GameW, GameH); pMap->MakeTuneLayer(P); return P; }))
			return false;
		Manifest += "]}";

		if(!Host && Manifest != m_Manifest)
		{
			m_Status = Localize("The decoded map does not match the room.");
			return false;
		}

		m_vLayers = std::move(vLayers);
		m_GameId = GameId;
		m_FrontId = FrontId;
		m_pMap = std::move(pMap);
		m_pBrush = std::make_shared<CLayerGroup>(m_pMap.get());
		const auto FirstDecor = std::find_if(m_vLayers.begin(), m_vLayers.end(), [](const SNativeLayer &L) { return L.m_Kind == DECORATIVE; });
		m_pMap->m_aFilename[0] = '\0';
		str_copy(m_pMap->m_aDisplayName, Host ? Editor.Map()->m_aDisplayName : Localize("Room"));
		str_copy(m_pMap->m_aAutosaveName, "multimapping");
		const auto &Initial = FirstDecor == m_vLayers.end() ? m_vLayers[m_GameId - 1] : *FirstDecor;
		m_pMap->SelectLayer(Initial.m_Layer, Initial.m_Group);
		if(Host)
		{
			const auto &Source = Editor.Map()->m_MapViewState;
			auto &Target = m_pMap->m_MapViewState;
			Target.m_Zoom.SetValueInstant(Source.m_Zoom.GetValue());
			Target.m_WorldZoom = Source.m_WorldZoom;
			Target.m_WorldOffset = Source.m_WorldOffset;
			Target.m_EditorOffset = Source.m_EditorOffset;
		}
		else
		{
			m_pMap->m_MapViewState.m_Zoom.SetValueInstant(170.0f);
			m_pMap->m_MapViewState.m_WorldOffset = vec2(GameW * 16.0f, GameH * 16.0f);
		}
		m_MapHash = Digest;
		m_Manifest = std::move(Manifest);
		m_StructuralBasisMeta = m_Manifest;
		InitializeObjectIds(Digest);
		m_pStructuralBasis = std::make_shared<const std::string>(Data);
		m_StructuralBasisRevision = 0;
		return true;
	}

	bool CPanel::ReadRoom(const json_value &Json)
	{
		const auto &Room = Json["room"];
		const auto &Digest = Json["hash"];
		const auto &Layers = Json["layers"];
		int Revision;
		if(Room.type != json_string || Room.u.string.length != 32 || Digest.type != json_string || Digest.u.string.length != 64 ||
			!ReadInteger(Json["rev"], 0, MAX_REVISION, Revision) ||
			Layers.type != json_array || Layers.u.array.length < 1 || Layers.u.array.length > MAX_LAYERS)
			return false;
		const std::string Code(Room.u.string.ptr, Room.u.string.length);
		const std::string MapHash(Digest.u.string.ptr, Digest.u.string.length);
		if(!CRoom::IsToken(Code, 32) || !CRoom::IsToken(MapHash, 64))
			return false;
		std::string Manifest = "{\"layers\":[";
		for(unsigned i = 0; i < Layers.u.array.length; ++i)
		{
			const auto &Layer = *Layers.u.array.values[i];
			int Id, Width, Height, Kind = 0;
			if(!ReadInteger(Layer["id"], i + 1, i + 1, Id) ||
				!ReadInteger(Layer["width"], 1, MAX_SIDE, Width) || !ReadInteger(Layer["height"], 1, MAX_SIDE, Height))
				return false;
			if(i)
				Manifest += ',';
			if(Layer["kind"].type != json_none && !ReadInteger(Layer["kind"], DECORATIVE, TUNE, Kind))
				return false;
			Manifest += LayerJson(Id, Width, Height, Kind);
		}
		Manifest += "]}";
		if(m_Connect == EConnect::CREATE && (m_MapHash != MapHash || m_Manifest != Manifest || Revision != 0))
			return false;
		if((m_Connect == EConnect::RESUME && Code != m_RoomCode) ||
			(m_Connect == EConnect::JOIN && m_JoinCode.size() == 32 && Code != m_JoinCode))
			return false;
		if(m_Connect == EConnect::RESUME && (m_MapHash != MapHash || m_Manifest != Manifest || Revision < m_Revision))
			return false;
		const auto &Invite = Json["invite"];
		std::string DisplayCode = Code;
		if(Invite.type != json_none)
		{
			if(Invite.type != json_string || Invite.u.string.length != 6)
				return false;
			DisplayCode = NormalizeJoinCode({Invite.u.string.ptr, Invite.u.string.length});
			if(DisplayCode.empty())
				return false;
		}
		if(m_Connect == EConnect::JOIN && m_JoinCode.size() == 6 && m_JoinCode != DisplayCode)
			return false;
		int History = 0;
		if((Json["history"].type != json_none && !ReadInteger(Json["history"], 2, 2, History)) ||
			(m_Connect == EConnect::RESUME && (History == 2) != m_History2))
			return false;
		m_History2 = History == 2;
		m_RoomCode = Code;
		m_InviteCode = std::move(DisplayCode);
		m_MapHash = MapHash;
		m_Manifest = std::move(Manifest);
		m_Catchup = Revision;
		m_JoinCheckpoint = 0;
		m_JoinCheckpointHash.clear();
		m_JoinObjectsHash.clear();
		if(m_Connect == EConnect::JOIN && Json["checkpoint"].type != json_none)
		{
			const auto &CheckpointHash = Json["checkpoint_hash"];
			if(!ReadInteger(Json["checkpoint"], 1, Revision, m_JoinCheckpoint) ||
				CheckpointHash.type != json_string || CheckpointHash.u.string.length != 64)
				return false;
			m_JoinCheckpointHash.assign(CheckpointHash.u.string.ptr, CheckpointHash.u.string.length);
			if(!CRoom::IsToken(m_JoinCheckpointHash, 64))
				return false;
			const auto &ObjectsHash = Json["checkpoint_objects_hash"];
			if(ObjectsHash.type != json_none)
			{
				if(ObjectsHash.type != json_string || ObjectsHash.u.string.length != 64)
					return false;
				m_JoinObjectsHash.assign(ObjectsHash.u.string.ptr, ObjectsHash.u.string.length);
				if(!m_History2 || !CRoom::IsToken(m_JoinObjectsHash, 64))
					return false;
			}
		}
		return true;
	}

	void CPanel::ClearPreview()
	{
		for(const auto &[Key, Tile] : m_Preview)
		{
			const auto &[Id, X, Y] = Key;
			auto &Layer = m_vLayers[Id - 1];
			WriteTile(*Layer.m_pTiles, X, Y, Tile);
			if(Layer.m_Added)
				Layer.m_pTiles->m_Visible = Layer.m_Nonempty > 0;
		}
		m_Preview.clear();
	}

	void CPanel::PreviewEdit(const SPatchCell &Cell)
	{
		auto &L = *m_vLayers[Cell.m_Layer - 1].m_pTiles;
		m_Preview.try_emplace({Cell.m_Layer, Cell.m_X, Cell.m_Y}, ReadTile(L, Cell.m_X, Cell.m_Y));
		WriteTile(L, Cell.m_X, Cell.m_Y, Cell.m_Value);
		if(Cell.m_Value.m_Tile != TILE_AIR && m_vLayers[Cell.m_Layer - 1].m_Added)
			L.m_Visible = true;
	}

	void CPanel::RestorePreview()
	{
		for(const auto &Op : m_Pending)
			for(const auto &Cell : Op.m_vPatch)
				PreviewEdit(Cell);
		for(const auto &Cell : m_Stroke.m_vPatch)
			PreviewEdit(Cell);
	}

	bool CPanel::NativeHistoryEditable() const
	{
		return !m_Rendering || (m_Revision == m_NativeHistoryRevision && !m_StructuralDirty && CanEditStructure());
	}

	bool CPanel::CanChangeNativeHistory(CEditor &Editor, bool Redo, bool Active) const
	{
		if(!NativeHistoryEditable())
			return false;
		const auto &History = Active ? Editor.ActiveHistory() : Editor.Map()->m_EditorHistory;
		return Redo ? History.CanRedo() : History.CanUndo();
	}

	void CPanel::ChangeNativeHistory(CEditor &Editor, bool Redo, bool Active)
	{
		if(!CanChangeNativeHistory(Editor, Redo, Active))
			return;
		auto &History = Active ? Editor.ActiveHistory() : Editor.Map()->m_EditorHistory;
		if(Redo ? History.Redo() : History.Undo())
			Editor.Map()->OnModify();
	}

	void CPanel::MoveHistory(bool Redo)
	{
		if(!m_Online || m_StructuralDirty || m_CheckpointEvent || m_Revision < m_Catchup || HasQueuedTileWork() ||
			(Redo && !m_History2))
			return;
		const auto &Stack = Redo ? m_vRedo : m_vUndo;
		if(Stack.empty())
			return;
		SOperation Op;
		Op.m_Kind = Redo ? "native_redo" : "native_undo";
		Op.m_Id = 1;
		Op.m_Version = Stack.back().m_Revision;
		Op.m_Gesture = Stack.back().m_Gesture;
		m_Pending.push_back(std::move(Op));
	}

	void CPanel::ConfirmHistory(const SRecord &Record)
	{
		const auto &Op = Record.m_Operation;
		if(Op.m_Kind == "native_patch")
		{
			if(Op.m_Gesture && !m_vUndo.empty() && m_vUndo.back().m_Gesture == Op.m_Gesture)
				m_vUndo.back().m_Revision = Record.m_Revision;
			else
				m_vUndo.push_back({Record.m_Revision, Op.m_Gesture});
			m_vRedo.clear();
			return;
		}
		const bool Redo = Op.m_Kind == "native_redo";
		auto &Stack = Redo ? m_vRedo : m_vUndo;
		std::erase_if(Stack, [&](const SHistoryStep &Step) { return Step.m_Revision == Op.m_Version; });
		if(m_History2)
			(Redo ? m_vUndo : m_vRedo).push_back({Record.m_Revision, Op.m_Gesture});
	}

	bool CPanel::CanRebaseStructure(const json_value &Events) const
	{
		if(Events.type != json_array || Events.u.array.length > 16 || HasQueuedTileWork())
			return false;
		std::array<bool, MAX_LAYERS> aPresent{};
		for(const auto &pGroup : m_pMap->m_vpGroups)
			for(const auto &pLayer : pGroup->m_vpLayers)
			{
				if(pLayer->m_Type != LAYERTYPE_TILES)
					continue;
				const auto It = std::find_if(m_vLayers.begin(), m_vLayers.end(), [&](const SNativeLayer &Layer) {
					return Layer.m_pTiles == pLayer.get() && Layer.m_Kind == LayerKind(static_cast<const CLayerTiles &>(*pLayer));
				});
				if(It != m_vLayers.end())
					aPresent[It - m_vLayers.begin()] = true;
			}
		std::map<std::tuple<int, int, int>, STileValue> Preview;
		for(const auto *pEvent : Events.u.array)
		{
			SRecord Record{};
			if(!CRoom::ReadRecord(*pEvent, Record) ||
				(Record.m_Operation.m_Kind != "native_patch" && Record.m_Operation.m_Kind != "native_undo" &&
					Record.m_Operation.m_Kind != "native_redo"))
				return false;
			for(const auto &Cell : Record.m_Operation.m_vPatch)
			{
				if(Cell.m_Layer < 1 || size_t(Cell.m_Layer) > m_vLayers.size() || !aPresent[Cell.m_Layer - 1])
					return false;
				const auto &Layer = *m_vLayers[Cell.m_Layer - 1].m_pTiles;
				if(Cell.m_X >= Layer.m_Width || Cell.m_Y >= Layer.m_Height)
					return false;
				const auto Key = std::tuple{Cell.m_Layer, Cell.m_X, Cell.m_Y};
				const auto [It, Inserted] = Preview.try_emplace(Key);
				const auto Before = Inserted ? ReadTile(Layer, Cell.m_X, Cell.m_Y) : It->second;
				if(Before != Cell.m_Before)
					return false;
				It->second = Cell.m_Value;
			}
		}
		return true;
	}

	bool CPanel::ApplyEvents(const json_value &Root)
	{
		if(Root.type != json_array || Root.u.array.length > 16)
			return false;
		std::array<SRecord, 16> aRecords;
		size_t Cells = 0;
		for(unsigned i = 0; i < Root.u.array.length; ++i)
		{
			auto &Record = aRecords[i];
			if(!CRoom::ReadRecord(*Root.u.array.values[i], Record) || Record.m_Revision != m_Revision + int(i) + 1)
				return false;
			const auto &Op = Record.m_Operation;
			const bool History = Op.m_Kind == "native_undo" || Op.m_Kind == "native_redo";
			if((Op.m_Kind != "native_patch" && !History && Op.m_Kind != "native_checkpoint") ||
				(!m_History2 && (Op.m_Kind == "native_redo" || Op.m_Gesture || Op.m_vPatch.size() > MAX_BATCH)) ||
				(Op.m_Kind == "native_checkpoint" && i + 1 != Root.u.array.length))
				return false;
			Cells += Op.m_vPatch.size();
			if(Cells > 1024 && !(m_History2 && History && Root.u.array.length == 1))
				return false;
			for(const auto &Cell : Record.m_Operation.m_vPatch)
			{
				if(size_t(Cell.m_Layer) > m_vLayers.size())
					return false;
				const auto &Layer = m_vLayers[Cell.m_Layer - 1];
				if(Cell.m_X >= Layer.m_pTiles->m_Width || Cell.m_Y >= Layer.m_pTiles->m_Height ||
					(!History && !ValidTile(Layer.m_Kind, Cell.m_Value)))
					return false;
			}
		}
		if(!Root.u.array.length)
			return true;
		ClearPreview();
		for(unsigned i = 0; i < Root.u.array.length; ++i)
		{
			const auto &Record = aRecords[i];
			const auto &Op = Record.m_Operation;
			if(Op.m_Kind == "native_checkpoint")
			{
				m_CheckpointEvent = Record;
				break;
			}
			for(const auto &Cell : Op.m_vPatch)
			{
				auto &Layer = m_vLayers[Cell.m_Layer - 1];
				if(Layer.m_Added)
				{
					Layer.m_Nonempty += (Cell.m_Value.m_Tile != 0) - (ReadTile(*Layer.m_pTiles, Cell.m_X, Cell.m_Y).m_Tile != 0);
					Layer.m_pTiles->m_Visible = Layer.m_Nonempty > 0;
				}
				WriteTile(*Layer.m_pTiles, Cell.m_X, Cell.m_Y, Cell.m_Value);
			}
			m_Revision = Record.m_Revision;
			if(Record.m_Member == m_Member && Record.m_Sequence == m_NextSequence)
			{
				ConfirmHistory(Record);
				if(!m_Pending.empty())
					m_Pending.pop_front();
				++m_NextSequence;
				m_Accepted = false;
				m_OpRetries = 0;
				m_NextOpRetry = 0;
			}
		}
		m_pMap->OnModify();
		RestorePreview();
		return true;
	}

	bool CPanel::ReindexOwnStructure(std::string_view Manifest)
	{
		std::array<std::optional<SNativeLayer>, 7> aSynthetic{};
		std::vector<SNativeLayer> vLayers;
		for(size_t g = 0; g < m_pMap->m_vpGroups.size(); ++g)
		{
			const auto &vpLayers = m_pMap->m_vpGroups[g]->m_vpLayers;
			for(size_t l = 0; l < vpLayers.size(); ++l)
			{
				if(vpLayers[l]->m_Type != LAYERTYPE_TILES)
					continue;
				auto *pTiles = static_cast<CLayerTiles *>(vpLayers[l].get());
				const int Kind = LayerKind(*pTiles);
				if(Kind == DECORATIVE && (pTiles->m_Image < 0 || pTiles->m_AutoAutomapper))
					continue;
				const bool Synthetic = Kind != DECORATIVE && std::any_of(m_vLayers.begin(), m_vLayers.end(), [&](const SNativeLayer &Layer) {
					return Layer.m_pTiles == pTiles && Layer.m_Added && Layer.m_Nonempty == 0;
				});
				const SNativeLayer NewLayer{int(g), int(l), Kind, Synthetic, 0, pTiles};
				if(Synthetic)
				{
					if(aSynthetic[Kind])
						return false;
					aSynthetic[Kind] = NewLayer;
				}
				else
					vLayers.push_back(NewLayer);
			}
		}
		for(const auto &Item : aSynthetic)
			if(Item)
				vLayers.push_back(*Item);
		if(vLayers.empty() || vLayers.size() > MAX_LAYERS)
			return false;
		int Game = 0;
		int Front = 0;
		std::string Actual = "{\"layers\":[";
		for(size_t i = 0; i < vLayers.size(); ++i)
		{
			if(i)
				Actual += ',';
			const int Id = i + 1;
			const auto &Layer = vLayers[i];
			if(Layer.m_Kind == GAME)
				Game = Id;
			else if(Layer.m_Kind == FRONT)
				Front = Id;
			Actual += LayerJson(Id, Layer.m_pTiles->m_Width, Layer.m_pTiles->m_Height, Layer.m_Kind);
		}
		Actual += "]}";
		if(Game == 0 || Front == 0 || Actual != Manifest)
			return false;
		m_vLayers = std::move(vLayers);
		m_GameId = Game;
		m_FrontId = Front;
		return true;
	}

	bool CPanel::ApplyCheckpoint(CEditor &Editor, CCheckpointPreparation &Prepared)
	{
		if(!m_CheckpointEvent || !Prepared.m_Ready)
			return false;
		const auto &Rec = *m_CheckpointEvent;
		const bool Own = Rec.m_Member == m_Member;
		if(Own && Rec.m_Sequence != m_NextSequence)
			return false;
		const auto Bytes = Prepared.m_Bytes;
		const auto Manifest = Prepared.m_Manifest;

		const bool KeepNativeHistory = Own && !m_ReplacingMap && m_StructuralAccepted && !m_ModifiedDuringStructure && !HasQueuedTileWork() &&
					       m_StructuralUploadHash == Rec.m_Operation.m_Name && ReindexOwnStructure(LayersManifest(Manifest)) && ReadObjectIds(Manifest, Rec.m_Operation.m_ObjectsHash);
		CPanel Check;
		Check.m_Connect = EConnect::CREATE;
		if(!KeepNativeHistory && (!Check.LoadSeed(Editor, Bytes, Prepared.m_pMap.get()) || LayersManifest(Manifest) != Check.m_Manifest ||
						 !Check.ReadObjectIds(Manifest, Rec.m_Operation.m_ObjectsHash)))
			return false;
		bool Dropped = false;
		std::deque<SOperation> Carry;
		std::deque<SBrushWork> CarryBrush;
		if(!Own && !m_StructuralDirty && HasQueuedTileWork())
		{
			std::array<int, MAX_LAYERS> aDestination{};
			for(size_t i = 0; i < m_vLayers.size(); ++i)
			{
				const auto &Old = m_vLayers[i];
				for(size_t j = 0; j < Check.m_vLayers.size(); ++j)
				{
					const auto &New = Check.m_vLayers[j];
					const auto Stable = ObjectId(*Old.m_pTiles);
					const bool SameObject = Check.m_ExtendedObjectIds ?
									!Stable.empty() && Stable == Check.ObjectId(*New.m_pTiles) :
									Old.m_Kind != DECORATIVE;
					if(!SameObject || Old.m_Kind != New.m_Kind || Old.m_pTiles->m_Width != New.m_pTiles->m_Width ||
						Old.m_pTiles->m_Height != New.m_pTiles->m_Height)
						continue;
					if(aDestination[i] != 0)
					{
						aDestination[i] = -1;
						break;
					}
					aDestination[i] = j + 1;
				}
			}
			const auto Candidates = aDestination;
			for(auto &Id : aDestination)
				if(Id > 0 && std::count(Candidates.begin(), Candidates.end(), Id) > 1)
					Id = -1;
			std::map<std::tuple<int, int, int>, STileValue> Preview;
			const auto RebasePaint = [&](const SOperation &Operation) {
				if(Operation.Empty() && Operation.m_Kind.empty())
					return;
				if(Operation.m_Kind != "native_patch")
				{
					Dropped = true;
					return;
				}
				SOperation Edit = Operation;
				Edit.m_Version = Rec.m_Revision;
				for(auto &Cell : Edit.m_vPatch)
				{
					const int Dest = aDestination[Cell.m_Layer - 1];
					if(Dest <= 0)
					{
						Dropped = true;
						return;
					}
					const auto It = Preview.find({Dest, Cell.m_X, Cell.m_Y});
					const auto Before = It == Preview.end() ?
								    ReadTile(*Check.m_vLayers[Dest - 1].m_pTiles, Cell.m_X, Cell.m_Y) :
								    It->second;
					if(Before != Cell.m_Before)
					{
						Dropped = true;
						return;
					}
					Cell.m_Layer = Dest;
				}
				if(Carry.size() >= MAX_PENDING)
				{
					Dropped = true;
					return;
				}
				for(const auto &Cell : Edit.m_vPatch)
					Preview[{Cell.m_Layer, Cell.m_X, Cell.m_Y}] = Cell.m_Value;
				Carry.push_back(std::move(Edit));
			};
			for(const auto &Operation : m_Pending)
				RebasePaint(Operation);
			RebasePaint(m_Stroke);
			const auto LayerPtr = [&](int Id) {
				const auto &Layer = m_vLayers[Id - 1];
				return std::static_pointer_cast<const CLayerTiles>(m_pMap->m_vpGroups[Layer.m_Group]->m_vpLayers[Layer.m_Layer]);
			};
			std::unordered_set<const CLayerTiles *> GuardLayers;
			size_t GuardCells = 0;
			for(auto &Work : m_BrushWork)
			{
				const int Dest = aDestination[Work.m_Layer - 1];
				const int Kind = m_vLayers[Work.m_Layer - 1].m_Kind;
				const bool Physics = Kind == GAME || Kind == FRONT;
				if(Dest <= 0 || (Physics && (aDestination[m_GameId - 1] <= 0 || aDestination[m_FrontId - 1] <= 0)))
				{
					Dropped = true;
					continue;
				}
				if(!Work.m_pExpected)
				{
					Work.m_pExpected = LayerPtr(Physics ? m_GameId : Work.m_Layer);
					if(Physics)
						Work.m_pExpectedFront = LayerPtr(m_FrontId);
				}
				const auto CellCost = [&](const std::shared_ptr<const CLayerTiles> &pLayer) {
					return pLayer && !GuardLayers.contains(pLayer.get()) ? size_t(pLayer->m_Width) * pLayer->m_Height : 0;
				};
				const size_t Added = CellCost(Work.m_pExpected) + CellCost(Work.m_pExpectedFront);
				if(Added > MAX_MAP_CELLS - GuardCells)
				{
					Dropped = true;
					continue;
				}
				GuardCells += Added;
				GuardLayers.insert(Work.m_pExpected.get());
				if(Work.m_pExpectedFront)
					GuardLayers.insert(Work.m_pExpectedFront.get());
				Work.m_Layer = Dest;
				Work.m_Revision = Rec.m_Revision;
				CarryBrush.push_back(std::move(Work));
			}
		}
		else
			Dropped = HasQueuedTileWork();
		if(m_pSubmit)
			m_pSubmit->Abort();
		m_pSubmit.reset();
		m_Accepted = false;
		m_Preview.clear();
		m_Pending.clear();
		m_Stroke = {};
		ClearBrushWork();
		m_vUndo.clear();
		m_vRedo.clear();
		m_Revision = Rec.m_Revision;
		m_pStructuralBasis = KeepNativeHistory ? std::make_shared<const std::string>(Bytes) : std::move(Check.m_pStructuralBasis);
		m_StructuralBasisMeta.assign(Manifest);
		m_StructuralBasisRevision = m_Revision;
		if(Own)
			++m_NextSequence;
		m_CheckpointEvent.reset();
		m_StructuralBasisSequence = m_NextSequence;
		m_StructuralDirty = false;
		m_StructuralAccepted = false;
		m_ReplacingMap = false;
		m_StructuralRebasing = false;
		m_StructuralRebaseCount = 0;
		m_StructuralUploadHash.clear();
		m_pConflictingUpload.reset();
		m_ModifiedDuringStructure = false;
		if(!KeepNativeHistory)
			AdoptStructure(Editor, Check);
		else
		{
			m_aSavedBrushes = {};
			m_NativeHistoryRevision = m_Revision;
		}
		m_Pending = std::move(Carry);
		m_BrushWork = std::move(CarryBrush);
		std::unordered_set<const CLayerTiles *> Brushes;
		for(const auto &Work : m_BrushWork)
			if(Work.m_pBrush && Brushes.insert(Work.m_pBrush.get()).second)
				m_QueuedBrushCells += size_t(Work.m_pBrush->m_Width) * Work.m_pBrush->m_Height;
		RestorePreview();
		m_Status = Dropped ? Localize("Some pending tiles were skipped after the map changed.") : "";
		return true;
	}

	void CPanel::ResetSoundPreview(CEditor &Editor, const CEditorMap *pSource)
	{
		const int Sample = std::exchange(Editor.m_ToolbarPreviewSound, -1);
		if(Sample >= 0 && pSource && std::any_of(pSource->m_vpSounds.begin(), pSource->m_vpSounds.end(), [&](const auto &pSound) {
			   return pSound->m_SoundId == Sample;
		   }))
			Editor.Sound()->Stop(Sample);
	}

	namespace
	{
		template<typename CRange, typename TPredicate>
		int UniqueIndex(const CRange &Range, TPredicate Predicate)
		{
			int Index = -1;
			for(size_t i = 0; i < Range.size(); ++i)
			{
				if(!Predicate(*Range[i]))
					continue;
				if(Index >= 0)
					return -1;
				Index = i;
			}
			return Index;
		}

		template<typename TIdentity>
		void KeepLocalMapView(const CEditorMap &Source, CEditorMap &Target, bool Stable, const TIdentity &GetId)
		{
			int GroupSelection = -1;
			std::vector<int> vLayersSelected;
			if(Stable)
			{
				std::map<std::string_view, int> Groups;
				std::map<std::string_view, std::pair<int, int>> Layers;
				for(size_t g = 0; g < Target.m_vpGroups.size(); ++g)
				{
					const auto &Group = *Target.m_vpGroups[g];
					Groups.emplace(GetId(Group, false), g);
					for(size_t l = 0; l < Group.m_vpLayers.size(); ++l)
						Layers.emplace(GetId(*Group.m_vpLayers[l], false), std::make_pair(g, l));
				}
				std::vector<std::pair<int, int>> vSurvivors;
				for(size_t g = 0; g < Source.m_vpGroups.size(); ++g)
				{
					const auto &Old = *Source.m_vpGroups[g];
					const bool Selected = int(g) == Source.m_SelectedGroup;
					const auto Group = Groups.find(GetId(Old, true));
					if(Group != Groups.end() && !Group->first.empty())
					{
						auto &New = *Target.m_vpGroups[Group->second];
						New.m_Visible = Old.m_Visible;
						New.m_Collapse = Old.m_Collapse;
						if(Selected)
							GroupSelection = Group->second;
					}
					for(size_t l = 0; l < Old.m_vpLayers.size(); ++l)
					{
						const auto &OldLayer = *Old.m_vpLayers[l];
						const auto Layer = Layers.find(GetId(OldLayer, true));
						if(Layer == Layers.end() || Layer->first.empty())
							continue;
						const auto [NewGroup, NewLayer] = Layer->second;
						auto &New = *Target.m_vpGroups[NewGroup]->m_vpLayers[NewLayer];
						if(OldLayer.m_Type != New.m_Type)
							continue;
						New.m_Visible = OldLayer.m_Visible;
						if(Selected && std::find(Source.m_vSelectedLayers.begin(), Source.m_vSelectedLayers.end(), int(l)) != Source.m_vSelectedLayers.end())
							vSurvivors.emplace_back(NewGroup, NewLayer);
					}
				}
				if(!vSurvivors.empty())
				{
					if(std::none_of(vSurvivors.begin(), vSurvivors.end(), [&](const auto &Item) { return Item.first == GroupSelection; }))
						GroupSelection = vSurvivors.front().first;
					for(const auto &[Group, Layer] : vSurvivors)
						if(Group == GroupSelection)
							vLayersSelected.push_back(Layer);
				}
			}
			else
			{
				const auto pSourceGroup = Source.SelectedGroup();
				if(pSourceGroup && pSourceGroup->m_GameGroup)
				{
					GroupSelection = UniqueIndex(Target.m_vpGroups, [](const CLayerGroup &Group) { return Group.m_GameGroup; });
					for(const int LayerIndex : Source.m_vSelectedLayers)
					{
						if(LayerIndex < 0 || LayerIndex >= static_cast<int>(pSourceGroup->m_vpLayers.size()) || GroupSelection < 0)
							continue;
						const auto &Layer = *pSourceGroup->m_vpLayers[LayerIndex];
						if(Layer.m_Type != LAYERTYPE_TILES)
							continue;
						const int Kind = LayerKind(static_cast<const CLayerTiles &>(Layer));
						if(Kind == DECORATIVE)
							continue;
						const int Index = UniqueIndex(Target.m_vpGroups[GroupSelection]->m_vpLayers, [&](const CLayer &New) {
							return New.m_Type == LAYERTYPE_TILES && LayerKind(static_cast<const CLayerTiles &>(New)) == Kind;
						});
						if(Index >= 0)
							vLayersSelected.push_back(Index);
					}
				}
			}
			Target.SelectLayer(vLayersSelected.empty() ? -1 : vLayersSelected.front(), GroupSelection);
			for(size_t i = 1; i < vLayersSelected.size(); ++i)
				Target.AddSelectedLayer(vLayersSelected[i]);
			if(const auto pImage = Source.SelectedImage())
			{
				const int Image = UniqueIndex(Target.m_vpImages, [&](const CEditorImage &Other) {
					return str_comp(pImage->m_aName, Other.m_aName) == 0;
				});
				if(Image >= 0)
					Target.SelectImage(Target.m_vpImages[Image]);
			}
			if(const auto pSound = Source.SelectedSound())
			{
				const int Sound = UniqueIndex(Target.m_vpSounds, [&](const CEditorSound &Other) {
					return str_comp(pSound->m_aName, Other.m_aName) == 0;
				});
				if(Sound >= 0)
					Target.SelectSound(Target.m_vpSounds[Sound]);
			}
		}
	}

	void CPanel::AdoptStructure(CEditor &Editor, CPanel &Next)
	{
		ResetSoundPreview(Editor, m_pMap.get());
		if(CLineInput::GetActiveInputPriority() == EInputPriority::UI)
			if(auto *pInput = CLineInput::GetActiveInput())
				pInput->Deactivate();
		Editor.Ui()->ClosePopupMenus();
		Editor.Ui()->SetActiveItem(nullptr);
		if(Editor.m_Dialog != DIALOG_NONE)
			Editor.OnDialogClose();
		Editor.m_PopupEventActivated = false;
		m_NativeHistoryRevision = -1;
		auto &TargetView = Next.m_pMap->m_MapViewState;
		const auto &SourceView = m_pMap->m_MapViewState;
		const bool NewMap = Next.m_ExtendedObjectIds && ObjectId(*m_pMap->m_pGameGroup) != Next.ObjectId(*Next.m_pMap->m_pGameGroup);
		if(!NewMap)
		{
			TargetView.m_Zoom.SetValueInstant(SourceView.m_Zoom.GetValue());
			TargetView.m_WorldZoom = SourceView.m_WorldZoom;
			TargetView.m_WorldOffset = SourceView.m_WorldOffset;
			TargetView.m_EditorOffset = SourceView.m_EditorOffset;
			Next.m_pMap->m_ShowDetail = m_pMap->m_ShowDetail;
			Next.m_pMap->m_PreviewZoom = m_pMap->m_PreviewZoom;
			Next.m_pMap->m_MapGridState = m_pMap->m_MapGridState;
			str_copy(Next.m_pMap->m_aFilename, m_pMap->m_aFilename);
			str_copy(Next.m_pMap->m_aDisplayName, m_pMap->m_aDisplayName);
			Next.m_pMap->m_ValidSaveFilename = m_pMap->m_ValidSaveFilename;
			KeepLocalMapView(*m_pMap, *Next.m_pMap, Next.m_ExtendedObjectIds,
				[&](const CMapObject &Object, bool Source) {
					return Source ? ObjectId(Object) : Next.ObjectId(Object);
				});
		}
		else
			str_copy(Next.m_pMap->m_aDisplayName, Localize("Room"));
		Next.m_pMap->OnModify();
		m_vLayers = std::move(Next.m_vLayers);
		m_ObjectIds = std::move(Next.m_ObjectIds);
		m_ExtendedObjectIds = Next.m_ExtendedObjectIds;
		m_aSavedBrushes = {};
		m_pBrush.reset();
		m_pMap = std::move(Next.m_pMap);
		m_pBrush = std::move(Next.m_pBrush);
		m_GameId = Next.m_GameId;
		m_FrontId = Next.m_FrontId;
		m_Picker = m_PickerToggle = false;
		Editor.m_pContainerPanned = nullptr;
		Editor.m_RenderLayersState.Reset();
	}

	bool CPanel::CanEditStructure() const
	{
		return !m_Rendering || (m_Online && !StructuralBusy() && !m_CheckpointEvent && m_Revision >= m_Catchup && !HasQueuedTileWork());
	}

	bool CPanel::StructuralBusy() const
	{
		return m_Online && (!m_StructuralStageFile.empty() || m_pStructuralUpload || m_pStructuralPost || m_StructuralAccepted || m_StructuralRebasing);
	}

	void CPanel::NativeModified(const CEditorMap &Map)
	{
		if(m_Rendering && m_pMap.get() == &Map)
		{
			m_StructuralDirty = true;
			m_ModifiedDuringStructure |= StructuralBusy();
		}
	}

	bool CPanel::CanReplaceMap() const
	{
		return m_Rendering && m_Creator && m_History2 && !m_StructuralDirty && CanEditStructure();
	}

	bool CPanel::ReplaceMap(CEditor &Editor, const char *pFilename, int StorageType)
	{
		if(!CanReplaceMap())
			return false;
		CEditorMap Candidate(&Editor);
		if(pFilename)
		{
			bool Warning = false;
			if(!Candidate.Load(pFilename, StorageType, [&](const char *pError) {
				   m_Status = pError;
				   Warning = true;
			   }) || Warning)
				return false;
		}
		else
			Candidate.CreateDefault();
		return SaveStructure(Editor, Candidate, true);
	}

	bool CPanel::SaveStructure(CEditor &Editor, CEditorMap &Map, bool Replace)
	{
		std::string Manifest = "{\"layers\":[";
		int Id = 0;
		std::array<bool, 7> aPresent{};
		const auto IsSynthetic = [&](const std::shared_ptr<CLayer> &pLayer) {
			return !Replace && std::any_of(m_vLayers.begin(), m_vLayers.end(), [&](const SNativeLayer &Layer) {
				return Layer.m_pTiles == pLayer.get() && Layer.m_Added && Layer.m_Nonempty == 0;
			});
		};
		for(const auto &pGroup : Map.m_vpGroups)
		{
			for(const auto &pLayer : pGroup->m_vpLayers)
			{
				if(pLayer->m_Type != LAYERTYPE_TILES || IsSynthetic(pLayer))
					continue;
				const auto &Layer = static_cast<const CLayerTiles &>(*pLayer);
				const int Kind = LayerKind(Layer);
				if(Kind == DECORATIVE && (Layer.m_Image < 0 || Layer.m_AutoAutomapper))
					continue;
				aPresent[Kind] = true;
				if(Id)
					Manifest += ',';
				if(++Id > MAX_LAYERS || Layer.m_Width > MAX_SIDE || Layer.m_Height > MAX_SIDE)
					return false;
				Manifest += LayerJson(Id, Layer.m_Width, Layer.m_Height, Kind);
			}
		}
		if(!aPresent[GAME] || !Map.m_pGameLayer || !Map.m_pGameGroup ||
			(!Replace && std::any_of(Map.m_vpImages.begin(), Map.m_vpImages.end(), [](const auto &pImage) { return pImage->m_External; })))
			return false;
		for(int Kind : {FRONT, TELE, SPEEDUP, SWITCH, TUNE})
		{
			if(aPresent[Kind])
				continue;
			if(++Id > MAX_LAYERS)
				return false;
			Manifest += ',' + LayerJson(Id, Map.m_pGameLayer->m_Width, Map.m_pGameLayer->m_Height, Kind);
		}
		Manifest += "]}";
		if(m_History2)
			Manifest = AppendObjects(std::move(Manifest), Map);
		if(Manifest.size() > static_cast<size_t>(m_History2 ? MANIFEST_LIMIT : LEGACY_MANIFEST_LIMIT))
			return false;
		const std::string Path = std::string(MAP_FOLDER) + "/.structure-" + Token() + ".map";
		auto &Layers = Map.m_pGameGroup->m_vpLayers;
		auto vUnfiltered = Layers;
		std::erase_if(Layers, IsSynthetic);
		const bool Saved = Map.Save(Path.c_str(), [&](const char *pError) { m_Status = pError; }, Replace ? CEditorMap::EImageSaveMode::EMBED : CEditorMap::EImageSaveMode::PRESERVE);
		Layers = std::move(vUnfiltered);
		if(!Saved)
			return false;
		m_StructuralStageFile = Path;
		m_ReplacingMap = Replace;
		m_ModifiedDuringStructure = false;
		m_StructuralManifest = std::move(Manifest);
		m_StructuralAttempts = 0;
		m_StructuralRetryAt = 0;
		return true;
	}

	void CPanel::RecoverStructure(CEditor &Editor, const char *pReason)
	{
		std::string Reason = pReason;
		if(auto pDraft = std::move(m_pConflictingUpload))
		{
			const std::string Draft = pDraft->PreserveDraft();
			if(!Draft.empty())
				m_RecoveryDraft = Draft;
			else
			{
				Reason += " ";
				Reason += Localize("Could not save a local copy.");
			}
		}
		m_StructuralDirty = false;
		m_StructuralAccepted = false;
		m_ReplacingMap = false;
		m_StructuralRebasing = false;
		m_StructuralRebaseCount = 0;
		if(m_pPoll)
			m_pPoll->Abort();
		m_pPoll.reset();
		CPanel Next;
		Next.m_Connect = EConnect::CREATE;
		if(!m_pStructuralBasis || !Next.LoadSeed(Editor, *m_pStructuralBasis) ||
			!Next.ReadObjectIds(m_StructuralBasisMeta,
				m_StructuralBasisMeta.find(",\"objects\":") == std::string::npos ? std::string() : Hash(m_StructuralBasisMeta)))
		{
			Disconnect(Reason.c_str());
			return;
		}
		if(m_pSubmit)
			m_pSubmit->Abort();
		m_pSubmit.reset();
		m_Accepted = false;
		m_OpRetries = 0;
		m_NextOpRetry = 0;
		m_Pending.clear();
		m_Stroke = {};
		m_Preview.clear();
		ClearBrushWork();
		m_Catchup = std::max(m_Catchup, m_Revision);
		m_Revision = m_StructuralBasisRevision;
		m_NextSequence = m_StructuralBasisSequence;
		m_vUndo.clear();
		m_vRedo.clear();
		AdoptStructure(Editor, Next);
		m_Status = std::move(Reason);
	}

	bool CPanel::UpdateStructure(CEditor &Editor)
	{
		if(!m_StructuralStageFile.empty())
		{
			if(Editor.IsSaving(m_StructuralStageFile.c_str()))
				return true;
			m_pStructuralUpload = std::make_shared<CStructuralUpload>(*Editor.Storage(), std::exchange(m_StructuralStageFile, {}),
				std::exchange(m_StructuralManifest, {}), m_StructuralBasisMeta, m_pStructuralBasis, m_History2);
			Editor.Engine()->AddJob(m_pStructuralUpload);
		}
		if(m_pStructuralPost)
		{
			if(!m_pStructuralPost->Done())
				return true;
			const auto Post = std::move(m_pStructuralPost);
			const int Code = Status(Post);
			if(Code == 200)
			{
				m_pStructuralUpload.reset();
				m_StructuralAccepted = true;
			}
			else if(Code == 409 && !m_ReplacingMap && m_StructuralRebaseCount < 3)
			{
				m_pConflictingUpload = std::move(m_pStructuralUpload);
				m_StructuralRebasing = true;
				++m_StructuralRebaseCount;
				return false;
			}
			else if((Code == 503 || Code == 429 || Code == 0) && m_StructuralAttempts < 3)
			{
				m_StructuralRetryAt = time_get() + time_freq() * m_StructuralAttempts;
				return true;
			}
			else
			{
				m_pConflictingUpload = std::move(m_pStructuralUpload);
				RecoverStructure(Editor, Localize("Room change was not confirmed. The room is catching up."));
				return true;
			}
		}
		if(m_pStructuralUpload)
		{
			if(!m_pStructuralUpload->Done() || time_get() < m_StructuralRetryAt)
				return true;
			const auto &Upload = *m_pStructuralUpload;
			if(Upload.State() == IJob::STATE_DONE && Upload.m_Unchanged)
			{
				m_pStructuralUpload.reset();
				m_StructuralDirty = m_ModifiedDuringStructure;
				m_StructuralRebaseCount = 0;
				m_pConflictingUpload.reset();
				return m_StructuralDirty;
			}
			if(m_Online && Upload.State() == IJob::STATE_DONE && !Upload.m_Body.empty())
			{
				auto Target = Path("checkpoint?after=") + std::to_string(m_Revision) + "&seq=" + std::to_string(m_NextSequence);
				if(Upload.m_Delta)
					Target += "&delta_from=" + std::to_string(m_StructuralBasisRevision);
				m_pStructuralPost = Request(Editor, Target, nullptr, 8192, Upload.m_Body);
				if(m_pStructuralPost)
				{
					m_StructuralUploadHash = Upload.m_Hash;
					++m_StructuralAttempts;
					return true;
				}
			}
			m_pStructuralUpload.reset();
			RecoverStructure(Editor, Localize("Could not prepare the room change."));
		}
		if(!m_Online && m_StructuralDirty)
		{
			RecoverStructure(Editor, Localize("Connection interrupted while sharing the map change."));
			return false;
		}
		if(m_StructuralDirty && !m_StructuralAccepted && !m_StructuralRebasing && m_Online)
		{
			if(HasQueuedTileWork() || !m_Preview.empty())
			{
				RecoverStructure(Editor, Localize("Room change interrupted pending edits. The room is catching up."));
				return true;
			}
			if(Editor.Ui()->CheckActiveItem(nullptr) && CLineInput::GetActiveInput() == nullptr && !SaveStructure(Editor, *m_pMap))
				RecoverStructure(Editor, Localize("This change cannot be shared in the room."));
			return true;
		}
		return false;
	}

	void CPanel::Update(CEditor &Editor)
	{
		if(!m_StageFile.empty() && !Editor.IsSaving(m_StageFile.c_str()))
		{
			std::string Bytes;
			const bool Read = ReadMap(*Editor.Storage(), m_StageFile, Bytes);
			Editor.Storage()->RemoveFile(m_StageFile.c_str(), IStorage::TYPE_SAVE);
			m_StageFile.clear();
			if(m_Connect == EConnect::CANCELLED)
				return;
			if(!Read)
				m_Status = Localize("Could not prepare the room map (8 MiB maximum).");
			else if(LoadSeed(Editor, Bytes))
			{
				const std::string Body = RequestBody(m_Manifest, Bytes);
				m_pConnect = Request(Editor, "", nullptr, 32 * 1024, Body);
				m_Status = m_pConnect ? Localize("Creating room…") : Localize("HTTP is unavailable.");
			}
		}
		if(m_pConnect && m_pConnect->Done())
		{
			auto pRequest = std::move(m_pConnect);
			const int Code = Status(pRequest);
			if((m_Connect == EConnect::CREATE && Code == 201) || (m_Connect != EConnect::CREATE && Code == 200))
			{
				CJson pJson(pRequest->ResultJson(), &json_value_free);
				if(!pJson || !ReadRoom(*pJson))
					m_Status = Localize("Invalid room description.");
				else if(m_Connect != EConnect::JOIN)
					m_Online = true;
				else
				{
					if(m_JoinCheckpoint > 0)
						m_pMapRequest = Request(Editor, Path("checkpoint?rev=") + std::to_string(m_JoinCheckpoint), nullptr, MAP_LIMIT + MANIFEST_LIMIT + 4);
					else
						m_pMapRequest = Request(Editor, Path("map"), nullptr, MAP_LIMIT);
					m_Status = m_pMapRequest ? Localize("Downloading room map…") : Localize("HTTP is unavailable.");
				}
			}
			else
				m_Status = Code == 426 ? Localize("This room requires a newer BestClient.") :
					   Code == 409 ? Localize("Room full or revision unavailable.") :
							 Localize("Cannot connect to the room.");
			if(m_Online)
				m_Status.clear();
			else if(!m_pMapRequest && m_Connect == EConnect::CREATE)
			{
				m_vLayers.clear();
				m_pBrush.reset();
				m_pMap.reset();
			}
		}
		if(m_pMapRequest && m_pMapRequest->Done())
		{
			auto pRequest = std::move(m_pMapRequest);
			m_Status = Localize("Could not download or verify the room map.");
			if(Status(pRequest) == 200)
			{
				unsigned char *pData;
				size_t Size;
				pRequest->Result(&pData, &Size);
				const std::string_view Body{reinterpret_cast<const char *>(pData), Size};
				if(m_JoinCheckpoint > 0)
				{
					if(Body.size() >= 4)
					{
						size_t Meta = 0;
						for(int i = 0; i < 4; ++i)
							Meta = (Meta << 8) | static_cast<unsigned char>(Body[i]);
						if(Meta > 0 && Meta <= MANIFEST_LIMIT && Meta <= Body.size() - 4)
						{
							const auto HashBefore = std::exchange(m_MapHash, m_JoinCheckpointHash);
							const auto CheckpointMeta = Body.substr(4, Meta);
							const auto ManifestBefore = std::exchange(m_Manifest, LayersManifest(CheckpointMeta));
							m_Online = LoadSeed(Editor, Body.substr(4 + Meta)) && ReadObjectIds(CheckpointMeta, m_JoinObjectsHash);
							m_MapHash = HashBefore;
							m_Manifest = ManifestBefore;
							if(m_Online)
							{
								m_StructuralBasisMeta.assign(CheckpointMeta);
								m_Revision = m_StructuralBasisRevision = m_JoinCheckpoint;
							}
						}
					}
				}
				else
					m_Online = LoadSeed(Editor, Body);
				if(m_Online)
					m_Status.clear();
			}
			if(!m_Online)
				Request(Editor, Path("leave"), "{}", 1024);
		}

		if(UpdateStructure(Editor) || !m_Online)
			return;
		if(m_CheckpointEvent)
		{
			if(!m_pCheckpointPreparation)
			{
				if(!m_pCheckpoint && time_get() >= m_NextCheckpointRetry)
				{
					std::string Target = Path("checkpoint?rev=") + std::to_string(m_CheckpointEvent->m_Revision);
					if(m_pStructuralBasis)
						Target += "&delta_from=" + std::to_string(m_StructuralBasisRevision);
					m_pCheckpoint = Request(Editor, Target, nullptr, MAP_LIMIT + MANIFEST_LIMIT + 4);
				}
				if(!m_pCheckpoint || !m_pCheckpoint->Done())
					return;
				auto pRequest = std::move(m_pCheckpoint);
				const int Code = Status(pRequest);
				if(RetryRequest(Code, false, m_CheckpointRetries, m_NextCheckpointRetry))
					return;
				if(Code == 200)
				{
					m_CheckpointRetries = 0;
					m_NextCheckpointRetry = 0;
					const auto &Rec = *m_CheckpointEvent;
					const bool Own = Rec.m_Member == m_Member;
					m_pCheckpointPreparation = std::make_shared<CCheckpointPreparation>(*Editor.Storage(), std::move(pRequest), m_pStructuralBasis, Rec.m_Operation.m_Name, !Own || m_ReplacingMap);
					Editor.Engine()->AddJob(m_pCheckpointPreparation);
					return;
				}
			}
			else
			{
				if(!m_pCheckpointPreparation->Done() ||
					(!m_StructuralAccepted && CLineInput::GetActiveInputPriority() == EInputPriority::UI && CLineInput::GetActiveInput() != nullptr))
					return;
				const auto pPrepared = std::move(m_pCheckpointPreparation);
				if(pPrepared->State() == IJob::STATE_DONE && ApplyCheckpoint(Editor, *pPrepared))
					return;
			}
			Disconnect(Localize("Could not verify the new room map. Reconnect to retry."));
			return;
		}
		if(m_pPoll && m_pPoll->Done())
		{
			auto pRequest = std::move(m_pPoll);
			const int Code = Status(pRequest);
			if(RetryRequest(Code, true, m_PollRetries, m_NextPollRetry))
				return;
			m_PollRetries = 0;
			m_NextPollRetry = 0;
			CJson pJson(Code == 200 ? pRequest->ResultJson() : nullptr, &json_value_free);
			if(m_StructuralRebasing && (!pJson || !CanRebaseStructure(*pJson)))
			{
				RecoverStructure(Editor, Localize("Another editor changed the same map structure. Your change was not applied."));
				return;
			}
			const int Before = m_Revision;
			if(!pJson || !ApplyEvents(*pJson))
			{
				Disconnect(Localize("Room connection lost. Reconnect to keep pending changes."));
				return;
			}
			if(m_StructuralRebasing && m_Revision > Before)
			{
				m_StructuralRebasing = false;
				return;
			}
			if(m_CheckpointEvent)
				return;
		}
		if(m_pSubmit && m_pSubmit->Done())
		{
			auto pRequest = std::move(m_pSubmit);
			const int Code = Status(pRequest);
			if(m_SubmitSequence == m_NextSequence && !m_Pending.empty())
			{
				if(RetryRequest(Code, false, m_OpRetries, m_NextOpRetry))
					return;
				m_OpRetries = 0;
				m_NextOpRetry = 0;
				if(Code == 200)
				{
					m_Accepted = true;
					m_Status.clear();
				}
				else if(Code == 409 || Code == 400 || Code == 422)
				{
					const auto &Rejected = m_Pending.front();
					if(Rejected.m_Kind == "native_undo" || Rejected.m_Kind == "native_redo")
					{
						const bool Redo = Rejected.m_Kind == "native_redo";
						auto &Stack = Redo ? m_vRedo : m_vUndo;
						std::erase_if(Stack, [&](const SHistoryStep &Step) { return Step.m_Revision == Rejected.m_Version; });
						m_Status = Code == 422 ? Localize("This edit is too large to undo in one operation.") :
							   Redo        ? Localize("Cannot redo: another edit touched those tiles.") :
									 Localize("Cannot undo: another edit touched those tiles.");
					}
					else
						m_Status = Localize("Paint not applied: those tiles changed. Try again.");
					ClearPreview();
					m_Pending.pop_front();
					RestorePreview();
				}
				else
				{
					Disconnect(Code == 507 ? Localize("Room operation limit reached.") : Localize("Change not confirmed. Reconnect to retry."));
					return;
				}
			}
		}
		if(!m_pPoll && time_get() >= m_NextPollRetry)
			m_pPoll = Request(Editor, Path("events?after=") + std::to_string(m_Revision), nullptr, m_History2 ? MAX_HISTORY_PACKET : 192 * 1024);
		if(m_Revision >= m_Catchup)
			ProcessBrush();
		if(!m_Stroke.Empty() && time_get() - m_LastFlush >= time_freq() / 25)
			FlushStroke();
		if(!m_pSubmit && !m_Accepted && !m_Pending.empty() && m_Revision >= m_Catchup && time_get() >= m_NextOpRetry)
		{
			m_SubmitSequence = m_NextSequence;
			const std::string Json = m_Pending.front().Encode(m_SubmitSequence);
			const bool History = m_Pending.front().m_Kind != "native_patch";
			m_pSubmit = Request(Editor, Path("ops"), Json.c_str(), m_History2 && History ? MAX_HISTORY_PACKET : 32 * 1024);
		}
	}

	void CPanel::FlushStroke()
	{
		if(m_Stroke.Empty() || m_Pending.size() >= MAX_PENDING)
			return;
		m_Pending.push_back(std::move(m_Stroke));
		m_Stroke = {};
		m_LastFlush = time_get();
	}

	int CPanel::Gesture()
	{
		if(m_History2 && !m_ActiveGesture)
			m_ActiveGesture = ++m_LastGesture;
		return m_ActiveGesture;
	}

	void CPanel::ClearBrushWork()
	{
		m_BrushWork.clear();
		m_LastStamp.clear();
		m_StampSources.clear();
		m_ActiveGesture = 0;
		m_QueuedBrushCells = 0;
	}

	int CPanel::PaintLayer(CLayerTiles &Layer) const
	{
		if(!m_Online || m_StructuralDirty || m_ReplacingMap || Layer.m_Readonly || Layer.Editor()->Ui()->IsPopupOpen(&m_Menu) || m_CheckpointEvent || m_Revision < m_Catchup)
			return 0;
		const auto It = std::find_if(m_vLayers.begin(), m_vLayers.end(), [&](const SNativeLayer &Item) { return Item.m_pTiles == &Layer; });
		return It == m_vLayers.end() ? 0 : It - m_vLayers.begin() + 1;
	}

	bool CPanel::StageTile(int Id, int Revision, int Gesture, int X, int Y, STileValue Tile, bool Destructive)
	{
		auto &Layer = *m_vLayers[Id - 1].m_pTiles;
		const int Kind = m_vLayers[Id - 1].m_Kind;
		const STileValue Old = ReadTile(Layer, X, Y);
		if((!Destructive && Layer.GetTile(X, Y).m_Index) || !ValidTile(Kind, Tile))
			return true;

		std::array<SPatchCell, 2> aWrites;
		size_t Count = 1;
		if(Kind == GAME || Kind == FRONT)
		{
			const STileValue OldGame = ReadTile(*m_vLayers[m_GameId - 1].m_pTiles, X, Y);
			const STileValue OldFront = ReadTile(*m_vLayers[m_FrontId - 1].m_pTiles, X, Y);
			STileValue Game = OldGame;
			STileValue Front = OldFront;
			if(Tile.m_Tile == TILE_THROUGH_CUT)
			{
				if(!Destructive && (Game.m_Tile || Front.m_Tile))
					return true;
				Game = {TILE_NOHOOK};
				Front = {TILE_THROUGH_CUT};
			}
			else if(Kind == GAME)
			{
				Game = Tile;
				if(Front.m_Tile == TILE_THROUGH_CUT)
					Front = {};
			}
			else
			{
				Front = Tile;
				if(OldFront.m_Tile == TILE_THROUGH_CUT && Front.m_Tile == TILE_AIR)
					Game = {};
			}
			if(Game == OldGame && Front == OldFront)
				return true;
			aWrites = {{{m_GameId, X, Y, Game, OldGame}, {m_FrontId, X, Y, Front, OldFront}}};
			Count = 2;
		}
		else
		{
			if(Tile == Old)
				return true;
			aWrites[0] = {Id, X, Y, Tile, Old};
		}

		if(!m_Stroke.Empty() && (m_Stroke.m_Version != Revision || m_Stroke.m_Gesture != Gesture || m_Stroke.m_vPatch.size() + Count > MAX_BATCH))
		{
			FlushStroke();
			if(!m_Stroke.Empty())
				return false;
		}
		if(m_Stroke.Empty())
		{
			m_Stroke.m_Id = 1;
			m_Stroke.m_Kind = "native_patch";
			m_Stroke.m_Version = Revision;
			m_Stroke.m_Gesture = Gesture;
		}
		for(size_t i = 0; i < Count; ++i)
		{
			const auto &Write = aWrites[i];
			const auto Existing = std::find_if(m_Stroke.m_vPatch.begin(), m_Stroke.m_vPatch.end(), [&](const SPatchCell &Cell) {
				return Cell.m_Layer == Write.m_Layer && Cell.m_X == X && Cell.m_Y == Y;
			});
			if(Existing == m_Stroke.m_vPatch.end())
				m_Stroke.m_vPatch.push_back(Write);
			else
				Existing->m_Value = Write.m_Value;
			PreviewEdit(Write);
		}
		return true;
	}

	void CPanel::QueueBrush(const CLayerTiles &Layer, int Id, const CLayerTiles *pBrush, CIntRect Area, bool Fill)
	{
		const ivec2 Origin(Area.x, Area.y);
		Layer.Clamp(&Area);
		if(Area.w <= 0 || Area.h <= 0)
			return;

		const auto Previous = m_LastStamp.find(Id);
		if(!Fill && Previous != m_LastStamp.end() && Previous->second == Origin)
			return;
		std::shared_ptr<const CLayerTiles> pSnapshot;
		if(!Fill && pBrush)
		{
			const auto It = m_StampSources.find(pBrush);
			if(It != m_StampSources.end())
				pSnapshot = It->second;
		}
		const bool NewInQueue = pBrush && (!pSnapshot || std::none_of(m_BrushWork.begin(), m_BrushWork.end(), [&](const SBrushWork &Work) {
			return Work.m_pBrush.get() == pSnapshot.get();
		}));
		const size_t SourceCells = NewInQueue ? size_t(pBrush->m_Width) * pBrush->m_Height : 0;
		if(m_BrushWork.size() >= MAX_LAYERS || SourceCells > MAX_MAP_CELLS - m_QueuedBrushCells)
		{
			m_Status = Localize("Waiting for earlier changes. Release the brush and retry.");
			return;
		}
		if(!Fill)
			m_LastStamp[Id] = Origin;

		const ivec2 Start(Area.x, Area.y);
		const bool Destructive = Layer.Editor()->m_BrushDrawDestructive || !pBrush || pBrush->IsEmpty();
		if(pBrush && !pSnapshot)
		{
			pSnapshot = std::static_pointer_cast<const CLayerTiles>(pBrush->Duplicate());
			if(!Fill)
				m_StampSources[pBrush] = pSnapshot;
		}
		m_BrushWork.push_back({Id, m_Revision, Gesture(), Origin, Start, Start + ivec2(Area.w, Area.h), Start, Destructive,
			std::move(pSnapshot), pBrush && Fill ? FillSettings(*pBrush) : nullptr, {}, {}});
		m_QueuedBrushCells += SourceCells;
	}

	void CPanel::ProcessBrush()
	{
		for(int Left = BRUSH_STEP; Left > 0 && !m_BrushWork.empty() && m_Pending.size() < MAX_PENDING; --Left)
		{
			auto &Work = m_BrushWork.front();
			STileValue Tile;
			if(Work.m_pBrush)
			{
				const ivec2 P = Work.m_Cursor - Work.m_Origin;
				const auto &Brush = *Work.m_pBrush;
				Tile = ReadTile(Brush, P.x % Brush.m_Width, P.y % Brush.m_Height, true);
				if(Tile.m_Tile && Work.m_FillSettings)
					Tile = Work.m_FillSettings(Tile);
			}
			const int X = Work.m_Cursor.x;
			const int Y = Work.m_Cursor.y;
			const bool Match = !Work.m_pExpected ||
					   (Work.m_pExpectedFront ?
							   ReadTile(*Work.m_pExpected, X, Y) == ReadTile(*m_vLayers[m_GameId - 1].m_pTiles, X, Y) &&
								   ReadTile(*Work.m_pExpectedFront, X, Y) == ReadTile(*m_vLayers[m_FrontId - 1].m_pTiles, X, Y) :
							   ReadTile(*Work.m_pExpected, X, Y) == ReadTile(*m_vLayers[Work.m_Layer - 1].m_pTiles, X, Y));
			if(Match)
			{
				if(!StageTile(Work.m_Layer, Work.m_Revision, Work.m_Gesture, X, Y, Tile, Work.m_Destructive))
					break;
			}
			else
				m_Status = Localize("Some pending tiles were skipped after the map changed.");
			if(++Work.m_Cursor.x == Work.m_End.x)
			{
				Work.m_Cursor.x = Work.m_Start.x;
				if(++Work.m_Cursor.y == Work.m_End.y)
				{
					if(Work.m_pBrush && std::none_of(std::next(m_BrushWork.begin()), m_BrushWork.end(), [&](const SBrushWork &Other) {
						   return Other.m_pBrush.get() == Work.m_pBrush.get();
					   }))
						m_QueuedBrushCells -= size_t(Work.m_pBrush->m_Width) * Work.m_pBrush->m_Height;
					m_BrushWork.pop_front();
				}
			}
		}
	}

	void CPanel::FillSelection(CLayerTiles &Layer, const CLayer *pBrush, CUIRect Rect)
	{
		const int Id = PaintLayer(Layer);
		const auto *pTiles = pBrush && pBrush->m_Type == LAYERTYPE_TILES ? static_cast<const CLayerTiles *>(pBrush) : nullptr;
		const auto SafeCoord = [](float Value) { return std::isfinite(Value) && std::abs(Value) <= 10000000.0f; };
		if(!Id || (pBrush && (!pTiles || LayerKind(Layer) != LayerKind(*pTiles) || pTiles->m_Width <= 0 || pTiles->m_Height <= 0)) ||
			!SafeCoord(Rect.x) || !SafeCoord(Rect.y) || !SafeCoord(Rect.x + Rect.w) || !SafeCoord(Rect.y + Rect.h))
			return;
		CIntRect Area;
		Layer.Convert(Rect, &Area);
		QueueBrush(Layer, Id, pTiles, Area, true);
	}

	void CPanel::Paint(CLayerTiles &Layer, const CLayerTiles &Brush, vec2 Pos)
	{
		const int Id = PaintLayer(Layer);
		if(!Id || LayerKind(Layer) != LayerKind(Brush) || Brush.m_Width <= 0 || Brush.m_Height <= 0 ||
			!std::isfinite(Pos.x) || !std::isfinite(Pos.y) || std::abs(Pos.x) > 10000000.0f || std::abs(Pos.y) > 10000000.0f)
			return;
		const int X = Layer.ConvertX(Pos.x);
		const int Y = Layer.ConvertY(Pos.y);
		if(!m_BrushWork.empty() || int64_t(Brush.m_Width) * Brush.m_Height > MAX_BATCH / 2)
		{
			QueueBrush(Layer, Id, &Brush, {X, Y, Brush.m_Width, Brush.m_Height}, false);
			return;
		}

		const bool Destructive = Layer.Editor()->m_BrushDrawDestructive || Brush.IsEmpty();
		for(int Dy = std::max(0, -Y); Dy < std::min(Brush.m_Height, Layer.m_Height - Y); ++Dy)
			for(int Dx = std::max(0, -X); Dx < std::min(Brush.m_Width, Layer.m_Width - X); ++Dx)
				if(!StageTile(Id, m_Revision, Gesture(), X + Dx, Y + Dy, ReadTile(Brush, Dx, Dy, true), Destructive))
				{
					m_Status = Localize("Waiting for earlier changes. Release the brush and retry.");
					return;
				}
	}

	bool CPanel::Save(CEditor &Editor, const char *pFilename)
	{
		if(m_StructuralDirty || StructuralBusy() || m_CheckpointEvent || m_Revision < m_Catchup || HasQueuedTileWork())
		{
			m_Status = Localize("Wait for pending changes before saving.");
			return false;
		}
		auto &Layers = m_pMap->m_pGameGroup->m_vpLayers;
		auto vOriginal = Layers;
		std::erase_if(Layers, [&](const auto &pLayer) {
			return std::any_of(m_vLayers.begin(), m_vLayers.end(), [&](const SNativeLayer &Layer) {
				return Layer.m_pTiles == pLayer.get() && Layer.m_Added && Layer.m_Nonempty == 0;
			});
		});
		const bool Saved = m_pMap->Save(pFilename, [&](const char *pError) { Editor.ShowFileDialogError("%s", pError); });
		Layers = std::move(vOriginal);
		return Saved;
	}

	void CPanel::SwapRoomView(CEditor &Editor)
	{
		const std::array<unsigned char *, 7> apSettings{&Editor.m_TeleNumber, &Editor.m_TeleCheckpointNumber,
			&Editor.m_SpeedupForce, &Editor.m_SpeedupMaxSpeed, &Editor.m_SwitchNumber, &Editor.m_SwitchDelay, &Editor.m_TuningNumber};
		for(size_t i = 0; i < apSettings.size(); ++i)
			std::swap(*apSettings[i], m_aRoomTileSettings[i]);
		std::swap(Editor.m_SpeedupAngle, m_RoomSpeedupAngle);
		std::swap(Editor.m_pBrush, m_pBrush);
		static_assert(std::extent_v<decltype(CEditor::m_apSavedBrushes)> == std::tuple_size_v<decltype(m_aSavedBrushes)>);
		for(size_t i = 0; i < m_aSavedBrushes.size(); ++i)
			std::swap(Editor.m_apSavedBrushes[i], m_aSavedBrushes[i]);
		std::swap(Editor.m_ShowPicker, m_Picker);
		std::swap(Editor.m_ShowPickerToggle, m_PickerToggle);
		std::swap(Editor.m_Mode, m_RoomMode);
		const auto ExtraEditor = static_cast<CEditor::EExtraEditor>(m_RoomExtraEditor);
		m_RoomExtraEditor = Editor.m_ActiveExtraEditor;
		Editor.m_ActiveExtraEditor = ExtraEditor;
	}

	int CPanel::EditorVisual(const CEditor &Editor)
	{
		return (Editor.m_BrushColorEnabled ? 1 : 0) |
		       (static_cast<int>(Editor.m_ShowTileInfo) << 1) |
		       (Editor.m_ShowEnvelopePreview ? 8 : 0) |
		       (g_Config.m_EdAlignQuads ? 16 : 0) |
		       (g_Config.m_EdShowQuadsRect ? 32 : 0) |
		       (g_Config.m_EdLayerSelector ? 64 : 0) |
		       (g_Config.m_EdShowIngameEntities ? 128 : 0);
	}

	void CPanel::ApplyVisual(CEditor &Editor, int Value)
	{
		Editor.m_BrushColorEnabled = (Value & 1) != 0;
		Editor.m_ShowTileInfo = static_cast<CEditor::EShowTile>((Value >> 1) & 3);
		Editor.m_ShowEnvelopePreview = (Value & 8) != 0;
		g_Config.m_EdAlignQuads = (Value & 16) != 0;
		g_Config.m_EdShowQuadsRect = (Value & 32) != 0;
		g_Config.m_EdLayerSelector = (Value & 64) != 0;
		g_Config.m_EdShowIngameEntities = (Value & 128) != 0;
	}

	bool CPanel::ReadVisual(const json_value &Visual)
	{
		int Version, Mask, Value;
		if(!ReadInteger(Visual["version"], 0, 2147483647, Version) || !ReadInteger(Visual["mask"], 0, 255, Mask) ||
			!ReadInteger(Visual["value"], 0, 255, Value) || (Value & ~Mask) || (Value & 6) == 6 || ((Mask & 6) && (Mask & 6) != 6))
			return false;
		if(Version >= m_VisualVersion)
		{
			m_VisualVersion = Version;
			m_VisualMask = Mask;
			m_VisualValue = Value;
		}
		return true;
	}

	void CPanel::BeginFrame(CEditor &Editor)
	{
		if(!m_Open || !m_pMap)
			return;
		Editor.m_pMultimappingRenderMap = m_pMap.get();
		m_Rendering = true;
		m_LocalCursor.reset();
		SwapRoomView(Editor);
		if(m_VisualVersion >= 0)
		{
			m_VisualOffline = EditorVisual(Editor);
			const int Shared = (m_VisualOffline & ~m_VisualMask) | m_VisualValue;
			const int Posted = (Shared & ~m_VisualPostedMask) | m_VisualPostedValue;
			m_VisualFrame = (Posted & ~m_VisualPendingMask) | m_VisualPendingValue;
			ApplyVisual(Editor, m_VisualFrame);
			m_VisualApplied = true;
		}
		Editor.MapView()->UpdateMouseWorld();
		if(Editor.Map()->m_EnvelopeEvaluator.m_Animate)
			Editor.Map()->m_EnvelopeEvaluator.m_AnimateTime = Editor.Client()->GlobalTime() - Editor.Map()->m_EnvelopeEvaluator.m_AnimateStart;
	}

	void CPanel::EndFrame(CEditor &Editor)
	{
		if(!Editor.Ui()->MouseButton(0))
		{
			m_LastStamp.clear();
			m_StampSources.clear();
			m_ActiveGesture = 0;
		}
		if(m_Rendering)
		{
			if(m_VisualApplied)
			{
				const int Visual = EditorVisual(Editor);
				int Modified = Visual ^ m_VisualFrame;
				if(Modified & 6)
					Modified |= 6;
				if(m_Online)
				{
					m_VisualPendingMask |= Modified;
					m_VisualPendingValue = (m_VisualPendingValue & ~Modified) | (Visual & Modified);
				}
				ApplyVisual(Editor, m_VisualOffline);
				m_VisualApplied = false;
			}
			if(m_Online)
				UpdatePresence(Editor);
			Editor.MapView()->ResetMouseDeltaWorld();
			SwapRoomView(Editor);
			Editor.m_pMultimappingRenderMap = nullptr;
			m_Rendering = false;
		}
		if(m_ForgetAfterRender)
		{
			m_ForgetAfterRender = false;
			Forget();
		}
	}

	bool CPanel::HideLayer(const CLayer &Layer) const
	{
		return Layer.IsEntitiesLayer() && std::any_of(m_vLayers.begin(), m_vLayers.end(), [&](const SNativeLayer &Item) { return Item.m_pTiles == &Layer && Item.m_Added && Item.m_Nonempty == 0; });
	}

	float CPanel::MenuHeight() const
	{
		if(m_pConnect || m_pMapRequest || !m_StageFile.empty())
			return 70.0f;
		const float Extra = m_RecoveryDraft.empty() ? 0.0f : 28.0f;
		if(m_Online)
			return 106.0f + 13.0f * m_vPeers.size() + Extra;
		return 112.0f + Extra;
	}

	void CPanel::Tick(CEditor &Editor)
	{
		const bool WasOnline = m_Online;
		Update(Editor);
		if(m_Online && !WasOnline)
		{
			ResetSoundPreview(Editor, Editor.Map());
			m_Open = true;
			m_CodeInput.Deactivate();
			Editor.Ui()->ClosePopupMenus();
			Editor.Ui()->SetActiveItem(nullptr);
			Editor.m_pContainerPanned = nullptr;
			Editor.m_RenderLayersState.Reset();
		}
		if(Editor.Ui()->IsPopupOpen(&m_Menu))
			Editor.Ui()->SetPopupMenuHeight(&m_Menu, std::min(MenuHeight(), Editor.Ui()->Screen()->h - 24.0f));
		else
			m_CodeInput.Deactivate();
	}
}

namespace Multimapping
{
	std::shared_ptr<IHttpRequest> CPanel::PostPresence(CEditor &Editor, int Activity, std::optional<ivec2> Cursor, int VisualMask, int VisualValue)
	{
		std::string Body = "{\"name\":" + JsonString(g_Config.m_PlayerName) + ",\"activity\":" + std::to_string(Activity) +
				   ",\"serial\":" + std::to_string(++m_ActivitySerial);
		if(Cursor)
			Body += ",\"cursor\":{\"x\":" + std::to_string(Cursor->x) + ",\"y\":" + std::to_string(Cursor->y) + "}";
		if(VisualMask)
			Body += ",\"visual\":{\"mask\":" + std::to_string(VisualMask) + ",\"value\":" + std::to_string(VisualValue) + "}";
		Body += '}';
		return Request(Editor, Path("presence"), Body.c_str(), 8192);
	}

	void CPanel::UpdateTesting(CEditor &Editor)
	{
		if(m_Open && m_Online)
			UpdatePresence(Editor, true);
	}

	void CPanel::ReturnFromTesting(CEditor &Editor)
	{
		if(!m_Open || !m_Online)
			return;
		Disconnect(Localize("Synchronizing…"));
		Connect(Editor, EConnect::RESUME);
	}

	void CPanel::UpdatePresence(CEditor &Editor, bool Testing)
	{
		const auto Now = time_get();
		const auto Freq = time_freq();
		if(m_pPing && m_pPing->Done())
		{
			m_PingMs = Status(m_pPing) == 204 ? m_pPing->ResponseLatencyMs() : -1;
			m_pPing.reset();
		}
		if(!m_pPing && Now >= m_NextPing)
		{
			m_pPing = Request(Editor, SERVER_PING_PATH, nullptr, 0);
			m_NextPing = Now + 2 * Freq;
		}
		if(m_pPresencePost && m_pPresencePost->Done())
		{
			if(Testing && Status(m_pPresencePost) == 403)
			{
				Disconnect(Localize("Room connection lost. Reconnect to keep pending changes."));
				return;
			}
			const int Code = Status(m_pPresencePost);
			bool Confirmed = Code == 204 && m_VisualPostedMask == 0;
			if(Code == 200 && m_VisualPostedMask)
			{
				CJson Ack(m_pPresencePost->ResultJson(), &json_value_free);
				Confirmed = Ack && ReadVisual(*Ack);
			}
			if(!Confirmed)
			{
				m_VisualPendingValue |= m_VisualPostedValue & ~m_VisualPendingMask;
				m_VisualPendingMask |= m_VisualPostedMask;
				m_LastActivity = -1;
				m_NextPresencePost = Now + Freq / 2;
			}
			m_VisualPostedMask = m_VisualPostedValue = 0;
			m_pPresencePost.reset();
		}
		if(m_pPresencePoll && m_pPresencePoll->Done())
		{
			auto Poll = std::move(m_pPresencePoll);
			CJson pJson(Status(Poll) == 200 ? Poll->ResultJson() : nullptr, &json_value_free);
			int Version;
			if(pJson && ReadInteger((*pJson)["version"], 0, 2147483647, Version))
			{
				ReadVisual((*pJson)["visual"]);
				const auto &Peers = (*pJson)["peers"];
				if(Peers.type == json_array && Peers.u.array.length <= PEER_COLORS.size())
				{
					std::vector<SPeer> vPeers;
					for(const auto *pPeer : Peers.u.array)
					{
						const auto &Id = (*pPeer)["id"];
						const auto &Name = (*pPeer)["name"];
						int Activity, Slot;
						if(Id.type != json_string || Id.u.string.length != 64 || !CRoom::IsToken(Id.u.string.ptr, 64) ||
							Name.type != json_string || Name.u.string.length > 32 ||
							!ReadInteger((*pPeer)["activity"], ACTIVITY_MAPPING, ACTIVITY_TESTING, Activity) ||
							!ReadInteger((*pPeer)["slot"], 0, PEER_COLORS.size() - 1, Slot))
							continue;
						const auto &Cursor = (*pPeer)["cursor"];
						ivec2 Position;
						const bool HasCursor = Activity == ACTIVITY_MAPPING &&
								       ReadInteger(Cursor["x"], -MAX_CURSOR_COORD, MAX_CURSOR_COORD, Position.x) &&
								       ReadInteger(Cursor["y"], -MAX_CURSOR_COORD, MAX_CURSOR_COORD, Position.y);
						vPeers.push_back({Id.u.string.ptr, Name.u.string.ptr, Activity, Slot, HasCursor ? std::optional(Position) : std::nullopt});
					}
					m_vPeers = std::move(vPeers);
					m_PresenceVersion = Version;
					m_LastPresence = Now;
				}
			}
			else
				m_NextPresencePoll = Now + Freq / 2;
		}
		if(m_LastPresence && Now - m_LastPresence > 5 * Freq)
			m_vPeers.clear();
		if(!m_pPresencePoll && Now >= m_NextPresencePoll)
		{
			m_pPresencePoll = Request(Editor, Path("presence?after=") + std::to_string(m_PresenceVersion), nullptr, 8192);
			m_NextPresencePoll = Now + Freq / 30;
		}

		const auto Act = Testing ? ACTIVITY_TESTING : StructuralBusy() || m_StructuralDirty || m_Revision < m_Catchup || m_CheckpointEvent ? ACTIVITY_SYNC :
						      Editor.m_ShowPicker                                                                          ? ACTIVITY_PICKER :
						      Editor.Ui()->IsPopupOpen(&m_Menu)                                                            ? ACTIVITY_ROOM_MENU :
						      Editor.m_Dialog != DIALOG_NONE || Editor.Ui()->IsPopupOpen()                                 ? ACTIVITY_DIALOG :
						      Editor.m_ActiveExtraEditor == CEditor::EXTRAEDITOR_ENVELOPES                                 ? ACTIVITY_ENVELOPES :
						      Editor.m_ActiveExtraEditor == CEditor::EXTRAEDITOR_SERVER_SETTINGS                           ? ACTIVITY_SETTINGS :
						      static_cast<IEngineGraphics *>(Editor.Graphics())->WindowActive() == 0                       ? ACTIVITY_AWAY :
																		     ACTIVITY_MAPPING;
		const auto Cursor = Act == ACTIVITY_MAPPING ? m_LocalCursor : std::nullopt;
		if(m_pPresencePost || Now < m_NextPresencePost ||
			(!m_VisualPendingMask && Act == m_LastActivity && Cursor == m_SentCursor && Now < m_NextPresence))
			return;
		m_LastActivity = Act;
		m_SentCursor = Cursor;
		m_NextPresence = Now + 2 * Freq;
		m_NextPresencePost = Now + Freq / 30;
		m_pPresencePost = PostPresence(Editor, Act, Cursor, m_VisualPendingMask, m_VisualPendingValue);
		if(m_pPresencePost)
		{
			m_VisualPostedMask = std::exchange(m_VisualPendingMask, 0);
			m_VisualPostedValue = std::exchange(m_VisualPendingValue, 0);
		}
	}

	void CPanel::RenderCursors(CEditor &Editor, const CUIRect &View)
	{
		if(!m_Online || StructuralBusy() || m_CheckpointEvent || m_Revision < m_Catchup || !m_pMap->m_pGameGroup || View.w <= 0.0f || View.h <= 0.0f)
			return;
		const auto Mapping = m_pMap->m_pGameGroup->Mapping();
		if(!(Mapping.Width() > 0.0f && Mapping.Height() > 0.0f))
			return;
		const auto *pScreen = Editor.Ui()->Screen();
		if(Editor.Ui()->MouseHovered(&View))
		{
			const float X = CURSOR_SCALE * (Mapping.m_TopLeft.x + Mapping.Width() * Editor.Ui()->MouseX() / pScreen->w);
			const float Y = CURSOR_SCALE * (Mapping.m_TopLeft.y + Mapping.Height() * Editor.Ui()->MouseY() / pScreen->h);
			if(std::abs(X) <= MAX_CURSOR_COORD && std::abs(Y) <= MAX_CURSOR_COORD)
				m_LocalCursor = ivec2(round_to_int(X), round_to_int(Y));
		}
		if(std::none_of(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) { return Peer.m_Id != m_Member && Peer.m_Cursor; }))
			return;
		auto *pGraphics = Editor.Graphics();
		Editor.Ui()->ClipEnable(&View);
		for(const auto &Peer : m_vPeers)
		{
			if(Peer.m_Id == m_Member || !Peer.m_Cursor)
				continue;
			const float X = (Peer.m_Cursor->x / CURSOR_SCALE - Mapping.m_TopLeft.x) / Mapping.Width() * pScreen->w;
			const float Y = (Peer.m_Cursor->y / CURSOR_SCALE - Mapping.m_TopLeft.y) / Mapping.Height() * pScreen->h;
			if(!(X >= View.x && X < View.x + View.w && Y >= View.y && Y < View.y + View.h))
				continue;

			const ColorRGBA Color = PEER_COLORS[Peer.m_Slot];
			pGraphics->WrapClamp();
			pGraphics->TextureSet(Editor.m_aCursorTextures[CEditor::CURSOR_NORMAL]);
			pGraphics->QuadsBegin();
			pGraphics->SetColor(Color);
			const IGraphics::CQuadItem Quad(X, Y, 16.0f, 16.0f);
			pGraphics->QuadsDrawTL(&Quad, 1);
			pGraphics->QuadsEnd();
			pGraphics->WrapNormal();
			const CUIRect Name{X + 12.0f, Y - 2.0f, 120.0f, 12.0f};
			Editor.TextRender()->TextColor(Color.r, Color.g, Color.b, 1.0f);
			Editor.Ui()->DoLabel(&Name, Peer.m_Name.c_str(), 8.0f, TEXTALIGN_ML);
			Editor.TextRender()->TextColor(1, 1, 1, 1);
		}
		Editor.Ui()->ClipDisable();
	}

	void CPanel::MenuButton(CEditor &Editor, CUIRect View)
	{
		if(!Editor.DoButton_Env(&m_aButtons[11], Localize("MultiMapping"), m_Online ? 1 : 0, &View,
			   Localize("Collaborate on a map in real-time."), ColorRGBA(0.62f, 0.28f, 0.95f, 1.0f), IGraphics::CORNER_ALL))
			return;
		if(Editor.Ui()->IsPopupOpen(&m_Menu))
		{
			Editor.Ui()->ClosePopupMenu(&m_Menu);
			return;
		}
		const auto *pScreen = Editor.Ui()->Screen();
		const float Width = std::min(240.0f, pScreen->w);
		const float Height = std::min(MenuHeight(), View.y - pScreen->y - 4.0f);
		if(Height > 0)
			Editor.Ui()->DoPopupMenu(&m_Menu, std::clamp(View.x, pScreen->x, pScreen->x + pScreen->w - Width),
				View.y - Height - 2.0f, Width, Height, &Editor, Popup);
	}

	CUi::EPopupMenuFunctionResult CPanel::Popup(void *pContext, CUIRect View, bool Active)
	{
		auto &Editor = *static_cast<CEditor *>(pContext);
		return Editor.m_MultimappingPanel.RenderPopup(Editor, View);
	}

	CUi::EPopupMenuFunctionResult CPanel::RenderPopup(CEditor &Editor, CUIRect View)
	{
		auto *pUi = Editor.Ui();
		CUIRect Row;
		View.Margin(6.0f, &View);
		const auto Label = [&](const char *pText, float Height = 14.0f, int Align = TEXTALIGN_ML) {
			View.HSplitTop(Height, &Row, &View);
			SLabelProperties Props;
			Props.m_MaxWidth = Row.w;
			Props.m_EllipsisAtEnd = true;
			pUi->DoLabel(&Row, pText, 10.0f, Align, Props);
		};
		const auto Button = [&](int Id, const char *pText) {
			View.HSplitTop(15.0f, &Row, &View);
			View.HSplitTop(2.0f, nullptr, &View);
			return Editor.DoButton_Editor(&m_aButtons[Id], pText, 0, &Row, BUTTONFLAG_LEFT, nullptr);
		};

		const auto LabelRecovery = [&] {
			if(!m_RecoveryDraft.empty())
			{
				Label(Localize("Local copy of conflicting edit:"));
				Label(m_RecoveryDraft.c_str());
			}
		};

		Label(Localize("MultiMapping"), 16.0f, TEXTALIGN_MC);
		View.HSplitTop(4.0f, nullptr, &View);
		if(m_pConnect || m_pMapRequest || !m_StageFile.empty())
		{
			Label(m_Status.c_str());
			if(m_StageFile.empty() && Button(0, Localize("Cancel")))
			{
				Disconnect(Localize("Connection cancelled."));
				return CUi::POPUP_CLOSE_CURRENT;
			}
			return CUi::POPUP_KEEP_OPEN;
		}
		if(!m_pMap || !CRoom::IsToken(m_RoomCode, 32))
		{
			if(Button(6, Localize("Create room")))
				Connect(Editor, EConnect::CREATE);
			View.HSplitTop(4.0f, nullptr, &View);
			Label(Localize("Join room:"));
			View.HSplitTop(16.0f, &Row, &View);
			Editor.DoEditBox(&m_CodeInput, &Row, 10.0f);
			View.HSplitTop(3.0f, nullptr, &View);
			if(Button(7, Localize("Connect")))
			{
				m_JoinCode = NormalizeJoinCode(m_CodeInput.GetString());
				Connect(Editor, EConnect::JOIN);
			}
			Label(m_Status.empty() ? Localize("Enter room code to join.") : m_Status.c_str());
			return CUi::POPUP_KEEP_OPEN;
		}
		if(!m_Online)
		{
			Label(m_Status.empty() ? Localize("Disconnected") : m_Status.c_str());
			LabelRecovery();
			if(Button(4, Localize("Reconnect")))
				Connect(Editor, EConnect::RESUME);
			if(Button(5, m_ConfirmForget ? Localize("Discard and leave") : Localize("Forget room")))
			{
				if(m_ConfirmForget || (!m_StructuralDirty && !HasQueuedTileWork()))
				{
					Pause(Editor);
					m_ForgetAfterRender = true;
					return CUi::POPUP_CLOSE_CURRENT;
				}
				m_ConfirmForget = true;
				m_Status = Localize("Unconfirmed changes will be lost. Click again to discard them.");
			}
			if(m_Open && Button(0, Localize("Back to editor")))
			{
				Pause(Editor);
				return CUi::POPUP_CLOSE_CURRENT;
			}
			return CUi::POPUP_KEEP_OPEN;
		}

		View.HSplitTop(16.0f, &Row, &View);
		CUIRect Room, Copy;
		Row.VSplitRight(51.0f, &Room, &Copy);
		char aCode[80];
		str_format(aCode, sizeof(aCode), "%s: %s", Localize("Room"), m_InviteCode.c_str());
		pUi->DoLabel(&Room, aCode, 9.0f, TEXTALIGN_ML);
		if(Editor.DoButton_Editor(&m_aButtons[1], Localize("Copy"), 0, &Copy, BUTTONFLAG_LEFT, Localize("Copy room code")))
			Editor.Input()->SetClipboardText(m_InviteCode.c_str());
		char aInfo[92];
		const bool HasOther = std::any_of(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) { return Peer.m_Id != m_Member; });
		str_format(aInfo, sizeof(aInfo), "%s: %d/8", Localize("Players"), std::max(1, int(m_vPeers.size())));
		Label(aInfo);
		str_format(aInfo, sizeof(aInfo), "%s: %s", Localize("Role"), m_Creator ? Localize("Owner") : Localize("Joiner"));
		Label(aInfo);
		for(const auto &Peer : m_vPeers)
		{
			View.HSplitTop(12.0f, &Row, &View);
			CUIRect Dot;
			Row.VSplitLeft(12.0f, &Dot, &Row);
			Dot.Margin(2.0f, &Dot);
			Dot.Draw(PEER_COLORS[Peer.m_Slot], IGraphics::CORNER_ALL, 2.0f);
			const char *pState = ActivityLabel(Peer.m_Activity);
			str_format(aInfo, sizeof(aInfo), "%s%s  %s", Peer.m_Name.empty() ? Localize("Player") : Peer.m_Name.c_str(),
				Peer.m_Id == m_Member ? Localize(" (You)") : "", pState);
			SLabelProperties Props;
			Props.m_MaxWidth = Row.w;
			Props.m_EllipsisAtEnd = true;
			pUi->DoLabel(&Row, aInfo, 9.0f, TEXTALIGN_ML, Props);
		}
		Label(StructuralBusy() || m_Revision < m_Catchup || m_CheckpointEvent ? Localize("Synchronizing…") :
			HasOther                                                      ? Localize("Connected!") :
											Localize("Waiting for partner…"),
			15.0f, TEXTALIGN_MC);
		LabelRecovery();
		if(Button(3, Localize("Disconnect")))
		{
			if(m_StructuralDirty || HasQueuedTileWork())
				m_Status = Localize("Wait for pending changes before leaving.");
			else
			{
				Request(Editor, Path("leave"), "{}", 1024);
				Pause(Editor, false);
				m_ForgetAfterRender = true;
				return CUi::POPUP_CLOSE_CURRENT;
			}
		}
		return CUi::POPUP_KEEP_OPEN;
	}

	void CPanel::RenderStatus(CEditor &Editor, CUIRect View)
	{
		char aInfo[200];
		CUIRect Ping;
		View.VSplitLeft(2.0f, nullptr, &View);
		if(m_Online)
		{
			View.VSplitLeft(47.0f, &Ping, &View);
			ColorRGBA Color{0.6f, 0.6f, 0.6f, 1};
			if(m_PingMs >= 0)
			{
				str_format(aInfo, sizeof(aInfo), "%d ms", m_PingMs);
				Color = m_PingMs < 100 ? ColorRGBA{0.3f, 1, 0.5f, 1} :
					m_PingMs < 300 ? ColorRGBA{1, 0.8f, 0.2f, 1} :
							 ColorRGBA{1, 0.3f, 0.3f, 1};
			}
			else
				str_copy(aInfo, "-- ms");
			Editor.TextRender()->TextColor(Color);
			Editor.Ui()->DoLabel(&Ping, aInfo, 10.0f, TEXTALIGN_ML);
			Editor.TextRender()->TextColor(1, 1, 1, 1);
			if(Editor.Ui()->MouseHovered(&Ping))
				str_copy(Editor.m_aTooltip, Localize("Round-trip time to the Multimapping server."));
		}
		const bool HasOther = std::any_of(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) { return Peer.m_Id != m_Member; });
		const char *pStatus = !m_Status.empty() ? m_Status.c_str() : !m_Online                                               ? Localize("Disconnected") :
								     StructuralBusy() || m_Revision < m_Catchup || m_CheckpointEvent ? Localize("Synchronizing…") :
								     HasOther                                                        ? Localize("Connected!") :
																       Localize("Waiting for partner…");
		const auto PeerActivity = std::find_if(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) {
			return Peer.m_Id != m_Member && Peer.m_Activity != ACTIVITY_MAPPING;
		});
		str_format(aInfo, sizeof(aInfo), "%s%s%s", pStatus,
			PeerActivity == m_vPeers.end() ? "" : "  ·  ", PeerActivity == m_vPeers.end() ? "" : ActivityLabel(PeerActivity->m_Activity));
		SLabelProperties Props;
		Props.m_MaxWidth = View.w;
		Props.m_EllipsisAtEnd = true;
		Editor.Ui()->DoLabel(&View, aInfo, 10.0f, TEXTALIGN_ML, Props);
	}

}
