#include "ddfile_viewer.h"

#include <base/bytes.h>
#include <base/fs.h>
#include <base/io.h>
#include <base/log.h>
#include <base/mem.h>
#include <base/net.h>
#include <base/process.h>
#include <base/secure.h>
#include <base/time.h>

#include <engine/engine.h>
#include <engine/external/json-parser/json.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/datafile.h>
#include <engine/shared/jobs.h>
#include <engine/shared/packer.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/components/bestclient/ui_theme/style.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/gamecore.h>
#include <game/localization.h>

#if defined(CONF_PLATFORM_ANDROID)
#include <android/android_main.h>
#endif
#include <game/version.h>

#include <zlib.h>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <map>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

#if defined(CONF_FAMILY_WINDOWS)
#include <base/windows.h>

#include <windows.h>
// Need to include windows.h before wincrypt.h because the latter is missing the former include
#include <wincrypt.h>
#endif

namespace
{
	constexpr const char *PLAYER_DEMOS_API = "https://ddfile.tw/api/viewer-player-demos";
	constexpr const char *VIEWER_CONNECT_API = "https://ddfile.tw/api/viewer-connect";
	constexpr const char *VIEWER_DATA = "ddfile-viewer";
	constexpr const char *VIEWER_DEMOS = "demos/auto/viewer";
	constexpr const char *VIEWER_CACHE = "demos/auto/viewer/cache";
#if defined(CONF_FAMILY_WINDOWS)
	constexpr const char *VIEWER_DEVICE = "ddfile-viewer/access";
#endif
	constexpr int64_t MAX_DEMO_BYTES = 64 * 1024 * 1024;
	constexpr int64_t MAX_OFFICIAL_DEMO_BYTES = 128 * 1024 * 1024;
	constexpr float MAX_POSITION_DISTANCE = 3.0f * 32.0f;
	constexpr int SWITCH_MATCH_STEPS = 8;
	constexpr float SWITCH_MATCH_DISTANCE = SWITCH_MATCH_STEPS * 32.0f;
	constexpr int MAX_SCENE_COORDINATE = 1 << 23;

	const char *ProjectFromCommunity(const char *pCommunityId)
	{
		if(str_comp(pCommunityId, IServerBrowser::COMMUNITY_DDNET) == 0)
			return "DDNet";
		if(str_comp(pCommunityId, "kog") == 0)
			return "KoG";
		if(str_comp(pCommunityId, "ddrock") == 0)
			return "DDROCK";
		return nullptr;
	}

