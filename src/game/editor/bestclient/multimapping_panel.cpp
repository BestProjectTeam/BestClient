#include "multimapping_panel.h"

#include <base/hash.h>
#include <base/io.h>
#include <base/secure.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/external/json-parser/json.h>
#include <engine/http.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <game/editor/editor.h>
#include <game/editor/mapitems/image.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace Multimapping
{
	namespace
	{
		constexpr int MAX_PENDING = 8;
		constexpr int MANIFEST_LIMIT = 16 * 1024;
		constexpr int MAP_LIMIT = 8 * 1024 * 1024;
		constexpr int DECODE_LIMIT = 64 * 1024 * 1024;
		constexpr int MAX_MAP_CELLS = 4 * 1024 * 1024;
		constexpr int MAX_SIDE = 2048;
		constexpr int MAX_LAYERS = 128;
		constexpr int ROTATION_FLAGS = TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE;
		constexpr const char *MAP_FOLDER = "maps/multimapping";
		using CJson = std::unique_ptr<json_value, decltype(&json_value_free)>;

		int Status(const std::shared_ptr<IHttpRequest> &pRequest)
		{
			return pRequest->State() == EHttpState::DONE ? pRequest->StatusCode() : 0;
		}

		bool ReadInteger(const json_value &Value, int Min, int Max, int &Dest)
		{
			if(Value.type != json_integer || Value.u.integer < Min || Value.u.integer > Max)
				return false;
			Dest = static_cast<int>(Value.u.integer);
			return true;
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
			case 1: return Localize("Selecting tileset…");
			case 2: return Localize("Room menu");
			case 3: return Localize("Synchronizing…");
			case 4: return Localize("Editing map draft…");
			default: return Localize("Mapping");
			}
		}

		bool IsBetaOrigin(std::string_view Url)
		{
			if(!Url.starts_with("https://"))
				return false;
			const auto Domain = Url.substr(8);
			if(Domain.empty() || Domain.size() > 100 || Domain.front() == '.' || Domain.back() == '.' || Domain.find('.') == Domain.npos)
				return false;
			return std::all_of(Domain.begin(), Domain.end(), [](char c) {
				return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
			});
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

		bool CheckMap(IStorage *pStorage, const char *pFile, std::string &StatusText)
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
				if(pImage->m_External || pImage->m_Version != 1)
				{
					StatusText = Localize("Embed external images before starting a room.");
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
					StatusText = Localize("Embed external sounds before starting a room.");
					return false;
				}
			}
			Reader.GetType(MAPITEMTYPE_LAYER, &Start, &Count);
			int64_t Cells = 0;
			for(int i = Start; i < Start + Count; ++i)
			{
				const int Size = Reader.GetItemSize(i);
				if(Size < static_cast<int>(sizeof(CMapItemLayer)))
					return false;
				const auto *pLayer = static_cast<const CMapItemLayer *>(Reader.GetItem(i));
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
		const std::string Url = m_ServerUrl + "/v2/native-rooms" + Path;
		std::shared_ptr<IHttpRequest> pRequest = !Binary.empty() ? HttpPost(Url.c_str(), reinterpret_cast<const unsigned char *>(Binary.data()), Binary.size()) :
							 pJson           ? HttpPostJson(Url.c_str(), pJson) :
									   HttpGet(Url.c_str());
		pRequest->AllowHttp(m_ServerUrl == "http://127.0.0.1:17834");
		pRequest->FollowRedirects(false);
		pRequest->DirectConnection(true);
		pRequest->FailOnErrorStatus(false);
		pRequest->LogProgress(HTTPLOG::NONE);
		pRequest->Timeout({1000, (!Binary.empty() || Limit >= MAP_LIMIT) ? 40000 : 7000, 0, 0});
		pRequest->MaxResponseSize(Limit);
		pRequest->HeaderString("Authorization", ("Bearer " + m_Secret).c_str());
		if(!m_DeploymentKey.empty())
			pRequest->HeaderString("X-Multimapping-Key", m_DeploymentKey.c_str());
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
		if(Action != EConnect::CREATE && !CRoom::IsToken(m_RoomCode, 32))
		{
			m_Status = Localize("Enter a valid room code.");
			return;
		}
		if(m_Secret.empty())
		{
			const char *pUrl = std::getenv("BC_MULTIMAPPING_URL");
			const char *pKey = std::getenv("BC_MULTIMAPPING_KEY");
			if(pUrl && *pUrl)
			{
				if(!IsBetaOrigin(pUrl) || !pKey || !CRoom::IsToken(pKey, 64))
				{
					m_Status = Localize("Private rooms need an HTTPS origin and deployment key.");
					return;
				}
				m_ServerUrl = pUrl;
				m_DeploymentKey = pKey;
			}
			else
			{
				m_ServerUrl = "http://127.0.0.1:17834";
				m_DeploymentKey.clear();
			}
			m_Secret = Token();
			m_Member = Hash(m_Secret);
		}
		m_ConfirmForget = false;
		if(Action != EConnect::RESUME)
			m_Creator = Action == EConnect::CREATE;
		m_Connect = Action;
		if(Action == EConnect::CREATE)
		{
			if(std::any_of(Editor.Map()->m_vpImages.begin(), Editor.Map()->m_vpImages.end(), [](const auto &pImage) { return pImage->m_External; }))
			{
				m_Status = Localize("Embed external images before starting a room.");
				return;
			}
			Editor.Storage()->CreateFolder(MAP_FOLDER, IStorage::TYPE_SAVE);
			m_StageFile = std::string(MAP_FOLDER) + "/.seed-" + Token() + ".map";
			if(!Editor.Map()->Save(m_StageFile.c_str(), [&](const char *pError) { m_Status = pError; }))
				m_StageFile.clear();
			else
				m_Status = Localize("Preparing a copy of this map…");
			return;
		}
		const std::string Target = Action == EConnect::JOIN ? Path("join") : Path("resume?after=") + std::to_string(m_Revision);
		m_pConnect = Request(Editor, Target, "{}", 32 * 1024);
		m_Status = m_pConnect ? Localize("Connecting…") : Localize("HTTP is unavailable.");
	}

	void CPanel::Disconnect(const char *pReason)
	{
		for(auto *pSlot : {&m_pConnect, &m_pMapRequest, &m_pPoll, &m_pSubmit, &m_pCheckpoint, &m_pPresencePoll, &m_pPresencePost})
		{
			if(*pSlot)
				(*pSlot)->Abort();
			pSlot->reset();
		}
		m_CheckpointEvent.reset();
		m_vPeers.clear();
		m_Echoes.clear();
		m_LastEcho.clear();
		m_PresenceVersion = m_PingMs = m_LastActivity = -1;
		m_ProbeStart = m_NextPresence = m_NextPoll = m_NextProbe = m_LastPresence = 0;
		m_ProbePeer.clear();
		m_Online = false;
		m_Accepted = false;
		m_ConfirmForget = false;
		m_Status = pReason;
	}

	void CPanel::Pause(CEditor &Editor)
	{
		if(!m_Open && !m_pConnect && !m_pMapRequest && m_StageFile.empty() && !m_pPresencePoll && !m_pPresencePost)
			return;
		if(!m_StageFile.empty())
			m_Connect = EConnect::CANCELLED;
		Editor.Ui()->ClosePopupMenu(&m_Menu);
		m_CodeInput.Deactivate();
		if(Editor.m_pContainerPanned == Editor.MapView())
			Editor.m_pContainerPanned = nullptr;
		if(Editor.Ui()->CheckActiveItem(Editor.MapView()))
			Editor.Ui()->SetActiveItem(nullptr);
		if(m_pMap)
			m_pMap->m_MapViewState.m_ActiveOp = CMapView::EActiveOp::NONE;
		m_Picker = m_PickerToggle = m_ConfirmForget = false;
		FlushStroke();
		Disconnect(Localize("Room paused. Reconnect to continue."));
		m_Open = false;
	}

	void CPanel::Forget()
	{
		Disconnect("");
		m_RoomCode.clear();
		m_Secret.clear();
		m_ServerUrl.clear();
		m_DeploymentKey.clear();
		m_Member.clear();
		m_MapHash.clear();
		m_Manifest.clear();
		m_DraftPath.clear();
		m_CheckpointBody.clear();
		m_DraftBase = -1;
		m_CodeInput.Clear();
		m_vLayers.clear();
		m_pBrush.reset();
		m_pMap.reset();
		m_Preview.clear();
		m_vUndo.clear();
		m_GameId = m_FrontId = 0;
		m_Pending.clear();
		m_Stroke = {};
		m_Revision = m_Catchup = m_ActiveLayer = 0;
		m_NextSequence = 1;
	}

	bool CPanel::LoadSeed(CEditor &Editor, std::string_view Data)
	{
		IStorage &Storage = *Editor.Storage();
		if(Data.empty() || Data.size() > MAP_LIMIT)
			return false;
		const bool Host = m_Connect == EConnect::CREATE;
		const std::string Digest = Hash(Data);
		if(!Host && m_MapHash != Digest)
			return false;
		Storage.CreateFolder(MAP_FOLDER, IStorage::TYPE_SAVE);
		const std::string Path = std::string(MAP_FOLDER) + "/.load-" + Token() + ".map";
		auto File = Storage.OpenFile(Path.c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const bool Wrote = io_write(File, Data.data(), Data.size()) == Data.size();
		const bool Closed = io_close(File) == 0;
		m_Status = Localize("This map cannot be opened in a room.");
		auto pMap = std::make_unique<CEditorMap>(&Editor);
		bool Warning = false;
		const bool Loaded = Wrote && Closed && CheckMap(&Storage, Path.c_str(), m_Status) &&
				    pMap->Load(Path.c_str(), IStorage::TYPE_SAVE, [&](const char *pError) {
					    m_Status = pError;
					    Warning = true;
				    });
		Storage.RemoveFile(Path.c_str(), IStorage::TYPE_SAVE);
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
				if(Kind == DECORATIVE && (pTiles->m_Image < 0 || pTiles->m_Readonly || pTiles->m_AutoAutomapper || pTiles->m_LiveGameTiles))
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
		m_ActiveLayer = FirstDecor == m_vLayers.end() ? m_GameId - 1 : int(FirstDecor - m_vLayers.begin());
		m_pMap->SelectLayer(m_vLayers[m_ActiveLayer].m_Layer, m_vLayers[m_ActiveLayer].m_Group);
		m_pMap->m_MapViewState.m_Zoom.SetValue(170.0f);
		auto *pTiles = m_vLayers.front().m_pTiles;
		m_pMap->m_MapViewState.m_WorldOffset = vec2(pTiles->m_Width * 16.0f, pTiles->m_Height * 16.0f);
		m_MapHash = Digest;
		m_Manifest = std::move(Manifest);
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
		if(m_Connect != EConnect::CREATE && Code != m_RoomCode)
			return false;
		if(m_Connect == EConnect::RESUME && (m_MapHash != MapHash || m_Manifest != Manifest || Revision < m_Revision))
			return false;
		m_RoomCode = Code;
		m_MapHash = MapHash;
		m_Manifest = std::move(Manifest);
		m_Catchup = Revision;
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

	void CPanel::Undo()
	{
		if(!m_Online || m_CheckpointEvent || m_Revision < m_Catchup || !m_Pending.empty() || !m_Stroke.Empty())
			return;
		if(m_vUndo.empty())
		{
			m_Status = Localize("No personal room edits to undo.");
			return;
		}
		SOperation Op;
		Op.m_Kind = "native_undo";
		Op.m_Id = 1;
		Op.m_Version = m_vUndo.back();
		m_Pending.push_back(std::move(Op));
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
			if(!CRoom::ReadRecord(*Root.u.array.values[i], Record) || Record.m_Revision != m_Revision + int(i) + 1 ||
				(Record.m_Operation.m_Kind != "native_patch" && Record.m_Operation.m_Kind != "native_undo" && Record.m_Operation.m_Kind != "native_checkpoint"))
				return false;
			if(Record.m_Operation.m_Kind == "native_checkpoint" && i + 1 != Root.u.array.length)
				return false;
			Cells += Record.m_Operation.m_vPatch.size();
			if(Cells > 1024)
				return false;
			for(const auto &Cell : Record.m_Operation.m_vPatch)
			{
				if(size_t(Cell.m_Layer) > m_vLayers.size())
					return false;
				const auto &Layer = m_vLayers[Cell.m_Layer - 1];
				if(Cell.m_X >= Layer.m_pTiles->m_Width || Cell.m_Y >= Layer.m_pTiles->m_Height ||
					(Record.m_Operation.m_Kind != "native_undo" && !ValidTile(Layer.m_Kind, Cell.m_Value)))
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
				if(Op.m_Kind == "native_patch")
					m_vUndo.push_back(Record.m_Revision);
				else
					std::erase(m_vUndo, Op.m_Version);
				if(!m_Pending.empty())
					m_Pending.pop_front();
				++m_NextSequence;
				m_Accepted = false;
			}
		}
		m_pMap->OnModify();
		RestorePreview();
		return true;
	}

	bool CPanel::ApplyCheckpoint(CEditor &Editor, std::string_view Body)
	{
		if(!m_CheckpointEvent || Body.size() < 4)
			return false;
		size_t MetaSize = 0;
		for(int i = 0; i < 4; ++i)
			MetaSize = (MetaSize << 8) | static_cast<unsigned char>(Body[i]);
		if(MetaSize == 0 || MetaSize > MANIFEST_LIMIT || MetaSize > Body.size() - 4)
			return false;
		const auto Bytes = Body.substr(4 + MetaSize);
		CPanel Check;
		Check.m_Connect = EConnect::CREATE;
		if(Hash(Bytes) != m_CheckpointEvent->m_Operation.m_Name || !Check.LoadSeed(Editor, Bytes) ||
			Body.substr(4, MetaSize) != Check.m_Manifest)
			return false;

		const SRecord &Rec = *m_CheckpointEvent;
		const bool Own = Rec.m_Member == m_Member && Rec.m_Sequence == m_NextSequence;
		const bool Dropped = !Own && (!m_Pending.empty() || !m_Stroke.Empty());
		if(Own)
		{
			++m_NextSequence;
			m_DraftBase = -1;
			m_DraftPath.clear();
		}
		if(m_pSubmit)
			m_pSubmit->Abort();
		m_pSubmit.reset();
		m_Accepted = false;
		m_Preview.clear();
		m_Pending.clear();
		m_Stroke = {};
		m_CheckpointBody.clear();
		m_vUndo.clear();
		m_Revision = Rec.m_Revision;
		m_CheckpointEvent.reset();
		m_vLayers = std::move(Check.m_vLayers);
		m_pBrush.reset();
		m_pMap = std::move(Check.m_pMap);
		m_pBrush = std::move(Check.m_pBrush);
		m_ActiveLayer = Check.m_ActiveLayer;
		m_GameId = Check.m_GameId;
		m_FrontId = Check.m_FrontId;
		m_Picker = m_PickerToggle = false;
		Editor.m_pContainerPanned = nullptr;
		Editor.Ui()->SetActiveItem(nullptr);
		m_Status = Dropped ? Localize("Map structure changed. Pending strokes were not applied.") : Localize("Room map updated.");
		return true;
	}

	void CPanel::Update(CEditor &Editor)
	{
		if(!m_DraftUploadFile.empty() && !Editor.IsSaving(m_DraftUploadFile.c_str()))
		{
			std::string Bytes;
			const bool Read = ReadMap(*Editor.Storage(), m_DraftUploadFile, Bytes);
			Editor.Storage()->RemoveFile(m_DraftUploadFile.c_str(), IStorage::TYPE_SAVE);
			m_DraftUploadFile.clear();
			CPanel Check;
			Check.m_Connect = EConnect::CREATE;
			if(!Read)
				m_Status = Localize("Could not prepare the room map (8 MiB maximum).");
			else if(!Check.LoadSeed(Editor, Bytes))
				m_Status = Check.m_Status;
			else if(!m_Online || m_DraftBase != m_Revision || !m_Stroke.Empty() || !m_Pending.empty())
				m_Status = Localize("The room changed. Your offline draft was kept.");
			else
			{
				SOperation Op;
				Op.m_Kind = "native_checkpoint";
				Op.m_Id = 1;
				Op.m_Version = m_DraftBase;
				m_CheckpointBody = RequestBody(Check.m_Manifest, Bytes);
				m_Pending.push_back(std::move(Op));
			}
		}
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
					m_pMapRequest = Request(Editor, Path("map"), nullptr, MAP_LIMIT);
					m_Status = m_pMapRequest ? Localize("Downloading room map…") : Localize("HTTP is unavailable.");
				}
			}
			else
				m_Status = Code == 409 ? Localize("Room full or revision unavailable.") : Localize("Cannot connect to the room.");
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
				if(LoadSeed(Editor, {reinterpret_cast<const char *>(pData), Size}))
				{
					m_Online = true;
					m_Status.clear();
				}
			}
			if(!m_Online)
				Request(Editor, Path("leave"), "{}", 1024);
		}

		if(!m_Online)
			return;
		if(m_CheckpointEvent)
		{
			if(!m_pCheckpoint)
				m_pCheckpoint = Request(Editor, Path("checkpoint?rev=") + std::to_string(m_CheckpointEvent->m_Revision), nullptr, MAP_LIMIT + MANIFEST_LIMIT + 4);
			if(!m_pCheckpoint || !m_pCheckpoint->Done())
				return;
			auto pRequest = std::move(m_pCheckpoint);
			if(Status(pRequest) == 200)
			{
				unsigned char *pData;
				size_t Size;
				pRequest->Result(&pData, &Size);
				if(ApplyCheckpoint(Editor, {reinterpret_cast<const char *>(pData), Size}))
					return;
			}
			Disconnect(Localize("Could not verify the new room map. Reconnect to retry."));
			return;
		}
		if(m_pPoll && m_pPoll->Done())
		{
			auto pRequest = std::move(m_pPoll);
			CJson pJson(Status(pRequest) == 200 ? pRequest->ResultJson() : nullptr, &json_value_free);
			if(!pJson || !ApplyEvents(*pJson))
			{
				Disconnect(Localize("Room connection lost. Reconnect to keep pending changes."));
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
				if(Code == 200)
				{
					m_Accepted = true;
					m_Status.clear();
				}
				else if(Code == 409 || Code == 400)
				{
					if(m_Pending.front().m_Kind == "native_undo")
					{
						std::erase(m_vUndo, m_Pending.front().m_Version);
						m_Status = Localize("Cannot undo: another edit touched those tiles.");
					}
					else if(m_Pending.front().m_Kind == "native_checkpoint")
					{
						m_CheckpointBody.clear();
						m_Status = Localize("The room changed. Your offline draft was kept.");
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
		if(!m_pPoll)
			m_pPoll = Request(Editor, Path("events?after=") + std::to_string(m_Revision), nullptr, 192 * 1024);
		if(!m_Stroke.Empty() && time_get() - m_LastFlush >= time_freq() / 25)
			FlushStroke();
		if(!m_pSubmit && !m_Accepted && !m_Pending.empty() && m_Revision >= m_Catchup)
		{
			m_SubmitSequence = m_NextSequence;
			if(m_Pending.front().m_Kind == "native_checkpoint")
			{
				const std::string Target = Path("checkpoint?seq=") + std::to_string(m_SubmitSequence) +
							   "&after=" + std::to_string(m_Pending.front().m_Version);
				m_pSubmit = Request(Editor, Target, nullptr, 32 * 1024, m_CheckpointBody);
			}
			else
			{
				const std::string Json = m_Pending.front().Encode(m_SubmitSequence);
				m_pSubmit = Request(Editor, Path("ops"), Json.c_str(), 32 * 1024);
			}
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

	bool CPanel::AllowGrab(int Width, int Height)
	{
		if(Width <= 0 || Height <= 0 || int64_t(Width) * Height <= MAX_BATCH)
			return true;
		m_Status = Localize("Room brushes are limited to 256 tiles.");
		return false;
	}

	void CPanel::Paint(CLayerTiles &Layer, const CLayerTiles &Brush, vec2 Pos)
	{
		if(!m_Online || Layer.Editor()->Ui()->IsPopupOpen(&m_Menu) || m_CheckpointEvent || m_Revision < m_Catchup || !std::isfinite(Pos.x) || !std::isfinite(Pos.y) ||
			std::abs(Pos.x) > 10000000.0f || std::abs(Pos.y) > 10000000.0f || m_vLayers[m_ActiveLayer].m_pTiles != &Layer ||
			(!m_Pending.empty() && m_Pending.front().m_Kind == "native_checkpoint") ||
			!m_DraftUploadFile.empty() || LayerKind(Layer) != LayerKind(Brush) || !AllowGrab(Brush.m_Width, Brush.m_Height))
			return;
		const int Id = m_ActiveLayer + 1;
		const int Kind = m_vLayers[m_ActiveLayer].m_Kind;
		const bool Destructive = Layer.Editor()->m_BrushDrawDestructive || Brush.IsEmpty();
		const int StartX = Layer.ConvertX(Pos.x);
		const int StartY = Layer.ConvertY(Pos.y);
		for(int y = 0; y < Brush.m_Height; ++y)
			for(int x = 0; x < Brush.m_Width; ++x)
			{
				const int X = StartX + x, Y = StartY + y;
				if(X < 0 || X >= Layer.m_Width || Y < 0 || Y >= Layer.m_Height)
					continue;
				const STileValue Old = ReadTile(Layer, X, Y);
				const STileValue Tile = ReadTile(Brush, x, y, true);
				if((!Destructive && Layer.GetTile(X, Y).m_Index) || !ValidTile(Kind, Tile))
					continue;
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
						continue;
					aWrites = {{{m_GameId, X, Y, Game, OldGame}, {m_FrontId, X, Y, Front, OldFront}}};
					Count = 2;
				}
				else
				{
					if(Tile == Old)
						continue;
					aWrites[0] = {Id, X, Y, Tile, Old};
				}
				if(m_Stroke.m_vPatch.size() + Count > MAX_BATCH)
					FlushStroke();
				if(m_Stroke.m_vPatch.size() + Count > MAX_BATCH)
				{
					m_Status = Localize("Waiting for earlier changes. Release the brush and retry.");
					return;
				}
				if(m_Stroke.Empty())
				{
					m_Stroke.m_Id = 1;
					m_Stroke.m_Kind = "native_patch";
					m_Stroke.m_Version = m_Revision;
				}
				for(size_t i = 0; i < Count; ++i)
				{
					const auto &Write = aWrites[i];
					const auto Existing = std::find_if(m_Stroke.m_vPatch.begin(), m_Stroke.m_vPatch.end(), [&](const SPatchCell &C) {
						return C.m_Layer == Write.m_Layer && C.m_X == X && C.m_Y == Y;
					});
					if(Existing == m_Stroke.m_vPatch.end())
						m_Stroke.m_vPatch.push_back(Write);
					else
						Existing->m_Value = Write.m_Value;
					PreviewEdit(Write);
				}
			}
	}

	void CPanel::Export(CEditor &Editor, bool Draft)
	{
		if(!m_pMap || !m_Online || m_CheckpointEvent || m_Revision < m_Catchup || !m_Pending.empty() || !m_Stroke.Empty() || !m_ExportFile.empty())
			return;
		m_ExportFile = std::string(MAP_FOLDER) + "/room-r" + std::to_string(m_Revision) + "-" + Token().substr(0, 12) + ".map";
		auto &Layers = m_pMap->m_pGameGroup->m_vpLayers;
		auto vOriginal = Layers;
		std::erase_if(Layers, [&](const auto &pLayer) {
			return std::any_of(m_vLayers.begin(), m_vLayers.end(), [&](const SNativeLayer &L) {
				return L.m_pTiles == pLayer.get() && L.m_Added && L.m_Nonempty == 0;
			});
		});
		const bool Saved = m_pMap->Save(m_ExportFile.c_str(), [&](const char *pError) { m_Status = pError; });
		Layers = std::move(vOriginal);
		if(!Saved)
			m_ExportFile.clear();
		else
		{
			m_OpenDraftAfterSave = Draft;
			if(Draft)
				m_DraftBase = m_Revision;
			m_Status = Localize("Saving a copy…");
		}
	}

	void CPanel::PublishDraft(CEditor &Editor)
	{
		if(m_DraftBase < 0 || m_DraftPath != Editor.Map()->m_aFilename || !m_DraftUploadFile.empty() ||
			!m_Pending.empty() || !m_Stroke.Empty() || m_Revision < m_Catchup || m_Revision != m_DraftBase)
		{
			m_Status = Localize("Open the current room draft or start a fresh one. The old draft was kept.");
			return;
		}
		m_DraftUploadFile = std::string(MAP_FOLDER) + "/.draft-" + Token() + ".map";
		if(!Editor.Map()->Save(m_DraftUploadFile.c_str(), [&](const char *pError) { m_Status = pError; }))
			m_DraftUploadFile.clear();
		else
			m_Status = Localize("Preparing the room draft…");
	}

	void CPanel::RenderMap(CEditor &Editor, CUIRect View)
	{
		struct SRestore
		{
			CEditorMap *&m_pMap;
			bool &m_Rendering;
			~SRestore()
			{
				m_Rendering = false;
				m_pMap = nullptr;
			}
		};
		Editor.m_pMultimappingRenderMap = m_pMap.get();
		m_Rendering = true;
		SRestore Restore{Editor.m_pMultimappingRenderMap, m_Rendering};
		const std::array<unsigned char *, 7> apSettings{&Editor.m_TeleNumber, &Editor.m_TeleCheckpointNumber,
			&Editor.m_SpeedupForce, &Editor.m_SpeedupMaxSpeed, &Editor.m_SwitchNumber, &Editor.m_SwitchDelay, &Editor.m_TuningNumber};
		for(size_t i = 0; i < apSettings.size(); ++i)
			std::swap(*apSettings[i], m_aRoomTileSettings[i]);
		std::swap(Editor.m_SpeedupAngle, m_RoomSpeedupAngle);
		std::swap(Editor.m_pBrush, m_pBrush);
		std::swap(Editor.m_ShowPicker, m_Picker);
		std::swap(Editor.m_ShowPickerToggle, m_PickerToggle);
		Editor.RenderBackground(View, Editor.m_CheckerTexture, 32.0f, 1.0f);

		CUIRect ToolBox;
		View.VSplitLeft(std::min(std::max(Editor.m_ToolBoxWidth, 115.0f), View.w * 0.45f), &ToolBox, &View);
		Editor.MapView()->UpdateMouseWorld();
		Editor.UpdateBrushPicker();
		if(Editor.Ui()->MouseInside(&View) && !Editor.m_ShowPicker)
		{
			if(Editor.Input()->KeyPress(KEY_MOUSE_WHEEL_UP))
				Editor.MapView()->Zoom()->ScaleValue(0.9f);
			if(Editor.Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN))
				Editor.MapView()->Zoom()->ScaleValue(1.111111f);
		}
		Editor.MapView()->UpdateZoom();
		Editor.MapView()->Render(View);
		Editor.MapView()->ResetMouseDeltaWorld();

		ToolBox.Draw(ColorRGBA(0.10f, 0.10f, 0.10f, 0.92f), IGraphics::CORNER_NONE, 0);
		ToolBox.Margin(3.0f, &ToolBox);
		CUIRect Row;
		ToolBox.HSplitTop(17.0f, &Row, &ToolBox);
		Editor.Ui()->DoLabel(&Row, Localize("Room layers"), 10.0f, TEXTALIGN_ML);
		const int Kind = m_vLayers[m_ActiveLayer].m_Kind;
		const auto Option = [&](auto &Value, const char *pName, int Min, int Max) {
			CUIRect Field;
			ToolBox.HSplitBottom(16.0f, &ToolBox, &Field);
			ToolBox.HSplitBottom(2.0f, &ToolBox, nullptr);
			Value = Editor.UiDoValueSelector(&Value, &Field, pName, Value, Min, Max, 1, 1.0f,
					      Localize("Applies when you next pick a tile."))
					.m_Value;
		};
		if(Kind == TELE)
		{
			Option(Editor.m_TeleCheckpointNumber, Localize("Checkpoint"), 1, 255);
			Option(Editor.m_TeleNumber, Localize("Tele number"), 1, 255);
		}
		else if(Kind == SPEEDUP)
		{
			Option(Editor.m_SpeedupAngle, Localize("Angle"), 0, 359);
			Option(Editor.m_SpeedupMaxSpeed, Localize("Max speed"), 0, 255);
			Option(Editor.m_SpeedupForce, Localize("Force"), 1, 255);
		}
		else if(Kind == SWITCH)
		{
			Option(Editor.m_SwitchDelay, Localize("Delay"), 0, 255);
			Option(Editor.m_SwitchNumber, Localize("Switch number"), 1, 255);
		}
		else if(Kind == TUNE)
			Option(Editor.m_TuningNumber, Localize("Tune zone"), 1, 255);
		CScrollRegionParams Params;
		Params.m_ScrollUnit = 48.0f;
		m_Scroll.Begin(&ToolBox, &Params);
		int Group = -1;
		for(size_t i = 0; i < m_vLayers.size(); ++i)
		{
			const auto &Layer = m_vLayers[i];
			if(Group != Layer.m_Group)
			{
				Group = Layer.m_Group;
				ToolBox.HSplitTop(15.0f, &Row, &ToolBox);
				if(m_Scroll.AddRect(Row))
				{
					char aGroupName[48];
					str_format(aGroupName, sizeof(aGroupName), "#%d %s", Group, m_pMap->m_vpGroups[Group]->m_aName);
					Editor.Ui()->DoLabel(&Row, aGroupName, 10.0f, TEXTALIGN_ML);
				}
			}
			ToolBox.HSplitTop(16.0f, &Row, &ToolBox);
			char aLayerLabel[48];
			const char *pName = Layer.m_pTiles->m_aName[0] ? Layer.m_pTiles->m_aName : (Layer.m_pTiles->m_Image >= 0 ? m_pMap->m_vpImages[Layer.m_pTiles->m_Image]->m_aName : Layer.m_pTiles->TypeName());
			str_format(aLayerLabel, sizeof(aLayerLabel), "%d  %s", Layer.m_Layer + 1, pName);
			if(m_Scroll.AddRect(Row) && Editor.DoButton_Editor(Layer.m_pTiles, aLayerLabel, int(i) == m_ActiveLayer,
							    &Row, BUTTONFLAG_LEFT, Localize("Select room tile layer")))
			{
				FlushStroke();
				m_ActiveLayer = i;
				m_pMap->SelectLayer(Layer.m_Layer, Layer.m_Group);
				Editor.m_pBrush->Clear();
			}
		}
		m_Scroll.End();
		std::swap(Editor.m_ShowPickerToggle, m_PickerToggle);
		std::swap(Editor.m_ShowPicker, m_Picker);
		std::swap(Editor.m_pBrush, m_pBrush);
		std::swap(Editor.m_SpeedupAngle, m_RoomSpeedupAngle);
		for(size_t i = 0; i < apSettings.size(); ++i)
			std::swap(*apSettings[i], m_aRoomTileSettings[i]);
	}

	void CPanel::Tick(CEditor &Editor)
	{
		const bool WasOnline = m_Online;
		Update(Editor);
		if(m_Online && !WasOnline)
		{
			m_Open = true;
			m_CodeInput.Deactivate();
		}
		if(m_Online || (!m_DraftPath.empty() && m_pMap && !m_pConnect && CRoom::IsToken(m_RoomCode, 32)))
			UpdatePresence(Editor);
		if(Editor.Ui()->IsPopupOpen(&m_Menu))
		{
			const float Height = m_Online ? 140.0f + 12.0f * m_vPeers.size() + (m_DraftBase >= 0 ? 17.0f : 0.0f) :
					     m_pMap   ? 120.0f :
							88.0f;
			Editor.Ui()->SetPopupMenuHeight(&m_Menu, std::min(Height, Editor.Ui()->Screen()->h - 24.0f));
		}
		else
			m_CodeInput.Deactivate();
		if(!m_ExportFile.empty() && !Editor.IsSaving(m_ExportFile.c_str()))
		{
			auto File = Editor.Storage()->OpenFile(m_ExportFile.c_str(), IOFLAG_READ, IStorage::TYPE_SAVE);
			if(File)
			{
				io_close(File);
				m_Status = std::string(Localize("Saved: ")) + m_ExportFile;
				if(m_OpenDraftAfterSave)
				{
					m_DraftPath = std::move(m_ExportFile);
					m_ExportFile.clear();
					m_OpenDraftAfterSave = false;
					Pause(Editor);
					Editor.Load(m_DraftPath.c_str(), IStorage::TYPE_SAVE);
					return;
				}
			}
			else
				m_Status = Localize("Could not save the room map.");
			m_OpenDraftAfterSave = false;
			m_ExportFile.clear();
		}
	}
}

namespace Multimapping
{
	void CPanel::UpdatePresence(CEditor &Editor)
	{
		const auto Now = time_get();
		const auto Freq = time_freq();
		if(m_pPresencePost && m_pPresencePost->Done())
		{
			if(Status(m_pPresencePost) != 204)
				m_ProbeStart = 0;
			m_pPresencePost.reset();
		}
		if(m_pPresencePoll && m_pPresencePoll->Done())
		{
			auto Poll = std::move(m_pPresencePoll);
			CJson pJson(Status(Poll) == 200 ? Poll->ResultJson() : nullptr, &json_value_free);
			int Version;
			if(pJson && ReadInteger((*pJson)["version"], 0, 2147483647, Version))
			{
				const auto &Peers = (*pJson)["peers"];
				const auto &Probes = (*pJson)["probes"];
				if(Peers.type == json_array && Peers.u.array.length <= 8 && Probes.type == json_array && Probes.u.array.length <= 8)
				{
					std::vector<SPeer> vPeers;
					for(const auto *pPeer : Peers.u.array)
					{
						const auto &Id = (*pPeer)["id"];
						const auto &Name = (*pPeer)["name"];
						int Activity, Slot;
						if(Id.type != json_string || Id.u.string.length != 64 || !CRoom::IsToken(Id.u.string.ptr, 64) ||
							Name.type != json_string || Name.u.string.length > 32 ||
							!ReadInteger((*pPeer)["activity"], 0, 4, Activity) || !ReadInteger((*pPeer)["slot"], 0, 7, Slot))
							continue;
						vPeers.push_back({Id.u.string.ptr, Name.u.string.ptr, Activity, Slot});
					}
					m_vPeers = std::move(vPeers);
					m_PresenceVersion = Version;
					m_LastPresence = Now;
					for(const auto *pProbe : Probes.u.array)
					{
						const auto &Id = (*pProbe)["id"];
						int Nonce;
						if(Id.type == json_string && Id.u.string.length == 64 && CRoom::IsToken(Id.u.string.ptr, 64) &&
							ReadInteger((*pProbe)["nonce"], 1, 1000000000, Nonce) && m_LastEcho[Id.u.string.ptr] != Nonce)
						{
							m_LastEcho[Id.u.string.ptr] = Nonce;
							m_Echoes[Id.u.string.ptr] = Nonce;
						}
					}
					std::erase_if(m_LastEcho, [&](const auto &Item) {
						return std::none_of(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) { return Peer.m_Id == Item.first; });
					});
					int Pong;
					if(m_ProbeStart && ReadInteger((*pJson)["pong"], 1, 1000000000, Pong) && Pong == m_ProbeNonce)
					{
						m_PingMs = static_cast<int>((Now - m_ProbeStart) * 1000 / Freq);
						m_ProbeStart = 0;
					}
				}
			}
			else
				m_NextPoll = Now + Freq / 2;
		}
		if(m_LastPresence && Now - m_LastPresence > 5 * Freq)
		{
			m_vPeers.clear();
			m_Echoes.clear();
			m_LastEcho.clear();
			m_PingMs = -1;
		}
		if(m_ProbeStart && Now - m_ProbeStart > 5 * Freq)
		{
			m_ProbeStart = 0;
			m_PingMs = -1;
		}
		if(!m_pPresencePoll && Now >= m_NextPoll)
			m_pPresencePoll = Request(Editor, Path("presence?after=") + std::to_string(m_PresenceVersion), nullptr, 8192);

		const int Act = !m_Online ? 4 : m_Revision < m_Catchup || m_CheckpointEvent ? 3 :
					Editor.Ui()->IsPopupOpen(&m_Menu)                   ? 2 :
					m_Picker                                            ? 1 :
											      0;
		const auto Other = std::find_if(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) { return Peer.m_Id != m_Member; });
		const std::string Target = Other == m_vPeers.end() ? "" : Other->m_Id;
		if(Target != m_ProbePeer)
		{
			m_ProbePeer = Target;
			m_PingMs = -1;
			m_ProbeStart = 0;
			m_NextProbe = 0;
		}
		const bool Probe = m_Online && !Target.empty() && !m_ProbeStart && Now >= m_NextProbe;
		if(m_pPresencePost || (!Probe && m_Echoes.empty() && Act == m_LastActivity && Now < m_NextPresence))
			return;
		if(Probe)
		{
			m_ProbeNonce = m_ProbeNonce % 1000000000 + 1;
			m_ProbeStart = Now;
			m_NextProbe = Now + 2 * Freq;
		}
		std::string Body = "{\"name\":" + JsonString(g_Config.m_PlayerName) + ",\"activity\":" + std::to_string(Act) +
				   ",\"target\":" + JsonString(Probe ? Target : "") + ",\"nonce\":" + std::to_string(Probe ? m_ProbeNonce : 0) + ",\"echoes\":[";
		bool First = true;
		for(const auto &[Peer, Nonce] : m_Echoes)
		{
			if(!First)
				Body += ',';
			Body += "{\"id\":" + JsonString(Peer) + ",\"nonce\":" + std::to_string(Nonce) + '}';
			First = false;
		}
		Body += "]}";
		m_Echoes.clear();
		m_LastActivity = Act;
		m_NextPresence = Now + 2 * Freq;
		m_pPresencePost = Request(Editor, Path("presence"), Body.c_str(), 8192);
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
		const float Height = std::min(m_Online ? 140.0f + 12.0f * m_vPeers.size() + (m_DraftBase >= 0 ? 17.0f : 0.0f) :
					      m_pMap   ? 120.0f :
							 88.0f,
			View.y - pScreen->y - 4.0f);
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

		Label(Localize("MultiMapping"), 16.0f, TEXTALIGN_MC);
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
			View.HSplitTop(16.0f, &Row, &View);
			CUIRect Code, Join;
			Row.VSplitRight(80.0f, &Code, &Join);
			pUi->DoEditBox(&m_CodeInput, &Code, 10.0f);
			if(Editor.DoButton_Editor(&m_aButtons[7], Localize("Join room"), 0, &Join, BUTTONFLAG_LEFT, nullptr))
			{
				m_RoomCode = m_CodeInput.GetString();
				Connect(Editor, EConnect::JOIN);
			}
			Label(m_Status.empty() ? Localize("Enter room code to join.") : m_Status.c_str());
			return CUi::POPUP_KEEP_OPEN;
		}
		if(!m_Online)
		{
			Label(m_Status.empty() ? Localize("Disconnected") : m_Status.c_str());
			if(Button(4, Localize("Reconnect")))
				Connect(Editor, EConnect::RESUME);
			if(Button(5, m_ConfirmForget ? Localize("Discard and leave") : Localize("Forget room")))
			{
				if(m_ConfirmForget || (m_Pending.empty() && m_Stroke.Empty()))
				{
					Pause(Editor);
					Forget();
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
		pUi->DoLabel(&Room, m_RoomCode.c_str(), 9.0f, TEXTALIGN_ML);
		if(Editor.DoButton_Editor(&m_aButtons[1], Localize("Copy"), 0, &Copy, BUTTONFLAG_LEFT, Localize("Copy room code")))
			Editor.Input()->SetClipboardText(m_RoomCode.c_str());
		char aInfo[92];
		const bool HasOther = std::any_of(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) { return Peer.m_Id != m_Member; });
		str_format(aInfo, sizeof(aInfo), "%s: %d/8   %s: %s", Localize("Players"), std::max(1, int(m_vPeers.size())),
			Localize("Role"), m_Creator ? Localize("Owner") : Localize("Joiner"));
		Label(aInfo);
		static const std::array<ColorRGBA, 8> s_aColors{
			ColorRGBA{0.20f, 0.80f, 1.00f, 0.85f}, ColorRGBA{1.00f, 0.55f, 0.10f, 0.85f},
			ColorRGBA{1.00f, 0.25f, 0.75f, 0.85f}, ColorRGBA{0.35f, 0.90f, 0.25f, 0.85f},
			ColorRGBA{1.00f, 0.90f, 0.15f, 0.85f}, ColorRGBA{0.65f, 0.35f, 1.00f, 0.85f},
			ColorRGBA{1.00f, 0.25f, 0.25f, 0.85f}, ColorRGBA{0.90f, 0.90f, 0.90f, 0.85f}};
		for(const auto &Peer : m_vPeers)
		{
			View.HSplitTop(12.0f, &Row, &View);
			CUIRect Dot;
			Row.VSplitLeft(12.0f, &Dot, &Row);
			Dot.Margin(2.0f, &Dot);
			Dot.Draw(s_aColors[Peer.m_Slot], IGraphics::CORNER_ALL, 2.0f);
			const char *pState = ActivityLabel(Peer.m_Activity);
			str_format(aInfo, sizeof(aInfo), "%s%s  %s", Peer.m_Name.empty() ? Localize("Player") : Peer.m_Name.c_str(),
				Peer.m_Id == m_Member ? Localize(" (You)") : "", pState);
			SLabelProperties Props;
			Props.m_MaxWidth = Row.w;
			Props.m_EllipsisAtEnd = true;
			pUi->DoLabel(&Row, aInfo, 9.0f, TEXTALIGN_ML, Props);
		}
		Label(m_Revision < m_Catchup || m_CheckpointEvent ? Localize("Synchronizing…") :
			HasOther                                  ? Localize("Connected!") :
								    Localize("Waiting for partner…"),
			15.0f, TEXTALIGN_MC);
		if(Button(2, Localize("Save copy")))
			Export(Editor);
		if(Button(8, Localize("Undo my edit")))
			Undo();
		if(Button(9, Localize("Edit map draft")))
			Export(Editor, true);
		if(m_DraftBase >= 0 && Button(10, Localize("Apply draft")))
			PublishDraft(Editor);
		if(Button(3, Localize("Disconnect")) && m_ExportFile.empty() && m_DraftUploadFile.empty())
		{
			if(!m_Pending.empty() || !m_Stroke.Empty())
				m_Status = Localize("Wait for pending changes before leaving.");
			else
			{
				Request(Editor, Path("leave"), "{}", 1024);
				Pause(Editor);
				Forget();
				return CUi::POPUP_CLOSE_CURRENT;
			}
		}
		return CUi::POPUP_KEEP_OPEN;
	}

	void CPanel::RenderStatus(CEditor &Editor, CUIRect View)
	{
		char aInfo[200];
		CUIRect Title, Ping;
		View.VSplitLeft(97.0f, &Title, &View);
		Editor.Ui()->DoLabel(&Title, Localize("MultiMapping"), 10.0f, TEXTALIGN_ML);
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
		}
		const bool HasOther = std::any_of(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) { return Peer.m_Id != m_Member; });
		const char *pStatus = !m_Status.empty() ? m_Status.c_str() : !m_Online                           ? Localize("Disconnected") :
								     m_Revision < m_Catchup || m_CheckpointEvent ? Localize("Synchronizing…") :
								     HasOther                                    ? Localize("Connected!") :
														   Localize("Waiting for partner…");
		const auto PeerActivity = std::find_if(m_vPeers.begin(), m_vPeers.end(), [&](const SPeer &Peer) {
			return Peer.m_Id != m_Member && Peer.m_Activity != 0;
		});
		if(m_Online)
			str_format(aInfo, sizeof(aInfo), "%s%s%s  |  %s %d  |  %s %d", pStatus,
				PeerActivity == m_vPeers.end() ? "" : "  ·  ", PeerActivity == m_vPeers.end() ? "" : ActivityLabel(PeerActivity->m_Activity),
				Localize("Revision"), m_Revision, Localize("Pending"), static_cast<int>(m_Pending.size()) + !m_Stroke.Empty());

		else
			str_copy(aInfo, pStatus);
		SLabelProperties Props;
		Props.m_MaxWidth = View.w;
		Props.m_EllipsisAtEnd = true;
		Editor.Ui()->DoLabel(&View, aInfo, 10.0f, TEXTALIGN_ML, Props);
	}

	void CPanel::Render(CEditor &Editor, CUIRect View)
	{
		auto *pUi = Editor.Ui();
		CUIRect Bar, Footer;
		View.HSplitTop(20.0f, &Bar, &View);
		View.HSplitBottom(16.0f, &View, &Footer);
		const bool PopupOpen = pUi->IsPopupOpen(&m_Menu);
		const auto Mouse = pUi->MousePos();
		const bool UiEnabled = pUi->Enabled();
		if(PopupOpen)
		{
			pUi->SetMousePos(vec2(-1.0f, -1.0f));
			pUi->SetEnabled(false);
		}
		if(m_pMap)
			RenderMap(Editor, View);
		pUi->SetMousePos(Mouse);
		pUi->SetEnabled(UiEnabled);
		pUi->MapScreen();
		Bar.Draw(ColorRGBA(0.10f, 0.10f, 0.10f, 0.98f), IGraphics::CORNER_NONE, 0);
		Footer.Draw(ColorRGBA(0.10f, 0.10f, 0.10f, 0.98f), IGraphics::CORNER_NONE, 0);
		Bar.VMargin(4.0f, &Bar);
		RenderStatus(Editor, Bar);
		CUIRect Menu, Instructions;
		Footer.VSplitRight(std::min(330.0f, Footer.w / 2), &Footer, nullptr);
		Footer.VSplitRight(std::min(110.0f, Footer.w), &Instructions, &Menu);
		MenuButton(Editor, Menu);
		pUi->DoLabel(&Instructions, Localize("Space: tile picker. Ctrl+Z: undo your edit."), 9.0f, TEXTALIGN_ML);
		if(!PopupOpen && Editor.Input()->ModifierIsPressed() && !Editor.Input()->ShiftIsPressed() && Editor.Input()->KeyPress(KEY_Z))
			Undo();
		if(!PopupOpen && pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE) && m_StageFile.empty() && !m_pConnect &&
			!m_pMapRequest && m_ExportFile.empty() && m_DraftUploadFile.empty())
			Pause(Editor);
		pUi->RenderPopupMenus();
	}
}