	std::string_view ReadArchiveProject(const json_value &Value)
	{
		if(Value.type != json_string)
			return {};
		const std::string_view Project(Value.u.string.ptr, Value.u.string.length);
		if(Project.size() > 32 || Project == "auto" || Project.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") != std::string_view::npos)
			return {};
		return Project;
	}

	bool IsViewerCacheFile(std::string_view Name)
	{
		if(!Name.starts_with("preview-"))
			return false;
		Name.remove_prefix(8);
		const bool Map = Name.starts_with("map-");
		if(Map)
			Name.remove_prefix(4);
		const auto TakeNumber = [&Name]() {
			const auto End = Name.find_first_not_of("0123456789");
			if(!End || End == std::string_view::npos)
				return false;
			Name.remove_prefix(End);
			return true;
		};
		if(!TakeNumber() || Name.front() != '-')
			return false;
		Name.remove_prefix(1);
		if(!TakeNumber())
			return false;
		if(Map)
			return Name == ".map";
		if(!Name.starts_with(".demo"))
			return false;
		Name.remove_prefix(Name.starts_with(".demo.gz") ? 8 : 5);
		if(Name.empty())
			return true;
		if(Name.front() != '.')
			return false;
		Name.remove_prefix(1);
		return TakeNumber() && Name == ".tmp";
	}

	bool ValidProof(std::string_view Proof)
	{
		return Proof.size() == 64 && Proof.find_first_not_of("0123456789abcdef") == std::string_view::npos;
	}

	std::string PlaybackTicket(const json_value &Json)
	{
		const json_value &Ticket = Json["ticket"];
		if(Ticket.type != json_string || Ticket.u.string.length == 0 || Ticket.u.string.length >= 2048)
			return {};
		const std::string_view Value(Ticket.u.string.ptr, Ticket.u.string.length);
		if(Value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") != std::string_view::npos)
			return {};
		return std::string(Value);
	}

	std::string ReadAccountName(const json_value &Json)
	{
		for(const json_value *pProfile : {&Json["account"], &Json["user"], &Json})
		{
			for(const char *pKey : {"nickname", "displayName", "username", "name"})
			{
				const auto &Name = (*pProfile)[pKey];
				if(Name.type != json_string || !Name.u.string.length || Name.u.string.length > 400 ||
					!std::cmp_equal(Name.u.string.length, str_length(Name.u.string.ptr)) || !str_utf8_check(Name.u.string.ptr))
					continue;
				char aName[401];
				str_copy(aName, Name.u.string.ptr);
				str_sanitize_cc(aName);
				str_utf8_trim_right(aName);
				const char *pName = str_utf8_skip_whitespaces(aName);
				if(pName[0])
					return pName;
			}
		}
		return {};
	}

	int BoardPlace(const json_value &Value)
	{
		if(Value.type != json_integer || Value.u.integer < 0 || Value.u.integer > 1000000000)
			return -1;
		return Value.u.integer;
	}

	const char *BoardName(int Rank, int TeamRank)
	{
		if(Rank >= 0 && TeamRank >= 0)
			return BcLocalize("Rank / TeamRank");
		if(TeamRank >= 0)
			return BcLocalize("TeamRank");
		return Rank >= 0 ? BcLocalize("Rank") : "";
	}

	void EvolveReplayCharacter(CNetObj_Character &Character, int Tick, CCollision &Collision)
	{
		const int64_t TicksToEvolve = static_cast<int64_t>(Tick) - Character.m_Tick;
		if(Character.m_Tick > 0 && TicksToEvolve > 0 && TicksToEvolve <= 3 * SERVER_TICK_SPEED &&
			static_cast<int64_t>(Character.m_HookTick) + TicksToEvolve <= std::numeric_limits<int>::max())
			CGameClient::EvolveCharacter(&Character, Tick, &Collision);
	}

	bool SameReplaySection(const CCollision &From, const CCollision &To, vec2 Position)
	{
		if(!From.GameLayer() || !To.GameLayer() || From.GetWidth() != To.GetWidth() || From.GetHeight() != To.GetHeight())
			return false;
		const int X = static_cast<int>(Position.x / 32.0f);
		const int Y = static_cast<int>(Position.y / 32.0f);
		if(Position.x < 0 || Position.y < 0 || X >= From.GetWidth() || Y >= From.GetHeight())
			return false;

		const auto TileAt = [](const auto *pTiles, int Index) {
			using TTile = std::remove_cvref_t<decltype(*pTiles)>;
			return pTiles ? pTiles[Index] : TTile{};
		};
		const auto Shape = [](CTile Tile) {
			if(Tile.m_Index >= TILE_TIME_CHECKPOINT_FIRST && Tile.m_Index <= TILE_TIME_CHECKPOINT_LAST)
				Tile.m_Index = TILE_AIR;
			return std::pair(Tile.m_Index, Tile.m_Index == TILE_AIR ? 0 : Tile.m_Flags);
		};
		constexpr int Radius = 4;
		for(int Row = std::max(0, Y - Radius); Row <= std::min(To.GetHeight() - 1, Y + Radius); ++Row)
		{
			for(int Col = std::max(0, X - Radius); Col <= std::min(To.GetWidth() - 1, X + Radius); ++Col)
			{
				const int Index = Row * To.GetWidth() + Col;
				const auto FromSpeed = TileAt(From.SpeedupLayer(), Index), ToSpeed = TileAt(To.SpeedupLayer(), Index);
				const auto FromSwitch = TileAt(From.SwitchLayer(), Index), ToSwitch = TileAt(To.SwitchLayer(), Index);
				const auto FromTune = TileAt(From.TuneLayer(), Index), ToTune = TileAt(To.TuneLayer(), Index);
				if(Shape(TileAt(From.GameLayer(), Index)) != Shape(TileAt(To.GameLayer(), Index)) ||
					Shape(TileAt(From.FrontLayer(), Index)) != Shape(TileAt(To.FrontLayer(), Index)) ||
					TileAt(From.TeleLayer(), Index).m_Type != TileAt(To.TeleLayer(), Index).m_Type ||
					std::tie(FromSpeed.m_Type, FromSpeed.m_Force, FromSpeed.m_MaxSpeed, FromSpeed.m_Angle) != std::tie(ToSpeed.m_Type, ToSpeed.m_Force, ToSpeed.m_MaxSpeed, ToSpeed.m_Angle) ||
					std::tie(FromSwitch.m_Type, FromSwitch.m_Number, FromSwitch.m_Flags, FromSwitch.m_Delay) != std::tie(ToSwitch.m_Type, ToSwitch.m_Number, ToSwitch.m_Flags, ToSwitch.m_Delay) ||
					std::tie(FromTune.m_Type, FromTune.m_Number) != std::tie(ToTune.m_Type, ToTune.m_Number))
					return false;
			}
		}
		return true;
	}

	int CheckpointAt(const CCollision &Collision, vec2 Position, int Previous, std::optional<vec2> From = std::nullopt)
	{
		if(!Collision.GameLayer())
			return Previous;
		if(From)
		{
			const float Distance = distance(*From, Position);
			if(Distance < MAX_POSITION_DISTANCE)
			{
				const int Samples = static_cast<int>(Distance / 16.0f);
				for(int Sample = 1; Sample <= Samples; ++Sample)
					Previous = CheckpointAt(Collision, mix(*From, Position, static_cast<float>(Sample) / (Samples + 1)), Previous);
			}
		}
		const int Index = Collision.GetPureMapIndex(Position);
		const int Checkpoint = std::max(Collision.IsTimeCheckpoint(Index), Collision.IsFrontTimeCheckpoint(Index));
		if(Checkpoint >= 0)
			return Checkpoint;
		const auto *pFront = Collision.FrontLayer();
		if(Collision.GameLayer()[Index].m_Index == TILE_START || (pFront && pFront[Index].m_Index == TILE_START))
			return -1;
		return Previous;
	}
}

class CDDFileViewer::CUnpackDemoJob : public IJob
{
	char m_aInput[IO_MAX_PATH_LENGTH];
	char m_aOutput[IO_MAX_PATH_LENGTH];
	bool m_Ready = false;
	bool m_TooLarge = false;
	bool m_KeepOutput = false;

	void Run() override
	{
		IOHANDLE Input = io_open(m_aInput, IOFLAG_READ);
		IOHANDLE Output = Input ? io_open(m_aOutput, IOFLAG_WRITE) : nullptr;
		if(Output)
		{
			m_Ready = Unpack(Input, Output);
			m_Ready = io_close(Output) == 0 && m_Ready;
		}
		if(Input)
			io_close(Input);
	}

	bool Unpack(IOHANDLE Input, IOHANDLE Output)
	{
		unsigned char aInput[64 * 1024];
		unsigned char aOutput[64 * 1024];
		z_stream Stream{};
		if(inflateInit2(&Stream, MAX_WBITS + 16) != Z_OK)
			return false;

		int Result = Z_OK;
		while(Result == Z_OK && State() != STATE_ABORTED)
		{
			if(Stream.avail_in == 0)
			{
				Stream.next_in = aInput;
				Stream.avail_in = io_read(Input, aInput, sizeof(aInput));
			}
			Stream.next_out = aOutput;
			Stream.avail_out = sizeof(aOutput);
			Result = inflate(&Stream, Z_NO_FLUSH);
			const unsigned Written = sizeof(aOutput) - Stream.avail_out;
			m_TooLarge = Stream.total_out > MAX_OFFICIAL_DEMO_BYTES;
			if(m_TooLarge || io_write(Output, aOutput, Written) != Written)
			{
				Result = Z_ERRNO;
				break;
			}
		}
		const bool Complete = Result == Z_STREAM_END && Stream.total_out > 0 && Stream.avail_in == 0 &&
				      io_read(Input, aInput, 1) == 0 && io_error(Input) == 0;
		inflateEnd(&Stream);
		return Complete;
	}

public:
	CUnpackDemoJob(IStorage &Storage, const char *pInput, const char *pOutput)
	{
		Abortable(true);
		Storage.GetCompletePath(IStorage::TYPE_SAVE, pInput, m_aInput, sizeof(m_aInput));
		Storage.GetCompletePath(IStorage::TYPE_SAVE, pOutput, m_aOutput, sizeof(m_aOutput));
	}

	~CUnpackDemoJob() override
	{
		(void)fs_remove(m_aInput);
		if(!m_KeepOutput)
			(void)fs_remove(m_aOutput);
	}

	bool TooLarge() const { return m_TooLarge; }

	bool TakeOutput()
	{
		m_KeepOutput = m_Ready;
		return m_Ready;
	}
};

class CDDFileViewer::CLocalDemosJob : public IJob
{
	struct CHeader
	{
		time_t m_Modified;
		CMapInfo m_Map;
	};
	using CHeaders = std::map<std::string, CHeader>;
	using CDimensions = std::map<std::string, ivec2, std::less<>>;
	IStorage &m_Storage;
	const CMapInfo m_Map;
	const ivec2 m_MapDimensions;
	CHeaders m_Previous;
	CHeaders m_Headers;
	CDimensions m_DimensionsByVersion;
	CDemoPlayer m_Reader{nullptr, nullptr, false};
	struct CRecording
	{
		std::string m_Path;
		int64_t m_Time;
		time_t m_Modified;
		CMapInfo m_Map;
		bool m_MapMatches;
	};
	std::vector<CRecording> m_vMatches;
	std::optional<std::vector<CArchiveRun>> m_Runs;
	static constexpr int64_t UNKNOWN_TIME = std::numeric_limits<int64_t>::max();

	static int64_t FinishTime(std::string_view Name, std::string_view Map, bool RaceDemo)
	{
		Name.remove_suffix(5);
		constexpr std::string_view DDFilePrefix = "ddfile_";
		if(!RaceDemo && Name.starts_with(DDFilePrefix) && Name.substr(DDFilePrefix.size()).starts_with(Map))
			Name.remove_prefix(DDFilePrefix.size());
		if(!Name.starts_with(Map))
			return UNKNOWN_TIME;
		Name.remove_prefix(Map.size());
		const bool Watch = !RaceDemo && Name.starts_with(" [");
		if(!Watch && !Name.starts_with('_'))
			return UNKNOWN_TIME;
		Name.remove_prefix(Watch ? 2 : 1);
		const int Precision = Watch ? 2 : 3;
		int Seconds, Millis;
		const char *pBegin = Name.data();
		const char *pEnd = pBegin + Name.size();
		const auto Whole = std::from_chars(pBegin, pEnd, Seconds);
		if(Whole.ec != std::errc{} || Seconds < 0 || pEnd - Whole.ptr <= Precision || *Whole.ptr != '.')
			return UNKNOWN_TIME;
		const char *pFractionEnd = Whole.ptr + 1 + Precision;
		const auto Fraction = std::from_chars(Whole.ptr + 1, pFractionEnd, Millis);
		if(Fraction.ec != std::errc{} || Whole.ptr[1] == '-' || Fraction.ptr != pFractionEnd)
			return UNKNOWN_TIME;
		const std::string_view Suffix(pFractionEnd, pEnd);
		if(Watch ? (!Suffix.starts_with(", ") || Suffix.find("] - ") == std::string_view::npos) :
			   (!Suffix.empty() && !Suffix.starts_with('_')))
			return UNKNOWN_TIME;
		return int64_t{Seconds} * 1000 + int64_t{Millis} * (Watch ? 10 : 1);
	}

	bool SameDimensions(const char *pPath, const CMapInfo &Map)
	{
		if(!Map.m_Size || Map.m_Size > MAX_DEMO_BYTES)
			return false;
		char aVersion[SHA256_MAXSTRSIZE];
		if(Map.m_Sha256)
			sha256_str(*Map.m_Sha256, aVersion, sizeof(aVersion));
		else
			str_format(aVersion, sizeof(aVersion), "%08x:%u", Map.m_Crc, Map.m_Size);
		if(const auto It = m_DimensionsByVersion.find(aVersion); It != m_DimensionsByVersion.end())
			return It->second == m_MapDimensions;

		CDemoHeader Header;
		CTimelineMarkers Markers;
		CMapInfo Embedded;
		IOHANDLE File;
		if(!m_Reader.GetDemoInfo(&m_Storage, pPath, IStorage::TYPE_SAVE, &Header, &Markers, &Embedded, &File))
			return false;
		if(Embedded.m_Size != Map.m_Size || Embedded.m_Sha256 != Map.m_Sha256 || Embedded.m_Crc != Map.m_Crc)
		{
			io_close(File);
			return false;
		}
		CDataFileReader Reader;
		if(!Reader.OpenMetadata(File, pPath, Map.m_Size))
			return false;
		int Start, Count;
		Reader.GetType(MAPITEMTYPE_LAYER, &Start, &Count);
		for(int Index = Start; Index < Start + Count; ++Index)
		{
			if(Reader.GetItemSize(Index) < (int)sizeof(CMapItemLayerTilemap_v2))
				continue;
			const auto *pTiles = static_cast<const CMapItemLayerTilemap_v2 *>(Reader.GetItem(Index));
			if(pTiles->m_Layer.m_Type == LAYERTYPE_TILES && (pTiles->m_Flags & TILESLAYERFLAG_GAME))
			{
				const ivec2 Size(pTiles->m_Width, pTiles->m_Height);
				m_DimensionsByVersion.emplace(aVersion, Size);
				return Size == m_MapDimensions;
			}
		}
		return false;
	}

	void ReadFile(std::string Path, time_t Modified, int64_t Time)
	{
		CMapInfo Map;
		const auto Previous = m_Previous.find(Path);
		if(Previous != m_Previous.end() && Previous->second.m_Modified == Modified)
			Map = Previous->second.m_Map;
		else
		{
			CDemoHeader Header;
			CTimelineMarkers Markers;
			if(!m_Reader.GetDemoInfo(&m_Storage, Path.c_str(), IStorage::TYPE_SAVE, &Header, &Markers, &Map) ||
				str_comp(Header.m_aNetversion, GAME_NETVERSION) != 0 || bytes_be_to_uint(Header.m_aLength) == 0)
				return;
		}
		m_Headers.emplace(Path, CHeader{Modified, Map});
		if(str_comp(Map.m_aName, m_Map.m_aName) == 0)
		{
			const bool MapMatches = Map.m_Sha256 ? Map.m_Sha256 == m_Map.m_Sha256 : Map.m_Crc == m_Map.m_Crc;
			if(MapMatches || SameDimensions(Path.c_str(), Map))
				m_vMatches.push_back({std::move(Path), Time, Modified, Map, MapMatches});
		}
	}

	void Scan(const char *pFolder, bool RaceDemos)
	{
		struct CScan
		{
			CLocalDemosJob &m_Job;
			const char *m_pFolder;
			bool m_RaceDemos;
		} Context{*this, pFolder, RaceDemos};
		m_Storage.ListDirectoryInfo(IStorage::TYPE_SAVE, pFolder, [](const CFsFileInfo *pInfo, int IsDir, int, void *pUser) {
			auto &Scan = *static_cast<CScan *>(pUser);
			if(Scan.m_Job.State() == IJob::STATE_ABORTED)
				return 1;
			const std::string_view Name = pInfo->m_pName;
			if(IsDir || Name.starts_with('.') || !Name.ends_with(".demo"))
				return 0;
			const int64_t Time = FinishTime(Name, Scan.m_Job.m_Map.m_aName, Scan.m_RaceDemos);
			if(Scan.m_RaceDemos ? Time == UNKNOWN_TIME : IsViewerCacheFile(Name))
				return 0;
			std::string Path = std::string(Scan.m_pFolder) + "/" + pInfo->m_pName;
			if(Path.size() < IO_MAX_PATH_LENGTH)
				Scan.m_Job.ReadFile(std::move(Path), pInfo->m_TimeModified, Time);
			return 0; }, &Context);
	}

	void Run() override
	{
		Scan("demos/auto/race", true);
		Scan(VIEWER_DEMOS, false);
		m_Previous.clear();
		const auto End = m_vMatches.begin() + std::min<size_t>(m_vMatches.size(), MAX_ARCHIVE_RUNS);
		const auto ByTime = [](const CRecording &Left, const CRecording &Right) {
			if(Left.m_Time != Right.m_Time)
				return Left.m_Time < Right.m_Time;
			if(Left.m_Modified != Right.m_Modified)
				return Left.m_Modified > Right.m_Modified;
			return Left.m_Path < Right.m_Path;
		};
		std::partial_sort(m_vMatches.begin(), End, m_vMatches.end(), [&](const CRecording &Left, const CRecording &Right) {
			return Left.m_MapMatches != Right.m_MapMatches ? Left.m_MapMatches : ByTime(Left, Right);
		});
		std::sort(m_vMatches.begin(), End, ByTime);
		m_Runs.emplace();
		for(auto It = m_vMatches.begin(); It != End; ++It)
		{
			auto &Run = m_Runs->emplace_back();
			const std::string_view Path = It->m_Path;
			const auto Name = Path.substr(Path.rfind('/') + 1);
			str_format(Run.m_aName, sizeof(Run.m_aName), "%.*s", static_cast<int>(Name.size() - 5), Name.data());
			Run.m_LocalPath = std::move(It->m_Path);
			Run.m_LocalMap = It->m_Map;
			Run.m_MapMatches = It->m_MapMatches;
		}
		m_vMatches.clear();
	}

public:
	CLocalDemosJob(IStorage &Storage, const CMapInfo &Map, ivec2 MapDimensions, CLocalDemosJob *pPrevious) :
		m_Storage(Storage),
		m_Map(Map),
		m_MapDimensions(MapDimensions),
		m_Previous(pPrevious ? std::move(pPrevious->m_Headers) : CHeaders{}),
		m_DimensionsByVersion(pPrevious ? std::move(pPrevious->m_DimensionsByVersion) : CDimensions{})
	{
		Abortable(true);
	}

	std::optional<std::vector<CArchiveRun>> TakeRuns() { return std::exchange(m_Runs, std::nullopt); }
};

void CDDFileViewer::CSeekRegion::Build(const CCollision &From, const CCollision &To, vec2 Position)
{
	m_aSteps.fill(-1);
	m_X = static_cast<int>(Position.x / 32.0f) - MAX_STEPS;
	m_Y = static_cast<int>(Position.y / 32.0f) - MAX_STEPS;
	if(!From.GameLayer() || !To.GameLayer() || From.GetWidth() != To.GetWidth() || From.GetHeight() != To.GetHeight() ||
		Position.x < 0 || Position.y < 0 ||
		m_X + MAX_STEPS >= To.GetWidth() || m_Y + MAX_STEPS >= To.GetHeight())
		return;

	const auto CanCross = [](const CCollision &Collision, int X, int Y) {
		const int Index = Y * Collision.GetWidth() + X;
		const int Tile = Collision.GetTileIndex(Index);
		const int Front = Collision.GetFrontTileIndex(Index);
		if(Tile == TILE_SOLID || Tile == TILE_NOHOOK || Tile == TILE_DEATH || Front == TILE_DEATH ||
			Tile == TILE_STOPA || Front == TILE_STOPA)
			return false;
		const auto *pTele = Collision.TeleLayer();
		const int Tele = pTele ? static_cast<int>(pTele[Index].m_Type) : TILE_AIR;
		return Tele != TILE_TELEIN && Tele != TILE_TELEINEVIL && Tele != TILE_TELECHECKIN && Tele != TILE_TELECHECKINEVIL;
	};
	const int Start = MAX_STEPS * SIDE + MAX_STEPS;
	std::array<int, SIDE * SIDE> aQueue;
	aQueue[0] = Start;
	m_aSteps[Start] = 0;
	int End = 1;
	constexpr ivec2 aDirections[] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
	for(int Begin = 0; Begin < End; ++Begin)
	{
		const int Index = aQueue[Begin];
		const int Steps = m_aSteps[Index] + 1;
		if(Steps > MAX_STEPS)
			break;
		for(const auto &Direction : aDirections)
		{
			const int Col = Index % SIDE + Direction.x;
			const int Row = Index / SIDE + Direction.y;
			const int X = m_X + Col;
			const int Y = m_Y + Row;
			if(Col < 0 || Col >= SIDE || Row < 0 || Row >= SIDE ||
				X < 0 || X >= To.GetWidth() || Y < 0 || Y >= To.GetHeight())
				continue;
			const int Next = Row * SIDE + Col;
			if(m_aSteps[Next] >= 0 || !CanCross(To, X, Y) || (&From != &To && !CanCross(From, X, Y)))
				continue;
			m_aSteps[Next] = Steps;
			aQueue[End++] = Next;
		}
	}
}

int CDDFileViewer::CSeekRegion::Steps(vec2 Position) const
{
	const int Col = static_cast<int>(Position.x / 32.0f) - m_X;
	const int Row = static_cast<int>(Position.y / 32.0f) - m_Y;
	return Position.x >= 0 && Position.y >= 0 && Col >= 0 && Col < SIDE && Row >= 0 && Row < SIDE ?
		       m_aSteps[Row * SIDE + Col] :
		       -1;
}

struct CDDFileViewer::CReplayMap
{
	IStorage &m_Storage;
	char m_aPath[IO_MAX_PATH_LENGTH] = "";
	std::unique_ptr<IMap> m_pMap = CreateMap();
	CLayers m_Layers;
	CCollision m_Collision;

	explicit CReplayMap(IStorage &Storage) :
		m_Storage(Storage)
	{
	}

	~CReplayMap()
	{
		m_pMap.reset();
		if(m_aPath[0])
			m_Storage.RemoveFile(m_aPath, IStorage::TYPE_SAVE);
	}
};

class CDDFileViewer::CIndexDemoJob : public IJob
{
	IStorage &m_Storage;
	char m_aPath[IO_MAX_PATH_LENGTH];
	char m_aAbsolutePath[IO_MAX_PATH_LENGTH];
	bool m_KeepFile = false;
	bool m_PrepareMap;
	std::shared_ptr<const CDemoPlayer::CFileIndex> m_pIndex;
	std::unique_ptr<CReplayMap> m_pReplayMap;

	void Run() override
	{
		const auto Start = std::chrono::steady_clock::now();
		auto pPlayer = std::make_unique<CDemoPlayer>(nullptr, nullptr, false);
		if(pPlayer->Load(&m_Storage, m_aPath, IStorage::TYPE_SAVE, nullptr, this) == 0)
		{
			if(m_PrepareMap && State() != STATE_ABORTED)
				m_pReplayMap = LoadReplayMap(m_Storage, *pPlayer, *pPlayer->GetMapInfo());
			m_pIndex = std::make_shared<CDemoPlayer::CFileIndex>(pPlayer->TakeFileIndex());
			pPlayer->Stop();
			log_debug("ddfile/viewer", "indexed replay in %.0f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count());
		}
	}

public:
	CIndexDemoJob(IStorage &Storage, const char *pPath, bool KeepFile = false, bool PrepareMap = false) :
		m_Storage(Storage),
		m_KeepFile(KeepFile),
		m_PrepareMap(PrepareMap)
	{
		Abortable(true);
		str_copy(m_aPath, pPath);
		m_Storage.GetCompletePath(IStorage::TYPE_SAVE, pPath, m_aAbsolutePath, sizeof(m_aAbsolutePath));
	}

	~CIndexDemoJob() override
	{
		if(!m_KeepFile)
			(void)fs_remove(m_aAbsolutePath);
	}

	std::shared_ptr<const CDemoPlayer::CFileIndex> TakeIndex()
	{
		m_KeepFile |= m_pIndex != nullptr;
		return std::move(m_pIndex);
	}

	std::unique_ptr<CReplayMap> TakeReplayMap() { return std::move(m_pReplayMap); }
};

CDDFileViewer::CDDFileViewer() = default;
CDDFileViewer::~CDDFileViewer() = default;

void CDDFileViewer::InitViewer()
{
	for(int Type = 0; Type < NUM_NETOBJTYPES; ++Type)
		m_Delta.SetStaticsize(Type, m_NetObjects.GetObjSize(Type));
	Storage()->CreateFolder(VIEWER_DEMOS, IStorage::TYPE_SAVE);
	for(const char *pFolder : {VIEWER_CACHE, VIEWER_DATA})
	{
		std::pair<IStorage *, const char *> Directory{Storage(), pFolder};
		Storage()->ListDirectoryInfo(IStorage::TYPE_SAVE, pFolder, [](const CFsFileInfo *pInfo, int IsDir, int Type, void *pUser) {
		if(!IsDir && pInfo->m_TimeModified > 0 && pInfo->m_TimeModified < std::time(nullptr) - 24 * 60 * 60 &&
			IsViewerCacheFile(pInfo->m_pName))
		{
			char aPath[IO_MAX_PATH_LENGTH];
			const auto &[pStorage, pCacheFolder] = *static_cast<std::pair<IStorage *, const char *> *>(pUser);
			str_format(aPath, sizeof(aPath), "%s/%s", pCacheFolder, pInfo->m_pName);
			pStorage->RemoveFile(aPath, Type);
		}
		return 0; }, &Directory);
	}
}

const char *CDDFileViewer::Open()
{
	if(Active() || m_pPendingPlayer || Client()->State() != IClient::STATE_ONLINE || !GameClient()->Map()->IsLoaded())
		return BcLocalize("Viewer needs an active map.");
	if(!HasRecording())
		return nullptr;
	m_ViewCenter = GameClient()->m_Camera.m_Center;
	m_ViewZoom = GameClient()->m_Camera.m_Zoom;
	const auto &Snap = GameClient()->m_Snap;
	const CNetObj_Character *pPosition = Snap.m_pLocalCharacter;
	if(Snap.m_SpecInfo.m_Active)
	{
		const int Target = Snap.m_SpecInfo.m_SpectatorId;
		pPosition = Target >= 0 && Target < MAX_CLIENTS && Snap.m_aCharacters[Target].m_Active ?
				    &Snap.m_aCharacters[Target].m_Cur :
				    nullptr;
	}
	m_ViewerPosition.reset();
	m_ViewerTeammatePosition.reset();
	if(pPosition)
	{
		const vec2 Position(pPosition->m_X, pPosition->m_Y);
		m_ViewerPosition = CReplayAnchor{Position, CheckpointAt(*GameClient()->Collision(), Position, -1)};
	}
	else if(Snap.m_SpecInfo.m_Active && Snap.m_SpecInfo.m_SpectatorId >= 0 && Snap.m_pSpectatorInfo)
	{
		const vec2 Position(Snap.m_pSpectatorInfo->m_X, Snap.m_pSpectatorInfo->m_Y);
		m_ViewerPosition = CReplayAnchor{Position, CheckpointAt(*GameClient()->Collision(), Position, -1)};
	}
	else if(Snap.m_SpecInfo.m_Active && Snap.m_SpecInfo.m_SpectatorId == SPEC_FREEVIEW && !GameClient()->m_MultiView.IsActivated())
	{
		m_ViewerPosition = CReplayAnchor{GameClient()->m_Camera.m_Center};
	}
	CancelLogin();
	if(SourceEnabled(SOURCE_DDFILE))
		LoadAccount();
	const char *pProject = ServerProject();
	m_pServerProject = pProject ? pProject : "auto";
	m_DDNetHasNoReplay = false;
	m_SharedArchiveMap = m_MenuSharedMap.value_or(false);
	UpdateLocalDemos(time_get());
	m_TryNextSource = true;
	m_aTriedSources.fill(false);
	m_ArchiveOpen = true;
	m_WaitingForArchiveSources = true;
	GameClient()->m_Menus.SetActive(false);
	GameClient()->ClearLiveInputForReplay();
	OpenPreferredArchive();
	return nullptr;
}

bool CDDFileViewer::SourceEnabled(int Source)
{
	if(Source == SOURCE_DDNET)
		return g_Config.m_ClDdfileViewerUseDdnet != 0;
	if(Source == SOURCE_DDFILE)
		return g_Config.m_ClDdfileViewerUseDdfile != 0;
	return Source == SOURCE_LOCAL;
}

int CDDFileViewer::NextAutomaticArchive() const
{
	if(!m_aTriedSources[SOURCE_LOCAL])
	{
		if(!m_LocalScanReady)
			return ARCHIVE_WAIT;
		if(!m_vLocalRuns.empty())
			return SOURCE_LOCAL;
	}
	if(!m_aTriedSources[SOURCE_DDNET] && SourceEnabled(SOURCE_DDNET))
	{
		if(HasOfficialReplay())
			return SOURCE_DDNET;
		if(m_OfficialCatalog.Loading() || m_pMenuMapRequest || m_pMenuRanksRequest)
			return ARCHIVE_WAIT;
	}
	if(!m_aTriedSources[SOURCE_DDFILE] && SourceEnabled(SOURCE_DDFILE))
		return SOURCE_DDFILE;
	return ARCHIVE_NONE;
}

void CDDFileViewer::OpenPreferredArchive()
{
	const int Preference = g_Config.m_ClDdfileViewerSource;
	const bool Initial = std::ranges::none_of(m_aTriedSources, [](bool Tried) { return Tried; });
	int Source;
	if(Initial && HasDDFileAccount() && Preference == SOURCE_DDFILE && SourceEnabled(SOURCE_DDFILE))
		Source = SOURCE_DDFILE;
	else if(Initial && HasDDFileAccount() && Preference == PREFER_DDNET && HasOfficialReplay())
		Source = SOURCE_DDNET;
	else
		Source = NextAutomaticArchive();

	if(Source == ARCHIVE_WAIT)
		return;
	m_WaitingForArchiveSources = false;
	if(Source == ARCHIVE_NONE)
	{
		if(Initial)
			Close();
		else
			ShowArchiveError(BcLocalize("No suitable demo found."));
		return;
	}
	SelectArchive(Source);
}

const char *CDDFileViewer::ServerProject() const
{
	if(const char *pProject = ProjectFromCommunity(Client()->ServerInfo().m_aCommunityId))
		return pProject;
	const auto *pEntry = ServerBrowser()->Find(Client()->ServerAddress());
	return pEntry ? ProjectFromCommunity(pEntry->m_Info.m_aCommunityId) : nullptr;
}

void CDDFileViewer::ResetMenuCheck()
{
	m_CachedDDFileRuns.reset();
	if(m_pMenuCheckRequest)
		m_pMenuCheckRequest->Abort();
	m_pMenuCheckRequest.reset();
	if(m_pMenuMapRequest)
		m_pMenuMapRequest->Abort();
	m_pMenuMapRequest.reset();
	m_pMenuRanksRequest.reset();
	m_pMenuProject = nullptr;
	m_MenuResolvedProject.clear();
	m_MenuSharedMap.reset();
	m_MenuMapRetry = 0;
	m_MenuHasDDFile = false;
	m_MenuHasOfficial = false;
	m_MenuCheckExpiry = 0;
	m_MenuRanksExpiry = 0;
}

void CDDFileViewer::UpdateMenuDDFile(const char *pQuery, int64_t Now)
{
	if(m_pMenuCheckRequest && m_pMenuCheckRequest->Done())
	{
		const auto pRequest = std::exchange(m_pMenuCheckRequest, nullptr);
		const int Status = pRequest->State() == EHttpState::DONE ? pRequest->StatusCode() : 0;
		const std::unique_ptr<json_value, decltype(&json_value_free)> pJson(Status == 200 ? pRequest->ResultJson() : nullptr, json_value_free);
		const std::string_view Resolved = pJson ? ReadArchiveProject((*pJson)["project"]) : std::string_view{};
		const bool Valid = !Resolved.empty() && (str_comp(pQuery, "auto") == 0 || Resolved == pQuery) &&
				   (*pJson)["available"].type == json_boolean;
		if(Valid || Status == 404)
		{
			m_MenuResolvedProject = Valid ? Resolved : std::string_view{};
			m_MenuHasDDFile = Valid && (*pJson)["available"].u.boolean;
		}
		m_MenuCheckExpiry = Now + (Valid || Status == 404 ? 30 : 5) * time_freq();
	}
	if(!m_pMenuCheckRequest && Now >= m_MenuCheckExpiry)
	{
		m_pMenuCheckRequest = PlayerDemoListRequest(pQuery, true);
		Http()->Run(m_pMenuCheckRequest);
	}
}

void CDDFileViewer::UpdateSharedMap(int64_t Now)
{
	if(m_pMenuMapRequest && m_pMenuMapRequest->Done())
	{
		const auto pRequest = std::exchange(m_pMenuMapRequest, nullptr);
		const int Status = pRequest->State() == EHttpState::DONE ? pRequest->StatusCode() : 0;
		if(Status == 200 || Status == 404)
			m_MenuSharedMap = Status == 200;
		else
			m_MenuMapRetry = Now + 5 * time_freq();
	}
	if(m_MenuSharedMap.has_value() || m_pMenuMapRequest || Now < m_MenuMapRetry)
		return;

	char aSha256[SHA256_MAXSTRSIZE];
	sha256_str(GameClient()->Map()->Sha256(), aSha256, sizeof(aSha256));
	char aMap[MAX_MAP_LENGTH * 3 + 1];
	EscapeUrl(aMap, GameClient()->Map()->BaseName());
	char aUrl[sizeof(aMap) + sizeof(aSha256) + 32];
	str_format(aUrl, sizeof(aUrl), "https://maps.ddnet.org/%s_%s.map", aMap, aSha256);
	m_pMenuMapRequest = HttpHead(aUrl);
	m_pMenuMapRequest->LogProgress(HTTPLOG::FAILURE);
	m_pMenuMapRequest->Timeout(CTimeout{4000, 12000, 0, 0});
	m_pMenuMapRequest->FailOnErrorStatus(false);
	Http()->Run(m_pMenuMapRequest);
}

std::string_view CDDFileViewer::MenuArchiveProject() const
{
	if(SourceEnabled(SOURCE_DDFILE) && m_MenuHasDDFile &&
		(m_MenuResolvedProject != "DDNet" || str_comp(m_pMenuProject, "DDNet") == 0 || m_MenuSharedMap.value_or(false)))
		return m_MenuResolvedProject;
	return {};
}

void CDDFileViewer::ResetLocalDemos()
{
	if(m_pLocalDemosJob)
		std::exchange(m_pLocalDemosJob, nullptr)->Abort();
	m_vLocalRuns.clear();
	m_NextLocalScan = 0;
	m_LocalScanReady = false;
}

void CDDFileViewer::UpdateLocalDemos(int64_t Now)
{
	if(m_pLocalDemosJob && m_pLocalDemosJob->State() != IJob::STATE_DONE)
		return;
	if(m_pLocalDemosJob)
	{
		if(auto Runs = m_pLocalDemosJob->TakeRuns())
		{
			m_vLocalRuns = std::move(*Runs);
			m_LocalScanReady = true;
		}
	}
	if(m_NextLocalScan != 0 && (m_ArchiveOpen || !GameClient()->m_Menus.IsActive() || Now < m_NextLocalScan))
		return;
	CMapInfo Map{};
	str_copy(Map.m_aName, GameClient()->Map()->BaseName());
	Map.m_Sha256 = GameClient()->Map()->Sha256();
	Map.m_Crc = GameClient()->Map()->Crc();
	const auto &Collision = *GameClient()->Collision();
	m_pLocalDemosJob = std::make_shared<CLocalDemosJob>(*Storage(), Map, ivec2(Collision.GetWidth(), Collision.GetHeight()), m_pLocalDemosJob.get());
	Engine()->AddJob(m_pLocalDemosJob);
	m_NextLocalScan = Now + 5 * time_freq();
}

void CDDFileViewer::UpdateMenuAvailability()
{
	if(Client()->State() != IClient::STATE_ONLINE || !GameClient()->Map()->IsLoaded())
		return;
	const int64_t Now = time_get();
	if(!GameClient()->m_Menus.IsActive() && !m_ArchiveOpen)
		return;
	UpdateLocalDemos(Now);
	if(!HasDDFileAccount() && !m_LocalScanReady)
		return;
	const bool UseDDNet = SourceEnabled(SOURCE_DDNET);
	const bool UseDDFile = SourceEnabled(SOURCE_DDFILE);
	if(!UseDDNet && !UseDDFile)
		return;

	const char *pProject = ServerProject();
	const char *pQuery = pProject ? pProject : "auto";
	if(!m_pMenuProject || str_comp(m_pMenuProject, pQuery) != 0)
	{
		ResetMenuCheck();
		m_pMenuProject = pQuery;
	}

	if(UseDDNet)
		m_OfficialCatalog.Refresh(*Http());
	const char *pMap = GameClient()->Map()->BaseName();
	const bool NativeDDNet = str_comp(pQuery, "DDNet") == 0;
	const bool HasOfficialMap = UseDDNet && m_OfficialCatalog.HasMap(pMap);
	if(!NativeDDNet && (HasOfficialMap || (UseDDFile && m_MenuHasDDFile && m_MenuResolvedProject == "DDNet")))
		UpdateSharedMap(Now);

	if(HasOfficialMap && (NativeDDNet || m_MenuSharedMap.value_or(false)))
	{
		if(!m_pMenuRanksRequest && Now >= m_MenuRanksExpiry)
			m_pMenuRanksRequest = m_OfficialCatalog.RequestRanks(*Http(), pMap);
		if(m_pMenuRanksRequest && m_pMenuRanksRequest->Done())
		{
			const auto pRequest = std::exchange(m_pMenuRanksRequest, nullptr);
			const auto Recordings = pRequest->State() == EHttpState::DONE && pRequest->StatusCode() == 200 ?
							m_OfficialCatalog.ReadRuns(pMap, *pRequest, MAX_ARCHIVE_RUNS / 2) :
							std::nullopt;
			if(Recordings)
				m_MenuHasOfficial = !Recordings->empty();
			m_MenuRanksExpiry = Now + (Recordings ? 30 : 5) * time_freq();
		}
	}
	else
	{
		m_MenuHasOfficial = false;
	}

	if(UseDDFile && (HasDDFileAccount() || m_vLocalRuns.empty()) &&
		(!m_ArchiveOpen || m_Archive.m_Source == SOURCE_LOCAL) && !m_MenuHasOfficial &&
		(!UseDDNet || !m_OfficialCatalog.Loading()) && !m_pMenuMapRequest && !m_pMenuRanksRequest)
		UpdateMenuDDFile(pQuery, Now);
}

bool CDDFileViewer::ShowViewerButton() const
{
	return g_Config.m_BcViewer && Client()->DemoPlayer_CanPlayInGame() && GameClient()->Map()->IsLoaded();
}

bool CDDFileViewer::Searching() const
{
	return !HasRecording() && (!m_LocalScanReady || m_pMenuCheckRequest || m_pMenuRanksRequest || m_pMenuMapRequest || m_OfficialCatalog.Loading());
}

const char *CDDFileViewer::MenuStatus() const
{
	if(HasRecording())
		return BcLocalize("Watch a run near your tee or camera without leaving the server.");
	if(Searching())
		return BcLocalize("Looking for runs on this map...");
	if(!SourceEnabled(SOURCE_DDNET) && !SourceEnabled(SOURCE_DDFILE))
		return BcLocalize("No local run found. Enable an archive in Viewer settings or add a demo to demos/auto/viewer.");
	return BcLocalize("No run available for this map. Try another archive in Viewer settings or open a local demo.");
}

void CDDFileViewer::RestoreView()
{
	auto &Scene = *m_pNativeScene;
	Scene.m_DemoSpecId = SPEC_FREEVIEW;
	Scene.m_Controls.m_aMousePos[IClient::CONN_MAIN] = m_ViewCenter;
	Scene.m_Camera.RestoreReplayView(m_ViewCenter, m_ViewZoom);
}

void CDDFileViewer::RestoreFollow()
{
	if(!m_ReplacingNativePlayback || !m_ViewFollowsTee)
		return;

	auto &Scene = *m_pNativeScene;
	const auto &Snap = Scene.m_Snap;
	const auto Active = [&](int Id) {
		return in_range(Id, 0, MAX_CLIENTS - 1) && Snap.m_aCharacters[Id].m_Active;
	};

	int Target = SPEC_FREEVIEW;
	if(!m_ViewFollowName.empty())
	{
		int Match = -1;
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			if(!Snap.m_apPlayerInfos[Id] || m_ViewFollowName != Scene.m_aClients[Id].m_aName)
				continue;
			if(Match >= 0)
			{
				Match = -1;
				break;
			}
			Match = Id;
		}
		if(Active(Match))
			Target = Match;
	}

	if(Target == SPEC_FREEVIEW)
	{
		const int Camera = ArchiveCamera();
		if(Active(Camera))
			Target = Camera;
		else if(Active(Snap.m_LocalClientId))
			Target = SPEC_FOLLOW;
		else if(Snap.m_pSpectatorInfo && Active(Snap.m_pSpectatorInfo->m_SpectatorId))
			Target = Snap.m_pSpectatorInfo->m_SpectatorId;
		else
		{
			float BestDistance = std::numeric_limits<float>::max();
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			{
				if(!Active(Id))
					continue;
				const auto &Character = Snap.m_aCharacters[Id].m_Cur;
				const float Distance = length_squared(vec2(Character.m_X, Character.m_Y) - m_ViewCenter);
				if(Distance < BestDistance)
				{
					BestDistance = Distance;
					Target = Id;
				}
			}
		}
	}
	Scene.m_DemoSpecId = Target;
}

int CDDFileViewer::FindTee() const
{
	const auto &Scene = *m_pNativeScene;
	const int Camera = ArchiveCamera();
	if(in_range(Camera, 0, MAX_CLIENTS - 1))
		return Camera;
	if(Scene.m_Snap.m_LocalClientId >= 0)
		return Scene.m_Snap.m_LocalClientId;

	int Target = -1;
	float BestDistance = std::numeric_limits<float>::max();
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		const auto &Character = Scene.m_Snap.m_aCharacters[Id];
		if(!Character.m_Active)
			continue;
		const float Distance = length_squared(vec2(Character.m_Cur.m_X, Character.m_Cur.m_Y) - Scene.m_Camera.m_Center);
		if(Distance < BestDistance)
		{
			BestDistance = Distance;
			Target = Id;
		}
	}
	return Target;
}

void CDDFileViewer::ToggleFollow()
{
	auto &Scene = *m_pNativeScene;
	if(Scene.m_MultiView.IsActivated())
		Scene.m_MultiView.Reset();
	if(Scene.m_DemoSpecId != SPEC_FREEVIEW)
	{
		Scene.m_Spectator.Spectate(SPEC_FREEVIEW);
		return;
	}
	const int Target = FindTee();
	Scene.m_Spectator.Spectate(Target < 0 || (ArchiveCamera() < 0 && Target == Scene.m_Snap.m_LocalClientId) ? SPEC_FOLLOW : Target);
}

void CDDFileViewer::ResetAutoPause()
{
	m_TrackedTee = -1;
	m_TeeVisible = false;
}

void CDDFileViewer::UpdateAutoPause()
{
	if(!g_Config.m_BcViewerAutoPause || !m_pNativeScene || m_pNativeScene->m_DemoSpecId != SPEC_FREEVIEW || m_pNativeScene->m_MultiView.IsActivated())
	{
		ResetAutoPause();
		return;
	}
	auto &Scene = *m_pNativeScene;
	if(m_TrackedTee < 0)
		m_TrackedTee = FindTee();
	if(!in_range(m_TrackedTee, 0, MAX_CLIENTS - 1) || !Scene.m_Snap.m_aCharacters[m_TrackedTee].m_Active)
	{
		m_TeeVisible = false;
		return;
	}

	const vec2 Delta = Scene.m_aClients[m_TrackedTee].m_RenderPos - Scene.m_Camera.m_Center;
	vec2 Size;
	Scene.m_AspectRatio.BeginCursorGameAspect();
	Graphics()->CalcScreenParams(Graphics()->ScreenAspect(), Scene.m_Camera.m_Zoom, &Size.x, &Size.y);
	Scene.m_AspectRatio.EndCursorGameAspect();
	constexpr float Radius = 24.0f;
	const bool Visible = absolute(Delta.x) <= Size.x * 0.5f + Radius && absolute(Delta.y) <= Size.y * 0.5f + Radius;
	if(m_TeeVisible && !Visible && !DemoPlayer()->BaseInfo()->m_Paused)
		DemoPlayer()->Pause();
	m_TeeVisible = Visible;
}

CDDFileViewer::EPlaybackAction CDDFileViewer::DrawPlaybackBar(const CUIRect &Bar, CUIRect &SeekBar, std::span<const std::string> Durations, int &SkipIndex)
{
	const BestClientUiTheme::CMenuThemeScope Theme(false);
	const float Scale = Bar.w / BAR_WIDTH;
	const auto Rect = [&](float X, float Y, float Width, float Height) {
		return CUIRect{Bar.x + X * Scale, Bar.y + Y * Scale, Width * Scale, Height * Scale};
	};
	const auto Island = [&](float X, float Width) {
		Rect(X, 0, Width, BAR_HEIGHT).Draw(ColorRGBA(0, 0, 0, 0.5f), IGraphics::CORNER_ALL, 12 * Scale);
	};
	Island(0, 208);
	Island(214, 271);
	Island(491, 183);

	const ColorRGBA White(0.96f, 0.95f, 0.93f, 1);
	const ColorRGBA Muted(0.73f, 0.72f, 0.71f, 1);
	const ColorRGBA Dark(0.08f, 0.08f, 0.08f, 1);
	const auto Label = [&](const CUIRect &Area, const char *pText, float Size, ColorRGBA Color) {
		TextRender()->TextColor(Color);
		Ui()->DoLabel(&Area, pText, Size * Scale, TEXTALIGN_MC);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	};
	const auto Icon = [&](const CUIRect &Area, const char *pIcon, float Size, ColorRGBA Color) {
		const unsigned Flags = TextRender()->GetRenderFlags();
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->SetRenderFlags(TEXT_RENDER_FLAG_NO_X_BEARING | TEXT_RENDER_FLAG_NO_Y_BEARING | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | TEXT_RENDER_FLAG_ONE_TIME_USE);
		CTextCursor Cursor;
		Cursor.m_FontSize = Size * Scale;
		STextContainerIndex Container;
		if(TextRender()->CreateTextContainer(Container, &Cursor, pIcon))
		{
			vec2 Center = Area.Center();
			if(pIcon == FontIcon::PLAY)
				Center.x += 1.1f * Scale;
			TextRender()->RenderTextContainer(Container, Color, ColorRGBA(0, 0, 0, 0),
				Center.x - Cursor.m_LongestLineWidth * 0.5f, Center.y + Cursor.m_MaxCharacterHeight * 0.5f - Cursor.m_AlignedFontSize);
			TextRender()->DeleteTextContainer(Container);
		}
		TextRender()->SetRenderFlags(Flags);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	};
	constexpr unsigned Both = BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT;
	const auto Button = [&](CButtonContainer &Id, CUIRect Area, const char *pHint, unsigned Flags = BUTTONFLAG_LEFT, bool Filled = false, float Rounding = 5.0f) {
		const int Click = Ui()->DoButtonLogic(&Id, 0, &Area, Flags);
		const float Alpha = Ui()->CheckActiveItem(&Id) ? 0.22f : Ui()->HotItem() == &Id ? 0.15f :
								 Filled                         ? 0.07f :
												  0.0f;
		if(Alpha > 0.0f)
			Area.Draw(ColorRGBA(1, 1, 1, Alpha), IGraphics::CORNER_ALL, Rounding * Scale);
		Ui()->DoToolTip(&Id, &Area, pHint, 280.0f);
		return Click;
	};

	static CButtonContainer s_Source, s_Board, s_Prev, s_Next, s_Name;
	const CUIRect Source = Rect(10, 9, 48, 18);
	if(CanSwitchArchive())
	{
		if(const int Click = Button(s_Source, Source, BcLocalize("Change the replay source"), Both, true))
			SwitchArchive(Click == 2);
	}
	Label(Source, ArchiveName(), 10, White);
	int Position;
	const int Count = ReplaySeries(Position);
	const bool Multiple = Count > 1 && Position > 0;
	char aBoard[128];
	FormatCurrentBoard(aBoard, sizeof(aBoard));
	if(aBoard[0])
	{
		const CUIRect Board = Rect(61, 9, std::min(Multiple ? 70.0f : 137.0f, TextRender()->TextWidth(9.0f * Scale, aBoard) / Scale + 10.0f), 18);
		if(CanSwitchBoard() && Button(s_Board, Board, BcLocalize("Switch solo and team runs"), Both, true))
			SwitchBoard();
		Label(Board, aBoard, 9, White);
	}
	if(Multiple)
	{
		const CUIRect Prev = Rect(134, 9, 16, 18);
		const CUIRect Next = Rect(184, 9, 16, 18);
		if(Button(s_Prev, Prev, BcLocalize("Previous run")))
			SwitchRun(true);
		if(Button(s_Next, Next, BcLocalize("Next run")))
			SwitchRun(false);
		Icon(Prev, FontIcon::CHEVRON_LEFT, 9, White);
		Icon(Next, FontIcon::CHEVRON_RIGHT, 9, White);
		char aCount[24];
		str_format(aCount, sizeof(aCount), "%d/%d", Position, Count);
		Label(Rect(151, 9, 32, 18), aCount, 9.5f, White);
	}
	const CUIRect Name = Rect(10, 33, 188, 22);
	SLabelProperties Props;
	Props.m_MaxWidth = Name.w;
	Props.m_EllipsisAtEnd = true;
	Props.m_EnableWidthCheck = false;
	const char *pName = ReplayName();
	Ui()->DoLabel(&Name, pName[0] ? pName : GameClient()->Map()->BaseName(), 11.1f * Scale, TEXTALIGN_ML, Props);
	if(const int Click = Ui()->DoButtonLogic(&s_Name, 0, &Name, Multiple ? Both : 0))
		SwitchRun(Click == 2);
	Ui()->DoToolTip(&s_Name, &Name, pName, 320.0f);

	const auto *pInfo = DemoPlayer()->BaseInfo();
	const int Total = std::max(1, pInfo->m_LastTick - pInfo->m_FirstTick);
	const int Current = std::clamp(pInfo->m_CurrentTick - pInfo->m_FirstTick, 0, Total);
	char aText[32];
	str_time((int64_t)Current / Client()->GameTickSpeed() * 100, ETimeFormat::HOURS, aText, sizeof(aText));
	Label(Rect(218, 8, 43, 15), aText, 10.4f, White);
	str_time((int64_t)Total / Client()->GameTickSpeed() * 100, ETimeFormat::HOURS, aText, sizeof(aText));
	Label(Rect(438, 8, 43, 15), aText, 10.4f, Muted);
	SeekBar = Rect(266, 8, 167, 15);
	const float Progress = 167.0f * Current / Total;
	Rect(266, 13.75f, 167, 3.5f).Draw(ColorRGBA(1, 1, 1, 0.18f), IGraphics::CORNER_ALL, 1.75f * Scale);
	if(Progress > 0)
		Rect(266, 13.75f, Progress, 3.5f).Draw(White, IGraphics::CORNER_ALL, std::min(Progress * 0.5f, 1.75f) * Scale);
	for(int i = 0; i < pInfo->m_NumTimelineMarkers; ++i)
	{
		const float Pos = std::clamp((pInfo->m_aTimelineMarkers[i] - pInfo->m_FirstTick) / (float)Total, 0.0f, 1.0f);
		Rect(265.5f + Pos * 167, 12.5f, 1, 6).Draw(White, IGraphics::CORNER_NONE, 0);
	}
	const float Radius = Ui()->MouseInside(&SeekBar) ? 4.5f : 3.5f;
	Rect(266 + Progress - Radius, 15.5f - Radius, 2 * Radius, 2 * Radius).Draw(White, IGraphics::CORNER_ALL, Radius * Scale);

	EPlaybackAction Action = EPlaybackAction::NONE;
	static CButtonContainer s_Stop, s_PrevMarker, s_PrevTick, s_Back, s_Play, s_Forward, s_NextTick, s_NextMarker;
	float X = 231.5f;
	const auto Control = [&](CButtonContainer &Id, float Width, const char *pIcon, float Size, const char *pHint) {
		const auto Area = Rect(X, 26.5f, Width, 31);
		X += Width + 3.5f;
		const bool Play = &Id == &s_Play;
		const bool Clicked = Button(Id, Area, pHint, BUTTONFLAG_LEFT, Play, Play ? 15.5f : 5.0f);
		Icon(Area, pIcon, Size, Size <= 9 && Ui()->HotItem() != &Id ? Muted : White);
		return Clicked;
	};
	auto &Menus = m_pNativeScene->m_Menus;
	if(Control(s_Stop, 20, FontIcon::STOP, 9, Localize("Stop the current demo")))
		Action = EPlaybackAction::STOP;
	if(Control(s_PrevMarker, 15, FontIcon::BACKWARD_FAST, 9, Localize("Go back one marker")))
		Action = EPlaybackAction::PREV_MARKER;
	if(Control(s_PrevTick, 16, FontIcon::BACKWARD_STEP, 10, Localize("Go back one tick")))
		Menus.DemoSeekTick(IDemoPlayer::TICK_PREVIOUS);
	if(Control(s_Back, 20, FontIcon::BACKWARD, 12, Localize("Go back the specified duration")))
		Action = EPlaybackAction::BACK;
	if(Control(s_Play, 31, pInfo->m_Paused ? FontIcon::PLAY : FontIcon::PAUSE, 14, pInfo->m_Paused ? Localize("Play the current demo") : Localize("Pause the current demo")))
		Action = EPlaybackAction::PLAY_PAUSE;
	if(Control(s_Forward, 20, FontIcon::FORWARD, 12, Localize("Go forward the specified duration")))
		Action = EPlaybackAction::FORWARD;
	if(Control(s_NextTick, 16, FontIcon::FORWARD_STEP, 10, Localize("Go forward one tick")))
		Menus.DemoSeekTick(IDemoPlayer::TICK_NEXT);
	if(Control(s_NextMarker, 15, FontIcon::FORWARD_FAST, 9, Localize("Go forward one marker")))
		Action = EPlaybackAction::NEXT_MARKER;
	if(Durations.size() >= 2)
	{
		static CButtonContainer s_Skip;
		static CUi::SSelectionPopupContext s_Popup;
		static CScrollRegion s_Scroll;
		if(s_Popup.m_SelectionIndex >= 0)
		{
			if((size_t)s_Popup.m_SelectionIndex < Durations.size())
				SkipIndex = s_Popup.m_SelectionIndex;
			s_Popup.Reset();
		}
		const auto Skip = Rect(X, 32, 55, 20);
		if(Button(s_Skip, Skip, Localize("Change the skip duration"), BUTTONFLAG_LEFT, true))
		{
			s_Popup.Reset();
			s_Popup.m_pScrollRegion = &s_Scroll;
			s_Popup.m_vEntries.assign(Durations.begin(), Durations.end());
			s_Popup.m_Width = Skip.w + 12 * Scale;
			s_Popup.m_EntryHeight = s_Popup.m_AlignmentHeight = Skip.h;
			s_Popup.m_FontSize = 10 * Scale;
			s_Popup.m_EntrySpacing = 1 * Scale;
			s_Popup.m_TransparentButtons = true;
			s_Popup.m_Props.m_BackgroundColor = ColorRGBA(0.1f, 0.1f, 0.1f, 0.98f);
			s_Popup.m_Props.m_BorderColor = ColorRGBA(1, 1, 1, 0.16f);
			Ui()->ShowPopupSelection(Skip.x, Skip.y, &s_Popup);
		}
		Label(Rect(X + 2, 32, 36, 20), Durations[SkipIndex].c_str(), 9.5f, White);
		Icon(Rect(X + 40, 32, 13, 20), FontIcon::CIRCLE_CHEVRON_DOWN, 9, Muted);
	}

	static CButtonContainer s_Follow, s_Return, s_Slower, s_Faster, s_AutoPause;
	const auto Follow = Rect(496, 8, 75, 21);
	const bool Free = m_pNativeScene->m_DemoSpecId == SPEC_FREEVIEW;
	if(Button(s_Follow, Follow, BcLocalize("Switch between following the player and moving the camera yourself."), BUTTONFLAG_LEFT, true))
		ToggleFollow();
	if(!Free)
		Follow.Draw(ColorRGBA(1, 1, 1, 0.1f), IGraphics::CORNER_ALL, 5 * Scale);
	Label(Follow, Free ? BcLocalize("Follow tee") : BcLocalize("Free camera"), 10, White);
	const auto Back = Rect(574, 8, 96, 21);
	if(Button(s_Return, Back, BcLocalize("Close the replay and resume playing."), BUTTONFLAG_LEFT, true))
		Action = EPlaybackAction::CLOSE;
	Label(Back, BcLocalize("Back to game"), 10, White);

	Rect(500, 36, 79, 20).Draw(ColorRGBA(0, 0, 0, 0.25f), IGraphics::CORNER_ALL, 5 * Scale);
	const auto Slower = Rect(500, 36, 18, 20);
	const auto Faster = Rect(561, 36, 18, 20);
	if(Button(s_Slower, Slower, Localize("Slow down the demo")))
		Action = EPlaybackAction::SLOWER;
	if(Button(s_Faster, Faster, Localize("Speed up the demo")))
		Action = EPlaybackAction::FASTER;
	Icon(Slower, FontIcon::MINUS, 10, White);
	Icon(Faster, FontIcon::PLUS, 10, White);
	str_format(aText, sizeof(aText), "×%g", pInfo->m_Speed);
	Label(Rect(518, 36, 43, 20), aText, 10, White);

	const auto AutoPause = Rect(582, 36, 85, 20);
	if(Button(s_AutoPause, AutoPause, BcLocalize("Pause when the tee leaves the camera view.")))
	{
		g_Config.m_BcViewerAutoPause ^= 1;
		UpdateAutoPause();
	}
	const auto Check = Rect(585, 40.5f, 11, 11);
	Check.Draw(g_Config.m_BcViewerAutoPause ? White : ColorRGBA(1, 1, 1, 0.45f), IGraphics::CORNER_ALL, 3 * Scale);
	if(g_Config.m_BcViewerAutoPause)
		Icon(Check, "\uF00C", 9, Dark);
	else
		Rect(586, 41.5f, 9, 9).Draw(Dark, IGraphics::CORNER_ALL, 2 * Scale);
	Label(Rect(599, 36, 68, 20), BcLocalize("Auto pause"), 10, White);
	return Action;
}

bool CDDFileViewer::HasRecording() const
{
	return ShowViewerButton() &&
	       (m_ArchiveOpen || !m_vLocalRuns.empty() || (SourceEnabled(SOURCE_DDNET) && m_MenuHasOfficial) || !MenuArchiveProject().empty());
}

const char *CDDFileViewer::ReplayName() const
{
	const auto &Archive = DisplayedArchive();
	return Archive.HasRun() ? Archive.m_Runs[Archive.m_Index].m_aName : "";
}

const char *CDDFileViewer::PlayLocal(const char *pPath, const std::optional<CReplayAnchor> &Anchor, bool *pWrongMap, std::unique_ptr<CReplayMap> pReplayMap)
{
	auto pPlayer = std::make_unique<CDemoPlayer>(&m_Delta, &m_Delta, false);
	CDemoHeader Header;
	CTimelineMarkers Markers;
	CMapInfo Map;
	if(!pPlayer->GetDemoInfo(Storage(), pPath, IStorage::TYPE_SAVE, &Header, &Markers, &Map))
		return BcLocalize("Could not read the demo.");
	if(Map.m_Size > MAX_DEMO_BYTES && !IsOpeningLocalArchive())
		return BcLocalize("The demo is too large.");
	if(str_comp(Header.m_aNetversion, GAME_NETVERSION) != 0)
		return BcLocalize("Viewer supports 0.6 demos.");
	const bool SameSha256 = Map.m_Sha256 && *Map.m_Sha256 == GameClient()->Map()->Sha256();
	const bool LocalArchive = IsOpeningLocalArchive();
	const bool DDFileArchive = m_Archive.m_Source == SOURCE_DDFILE;
	const bool SameVersion = Map.m_Sha256 ? SameSha256 : Map.m_Crc == GameClient()->Map()->Crc();
	const bool AlternateMap = (LocalArchive || DDFileArchive) && !SameVersion;
	const bool RequireSameVersion = str_comp(m_pServerProject, "DDNet") != 0 &&
					(m_Archive.m_Source == SOURCE_DDNET ||
						(DDFileArchive && m_ArchiveProject == "DDNet"));
	if(str_comp(Map.m_aName, GameClient()->Map()->BaseName()) != 0 ||
		(RequireSameVersion && !SameVersion) || (AlternateMap && !Anchor))
	{
		if(pWrongMap)
			*pWrongMap = true;
		return BcLocalize("The demo is for a different map.");
	}

	const int SliceBegin = g_Config.m_ClDemoSliceBegin;
	const int SliceEnd = g_Config.m_ClDemoSliceEnd;
	const int Result = pPlayer->Load(Storage(), pPath, IStorage::TYPE_SAVE, m_pPreparedIndex.get());
	g_Config.m_ClDemoSliceBegin = SliceBegin;
	g_Config.m_ClDemoSliceEnd = SliceEnd;
	if(Result != 0)
		return BcLocalize("Could not open the demo.");
	const CMapInfo &LoadedMap = *pPlayer->GetMapInfo();
	if(pPlayer->IsSixup() || LoadedMap.m_Sha256 != Map.m_Sha256 || LoadedMap.m_Crc != Map.m_Crc ||
		LoadedMap.m_Size != Map.m_Size || str_comp(LoadedMap.m_aName, Map.m_aName) != 0)
	{
		pPlayer->Stop();
		return BcLocalize("The demo changed before it could be opened.");
	}
	auto *pScene = static_cast<CGameClient *>(Client()->DemoPlayer_FindInGameScene(Map));
	if((LocalArchive ? !SameVersion : !SameSha256) && !pScene && !pReplayMap)
	{
		if(!LocalArchive)
			pReplayMap = LoadReplayMap(*Storage(), *pPlayer, Map);
		if(!pReplayMap)
		{
			pPlayer->Stop();
			return BcLocalize("The map version from this demo is unavailable.");
		}
	}

	if(m_Archive.HasRun())
		m_Archive.m_Runs[m_Archive.m_Index].m_MapMatches = SameVersion;
	const bool ServerDemoWithoutCamera = str_comp(Header.m_aType, "server") == 0 && ArchiveCamera() < 0;
	m_SeekAnyPlayer = (LocalArchive || AlternateMap) && ServerDemoWithoutCamera;
	if(!Anchor || (ServerDemoWithoutCamera && !m_SeekAnyPlayer))
	{
		if(Anchor)
			log_debug("ddfile/viewer", "position search skipped: no recorded player");
		return ActivateReplay(std::move(pPlayer), std::nullopt);
	}

	const auto &From = AlternateMap   ? *GameClient()->Collision() :
			   m_pNativeScene ? *m_pNativeScene->Collision() :
					    *GameClient()->Collision();
	auto &To = pScene ? *pScene->Collision() : pReplayMap ? pReplayMap->m_Collision :
								*GameClient()->Collision();
	if(&From != &To && !SameReplaySection(From, To, Anchor->m_Position))
	{
		log_debug("ddfile/viewer", "position search skipped: different map section");
		if(AlternateMap)
		{
			pPlayer->Stop();
			if(pWrongMap)
				*pWrongMap = true;
			return BcLocalize("The demo is for a different map.");
		}
		return ActivateReplay(std::move(pPlayer), std::nullopt);
	}

	m_SeekAnchor = Anchor;
	m_SeekRegion.Build(From, To, Anchor->m_Position);
	m_SeekTeammateRegion.reset();
	if(m_ArchiveBehindPicker && m_ViewerTeammatePosition)
	{
		const auto &ReplayCollision = m_pNativeScene ? *m_pNativeScene->Collision() : *GameClient()->Collision();
		const vec2 Position = m_ViewerTeammatePosition->m_Position;
		if(&ReplayCollision == &To || SameReplaySection(ReplayCollision, To, Position))
			m_SeekTeammateRegion.emplace().Build(ReplayCollision, To, Position);
	}
	m_pSeekCollision = &To;
	m_pPendingPlayer = std::move(pPlayer);
	m_pPendingReplayMap = std::move(pReplayMap);
	m_PositionDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	m_BestPositionTick = m_BestPositionCheckpoint = m_BestPositionPlayer = -1;
	m_SeekPrimary = {};
	m_aSeekPlayers.fill({});
	m_BestPositionSteps = CSeekRegion::MAX_STEPS + 1;
	m_BestPositionDistance = std::numeric_limits<float>::infinity();
	m_BestPositionUsesTeammateAnchor = false;
	m_PositionSamples = 0;
	m_SeekRace = m_Archive.HasRun() && m_Archive.m_Runs[m_Archive.m_Index].m_SingleFinisher ?
			     ESeekRace::BEFORE_START :
			     ESeekRace::UNTRACKED;
	m_pPendingPlayer->SetListener(this);
	m_pPendingPlayer->Play();
	if(m_pPendingPlayer->IsPlaying())
		return nullptr;
	ClearPendingReplay();
	return BcLocalize("The demo contains no playable frames.");
}

const char *CDDFileViewer::ActivateReplay(std::unique_ptr<CDemoPlayer> pPlayer, std::optional<int> Tick)
{
	const bool Replacing = IsNativePlayback();
	const int SpeedIndex = static_cast<CDemoPlayer *>(DemoPlayer())->SpeedIndex();
	const float Speed = DemoPlayer()->BaseInfo()->m_Speed;
	const std::string Filename = pPlayer->Filename();
	pPlayer->Stop();
	m_ReplacingNativePlayback = Replacing;
	const char *pError = Client()->DemoPlayer_PlayInGame(Filename.c_str(), IStorage::TYPE_SAVE, m_pPreparedIndex.get(), Tick, true);
	m_ReplacingNativePlayback = false;
	if(pError)
	{
		if(!IsNativePlayback())
			m_ArchiveBehindPicker.reset();
		return pError;
	}
	if(Replacing)
	{
		DemoPlayer()->SetSpeedIndex(SpeedIndex);
		DemoPlayer()->SetSpeed(Speed);
		if(m_NativeWasPaused)
			DemoPlayer()->Pause();
	}
	m_ArchiveBehindPicker.reset();
	GameClient()->m_Menus.SetActive(false);
	log_debug("ddfile/viewer", "opened on server tick %d using the regular demo player", Client()->GameTick(0));
	return nullptr;
}

void CDDFileViewer::ClearPendingReplay()
{
	if(m_pPendingPlayer && m_pPendingPlayer->IsPlaying())
		m_pPendingPlayer->Stop();
	m_pPendingPlayer.reset();
	m_SeekAnchor.reset();
	m_SeekTeammateRegion.reset();
	m_pSeekCollision = nullptr;
	m_pPendingReplayMap.reset();
}

std::unique_ptr<CDDFileViewer::CReplayMap> CDDFileViewer::LoadReplayMap(IStorage &Storage, CDemoPlayer &Player, const CMapInfo &MapInfo)
{
	if(!MapInfo.m_Size || MapInfo.m_Size > MAX_DEMO_BYTES)
		return nullptr;
	const std::unique_ptr<unsigned char, decltype(&std::free)> pData(Player.GetMapData(&Storage), std::free);
	if(!pData || (MapInfo.m_Sha256 && sha256(pData.get(), MapInfo.m_Size) != *MapInfo.m_Sha256))
		return nullptr;
	auto pReplayMap = std::make_unique<CReplayMap>(Storage);
	Storage.CreateFolder(VIEWER_CACHE, IStorage::TYPE_SAVE);
	str_format(pReplayMap->m_aPath, sizeof(pReplayMap->m_aPath), "%s/preview-map-%d-%lld.map", VIEWER_CACHE, process_id(), (long long)time_get());
	IOHANDLE File = Storage.OpenFile(pReplayMap->m_aPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
		return nullptr;
	const bool Written = io_write(File, pData.get(), MapInfo.m_Size) == MapInfo.m_Size;
	const bool Closed = io_close(File) == 0;
	if(!Written || !Closed || !pReplayMap->m_pMap->Load(MapInfo.m_aName, &Storage, pReplayMap->m_aPath, IStorage::TYPE_SAVE) ||
		pReplayMap->m_pMap->Crc() != MapInfo.m_Crc)
		return nullptr;
	pReplayMap->m_Layers.Init(pReplayMap->m_pMap.get(), false, false);
	pReplayMap->m_Collision.Init(&pReplayMap->m_Layers);
	return pReplayMap;
}

std::shared_ptr<IHttpRequest> CDDFileViewer::PlayerDemoListRequest(const char *pProject, bool Availability)
{
	char aMap[MAX_MAP_LENGTH * 3 + 1];
	EscapeUrl(aMap, GameClient()->Map()->BaseName());
	char aServer[NETADDR_MAXSTRSIZE * 3 + 1] = "";
	const NETADDR &Address = Client()->ServerAddress();
	if(str_comp(pProject, "auto") == 0 && !net_addr_is_local(&Address))
	{
		char aAddress[NETADDR_MAXSTRSIZE];
		net_addr_str(&Address, aAddress, sizeof(aAddress), true);
		EscapeUrl(aServer, aAddress);
	}
	char aUrl[768];
	str_format(aUrl, sizeof(aUrl), "%s?map=%s&project=%s%s%s%s", PLAYER_DEMOS_API, aMap, pProject, Availability ? "&available=1" : "",
		aServer[0] ? "&server=" : "", aServer);
	auto pRequest = HttpGet(aUrl);
	pRequest->LogProgress(aServer[0] ? HTTPLOG::SENSITIVE : HTTPLOG::FAILURE);
	pRequest->Timeout(CTimeout{4000, 12000, 0, 0});
	pRequest->MaxResponseSize(16 * 1024);
	pRequest->FailOnErrorStatus(false);
	return pRequest;
}

void CDDFileViewer::FetchArchive(bool CheckAvailability)
{
	if(m_Archive.m_Source == SOURCE_DDNET)
	{
		m_OfficialCatalog.Refresh(*Http());
		m_pArchiveRequest = m_OfficialCatalog.RequestRanks(*Http(), GameClient()->Map()->BaseName());
		return;
	}
	else
	{
		m_CheckingAvailability = CheckAvailability || m_LoginTicket.empty() || m_ArchiveProject.empty();
		m_pArchiveRequest = PlayerDemoListRequest(m_ArchiveProject.empty() ? m_pServerProject : m_ArchiveProject.c_str(), m_CheckingAvailability);
		if(!m_CheckingAvailability)
			AddArchiveAuthorization(*m_pArchiveRequest);
	}
	Http()->Run(m_pArchiveRequest);
}

void CDDFileViewer::CancelArchiveRequest()
{
	if(m_pArchiveRequest && !m_OfficialCatalog.IsRanksRequest(m_pArchiveRequest.get()))
		m_pArchiveRequest->Abort();
	m_pArchiveRequest.reset();
	if(m_pUnpackJob)
	{
		m_pUnpackJob->Abort();
		m_pUnpackJob.reset();
		m_aTemporaryDemo[0] = '\0';
	}
	if(m_pIndexJob)
	{
		m_pIndexJob->Abort();
		m_pIndexJob.reset();
		m_aTemporaryDemo[0] = '\0';
	}
	ClearPendingReplay();
	RemoveTemporaryDemo();
	m_OfficialDownload = false;
	m_CheckingAvailability = false;
	m_TriedDDFileListRefresh = false;
	m_RenewingDevice = false;
	m_RenewRun = -1;
}

void CDDFileViewer::SelectArchive(int Source)
{
	if(!SourceEnabled(Source))
	{
		Close();
		return;
	}
	KeepReplayBehindPicker();
	CancelArchiveRequest();
	m_Archive.m_Source = Source;
	m_aTriedSources[Source] = true;
	m_TriedDeviceRenewal = false;
	m_Archive.m_TeamBoard = m_aArchiveHistory[Source].m_LastTeamBoard.value_or(g_Config.m_ClDdfileViewerTeamRank);
	m_Archive.m_Count = 0;
	m_Archive.m_Index = -1;
	m_NextRunIndex = -1;
	m_DDFileAvailable = false;
	m_pArchiveError = nullptr;
	if(Source == SOURCE_LOCAL)
	{
		m_Archive.m_TeamBoard = false;
		m_Archive.m_Count = m_vLocalRuns.size();
		std::ranges::copy(m_vLocalRuns, m_Archive.m_Runs.begin());
		if(m_Archive.m_Count > 0)
			StartRun(PreferredBoardRun(m_Archive, false, BoardRuns(m_Archive, false)));
		else if(!TryArchiveFallback())
			ShowArchiveError(BcLocalize("No local demos for this map."));
		return;
	}
	if(Source == SOURCE_DDFILE)
	{
		m_ArchivePickerOpen = true;
		m_ArchiveProject = MenuArchiveProject();
		if(m_ArchiveProject.empty() && !m_LoginTicket.empty() && str_comp(m_pServerProject, "DDNet") == 0)
			m_ArchiveProject = m_pServerProject;
		if(m_CachedDDFileRuns && !m_LoginTicket.empty() &&
			(m_ArchiveProject.empty() || m_ArchiveProject == m_CachedDDFileRuns->m_Project))
		{
			m_ArchiveProject = m_CachedDDFileRuns->m_Project;
			m_Archive.m_DDNetPlayerDemos = m_ArchiveProject == "DDNet";
			m_Archive.m_Count = m_CachedDDFileRuns->m_vRuns.size();
			std::ranges::copy(m_CachedDDFileRuns->m_vRuns, m_Archive.m_Runs.begin());
			m_DDFileAvailable = true;
			StartPreferredArchiveRun();
			return;
		}
	}
	FetchArchive();
}

bool CDDFileViewer::ArchiveLoading() const
{
	return m_WaitingForArchiveSources || m_pArchiveRequest || m_pUnpackJob || m_pIndexJob || m_pPendingPlayer || m_NextSource >= 0 || m_NextRunIndex >= 0;
}

bool CDDFileViewer::TryArchiveFallback()
{
	if(!m_TryNextSource)
		return false;
	const int Source = NextAutomaticArchive();
	if(Source == ARCHIVE_NONE)
		return false;
	m_ArchivePickerOpen = false;
	if(Source == ARCHIVE_WAIT)
		m_WaitingForArchiveSources = true;
	else
		SelectArchive(Source);
	return true;
}

void CDDFileViewer::ShowArchiveError(const char *pError)
{
	m_pArchiveError = pError;
	m_ArchivePickerOpen = true;
	GameClient()->m_Menus.SetActive(false);
}

void CDDFileViewer::SetLoginTicket(std::string Ticket)
{
	if(m_LoginTicket != Ticket)
	{
		++m_LoginGeneration;
		m_CachedDDFileRuns.reset();
	}
	m_LoginTicket = std::move(Ticket);
	if(m_LoginTicket.empty())
		m_AccountName.clear();
}

void CDDFileViewer::AddArchiveAuthorization(IHttpRequest &Request)
{
	if(m_Archive.m_Source == SOURCE_DDFILE && !m_LoginTicket.empty())
	{
		Request.LogProgress(HTTPLOG::SENSITIVE);
		Request.FollowRedirects(false);
		Request.Header(("Authorization: Bearer " + m_LoginTicket).c_str());
	}
}

std::string CDDFileViewer::ReadDeviceProof()
{
#if defined(CONF_FAMILY_WINDOWS)
	IOHANDLE File = Storage()->OpenFile(VIEWER_DEVICE, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
		return {};
	std::array<unsigned char, 4097> aEncrypted;
	const auto Size = io_read(File, aEncrypted.data(), aEncrypted.size());
	io_close(File);
	if(Size == 0 || Size == aEncrypted.size())
		return {};
	DATA_BLOB Input{static_cast<DWORD>(Size), aEncrypted.data()}, Output{};
	if(!CryptUnprotectData(&Input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Output))
		return {};
	const std::string_view Value(reinterpret_cast<const char *>(Output.pbData), Output.cbData);
	const std::string Proof = ValidProof(Value) ? std::string(Value) : std::string();
	SecureZeroMemory(Output.pbData, Output.cbData);
	LocalFree(Output.pbData);
	return Proof;
#elif defined(CONF_PLATFORM_ANDROID)
	std::string Proof = ReadAndroidViewerDeviceProof();
	return ValidProof(Proof) ? Proof : std::string();
#else
	return {};
#endif
}

void CDDFileViewer::SaveDeviceProof(std::string_view Proof)
{
#if defined(CONF_FAMILY_WINDOWS)
	if(!ValidProof(Proof))
		return;
	DATA_BLOB Input{static_cast<DWORD>(Proof.size()), reinterpret_cast<BYTE *>(const_cast<char *>(Proof.data()))}, Output{};
	if(!CryptProtectData(&Input, L"DDFile Viewer", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Output))
		return;
	Storage()->CreateFolder(VIEWER_DATA, IStorage::TYPE_SAVE);
	char aTemporary[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTemporary, sizeof(aTemporary), VIEWER_DEVICE);
	if(IOHANDLE File = Storage()->OpenFile(aTemporary, IOFLAG_WRITE, IStorage::TYPE_SAVE))
	{
		const bool Written = io_write(File, Output.pbData, Output.cbData) == Output.cbData && io_sync(File) == 0;
		const bool Closed = io_close(File) == 0;
		if(Written && Closed && Storage()->RenameFile(aTemporary, VIEWER_DEVICE, IStorage::TYPE_SAVE))
			m_DeviceProof.assign(Proof);
		else
			Storage()->RemoveFile(aTemporary, IStorage::TYPE_SAVE);
	}
	LocalFree(Output.pbData);
#elif defined(CONF_PLATFORM_ANDROID)
	if(ValidProof(Proof) && StoreAndroidViewerDeviceProof(std::string(Proof).c_str()))
		m_DeviceProof.assign(Proof);
#endif
}

void CDDFileViewer::LoadAccount()
{
	if(auto Proof = ReadDeviceProof(); Proof != m_DeviceProof)
	{
		SetLoginTicket({});
		m_DeviceProof = std::move(Proof);
	}
}

const char *CDDFileViewer::AccountProject() const
{
	const char *pProject = Client()->State() == IClient::STATE_ONLINE ? ServerProject() : nullptr;
	return pProject ? pProject : "DDNet";
}

bool CDDFileViewer::LoggedIn()
{
	if(!m_AccountLoaded && g_Config.m_BcViewer)
	{
		LoadAccount();
		m_AccountLoaded = true;
		if(!Active() && SourceEnabled(SOURCE_DDFILE) && !m_DeviceProof.empty() && m_LoginTicket.empty() && !m_aLoginProof[0])
			m_pLoginRequest = RequestDeviceTicket(AccountProject());
	}
	return HasDDFileAccount();
}

bool CDDFileViewer::RemoveDeviceProof()
{
#if defined(CONF_FAMILY_WINDOWS)
	return !Storage()->FileExists(VIEWER_DEVICE, IStorage::TYPE_SAVE) || Storage()->RemoveFile(VIEWER_DEVICE, IStorage::TYPE_SAVE);
#elif defined(CONF_PLATFORM_ANDROID)
	return StoreAndroidViewerDeviceProof(nullptr);
#else
	return true;
#endif
}

void CDDFileViewer::ToggleLogin()
{
	if(Active() || !g_Config.m_BcViewer)
		return;
	m_pLoginError = nullptr;
	if(m_aLoginProof[0])
	{
		CancelLogin();
		return;
	}
	if(!LoggedIn())
	{
		StartLogin(AccountProject());
		return;
	}
	CancelLogin();
	if(!m_DeviceProof.empty() && !RemoveDeviceProof())
	{
		m_pLoginError = "Could not remove the saved DDFile login. Try again.";
		return;
	}
	m_DeviceProof.clear();
	SetLoginTicket({});
	m_CachedDDFileRuns.reset();
	std::erase_if(m_vCachedDemos, [&](const CCachedDemo &Demo) {
		if(!Demo.m_Key.starts_with(PLAYER_DEMOS_API))
			return false;
		Storage()->RemoveFile(Demo.m_Path.c_str(), IStorage::TYPE_SAVE);
		return true;
	});
}

std::shared_ptr<IHttpRequest> CDDFileViewer::RequestDeviceTicket(const char *pProject)
{
	char aBody[128];
	str_format(aBody, sizeof(aBody), "{\"device\":\"%s\",\"project\":\"%s\"}", m_DeviceProof.c_str(), pProject);
	std::shared_ptr<IHttpRequest> pRequest = HttpPostJson(VIEWER_CONNECT_API, aBody);
	pRequest->LogProgress(HTTPLOG::SENSITIVE);
	pRequest->FollowRedirects(false);
	pRequest->MaxResponseSize(4096);
	pRequest->Timeout(CTimeout{4000, 12000, 0, 0});
	pRequest->FailOnErrorStatus(false);
	Http()->Run(pRequest);
	return pRequest;
}

bool CDDFileViewer::ReadLoginResponse(const IHttpRequest &Request)
{
	const std::unique_ptr<json_value, decltype(&json_value_free)> pJson(Request.ResultJson(), json_value_free);
	if(!pJson)
		return false;
	SetLoginTicket(PlaybackTicket(*pJson));
	if(m_LoginTicket.empty())
		return false;
	m_AccountName = ReadAccountName(*pJson);
	const json_value &Remember = (*pJson)["remember"];
	if(m_aLoginProof[0] && Remember.type == json_boolean && Remember.u.boolean)
		SaveDeviceProof(m_aLoginProof);
	return true;
}

void CDDFileViewer::RejectDevice()
{
	const auto Stored = ReadDeviceProof();
	if(Stored == m_DeviceProof)
		RemoveDeviceProof();
	m_DeviceProof = Stored == m_DeviceProof ? std::string() : Stored;
	SetLoginTicket({});
}

bool CDDFileViewer::StartDeviceRenewal(int RunIndex)
{
	if(m_ArchiveProject.empty() || m_TriedDeviceRenewal || !ValidProof(m_DeviceProof))
		return false;
	m_TriedDeviceRenewal = true;
	m_RenewingDevice = true;
	m_RenewRun = RunIndex;
	SetLoginTicket({});
	m_pArchiveError = nullptr;
	m_ArchivePickerOpen = true;
	m_pArchiveRequest = RequestDeviceTicket(m_ArchiveProject.c_str());
	return true;
}

void CDDFileViewer::FinishDeviceRenewal(const IHttpRequest &Request, int Status)
{
	const int RunIndex = std::exchange(m_RenewRun, -1);
	if(Status == 200 && ReadLoginResponse(Request))
	{
		if(RunIndex < 0)
			FetchArchive();
		else
			StartRun(RunIndex);
		return;
	}
	if(Status == 401)
	{
		RejectDevice();
		if(m_DeviceProof.empty())
		{
			if(TryArchiveFallback())
				m_aTriedSources[SOURCE_DDFILE] = false;
			return;
		}
	}
	if(TryArchiveFallback())
		return;
	if(Status == 403)
	{
		str_format(m_aArchiveError, sizeof(m_aArchiveError), BcLocalize("These demos require %s access on DDFile."), m_ArchiveProject.c_str());
		m_pArchiveError = m_aArchiveError;
	}
	else
		m_pArchiveError = BcLocalize("The DDFile archive is temporarily unavailable.");
}

void CDDFileViewer::LoginFailed(const char *pMessage)
{
	CancelLogin();
	if(m_ArchiveOpen)
		m_pArchiveError = BcLocalize(pMessage);
	else
		m_pLoginError = pMessage;
}

void CDDFileViewer::StartLogin(const char *pProject)
{
	if(m_aLoginProof[0] || !pProject[0])
		return;
	SHA256_DIGEST Random;
	secure_random_fill(Random.data, sizeof(Random.data));
	sha256_str(Random, m_aLoginProof, sizeof(m_aLoginProof));
	char aChallenge[SHA256_MAXSTRSIZE];
	sha256_str(sha256(m_aLoginProof, sizeof(m_aLoginProof) - 1), aChallenge, sizeof(aChallenge));
	str_copy(m_aLoginCode, aChallenge);
	char aUrl[256];
#if defined(CONF_FAMILY_WINDOWS) || defined(CONF_PLATFORM_ANDROID)
	str_format(aUrl, sizeof(aUrl), "%s?request=%s&project=%s&remember=1", VIEWER_CONNECT_API, aChallenge, pProject);
#else
	str_format(aUrl, sizeof(aUrl), "%s?request=%s&project=%s", VIEWER_CONNECT_API, aChallenge, pProject);
#endif
	m_pArchiveError = nullptr;
	if(!Client()->ViewLink(aUrl))
	{
		LoginFailed("Could not open the browser.");
		return;
	}
	m_NextLoginPoll = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	m_LoginDeadline = m_NextLoginPoll + std::chrono::minutes(4);
}

void CDDFileViewer::CancelLogin()
{
	if(m_pLoginRequest)
		m_pLoginRequest->Abort();
	m_pLoginRequest.reset();
	mem_zero(m_aLoginProof, sizeof(m_aLoginProof));
	mem_zero(m_aLoginCode, sizeof(m_aLoginCode));
}

void CDDFileViewer::UpdateLogin()
{
	const bool SigningIn = m_aLoginProof[0] != '\0';
	if(!SigningIn && !m_pLoginRequest)
		return;
	if(!SigningIn && !SourceEnabled(SOURCE_DDFILE))
	{
		CancelLogin();
		return;
	}
	const auto Now = std::chrono::steady_clock::now();
	if(SigningIn && Now >= m_LoginDeadline)
	{
		LoginFailed("Sign-in timed out. Try again.");
		return;
	}
	if(m_pLoginRequest)
	{
		if(!m_pLoginRequest->Done())
			return;
		const auto pRequest = std::exchange(m_pLoginRequest, nullptr);
		const int Status = pRequest->State() == EHttpState::DONE ? pRequest->StatusCode() : 0;
		if(Status == 200 && ReadLoginResponse(*pRequest))
		{
			CancelLogin();
			if(m_ArchiveOpen && m_Archive.m_Source == SOURCE_DDFILE && Client()->State() == IClient::STATE_ONLINE)
				FetchArchive();
			return;
		}
		if(!SigningIn)
		{
			if(Status == 401)
				RejectDevice();
			return;
		}
		m_NextLoginPoll = Now + std::chrono::seconds(4);
	}
	if(Now < m_NextLoginPoll)
		return;
	char aBody[128];
	str_format(aBody, sizeof(aBody), "{\"proof\":\"%s\"}", m_aLoginProof);
	m_pLoginRequest = HttpPostJson(VIEWER_CONNECT_API, aBody);
	m_pLoginRequest->LogProgress(HTTPLOG::SENSITIVE);
	m_pLoginRequest->FollowRedirects(false);
	m_pLoginRequest->MaxResponseSize(4096);
	m_pLoginRequest->Timeout(CTimeout{4000, 8000, 0, 0});
	m_pLoginRequest->FailOnErrorStatus(false);
	Http()->Run(m_pLoginRequest);
}

int CDDFileViewer::ReadDDFileRuns(const IHttpRequest &Request)
{
	const std::unique_ptr<json_value, decltype(&json_value_free)> pJson(Request.ResultJson(), json_value_free);
	if(!pJson)
		return 0;
	const json_value &Map = (*pJson)["map"];
	const json_value &Runs = (*pJson)["runs"];
	const std::string_view Project = ReadArchiveProject((*pJson)["project"]);
	if(Map.type != json_string || std::string_view(Map.u.string.ptr, Map.u.string.length) != GameClient()->Map()->BaseName() ||
		Runs.type != json_array || Project.empty() || (!m_ArchiveProject.empty() && Project != m_ArchiveProject))
		return 0;
	m_ArchiveProject = Project;
	m_Archive.m_DDNetPlayerDemos = Project == "DDNet";

	int Count = 0;
	for(unsigned i = 0; i < Runs.u.array.length && Count < (int)m_Archive.m_Runs.size(); ++i)
	{
		const json_value &Run = Runs[i];
		const json_value &Id = Run["id"];
		const json_value &Name = Run["name"];
		SHA256_DIGEST Digest;
		if(Id.type != json_string || Id.u.string.length != SHA256_MAXSTRSIZE - 1 ||
			sha256_from_str(&Digest, Id.u.string.ptr) != 0 || Name.type != json_string ||
			!Name.u.string.length || Name.u.string.length >= sizeof(CArchiveRun::m_aName) ||
			!std::cmp_equal(Name.u.string.length, str_length(Name.u.string.ptr)) || !str_utf8_check(Name.u.string.ptr))
			continue;
		CArchiveRun Entry;
		sha256_str(Digest, Entry.m_aId, sizeof(Entry.m_aId));
		str_copy(Entry.m_aName, Name.u.string.ptr);
		str_sanitize_cc(Entry.m_aName);
		const json_value &Boards = Run["boards"];
		Entry.m_Rank = BoardPlace(Boards["rank"]);
		Entry.m_TeamRank = BoardPlace(Boards["team"]);
		m_Archive.m_Runs[Count++] = Entry;
	}
	return Count;
}

std::optional<int> CDDFileViewer::ReadOfficialRuns(const IHttpRequest &Request)
{
	const auto Recordings = m_OfficialCatalog.ReadRuns(GameClient()->Map()->BaseName(), Request, MAX_ARCHIVE_RUNS / 2);
	if(!Recordings)
		return std::nullopt;

	int Count = 0;
	for(const auto &Recording : *Recordings)
	{
		auto &Run = m_Archive.m_Runs[Count++];
		Run = CArchiveRun{};
		str_copy(Run.m_aName, Recording.m_Name.c_str());
		str_copy(Run.m_aOfficialBlob, Recording.m_Blob.c_str());
		str_copy(Run.m_aOfficialRevision, Recording.m_Revision.c_str());
		Run.m_Camera = Recording.m_Camera;
		Run.m_SingleFinisher = Recording.m_SingleFinisher;
		Run.m_Teammates = Recording.m_Teammates;
		Run.m_Rank = Recording.m_Rank;
		Run.m_TeamRank = Recording.m_TeamRank;
	}
	return Count;
}

const CDDFileViewer::CCachedDemo *CDDFileViewer::FindCachedDemo() const
{
	const auto It = std::ranges::find(m_vCachedDemos, m_DemoCacheKey, &CCachedDemo::m_Key);
	return It != m_vCachedDemos.end() && Storage()->FileExists(It->m_Path.c_str(), IStorage::TYPE_SAVE) ? &*It : nullptr;
}

void CDDFileViewer::ClearDemoCache()
{
	for(const auto &Demo : m_vCachedDemos)
		Storage()->RemoveFile(Demo.m_Path.c_str(), IStorage::TYPE_SAVE);
	m_vCachedDemos.clear();
}

void CDDFileViewer::UseCachedDemo(const CCachedDemo &Demo)
{
	str_copy(m_aTemporaryDemo, Demo.m_Path.c_str());
	m_UsingCachedDemo = true;
	m_pPreparedIndex = Demo.m_pIndex;
	log_debug("ddfile/viewer", "reusing archive demo from session cache");
	FinishDownload(200, true);
}

void CDDFileViewer::StartPreferredArchiveRun()
{
	if(SourceEnabled(SOURCE_DDNET) && m_Archive.m_Source == SOURCE_DDFILE && m_Archive.m_DDNetPlayerDemos)
		m_OfficialCatalog.RequestRanks(*Http(), GameClient()->Map()->BaseName());
	const auto Board = BoardRuns(m_Archive, m_Archive.m_TeamBoard);
	StartRun(std::max(0, PreferredBoardRun(m_Archive, m_Archive.m_TeamBoard, Board)));
}

void CDDFileViewer::StartRun(int RunIndex, bool UseCache)
{
	if(RunIndex < 0 || RunIndex >= m_Archive.m_Count || RunIndex >= MAX_ARCHIVE_RUNS)
	{
		ShowArchiveError(BcLocalize("Could not open the demo."));
		return;
	}
	KeepReplayBehindPicker();
	RemoveTemporaryDemo();
	m_Archive.m_Index = RunIndex;
	m_pArchiveError = nullptr;
	CArchiveRun &Run = m_Archive.m_Runs[RunIndex];
	Run.m_MatchedCamera = -1;
	if(m_Archive.m_Source == SOURCE_LOCAL)
	{
		const bool PrepareMap = !Run.m_MapMatches && !Client()->DemoPlayer_FindInGameScene(Run.m_LocalMap);
		m_pIndexJob = std::make_shared<CIndexDemoJob>(*Storage(), Run.m_LocalPath.c_str(), true, PrepareMap);
		Engine()->AddJob(m_pIndexJob);
		return;
	}
	if((Run.m_Rank >= 0) != (Run.m_TeamRank >= 0))
		m_Archive.m_TeamBoard = Run.m_TeamRank >= 0;
	m_OfficialDownload = m_Archive.m_Source == SOURCE_DDNET;
	char aUrl[768];
	if(m_OfficialDownload)
	{
		str_format(aUrl, sizeof(aUrl), "%s%s%s%s", COfficialReplayCatalog::DEMO_URL, Run.m_aOfficialBlob,
			Run.m_aOfficialRevision[0] ? "?v=" : "", Run.m_aOfficialRevision);
	}
	else
	{
		char aMap[MAX_MAP_LENGTH * 3 + 1];
		EscapeUrl(aMap, GameClient()->Map()->BaseName());
		str_format(aUrl, sizeof(aUrl), "%s?map=%s&project=%s&run=%s", PLAYER_DEMOS_API, aMap, m_ArchiveProject.c_str(), Run.m_aId);
	}
	m_DemoCacheKey = aUrl;
	if(!m_OfficialDownload)
		m_DemoCacheKey += '#' + std::to_string(m_LoginGeneration);
	if(const CCachedDemo *pCached = UseCache ? FindCachedDemo() : nullptr)
	{
		UseCachedDemo(*pCached);
		return;
	}
	Storage()->CreateFolder(VIEWER_CACHE, IStorage::TYPE_SAVE);
	str_format(m_aTemporaryDemo, sizeof(m_aTemporaryDemo), "%s/preview-%d-%lld.demo", VIEWER_CACHE, process_id(), (long long)time_get());
	if(m_OfficialDownload)
		str_format(m_aCompressedDemo, sizeof(m_aCompressedDemo), "%s.gz", m_aTemporaryDemo);
	m_pArchiveRequest = HttpGetFile(aUrl, Storage(), m_OfficialDownload ? m_aCompressedDemo : m_aTemporaryDemo, IStorage::TYPE_SAVE);
	AddArchiveAuthorization(*m_pArchiveRequest);
	m_pArchiveRequest->Timeout(CTimeout{4000, m_OfficialDownload ? 240000L : 35000L, 1024, 8});
	m_pArchiveRequest->MaxResponseSize(m_OfficialDownload ? MAX_OFFICIAL_DEMO_BYTES : MAX_DEMO_BYTES);
	m_pArchiveRequest->FailOnErrorStatus(false);
	m_pArchiveRequest->SkipByFileTime(false);
	m_pArchiveRequest->ValidateBeforeOverwrite(true);
	Http()->Run(m_pArchiveRequest);
}

void CDDFileViewer::FinishLocalRun(std::unique_ptr<CReplayMap> pReplayMap)
{
	const auto &Run = m_Archive.m_Runs[m_Archive.m_Index];
	bool WrongMap = false;
	const char *pError = m_pPreparedIndex ? PlayLocal(Run.m_LocalPath.c_str(), m_ViewerPosition, &WrongMap, std::move(pReplayMap)) :
						BcLocalize("Could not open the demo.");
	if(!pError)
	{
		if(!m_pPendingPlayer)
			CompleteArchivePlayback();
		return;
	}
	if(WrongMap && m_ArchiveBehindPicker && m_ArchiveBehindPicker->m_Source == SOURCE_LOCAL)
	{
		auto &Previous = *m_ArchiveBehindPicker;
		auto *const pBegin = Previous.m_Runs.data();
		auto *const pEnd = pBegin + Previous.m_Count;
		auto *const pRemoved = std::ranges::find(pBegin, pEnd, Run.m_LocalPath, &CArchiveRun::m_LocalPath);
		if(pRemoved != pEnd && pRemoved != pBegin + Previous.m_Index)
		{
			if(pRemoved < pBegin + Previous.m_Index)
				--Previous.m_Index;
			std::move(pRemoved + 1, pEnd, pRemoved);
			--Previous.m_Count;
			ReturnFromArchive();
			return;
		}
	}
	if(m_TryNextSource && m_Archive.m_Count > 1)
	{
		auto *pRemoved = m_Archive.m_Runs.data() + m_Archive.m_Index;
		std::move(pRemoved + 1, m_Archive.m_Runs.data() + m_Archive.m_Count, pRemoved);
		--m_Archive.m_Count;
		StartRun(PreferredBoardRun(m_Archive, false, BoardRuns(m_Archive, false)));
	}
	else if(!TryArchiveFallback())
		ShowArchiveError(pError);
}

void CDDFileViewer::RemoveTemporaryDemo()
{
	if(m_aCompressedDemo[0])
	{
		Storage()->RemoveFile(m_aCompressedDemo, IStorage::TYPE_SAVE);
		m_aCompressedDemo[0] = '\0';
	}
	if(m_aTemporaryDemo[0])
	{
		if(!m_UsingCachedDemo)
			Storage()->RemoveFile(m_aTemporaryDemo, IStorage::TYPE_SAVE);
		m_aTemporaryDemo[0] = '\0';
	}
	m_UsingCachedDemo = false;
	m_pPreparedIndex.reset();
}

void CDDFileViewer::UpdateArchive()
{
	if(!m_pArchiveRequest->Done() || (m_Archive.m_Source == SOURCE_DDNET && m_Archive.m_Index < 0 && m_OfficialCatalog.Loading()))
		return;
	const auto pRequest = std::exchange(m_pArchiveRequest, nullptr);
	const int Status = pRequest->State() == EHttpState::DONE ? pRequest->StatusCode() : 0;
	if(std::exchange(m_RenewingDevice, false))
	{
		FinishDeviceRenewal(*pRequest, Status);
		return;
	}
	if(std::exchange(m_CheckingAvailability, false))
	{
		const std::unique_ptr<json_value, decltype(&json_value_free)> pJson(Status == 200 ? pRequest->ResultJson() : nullptr, json_value_free);
		const std::string_view Project = pJson ? ReadArchiveProject((*pJson)["project"]) : std::string_view{};
		const char *pQuery = m_ArchiveProject.empty() ? m_pServerProject : m_ArchiveProject.c_str();
		const bool Valid = !Project.empty() && (str_comp(pQuery, "auto") == 0 || Project == pQuery) &&
				   (*pJson)["available"].type == json_boolean;
		m_DDFileAvailable = Valid && (*pJson)["available"].u.boolean;
		if(m_ArchiveProject.empty() && m_SharedArchiveMap && !m_DDFileAvailable && (Valid || Status == 404) &&
			(Valid ? Project : std::string_view(pQuery)) != "DDNet")
		{
			m_ArchiveProject = "DDNet";
			FetchArchive(true);
			return;
		}
		if(Valid)
		{
			m_ArchiveProject = Project;
			m_pArchiveError = m_DDFileAvailable ? nullptr : BcLocalize("DDFile has no player demos for this map.");
			if(m_DDFileAvailable && !m_LoginTicket.empty())
			{
				FetchArchive();
				return;
			}
			if(m_DDFileAvailable && StartDeviceRenewal())
				return;
		}
		else
			m_pArchiveError = Status == 404 ? BcLocalize("DDFile has no player demos for this map.") : BcLocalize("The DDFile archive is temporarily unavailable.");
		TryArchiveFallback();
		return;
	}
	if(m_Archive.m_Index == -1)
	{
		if(Status == 200 && m_Archive.m_Source == SOURCE_DDNET)
		{
			const auto Count = ReadOfficialRuns(*pRequest);
			if(!Count)
			{
				if(!TryArchiveFallback())
					ShowArchiveError(BcLocalize("The DDNet archive is temporarily unavailable."));
				return;
			}
			m_Archive.m_Count = *Count;
			if(m_Archive.m_Count == 0)
			{
				m_DDNetHasNoReplay = true;
				if(m_ArchiveBehindPicker)
					ReturnFromArchive();
				else if(!TryArchiveFallback())
					ShowArchiveError(BcLocalize("DDNet has no public demo for this map."));
				return;
			}
		}
		else if(Status == 200)
		{
			m_Archive.m_Count = ReadDDFileRuns(*pRequest);
			m_DDFileAvailable = m_Archive.m_Count > 0;
			if(!m_DDFileAvailable)
			{
				m_CachedDDFileRuns.reset();
				if(!TryArchiveFallback())
					ShowArchiveError(BcLocalize("DDFile has no player demos for this map."));
				return;
			}
			m_CachedDDFileRuns = CDDFileRunList{m_ArchiveProject, {m_Archive.m_Runs.begin(), m_Archive.m_Runs.begin() + m_Archive.m_Count}};
		}
		if(m_Archive.m_Count > 0)
		{
			StartPreferredArchiveRun();
			return;
		}
		FinishDownload(Status, false);
		return;
	}
	pRequest->OnValidation(Status == 200);
	const bool Ready = Status == 200 && pRequest->State() == EHttpState::DONE;
	if(Ready && m_OfficialDownload)
	{
		char aMagic[7] = {};
		IOHANDLE File = Storage()->OpenFile(m_aCompressedDemo, IOFLAG_READ, IStorage::TYPE_SAVE);
		const auto Read = File ? io_read(File, aMagic, sizeof(aMagic)) : 0;
		if(File)
			io_close(File);
		constexpr char aDemoMagic[] = "TWDEMO";
		if(Read == sizeof(aMagic) && std::ranges::equal(aMagic, aDemoMagic))
		{
			const bool Moved = Storage()->RenameFile(m_aCompressedDemo, m_aTemporaryDemo, IStorage::TYPE_SAVE);
			if(Moved)
				m_aCompressedDemo[0] = '\0';
			FinishDownload(Status, Moved);
			return;
		}
		m_pUnpackJob = std::make_shared<CUnpackDemoJob>(*Storage(), m_aCompressedDemo, m_aTemporaryDemo);
		m_aCompressedDemo[0] = '\0';
		Kernel()->RequestInterface<IEngine>()->AddJob(m_pUnpackJob);
		return;
	}
	FinishDownload(Status, Ready, pRequest->ResponseTooLarge());
}

bool CDDFileViewer::TryNextArchiveRun()
{
	if(m_Archive.m_Count <= 1 || !m_Archive.HasRun() || (m_ArchiveBehindPicker && m_ArchiveBehindPicker->m_Source == m_Archive.m_Source))
		return false;
	auto *pRemoved = m_Archive.m_Runs.data() + m_Archive.m_Index;
	std::move(pRemoved + 1, m_Archive.m_Runs.data() + m_Archive.m_Count, pRemoved);
	--m_Archive.m_Count;
	const auto Board = BoardRuns(m_Archive, m_Archive.m_TeamBoard);
	StartRun(Board.m_Count ? Board.m_aIndices[0] : 0);
	return true;
}

void CDDFileViewer::FinishDownload(int Status, bool Ready, bool TooLarge)
{
	if(TooLarge)
	{
		RemoveTemporaryDemo();
		if(m_TryNextSource && TryNextArchiveRun())
			return;
		if(!TryArchiveFallback())
			ShowArchiveError(BcLocalize("The demo is too large."));
		return;
	}
	const char *pError = m_Archive.m_Source == SOURCE_DDNET ? BcLocalize("The DDNet archive is temporarily unavailable.") : BcLocalize("The DDFile archive is temporarily unavailable.");
	if(Ready)
	{
		if(!m_pPreparedIndex)
		{
			m_pIndexJob = std::make_shared<CIndexDemoJob>(*Storage(), m_aTemporaryDemo);
			Kernel()->RequestInterface<IEngine>()->AddJob(m_pIndexJob);
			return;
		}
		bool WrongMap = false;
		pError = PlayLocal(m_aTemporaryDemo, m_ViewerPosition, &WrongMap);
		if(!pError)
		{
			if(!m_pPendingPlayer)
				CompleteArchivePlayback();
			return;
		}
		if(m_UsingCachedDemo && !WrongMap)
		{
			StartRun(m_Archive.m_Index, false);
			return;
		}
		if((WrongMap || m_TryNextSource) && TryNextArchiveRun())
			return;
	}
	RemoveTemporaryDemo();
	if(m_TryNextSource && m_Archive.m_Source == SOURCE_DDNET && Status == 404 && TryNextArchiveRun())
		return;
	if(m_Archive.m_Source == SOURCE_DDFILE && (Status == 401 || Status == 409) && !m_TriedDeviceRenewal)
	{
		if(m_DDFileAvailable && StartDeviceRenewal(m_Archive.m_Index))
			return;
		if(!m_DDFileAvailable && m_Archive.m_Index < 0 && (Status == 401 || !m_DeviceProof.empty()))
		{
			SetLoginTicket({});
			FetchArchive();
			return;
		}
	}
	if(Status == 404 && m_Archive.m_Source == SOURCE_DDNET && m_Archive.m_Index < 0)
		pError = BcLocalize("DDNet has no public demo for this map.");
	if(m_Archive.m_Source == SOURCE_DDFILE && Status == 401)
	{
		SetLoginTicket({});
		pError = BcLocalize("Sign in through your browser to watch replays from the DDFile archive.");
	}
	else if(m_Archive.m_Source == SOURCE_DDFILE && Status == 403)
	{
		m_CachedDDFileRuns.reset();
		str_format(m_aArchiveError, sizeof(m_aArchiveError), BcLocalize("These demos require %s access on DDFile."),
			m_ArchiveProject.empty() ? m_pServerProject : m_ArchiveProject.c_str());
		pError = m_aArchiveError;
	}
	else if(m_Archive.m_Source == SOURCE_DDFILE && Status == 409)
	{
		SetLoginTicket({});
		pError = BcLocalize("Refresh project access in your DDFile account, then sign in again.");
	}
	else if(m_Archive.m_Source == SOURCE_DDFILE && Status == 404)
	{
		m_CachedDDFileRuns.reset();
		if(m_Archive.HasRun() && !std::exchange(m_TriedDDFileListRefresh, true))
		{
			m_Archive.m_Count = 0;
			m_Archive.m_Index = -1;
			FetchArchive();
			return;
		}
		pError = BcLocalize("This demo is no longer available.");
	}
	else if(Status == 429 && m_Archive.m_Source == SOURCE_DDNET)
		pError = BcLocalize("The DDNet archive is busy. Try again shortly.");
	const bool SignInRequired = m_Archive.m_Source == SOURCE_DDFILE && Status == 401 && m_DeviceProof.empty();
	if(TryArchiveFallback())
	{
		if(SignInRequired)
			m_aTriedSources[SOURCE_DDFILE] = false;
	}
	else
		ShowArchiveError(SignInRequired && m_DDFileAvailable ? nullptr : pError);
}

void CDDFileViewer::CompleteArchivePlayback()
{
	RememberArchiveRun();
	if(!IsOpeningLocalArchive())
	{
		const auto It = std::ranges::find(m_vCachedDemos, m_DemoCacheKey, &CCachedDemo::m_Key);
		if(It != m_vCachedDemos.end())
		{
			if(!m_UsingCachedDemo)
				Storage()->RemoveFile(It->m_Path.c_str(), IStorage::TYPE_SAVE);
			m_vCachedDemos.erase(It);
		}
		m_vCachedDemos.push_back({m_DemoCacheKey, m_aTemporaryDemo, std::move(m_pPreparedIndex)});
		if(m_vCachedDemos.size() > MAX_CACHED_DEMOS)
		{
			Storage()->RemoveFile(m_vCachedDemos.front().m_Path.c_str(), IStorage::TYPE_SAVE);
			m_vCachedDemos.erase(m_vCachedDemos.begin());
		}
		m_aTemporaryDemo[0] = '\0';
		m_UsingCachedDemo = false;
		m_TriedDeviceRenewal = false;
	}
	m_pPreparedIndex.reset();
	m_TryNextSource = false;
	if(std::exchange(m_SaveArchiveSource, false))
		g_Config.m_ClDdfileViewerSource = m_Archive.m_Source == SOURCE_DDNET ? PREFER_DDNET : m_Archive.m_Source;
	m_ArchivePickerOpen = false;
	log_debug("ddfile/viewer", "loaded archive demo from %s", IsOpeningLocalArchive() ? "local storage" : m_OfficialDownload ? "ddnet.org" :
																   "ddfile.tw");
}

void CDDFileViewer::SetNativeScene(CGameClient *pScene)
{
	ResetAutoPause();
	m_pNativeScene = pScene;
	if(!pScene && !m_ReplacingNativePlayback)
		Close();
}

CUi *CDDFileViewer::Ui() const
{
	return m_pNativeScene ? m_pNativeScene->Ui() : CComponentInterfaces::Ui();
}

void CDDFileViewer::Close()
{
	if(m_pNativeScene)
		Client()->DemoPlayer_RequestInGameClose();
	if(!m_ArchiveOpen && !m_pPendingPlayer)
		return;
	CancelArchiveRequest();
	CancelLogin();
	m_ArchiveBehindPicker.reset();
	m_aArchiveHistory = {};
	m_ArchiveOpen = false;
	m_WaitingForArchiveSources = false;
	m_Archive.m_Count = 0;
	m_Archive.m_Index = -1;
	m_NextRunIndex = -1;
	m_NextSource = -1;
	m_SkippedArchiveSource = -1;
	m_ArchivePickerOpen = false;
	GameClient()->m_Chat.ResetReplayMentions();
	m_TryNextSource = false;
	m_SaveArchiveSource = false;
	m_OfficialDownload = false;
	m_pArchiveError = nullptr;
	m_ViewerPosition.reset();
	m_ViewerTeammatePosition.reset();
	m_ViewFollowsTee = false;
	m_ViewFollowName.clear();
	Ui()->ClosePopupMenus();
	Ui()->SetHotItem(nullptr);
	Ui()->SetActiveItem(nullptr);
	Ui()->ClearHotkeys();
	log_debug("ddfile/viewer", "closed on server tick %d (state %d)", Client()->GameTick(0), Client()->State());
}

void CDDFileViewer::OnUpdate()
{
	if(!g_Config.m_BcViewer || !Client()->DemoPlayer_CanPlayInGame())
	{
		if(m_Enabled || (!g_Config.m_BcViewer && m_AccountLoaded))
		{
			OnReset();
			SetLoginTicket({});
			m_DeviceProof.clear();
			m_AccountLoaded = false;
			m_pLoginError = nullptr;
			m_Enabled = false;
		}
		if(g_Config.m_BcViewer)
			UpdateLogin();
		return;
	}
	if(!m_Enabled)
	{
		InitViewer();
		m_Enabled = true;
	}
	const std::array EnabledOnlineSources{SourceEnabled(SOURCE_DDNET), SourceEnabled(SOURCE_DDFILE)};
	if(m_aEnabledOnlineSources != EnabledOnlineSources)
	{
		m_aEnabledOnlineSources = EnabledOnlineSources;
		ResetMenuCheck();
		if(!SourceEnabled(SOURCE_DDNET))
			m_OfficialCatalog.CancelRequests();
		if(m_ArchiveOpen && !m_WaitingForArchiveSources && !SourceEnabled(m_Archive.m_Source))
			Close();
	}
	if(SourceEnabled(SOURCE_DDNET))
		m_OfficialCatalog.Update(*Engine());
	UpdateMenuAvailability();
	UpdateLogin();
	if(!m_ArchiveOpen && !m_pPendingPlayer)
		return;
	if(m_WaitingForArchiveSources)
	{
		OpenPreferredArchive();
		return;
	}
	if(m_NextSource >= 0)
	{
		SelectArchive(std::exchange(m_NextSource, -1));
		return;
	}
	if(m_pArchiveRequest)
	{
		UpdateArchive();
		return;
	}
	if(m_pUnpackJob)
	{
		if(m_pUnpackJob->State() == IJob::STATE_DONE)
		{
			const bool Ready = m_pUnpackJob->TakeOutput();
			const bool TooLarge = m_pUnpackJob->TooLarge();
			m_pUnpackJob.reset();
			FinishDownload(200, Ready, TooLarge);
		}
		return;
	}
	if(m_pIndexJob)
	{
		if(m_pIndexJob->State() == IJob::STATE_DONE)
		{
			const auto pJob = std::exchange(m_pIndexJob, nullptr);
			m_pPreparedIndex = pJob->TakeIndex();
			if(IsOpeningLocalArchive())
				FinishLocalRun(pJob->TakeReplayMap());
			else if(m_pPreparedIndex)
				FinishDownload(200, true);
			else if(!TryArchiveFallback())
			{
				RemoveTemporaryDemo();
				ShowArchiveError(BcLocalize("Could not open the demo."));
			}
		}
		return;
	}
	if(m_NextRunIndex >= 0)
	{
		m_TriedDDFileListRefresh = false;
		StartRun(std::exchange(m_NextRunIndex, -1));
		return;
	}
	if(m_pPendingPlayer)
	{
		FindStartPosition();
		return;
	}
}

void CDDFileViewer::CancelOpening()
{
	if(m_ArchiveBehindPicker)
		ReturnFromArchive();
	else
		Close();
}

bool CDDFileViewer::OnInput(const IInput::CEvent &Event)
{
	if(!m_ArchiveOpen || (m_pNativeScene && !m_ArchivePickerOpen && !Opening()))
		return false;
	if((Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key == KEY_ESCAPE)
	{
		if(Opening())
			CancelOpening();
		else
			ReturnFromArchive();
	}
	else
		Ui()->OnInput(Event);
	return true;
}

bool CDDFileViewer::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	if(!Active())
		return false;
	Ui()->ConvertMouseMove(&x, &y, CursorType);
	Ui()->OnCursorMove(x, y);
	return true;
}

void CDDFileViewer::OnDemoPlayerSnapshot(void *pData, int Size)
{
	const auto *pSnapshot = static_cast<const CSnapshot *>(pData);
	if(pSnapshot && m_pPendingPlayer && m_pSeekCollision && m_SeekAnchor && pSnapshot->IsValid(Size))
		ReadSeekSnapshot(*pSnapshot, m_pPendingPlayer->BaseInfo()->m_CurrentTick);
}

int CDDFileViewer::ArchiveCamera() const
{
	return m_Archive.HasRun() ? m_Archive.m_Runs[m_Archive.m_Index].Camera() : -1;
}

void CDDFileViewer::ReadSeekSnapshot(const CSnapshot &Snapshot, int Tick)
{
	if(m_SeekRace == ESeekRace::FINISHED)
		return;
	const auto *pRun = m_Archive.HasRun() ? &m_Archive.m_Runs[m_Archive.m_Index] : nullptr;
	int Id = pRun ? pRun->m_Camera : -1;
	const bool SeekTeammates = Id >= 0 && (m_BestPositionPlayer != Id || m_BestPositionUsesTeammateAnchor) && pRun->m_Teammates.any();
	CUnpacker Unpacker;
	if(Id < 0 && !m_SeekAnyPlayer)
	{
		for(int i = 0; i < Snapshot.NumItems(); ++i)
		{
			const auto *pItem = Snapshot.GetItem(i);
			if(pItem->Id() >= MAX_CLIENTS || pItem->InternalType() != NETOBJTYPE_PLAYERINFO)
				continue;
			Unpacker.Reset(pItem->Data(), Snapshot.GetItemSize(i));
			const auto *pInfo = static_cast<const CNetObj_PlayerInfo *>(m_NetObjects.SecureUnpackObj(NETOBJTYPE_PLAYERINFO, &Unpacker));
			if(pInfo && pInfo->m_Local)
			{
				Id = pItem->Id();
				break;
			}
		}
	}
	std::array<bool, MAX_CLIENTS> aPresent{};
	for(int i = 0; (Id >= 0 || m_SeekAnyPlayer) && i < Snapshot.NumItems(); ++i)
	{
		const auto *pItem = Snapshot.GetItem(i);
		const int PlayerId = pItem->Id();
		if(pItem->InternalType() != NETOBJTYPE_CHARACTER || !in_range(PlayerId, 0, MAX_CLIENTS - 1) ||
			(PlayerId != Id && !m_SeekAnyPlayer && !(SeekTeammates && pRun->m_Teammates.test(PlayerId))))
			continue;
		Unpacker.Reset(pItem->Data(), Snapshot.GetItemSize(i));
		const auto *pCharacter = static_cast<const CNetObj_Character *>(m_NetObjects.SecureUnpackObj(NETOBJTYPE_CHARACTER, &Unpacker));
		if(!pCharacter || !in_range(pCharacter->m_X, -MAX_SCENE_COORDINATE, MAX_SCENE_COORDINATE) ||
			!in_range(pCharacter->m_Y, -MAX_SCENE_COORDINATE, MAX_SCENE_COORDINATE))
			continue;

		aPresent[PlayerId] = true;
		auto &SeekPlayer = PlayerId == Id ? m_SeekPrimary : m_aSeekPlayers[PlayerId];
		auto Character = *pCharacter;
		auto &Collision = *m_pSeekCollision;
		EvolveReplayCharacter(Character, Tick, Collision);
		const vec2 Position(Character.m_X, Character.m_Y);
		if(m_SeekRace == ESeekRace::BEFORE_START || m_SeekRace == ESeekRace::RUNNING)
		{
			const int Index = Collision.GetPureMapIndex(Position);
			const int RaceTile = m_SeekRace == ESeekRace::BEFORE_START ? TILE_START : TILE_FINISH;
			if(Collision.GetTileIndex(Index) == RaceTile || Collision.GetFrontTileIndex(Index) == RaceTile)
				m_SeekRace = m_SeekRace == ESeekRace::BEFORE_START ? ESeekRace::RUNNING : ESeekRace::FINISHED;
		}
		SeekPlayer.m_Checkpoint = CheckpointAt(Collision, Position, SeekPlayer.m_Checkpoint, SeekPlayer.m_PreviousPosition);
		SeekPlayer.m_PreviousPosition = Position;
		++m_PositionSamples;
		int Steps = m_SeekRegion.Steps(Position);
		const bool UseTeammateAnchor = Steps < 0;
		if(UseTeammateAnchor && m_SeekTeammateRegion && (m_BestPositionTick < 0 || m_BestPositionUsesTeammateAnchor))
			Steps = m_SeekTeammateRegion->Steps(Position);
		if(Steps < 0)
			continue;
		const auto &Anchor = UseTeammateAnchor ? *m_ViewerTeammatePosition : *m_SeekAnchor;
		const float Distance = length_squared(Position - Anchor.m_Position);
		if(UseTeammateAnchor && (Steps > SWITCH_MATCH_STEPS || Distance > SWITCH_MATCH_DISTANCE * SWITCH_MATCH_DISTANCE))
			continue;
		const int WantedCheckpoint = Anchor.m_Checkpoint;
		const auto Quality = [Primary = pRun ? pRun->m_Camera : -1, WantedCheckpoint](int Player, int PathLength, float DistanceSquared, int Checkpoint) {
			const bool Near = PathLength <= 6 && DistanceSquared < MAX_POSITION_DISTANCE * MAX_POSITION_DISTANCE;
			return std::tuple(Primary >= 0 && Player != Primary, !Near, WantedCheckpoint >= 0 && WantedCheckpoint != Checkpoint, Near ? 0 : PathLength, DistanceSquared);
		};
		if(m_BestPositionTick < 0 ||
			std::tuple(UseTeammateAnchor, Quality(PlayerId, Steps, Distance, SeekPlayer.m_Checkpoint)) <
				std::tuple(m_BestPositionUsesTeammateAnchor, Quality(m_BestPositionPlayer, m_BestPositionSteps, m_BestPositionDistance, m_BestPositionCheckpoint)))
		{
			m_BestPositionDistance = Distance;
			m_BestPositionSteps = Steps;
			m_BestPositionTick = Tick;
			m_BestPositionCheckpoint = SeekPlayer.m_Checkpoint;
			m_BestPositionPlayer = PlayerId;
			m_BestPositionUsesTeammateAnchor = UseTeammateAnchor;
		}
	}
	if(m_SeekAnyPlayer || SeekTeammates)
	{
		for(int PlayerId = 0; PlayerId < MAX_CLIENTS; ++PlayerId)
			if(!aPresent[PlayerId])
				m_aSeekPlayers[PlayerId] = {};
	}
	if(!in_range(Id, 0, MAX_CLIENTS - 1) || !aPresent[Id])
		m_SeekPrimary.m_PreviousPosition.reset();
}

void CDDFileViewer::FindStartPosition()
{
	using Clock = std::chrono::steady_clock;
	const auto SliceEnd = Clock::now() + std::chrono::milliseconds(3);
	auto *pRun = m_Archive.HasRun() ? &m_Archive.m_Runs[m_Archive.m_Index] : nullptr;
	do
	{
		const bool ExactOrClose = m_BestPositionDistance == 0.0f ||
					  (!m_ArchiveBehindPicker && m_BestPositionSteps == 0 && m_BestPositionDistance <= 4.0f);
		const bool Perfect = ExactOrClose && !m_BestPositionUsesTeammateAnchor &&
				     (!pRun || pRun->m_Camera < 0 || m_BestPositionPlayer == pRun->m_Camera) &&
				     (m_SeekAnchor->m_Checkpoint < 0 || m_BestPositionCheckpoint == m_SeekAnchor->m_Checkpoint);
		const bool TimedOut = Clock::now() >= m_PositionDeadline;
		if(!Perfect && !TimedOut && m_SeekRace != ESeekRace::FINISHED && m_pPendingPlayer->ReadNextTick())
			continue;
		auto pPlayer = std::move(m_pPendingPlayer);
		const int FirstTick = pPlayer->BaseInfo()->m_FirstTick;
		const int LeadIn = m_ArchiveBehindPicker || m_SeekAnyPlayer ? 0 : SERVER_TICK_SPEED;
		const bool Matched = m_BestPositionTick >= 0;
		const int WantedTick = Matched ? std::max(FirstTick, m_BestPositionTick - LeadIn) : FirstTick;
		if(pRun && (m_SeekAnyPlayer || (pRun->m_Camera >= 0 && m_BestPositionPlayer != pRun->m_Camera)))
			pRun->m_MatchedCamera = m_BestPositionPlayer;
		m_SeekAnchor.reset();
		m_SeekTeammateRegion.reset();
		m_pSeekCollision = nullptr;
		if(!Matched && pRun && !pRun->m_MapMatches &&
			(m_Archive.m_Source == SOURCE_DDFILE || (m_TryNextSource && IsOpeningLocalArchive())))
		{
			pPlayer->Stop();
			m_pPendingReplayMap.reset();
			log_debug("ddfile/viewer", "no matching position in the demo for another map version");
			if((m_Archive.m_Source == SOURCE_DDFILE || IsOpeningLocalArchive()) && TryNextArchiveRun())
				return;
			RemoveTemporaryDemo();
			if(!TryArchiveFallback())
				ShowArchiveError(BcLocalize("Could not find your position in the demo."));
			return;
		}
		m_pPendingReplayMap.reset();
		const char *pError = ActivateReplay(std::move(pPlayer), WantedTick);
		if(pError)
		{
			RemoveTemporaryDemo();
			ShowArchiveError(pError);
			return;
		}
		log_debug("ddfile/viewer", "position search finished: matched=%d, start offset=%d ticks, distance=%.1f, path=%d tiles, samples=%d, timeout=%d",
			Matched, WantedTick - FirstTick, Matched ? std::sqrt(m_BestPositionDistance) : -1.0f,
			Matched ? m_BestPositionSteps : -1, m_PositionSamples, TimedOut);
		CompleteArchivePlayback();
		return;
	} while(Clock::now() < SliceEnd);
}

void CDDFileViewer::OnRender()
{
	if(!m_ArchiveOpen || m_pNativeScene)
		return;
	const CScreenRect Saved = Graphics()->GetScreen();
	Ui()->MapScreen();
	Ui()->StartCheck();
	Ui()->SetMouseSlow(false);
	Ui()->Update();
	RenderArchivePanel(GameClient()->m_Menus, *Ui()->Screen());
	RenderTools()->RenderCursor(Ui()->MousePos(), 24.0f);
	Ui()->FinishCheck();
	Ui()->ClearHotkeys();
	Graphics()->MapScreen(Saved);
}

void CDDFileViewer::RenderOpeningPanel(CMenus &Menus)
{
	const char *pStatus = BcLocalize("Checking demo availability");
	std::optional<float> Progress;
	if(m_pArchiveRequest && m_Archive.HasRun() && !m_RenewingDevice)
	{
		pStatus = BcLocalize("Downloading demo");
		const double Size = m_pArchiveRequest->Size();
		if(Size > 0.0)
			Progress = m_pArchiveRequest->Current() / Size;
	}
	else if(m_pUnpackJob)
		pStatus = BcLocalize("Unpacking demo");
	else if(m_pIndexJob)
		pStatus = BcLocalize("Loading demo file from storage");
	else if(m_pPendingPlayer)
		pStatus = BcLocalize("Finding your position");

	if(Menus.RenderLoadingPanel(BcLocalize("Preparing demo playback"), pStatus, Progress, true))
		CancelOpening();
}

void CDDFileViewer::RenderArchivePanel(CMenus &Menus, CUIRect Screen)
{
	if(Opening())
		RenderOpeningPanel(Menus);
	else if(m_ArchivePickerOpen)
		RenderArchivePicker(Screen);
}

const char *CDDFileViewer::ArchiveName() const
{
	const int Source = DisplayedArchive().m_Source;
	return Source == SOURCE_LOCAL ? BcLocalize("Local") : Source == SOURCE_DDFILE ? "DDFile" :
											"DDNet";
}

int CDDFileViewer::NextArchiveSource(bool Backwards) const
{
	const int Current = DisplayedArchive().m_Source;
	int Skipped = -1;
	for(int Offset = 1; Offset < NUM_SOURCES; ++Offset)
	{
		const int Source = (Current + (Backwards ? NUM_SOURCES - Offset : Offset)) % NUM_SOURCES;
		if(!SourceEnabled(Source) || (Source == SOURCE_LOCAL && m_vLocalRuns.empty()) || (Source == SOURCE_DDNET && !HasOfficialReplay()) ||
			(Source == SOURCE_DDFILE && HasDDFileAccount() && Current == SOURCE_LOCAL && !HasOfficialReplay() && MenuArchiveProject().empty()))
			continue;
		if(Source != m_SkippedArchiveSource)
			return Source;
		Skipped = Source;
	}
	return Skipped;
}

void CDDFileViewer::SwitchArchive(bool Backwards)
{
	const int Source = NextArchiveSource(Backwards);
	if(m_ArchivePickerOpen || !m_ArchiveOpen || Source < 0)
		return;
	m_SkippedArchiveSource = -1;
	KeepReplayBehindPicker(true);
	m_SaveArchiveSource = true;
	m_ArchivePickerOpen = true;
	m_NextSource = Source;
}

void CDDFileViewer::ReturnFromArchive()
{
	CancelLogin();
	m_SaveArchiveSource = false;
	if(m_ArchiveBehindPicker)
	{
		if(m_Archive.m_Source != m_ArchiveBehindPicker->m_Source && (m_pArchiveError || m_Archive.m_Source == SOURCE_DDFILE))
			m_SkippedArchiveSource = m_Archive.m_Source;
		CancelArchiveRequest();
		m_Archive = std::move(*m_ArchiveBehindPicker);
		m_ArchiveBehindPicker.reset();
		m_ArchivePickerOpen = false;
		m_NextSource = m_NextRunIndex = -1;
		m_pArchiveError = nullptr;
		if(m_pNativeScene)
		{
			if(!m_NativeWasPaused)
				DemoPlayer()->Unpause();
		}
		Ui()->SetActiveItem(nullptr);
		Ui()->SetHotItem(nullptr);
		Ui()->ClearHotkeys();
	}
	else
		Close();
}

std::optional<CDDFileViewer::CReplayAnchor> CDDFileViewer::ReplayTeammateAnchor(int Focus, vec2 Position, const CCollision &Collision) const
{
	if(!m_pNativeScene || !m_Archive.HasRun() || !in_range(Focus, MAX_CLIENTS - 1))
		return std::nullopt;
	const auto &Run = m_Archive.m_Runs[m_Archive.m_Index];
	const auto IsFinisher = [&Run](int Id) { return Run.m_Camera == Id || Run.m_Teammates.test(Id); };
	const bool UseFinishers = Run.m_Teammates.any() && IsFinisher(Focus);
	const auto Team = [this](int Id) { return m_pNativeScene->m_Teams.Team(Id); };
	const int FocusTeam = Team(Focus);
	const int SuperTeam = m_pNativeScene->m_Teams.TeamSuper();
	const bool HasRaceTeam = FocusTeam > TEAM_FLOCK && FocusTeam < SuperTeam;
	if(!UseFinishers && !HasRaceTeam)
		return std::nullopt;
	std::optional<vec2> Best;
	float BestDistance = 4.0f * SWITCH_MATCH_DISTANCE * SWITCH_MATCH_DISTANCE;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		if(Id == Focus || (!(UseFinishers && IsFinisher(Id)) && !(HasRaceTeam && Team(Id) == FocusTeam)))
			continue;
		const auto &Character = m_pNativeScene->m_Snap.m_aCharacters[Id];
		const auto *pCharacter = Character.m_Active ? &Character.m_Cur : nullptr;
		if(!pCharacter)
			continue;
		const vec2 Other(pCharacter->m_X, pCharacter->m_Y);
		const float Distance = length_squared(Other - Position);
		if(Distance < BestDistance)
		{
			BestDistance = Distance;
			Best = Other;
		}
	}
	return Best ? std::optional<CReplayAnchor>(CReplayAnchor{*Best, CheckpointAt(Collision, *Best, -1)}) : std::nullopt;
}

void CDDFileViewer::KeepReplayBehindPicker(bool CaptureTeammate)
{
	if(!m_ArchiveBehindPicker && IsNativePlayback())
	{
		m_ViewerTeammatePosition.reset();
		m_ViewCenter = m_pNativeScene->m_Camera.m_Center;
		m_ViewZoom = m_pNativeScene->m_Camera.m_Zoom;
		const auto &Snap = m_pNativeScene->m_Snap;
		m_ViewFollowsTee = m_pNativeScene->m_DemoSpecId != SPEC_FREEVIEW && !m_pNativeScene->m_MultiView.IsActivated();
		m_ViewFollowName.clear();
		const int SpecId = m_pNativeScene->m_DemoSpecId;
		if(m_ViewFollowsTee && in_range(SpecId, 0, MAX_CLIENTS - 1) && Snap.m_apPlayerInfos[SpecId])
			m_ViewFollowName = m_pNativeScene->m_aClients[SpecId].m_aName;
		const int Id = Snap.m_SpecInfo.m_Active ? Snap.m_SpecInfo.m_SpectatorId : Snap.m_LocalClientId;
		vec2 Position = m_pNativeScene->m_Camera.m_Center;
		if(Id >= 0 && Id < MAX_CLIENTS && Snap.m_aCharacters[Id].m_Active)
		{
			const auto &Character = Snap.m_aCharacters[Id].m_Cur;
			Position = vec2(Character.m_X, Character.m_Y);
			if(CaptureTeammate && m_Archive.HasRun())
				m_ViewerTeammatePosition = ReplayTeammateAnchor(Id, Position, *m_pNativeScene->Collision());
		}
		m_ViewerPosition = CReplayAnchor{Position, CheckpointAt(*m_pNativeScene->Collision(), Position, -1)};
		m_NativeWasPaused = DemoPlayer()->BaseInfo()->m_Paused;
		DemoPlayer()->Pause();
		m_ArchiveBehindPicker = m_Archive;
		Ui()->ClosePopupMenus();
		Ui()->SetActiveItem(nullptr);
		Ui()->SetHotItem(nullptr);
		Ui()->ClearHotkeys();
	}
}

CDDFileViewer::CBoardRuns CDDFileViewer::BoardRuns(const CArchiveSelection &Archive, bool Team)
{
	CBoardRuns Result;
	const auto Place = [&](int Index) {
		const auto &Run = Archive.m_Runs[Index];
		return Archive.m_Source == SOURCE_LOCAL ? 0 : Team ? Run.m_TeamRank :
								     Run.m_Rank;
	};
	const auto Order = [&](int Index) {
		const int Rank = Place(Index);
		return std::pair(Rank > 0 ? Rank : 1000000001, Index);
	};
	for(int Index = 0; Index < std::min(Archive.m_Count, MAX_ARCHIVE_RUNS); ++Index)
	{
		if(Place(Index) < 0)
			continue;
		const auto Key = Order(Index);
		int Position = Result.m_Count;
		while(Position > 0 && Key < Order(Result.m_aIndices[Position - 1]))
		{
			Result.m_aIndices[Position] = Result.m_aIndices[Position - 1];
			--Position;
		}
		Result.m_aIndices[Position] = Index;
		++Result.m_Count;
	}
	return Result;
}

void CDDFileViewer::FormatCurrentBoard(char *pBuffer, int BufferSize) const
{
	const auto &Archive = DisplayedArchive();
	if(!Archive.HasRun() || Archive.m_Source == SOURCE_LOCAL)
	{
		pBuffer[0] = '\0';
		return;
	}

	const auto &Run = Archive.m_Runs[Archive.m_Index];
	const auto Rank = BoardRuns(Archive, false);
	const auto Team = BoardRuns(Archive, true);
	const bool Shared = Rank.m_Count == 1 && Team.m_Count == 1 && Rank.m_aIndices[0] == Team.m_aIndices[0];
	const auto VisiblePlace = [](int Place) {
		return Place > 0 && Place <= COfficialReplayCatalog::DISPLAY_RANK_LIMIT ? Place : -1;
	};
	int RankPlace = VisiblePlace(Run.m_Rank);
	int TeamPlace = VisiblePlace(Run.m_TeamRank);

	const int LocalId = m_pNativeScene ? m_pNativeScene->m_Snap.m_LocalClientId : -1;
	if(Archive.m_Source == SOURCE_DDFILE && Archive.m_DDNetPlayerDemos && in_range(LocalId, 0, MAX_CLIENTS - 1))
	{
		const char *pMap = GameClient()->Map()->BaseName();
		const std::string_view Player = m_pNativeScene->m_aClients[LocalId].m_aName;
		if(Run.m_Rank >= 0 && (Shared || !Archive.m_TeamBoard))
			RankPlace = m_OfficialCatalog.PlayerDemoRank(pMap, Run.m_aName, Player);
		if(Run.m_TeamRank >= 0 && (Shared || Archive.m_TeamBoard) &&
			m_pNativeScene->m_Teams.Team(LocalId) > TEAM_FLOCK && m_pNativeScene->m_Teams.Team(LocalId) < TEAM_SUPER)
		{
			std::array<std::string_view, MAX_CLIENTS> aPlayers;
			int Count = 0;
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			{
				if(m_pNativeScene->m_Teams.Team(Id) != m_pNativeScene->m_Teams.Team(LocalId))
					continue;
				const auto &Info = m_pNativeScene->m_Snap.m_apPlayerInfos[Id];
				aPlayers[Count++] = Info && Info->m_Team != TEAM_SPECTATORS ? m_pNativeScene->m_aClients[Id].m_aName : "";
			}
			std::sort(aPlayers.begin(), aPlayers.begin() + Count);
			if(Count > 1 && !aPlayers.front().empty())
				TeamPlace = m_OfficialCatalog.PlayerDemoRank(pMap, Run.m_aName, Player, std::span(aPlayers.data(), Count));
		}
	}

	const auto Format = [](char *pLabel, int Size, const char *pBoard, int Place) {
		if(Place > 0)
			str_format(pLabel, Size, "%s %d", pBoard, Place);
		else
			str_copy(pLabel, pBoard, Size);
	};
	if(Shared && (RankPlace > 0 || TeamPlace > 0))
	{
		char aRank[64], aTeam[64];
		Format(aRank, sizeof(aRank), BoardName(0, -1), RankPlace);
		Format(aTeam, sizeof(aTeam), BoardName(-1, 0), TeamPlace);
		str_format(pBuffer, BufferSize, "%s / %s", aRank, aTeam);
		return;
	}
	const char *pBoard = BoardName(Shared || !Archive.m_TeamBoard ? Run.m_Rank : -1,
		Shared || Archive.m_TeamBoard ? Run.m_TeamRank : -1);
	Format(pBuffer, BufferSize, pBoard, Archive.m_TeamBoard ? TeamPlace : RankPlace);
}

int CDDFileViewer::ReplaySeries(int &Position) const
{
	const auto &Archive = DisplayedArchive();
	const auto Board = BoardRuns(Archive, Archive.m_TeamBoard);
	Position = 0;
	for(int Index = 0; Index < Board.m_Count; ++Index)
	{
		if(Board.m_aIndices[Index] == Archive.m_Index)
			Position = Index + 1;
	}
	return Board.m_Count;
}

void CDDFileViewer::SwitchRun(bool Backwards)
{
	int Position;
	const int Count = ReplaySeries(Position);
	if(m_ArchivePickerOpen || !Position || Count < 2)
		return;
	const auto Board = BoardRuns(m_Archive, m_Archive.m_TeamBoard);
	KeepReplayBehindPicker();
	m_ArchivePickerOpen = true;
	const int Step = Backwards ? -1 : 1;
	m_NextRunIndex = Board.m_aIndices[(Position - 1 + Step + Count) % Count];
}

int CDDFileViewer::OtherBoardRun() const
{
	const auto &Archive = DisplayedArchive();
	if(!Archive.HasRun() || Archive.m_Source == SOURCE_LOCAL)
		return -1;
	const auto Other = BoardRuns(Archive, !Archive.m_TeamBoard);
	if(!Other.m_Count)
		return -1;
	if(Other.m_Count == 1 && Other.m_aIndices[0] == Archive.m_Index &&
		BoardRuns(Archive, Archive.m_TeamBoard).m_Count == 1)
		return -1;
	return PreferredBoardRun(Archive, !Archive.m_TeamBoard, Other);
}

const char *CDDFileViewer::ArchiveRunId(const CArchiveSelection &Archive, int Index)
{
	const auto &Run = Archive.m_Runs[Index];
	return Archive.m_Source == SOURCE_LOCAL ? Run.m_LocalPath.c_str() : Archive.m_Source == SOURCE_DDNET ? Run.m_aOfficialBlob :
													       Run.m_aId;
}

int CDDFileViewer::PreferredBoardRun(const CArchiveSelection &Archive, bool Team, const CBoardRuns &Board) const
{
	const std::span Runs(Board.m_aIndices.data(), Board.m_Count);
	if(Runs.empty())
		return -1;
	const auto &LastRunId = m_aArchiveHistory[Archive.m_Source].m_aRunIds[Team];
	const auto It = std::ranges::find_if(Runs, [&](int Index) { return LastRunId == ArchiveRunId(Archive, Index); });
	if(It != Runs.end())
		return *It;
	if(Archive.m_Source == SOURCE_LOCAL)
	{
		const auto Exact = std::ranges::find_if(Runs, [&](int Index) { return Archive.m_Runs[Index].m_MapMatches; });
		if(Exact != Runs.end())
			return *Exact;
	}
	return Runs.front();
}

void CDDFileViewer::RememberArchiveRun()
{
	auto &History = m_aArchiveHistory[m_Archive.m_Source];
	History.m_aRunIds[m_Archive.m_TeamBoard] = ArchiveRunId(m_Archive, m_Archive.m_Index);
	History.m_LastTeamBoard = m_Archive.m_TeamBoard;
}

void CDDFileViewer::SwitchBoard()
{
	const int Index = OtherBoardRun();
	if(m_ArchivePickerOpen || Index < 0)
		return;
	if(Index != m_Archive.m_Index)
	{
		KeepReplayBehindPicker();
		m_ArchivePickerOpen = true;
		m_NextRunIndex = Index;
	}
	m_Archive.m_TeamBoard = !m_Archive.m_TeamBoard;
	if(Index == m_Archive.m_Index)
		RememberArchiveRun();
	g_Config.m_ClDdfileViewerTeamRank = m_Archive.m_TeamBoard;
}

void CDDFileViewer::RenderArchivePicker(CUIRect Screen)
{
	if(!m_ArchiveOpen || !m_ArchivePickerOpen || ArchiveLoading())
		return;

	const bool SigningIn = m_Archive.m_Source == SOURCE_DDFILE && m_aLoginCode[0];
	const bool ShowSignIn = m_Archive.m_Source == SOURCE_DDFILE && !SigningIn && m_DDFileAvailable && m_LoginTicket.empty() && m_DeviceProof.empty();
	const bool ShowRetry = m_pArchiveError && !SigningIn && !ShowSignIn;
	const bool ExplainSignIn = ShowSignIn && m_TryNextSource && !m_ArchiveBehindPicker && !m_pArchiveError;
	const float Width = std::min(ExplainSignIn ? 390.0f : 360.0f, Screen.w - 24.0f);
	const float Height = ExplainSignIn ? 95.0f : 75.0f;
	CUIRect Panel{Screen.x + (Screen.w - Width) / 2.0f, Screen.y + (Screen.h - Height) / 2.0f, Width, Height};
	Panel.Draw(ColorRGBA(0.11f, 0.11f, 0.11f, 0.97f), IGraphics::CORNER_ALL, 7.0f);
	Panel.Margin(9.0f, &Panel);

	char aLoginStatus[192];
	const char *pStatus = m_pArchiveError;
	if(SigningIn)
	{
		str_format(aLoginStatus, sizeof(aLoginStatus), BcLocalize("Confirm code %s in your browser"), m_aLoginCode);
		pStatus = aLoginStatus;
	}
	else if(ExplainSignIn)
		pStatus = SourceEnabled(SOURCE_DDNET) ?
				  BcLocalize("No suitable demo was found locally or on DDNet. DDFile has demos for this map, but requires sign-in.") :
				  BcLocalize("No suitable local demo was found. DDFile has demos for this map, but requires sign-in.");
	else if(!pStatus)
		pStatus = BcLocalize("Sign in through your browser to watch replays from the DDFile archive.");

	CUIRect Status;
	Panel.HSplitTop(ExplainSignIn ? 47.0f : 27.0f, &Status, &Panel);
	SLabelProperties StatusProps;
	StatusProps.m_MaxWidth = Status.w;
	Ui()->DoLabel(&Status, pStatus, 11.0f, TEXTALIGN_MC, StatusProps);
	auto &Menus = m_pNativeScene ? m_pNativeScene->m_Menus : GameClient()->m_Menus;

	CUIRect Actions, Return;
	Panel.HSplitBottom(22.0f, nullptr, &Actions);
	if(ShowSignIn || ShowRetry)
	{
		Actions.VSplitMid(&Actions, &Return, 8.0f);
		static CButtonContainer s_Action;
		if(Menus.DoButton_Menu(&s_Action, ShowSignIn ? BcLocalize("Sign in") : BcLocalize("Retry"),
			   0, &Actions))
		{
			if(ShowSignIn)
				StartLogin(m_ArchiveProject.c_str());
			else if(m_Archive.HasRun() && (m_Archive.m_Source != SOURCE_DDFILE || !m_LoginTicket.empty()))
				m_NextRunIndex = m_Archive.m_Index;
			else
				m_NextSource = m_Archive.m_Source;
		}
	}
	else
	{
		Actions.VMargin(std::max(0.0f, (Actions.w - 120.0f) / 2.0f), &Return);
	}
	static CButtonContainer s_Return;
	if(Menus.DoButton_Menu(&s_Return, m_ArchiveBehindPicker ? BcLocalize("Return") : Localize("Close"), 0, &Return))
		ReturnFromArchive();
}
