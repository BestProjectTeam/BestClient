/* Copyright © 2026 BestProject Team */
#include "music_player.h"

#include "http_json.h"
#include "hud_extras.h"
#include "music_player_lyrics.h"
#include "music_player_modern.h"
#include "platform_support.h"
#include "visualizer/analyzer.h"
#include "visualizer/service.h"
#include "visualizer/source_priority.h"

#include <base/color.h>
#include <base/dbg.h>
#include <base/lock.h>
#include <base/math.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/engine.h>
#include <engine/external/readerwriterqueue/ReaderWriterQueue.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/bc_ui_animations.h>
#include <game/client/components/bestclient/media_decoder.h>
#include <game/client/components/hud_layout.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#if !defined(BC_MUSICPLAYER_HAS_DBUS)
#define BC_MUSICPLAYER_HAS_DBUS 0
#endif

#if defined(CONF_PLATFORM_LINUX) && BC_MUSICPLAYER_HAS_DBUS
#include <dbus/dbus.h>
#endif

#if defined(CONF_FAMILY_WINDOWS) && __has_include(<winrt/Windows.Media.Control.h>)
#define BC_MUSICPLAYER_HAS_WINRT 1
#include <windows.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/base.h>
#else
#define BC_MUSICPLAYER_HAS_WINRT 0
#endif

namespace
{
	constexpr size_t MUSIC_ART_MAX_BYTES = 8ull * 1024ull * 1024ull;
	constexpr int MUSIC_ART_MAX_DIMENSION = 512;
	constexpr int MUSIC_ART_MAX_FRAMES = 60;
	constexpr int64_t MUSIC_ART_TEXTURE_UPLOAD_BUDGET_US = 1500;
	constexpr int MUSIC_ART_MAX_TEXTURE_UPLOADS_PER_FRAME = 1;
	constexpr int64_t MUSIC_ARTWORK_RETRY_DELAY_SECONDS = 60;
	constexpr int MUSIC_PLAYER_MAX_VISUALIZER_BARS = 12;
	constexpr int COVER_BAR_SEGMENTS = 10;
	constexpr size_t COVER_TINT_TARGET_SAMPLES = 4096u;
	constexpr int COVER_BAR_TINT_X_SAMPLES = 18;
	constexpr int COVER_BAR_TINT_Y_SAMPLES = 28;
	constexpr float VISUALIZER_ATTACK_RATE = 46.0f;
	constexpr float VISUALIZER_RELEASE_RATE = 19.0f;
	constexpr int COVER_BAR_TINT_CELLS = MUSIC_PLAYER_MAX_VISUALIZER_BARS * COVER_BAR_SEGMENTS;

	CUIRect HudToUiRect(const CUIRect &HudRect, const CUIRect &UiScreen, float HudWidth, float HudHeight)
	{
		CUIRect UiRect;
		UiRect.x = UiScreen.x + HudRect.x * UiScreen.w / HudWidth;
		UiRect.y = UiScreen.y + HudRect.y * UiScreen.h / HudHeight;
		UiRect.w = HudRect.w * UiScreen.w / HudWidth;
		UiRect.h = HudRect.h * UiScreen.h / HudHeight;
		return UiRect;
	}

	bool MusicPlayerDebugEnabled(int Level)
	{
		(void)Level;
		return false;
	}

	void MusicPlayerDebugLog(int Level, const char *pSubsystem, const char *pFmt, ...)
	{
		(void)Level;
		(void)pSubsystem;
		(void)pFmt;
	}

	enum class EMusicPlaybackState
	{
		STOPPED,
		PAUSED,
		PLAYING,
	};

	const char *MusicPlaybackStateName(EMusicPlaybackState State)
	{
		switch(State)
		{
		case EMusicPlaybackState::STOPPED: return "stopped";
		case EMusicPlaybackState::PAUSED: return "paused";
		case EMusicPlaybackState::PLAYING: return "playing";
		}
		return "unknown";
	}

	struct SMusicArt
	{
		enum class EType
		{
			NONE,
			URL,
			BYTES,
		};

		EType m_Type = EType::NONE;
		std::string m_Key;
		std::string m_Url;
		std::vector<unsigned char> m_vBytes;
	};

	std::string MusicVisualizerBinsSummary(const BestClientVisualizer::SVisualizerFrame &Visualizer)
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "%.2f,%.2f,%.2f,%.2f",
			Visualizer.m_aBands[0],
			Visualizer.m_aBands[1],
			Visualizer.m_aBands[2],
			Visualizer.m_aBands[3]);
		return aBuf;
	}

	struct SNowPlayingSnapshot
	{
		bool m_Valid = false;
		std::string m_ServiceId;
		std::string m_Title;
		std::string m_Artist;
		std::string m_Album;
		int64_t m_DurationMs = 0;
		int64_t m_PositionMs = 0;
		EMusicPlaybackState m_PlaybackState = EMusicPlaybackState::STOPPED;
		bool m_CanPrev = false;
		bool m_CanPlayPause = false;
		bool m_CanNext = false;
		bool m_HasVisualizer = false;
		SMusicArt m_Art;
		BestClientVisualizer::SVisualizerFrame m_Visualizer;
	};

#if (defined(CONF_PLATFORM_LINUX) && BC_MUSICPLAYER_HAS_DBUS) || BC_MUSICPLAYER_HAS_WINRT
	bool ShouldForceOrderedNavigation(const SNowPlayingSnapshot &Snapshot)
	{
		if(!Snapshot.m_Valid)
			return false;
		const bool HasAlbumContext = !Snapshot.m_Album.empty();
		const bool HasQueueContext = Snapshot.m_CanPrev && Snapshot.m_CanNext && Snapshot.m_DurationMs > 0;
		return HasAlbumContext || HasQueueContext;
	}
#endif

	uint32_t HashBytes(std::string_view Value)
	{
		uint32_t Hash = 2166136261u;
		for(const unsigned char Byte : Value)
		{
			Hash ^= Byte;
			Hash *= 16777619u;
		}
		return Hash;
	}

	uint32_t TrackAnimationSeed(const SNowPlayingSnapshot &Snapshot)
	{
		uint32_t Hash = HashBytes(Snapshot.m_ServiceId);
		Hash ^= HashBytes(Snapshot.m_Title) + 0x9e3779b9u + (Hash << 6) + (Hash >> 2);
		Hash ^= HashBytes(Snapshot.m_Artist) + 0x9e3779b9u + (Hash << 6) + (Hash >> 2);
		return Hash;
	}

	float VisualizerBarPhase(const SNowPlayingSnapshot &Snapshot, int BarIndex)
	{
		uint32_t Seed = TrackAnimationSeed(Snapshot) ^ ((uint32_t)(BarIndex + 1) * 0x9e3779b9u);
		Seed ^= Seed >> 16;
		return (Seed & 0xffffu) / 65535.0f * 2.0f * pi;
	}

	float VisualizerBarTargetLevel(const SNowPlayingSnapshot &Snapshot, float TimeSeconds, float TrackProgress, int BarIndex, int NumBars)
	{
		const float BarT = BarIndex / std::max(1.0f, (float)(NumBars - 1));
		const float Centered = BarT * 2.0f - 1.0f;
		const float Distance = absolute(Centered);
		const float Arch = powf(std::max(0.0f, 1.0f - Distance), 0.58f);
		const float Shoulder = powf(std::max(0.0f, 1.0f - Distance * Distance), 1.15f);
		const uint32_t Seed = TrackAnimationSeed(Snapshot);
		const float SeedPhase = (Seed & 0xffffu) / 65535.0f * 2.0f * pi;
		const float DriftPhase = ((Seed >> 16) & 0xffffu) / 65535.0f * 2.0f * pi;
		const float BarPhase = VisualizerBarPhase(Snapshot, BarIndex);

		if(Snapshot.m_PlaybackState != EMusicPlaybackState::PLAYING)
		{
			const float Breathe = 0.5f + 0.5f * sinf(TimeSeconds * 0.68f * 2.0f * pi + SeedPhase * 0.45f + BarPhase * 0.65f);
			const float Ripple = 0.5f + 0.5f * sinf(TimeSeconds * (0.30f + 0.035f * BarIndex) * 2.0f * pi - Distance * 2.2f + DriftPhase + BarPhase);
			const float Calm = 0.34f + Arch * 0.18f + Shoulder * 0.06f + Breathe * (0.12f + Arch * 0.10f) + Ripple * (0.10f + Shoulder * 0.08f);
			return std::clamp(Calm, 0.38f, 0.88f);
		}

		const float Pulse = 0.5f + 0.5f * sinf(TimeSeconds * (1.08f + 0.05f * BarIndex) * 2.0f * pi + TrackProgress * 6.0f * pi + SeedPhase + BarPhase * 0.5f);
		const float Sweep = 0.5f + 0.5f * sinf(TimeSeconds * 1.78f * 2.0f * pi + Centered * 3.0f + DriftPhase + TrackProgress * 4.2f * pi + BarPhase * 0.7f);
		const float Crest = 0.5f + 0.5f * sinf(TimeSeconds * (2.45f + 0.09f * BarIndex) * 2.0f * pi - Distance * 3.1f + SeedPhase * 1.15f + BarPhase);
		const float Texture = 0.5f + 0.5f * sinf(TimeSeconds * 3.40f * 2.0f * pi + Centered * 5.0f - DriftPhase * 0.55f - BarPhase * 0.8f);
		const float Bounce = 0.5f + 0.5f * sinf(TimeSeconds * (1.36f + 0.12f * BarIndex) * 2.0f * pi + BarPhase * 1.7f - Centered * 1.8f);
		const float Motion = Pulse * (0.28f + 0.26f * Arch) + Sweep * 0.20f + Crest * 0.18f * Shoulder + Texture * 0.10f + Bounce * 0.24f;
		const float Level = 0.16f + Arch * 0.22f + Shoulder * 0.08f + Motion * (0.42f + 0.28f * Arch);
		return std::clamp(Level, 0.16f, 1.0f);
	}

	class IMusicPlaybackProvider
	{
	public:
		virtual ~IMusicPlaybackProvider() = default;

		virtual bool Poll(SNowPlayingSnapshot &Out) = 0;
		virtual void Previous() = 0;
		virtual void PlayPause() = 0;
		virtual void Next() = 0;
	};

	bool IsUrlScheme(const std::string &Url, const char *pScheme)
	{
		const int SchemeLength = str_length(pScheme);
		return Url.size() >= static_cast<size_t>(SchemeLength) && str_comp_num(Url.c_str(), pScheme, SchemeLength) == 0;
	}

	std::string UrlDecode(std::string_view Encoded)
	{
		std::string Decoded;
		Decoded.reserve(Encoded.size());
		for(size_t i = 0; i < Encoded.size(); ++i)
		{
			const char c = Encoded[i];
			if(c == '%' && i + 2 < Encoded.size())
			{
				auto HexToInt = [](char Hex) -> int {
					if(Hex >= '0' && Hex <= '9')
						return Hex - '0';
					if(Hex >= 'a' && Hex <= 'f')
						return 10 + (Hex - 'a');
					if(Hex >= 'A' && Hex <= 'F')
						return 10 + (Hex - 'A');
					return -1;
				};
				const int High = HexToInt(Encoded[i + 1]);
				const int Low = HexToInt(Encoded[i + 2]);
				if(High >= 0 && Low >= 0)
				{
					Decoded.push_back((char)((High << 4) | Low));
					i += 2;
					continue;
				}
			}
			else if(c == '+')
			{
				Decoded.push_back(' ');
				continue;
			}
			Decoded.push_back(c);
		}
		return Decoded;
	}

	std::string FileUrlToPath(const std::string &Url)
	{
		if(!IsUrlScheme(Url, "file://"))
			return Url;

		size_t PathOffset = 7;
		if(Url.compare(PathOffset, 9, "localhost") == 0)
			PathOffset += 9;
		std::string Path = Url.substr(PathOffset);
		if(!Path.empty() && Path[0] != '/')
			Path.insert(Path.begin(), '/');
		return UrlDecode(Path);
	}

	std::string BuildSnapshotTrackKey(const SNowPlayingSnapshot &Snapshot)
	{
		return Snapshot.m_ServiceId + "|" + Snapshot.m_Title + "|" + Snapshot.m_Artist + "|" + std::to_string(Snapshot.m_DurationMs);
	}

#if BC_MUSICPLAYER_HAS_WINRT
	static std::string TrimCopy(std::string Value)
	{
		auto IsSpace = [](unsigned char c) {
			return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
		};

		while(!Value.empty() && IsSpace((unsigned char)Value.front()))
			Value.erase(Value.begin());
		while(!Value.empty() && IsSpace((unsigned char)Value.back()))
			Value.pop_back();
		return Value;
	}

	static std::string FirstNonEmpty(std::string_view Primary, std::string_view Secondary)
	{
		if(!Primary.empty())
			return std::string(Primary);
		if(!Secondary.empty())
			return std::string(Secondary);
		return {};
	}

	static void ApplyBrowserMediaFallbacks(std::string &Title, std::string &Artist, const std::string &Subtitle, const std::string &AlbumArtist)
	{
		Title = TrimCopy(Title);
		Artist = TrimCopy(Artist);
		const std::string TrimmedSubtitle = TrimCopy(Subtitle);
		const std::string TrimmedAlbumArtist = TrimCopy(AlbumArtist);

		if(Title.empty())
			Title = FirstNonEmpty(TrimmedSubtitle, TrimmedAlbumArtist);
		if(Artist.empty())
			Artist = FirstNonEmpty(TrimmedAlbumArtist, TrimmedSubtitle);

		if(Title == Artist)
			Artist.clear();
	}
#endif

#if defined(CONF_PLATFORM_LINUX) && BC_MUSICPLAYER_HAS_DBUS
	int MusicServicePriorityScore(std::string_view ServiceId, bool IsCurrentService)
	{
		const int Priority = BestClientVisualizer::PlayerSourcePriority(ServiceId);
		if(Priority <= (int)BestClientVisualizer::EMediaSourcePriority::DISCORD)
			return -100000;

		int Score = Priority;
		if(IsCurrentService)
			Score += 1000;
		return Score;
	}
#endif

	struct SGameTimerDisplay
	{
		bool m_Valid = false;
		bool m_Warning = false;
		bool m_Blink = false;
		std::string m_Text;
	};

	SGameTimerDisplay BuildGameTimerDisplay(const CGameClient *pGameClient, bool ForcePreview)
	{
		SGameTimerDisplay Result;
		char aBuf[32];
		if(!ForcePreview && pGameClient->m_Training.Active())
		{
			pGameClient->m_Training.FormatTimer(aBuf, sizeof(aBuf));
			Result.m_Valid = true;
			Result.m_Text = aBuf;
			return Result;
		}

		const CNetObj_GameInfo *pGameInfo = pGameClient->m_Snap.m_pGameInfoObj;
		const bool HasGameInfo = pGameInfo != nullptr;
		if(!HasGameInfo && !ForcePreview)
			return Result;

		if(!ForcePreview && (pGameInfo->m_GameStateFlags & GAMESTATEFLAG_SUDDENDEATH))
		{
			Result.m_Valid = true;
			Result.m_Text = Localize("Sudden Death");
			return Result;
		}

		const int GameTick = pGameClient->Client()->GameTick(g_Config.m_ClDummy);
		const int GameTickSpeed = pGameClient->Client()->GameTickSpeed();
		int Time = 0;
		if(HasGameInfo && pGameInfo->m_TimeLimit && pGameInfo->m_WarmupTimer <= 0)
		{
			Time = pGameInfo->m_TimeLimit * 60 - ((GameTick - pGameInfo->m_RoundStartTick) / GameTickSpeed);
			if(pGameInfo->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER)
				Time = 0;
			Result.m_Warning = Time <= 60;
		}
		else if(HasGameInfo && (pGameInfo->m_GameStateFlags & GAMESTATEFLAG_RACETIME))
		{
			Time = (GameTick + pGameInfo->m_WarmupTimer) / GameTickSpeed;
		}
		else if(HasGameInfo)
		{
			Time = (GameTick - pGameInfo->m_RoundStartTick) / GameTickSpeed;
		}
		else
		{
			Time = 12 * 60 + 34;
		}

		if(g_Config.m_BcMusicPlayerMode && !ForcePreview)
			pGameClient->m_FastPractice.ApplyRaceTime(Time);
		str_time((int64_t)Time * 100, ETimeFormat::DAYS, aBuf, sizeof(aBuf));
		Result.m_Valid = true;
		Result.m_Text = aBuf;
		Result.m_Blink = Result.m_Warning && Time <= 10 && (2 * time_get() / time_freq()) % 2;
		return Result;
	}

#if defined(CONF_PLATFORM_LINUX) && BC_MUSICPLAYER_HAS_DBUS
	class CLinuxNowPlayingProvider final : public IMusicPlaybackProvider
	{
		DBusConnection *m_pConnection = nullptr;
		std::string m_CurrentService;
		SNowPlayingSnapshot m_LastSnapshot;
		bool m_ShuffleForcedForCurrentService = false;

		bool EnsureConnection()
		{
			if(m_pConnection != nullptr)
				return true;

			DBusError Error;
			dbus_error_init(&Error);
			m_pConnection = dbus_bus_get(DBUS_BUS_SESSION, &Error);
			if(dbus_error_is_set(&Error))
			{
				dbus_error_free(&Error);
				m_pConnection = nullptr;
			}
			if(m_pConnection != nullptr)
				dbus_connection_set_exit_on_disconnect(m_pConnection, false);
			return m_pConnection != nullptr;
		}

		static bool NextDictEntry(DBusMessageIter &ArrayIter, DBusMessageIter &EntryIter, const char *&pKey, DBusMessageIter &VariantIter)
		{
			if(dbus_message_iter_get_arg_type(&ArrayIter) != DBUS_TYPE_DICT_ENTRY)
				return false;
			dbus_message_iter_recurse(&ArrayIter, &EntryIter);
			if(dbus_message_iter_get_arg_type(&EntryIter) != DBUS_TYPE_STRING)
				return false;
			dbus_message_iter_get_basic(&EntryIter, &pKey);
			if(!dbus_message_iter_next(&EntryIter) || dbus_message_iter_get_arg_type(&EntryIter) != DBUS_TYPE_VARIANT)
				return false;
			VariantIter = EntryIter;
			return true;
		}

		static bool VariantToString(DBusMessageIter VariantIter, std::string &Out)
		{
			DBusMessageIter ValueIter;
			dbus_message_iter_recurse(&VariantIter, &ValueIter);
			const int Type = dbus_message_iter_get_arg_type(&ValueIter);
			if(Type != DBUS_TYPE_STRING && Type != DBUS_TYPE_OBJECT_PATH)
				return false;
			const char *pValue = nullptr;
			dbus_message_iter_get_basic(&ValueIter, &pValue);
			Out = pValue != nullptr ? pValue : "";
			return true;
		}

		static bool VariantToBool(DBusMessageIter VariantIter, bool &Out)
		{
			DBusMessageIter ValueIter;
			dbus_message_iter_recurse(&VariantIter, &ValueIter);
			if(dbus_message_iter_get_arg_type(&ValueIter) != DBUS_TYPE_BOOLEAN)
				return false;
			dbus_bool_t Value = false;
			dbus_message_iter_get_basic(&ValueIter, &Value);
			Out = Value != 0;
			return true;
		}

		static bool VariantToInt64(DBusMessageIter VariantIter, int64_t &Out)
		{
			DBusMessageIter ValueIter;
			dbus_message_iter_recurse(&VariantIter, &ValueIter);
			const int Type = dbus_message_iter_get_arg_type(&ValueIter);
			if(Type == DBUS_TYPE_INT64)
			{
				dbus_int64_t Value = 0;
				dbus_message_iter_get_basic(&ValueIter, &Value);
				Out = Value;
				return true;
			}
			if(Type == DBUS_TYPE_UINT64)
			{
				dbus_uint64_t Value = 0;
				dbus_message_iter_get_basic(&ValueIter, &Value);
				Out = (int64_t)Value;
				return true;
			}
			if(Type == DBUS_TYPE_INT32)
			{
				dbus_int32_t Value = 0;
				dbus_message_iter_get_basic(&ValueIter, &Value);
				Out = Value;
				return true;
			}
			if(Type == DBUS_TYPE_UINT32)
			{
				dbus_uint32_t Value = 0;
				dbus_message_iter_get_basic(&ValueIter, &Value);
				Out = Value;
				return true;
			}
			return false;
		}

		static bool VariantToJoinedStringArray(DBusMessageIter VariantIter, std::string &Out)
		{
			DBusMessageIter ValueIter;
			dbus_message_iter_recurse(&VariantIter, &ValueIter);
			if(dbus_message_iter_get_arg_type(&ValueIter) != DBUS_TYPE_ARRAY)
				return false;

			DBusMessageIter ArrayIter;
			dbus_message_iter_recurse(&ValueIter, &ArrayIter);
			Out.clear();
			while(dbus_message_iter_get_arg_type(&ArrayIter) == DBUS_TYPE_STRING)
			{
				const char *pValue = nullptr;
				dbus_message_iter_get_basic(&ArrayIter, &pValue);
				if(pValue != nullptr && pValue[0] != '\0')
				{
					if(!Out.empty())
						Out += ", ";
					Out += pValue;
				}
				if(!dbus_message_iter_next(&ArrayIter))
					break;
			}
			return true;
		}

		bool ParseMetadata(DBusMessageIter VariantIter, SNowPlayingSnapshot &Out) const
		{
			std::string AlbumArtist;
			DBusMessageIter MetadataVariant;
			dbus_message_iter_recurse(&VariantIter, &MetadataVariant);
			if(dbus_message_iter_get_arg_type(&MetadataVariant) != DBUS_TYPE_ARRAY)
				return false;

			DBusMessageIter MetadataArray;
			dbus_message_iter_recurse(&MetadataVariant, &MetadataArray);
			while(dbus_message_iter_get_arg_type(&MetadataArray) == DBUS_TYPE_DICT_ENTRY)
			{
				DBusMessageIter EntryIter;
				DBusMessageIter ValueVariantIter;
				const char *pKey = nullptr;
				if(NextDictEntry(MetadataArray, EntryIter, pKey, ValueVariantIter))
				{
					if(str_comp(pKey, "xesam:title") == 0)
					{
						VariantToString(ValueVariantIter, Out.m_Title);
					}
					else if(str_comp(pKey, "xesam:artist") == 0)
					{
						VariantToJoinedStringArray(ValueVariantIter, Out.m_Artist);
					}
					else if(str_comp(pKey, "xesam:albumArtist") == 0)
					{
						VariantToJoinedStringArray(ValueVariantIter, AlbumArtist);
					}
					else if(str_comp(pKey, "xesam:album") == 0)
					{
						VariantToString(ValueVariantIter, Out.m_Album);
					}
					else if(str_comp(pKey, "mpris:length") == 0)
					{
						int64_t DurationUs = 0;
						if(VariantToInt64(ValueVariantIter, DurationUs))
							Out.m_DurationMs = std::max<int64_t>(0, DurationUs / 1000);
					}
					else if(str_comp(pKey, "mpris:artUrl") == 0)
					{
						std::string ArtUrl;
						if(VariantToString(ValueVariantIter, ArtUrl) && !ArtUrl.empty())
						{
							Out.m_Art.m_Type = SMusicArt::EType::URL;
							Out.m_Art.m_Url = ArtUrl;
							Out.m_Art.m_Key = ArtUrl;
						}
					}
				}

				if(!dbus_message_iter_next(&MetadataArray))
					break;
			}
			if(Out.m_Artist.empty())
				Out.m_Artist = std::move(AlbumArtist);
			return true;
		}

		DBusMessage *CallMethod(const char *pService, const char *pPath, const char *pInterface, const char *pMethod, const char *pSingleStringArg = nullptr) const
		{
			if(m_pConnection == nullptr)
				return nullptr;

			DBusMessage *pMsg = dbus_message_new_method_call(pService, pPath, pInterface, pMethod);
			if(pMsg == nullptr)
				return nullptr;

			if(pSingleStringArg != nullptr)
			{
				const char *pArg = pSingleStringArg;
				if(!dbus_message_append_args(pMsg, DBUS_TYPE_STRING, &pArg, DBUS_TYPE_INVALID))
				{
					dbus_message_unref(pMsg);
					return nullptr;
				}
			}

			DBusError Error;
			dbus_error_init(&Error);
			DBusMessage *pReply = dbus_connection_send_with_reply_and_block(m_pConnection, pMsg, 1000, &Error);
			dbus_message_unref(pMsg);
			if(dbus_error_is_set(&Error))
			{
				dbus_error_free(&Error);
				if(pReply != nullptr)
					dbus_message_unref(pReply);
				return nullptr;
			}
			return pReply;
		}

		std::vector<std::string> ListServices()
		{
			std::vector<std::string> vServices;
			DBusMessage *pReply = CallMethod("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames");
			if(pReply == nullptr)
				return vServices;

			DBusMessageIter RootIter;
			if(dbus_message_iter_init(pReply, &RootIter) && dbus_message_iter_get_arg_type(&RootIter) == DBUS_TYPE_ARRAY)
			{
				DBusMessageIter ArrayIter;
				dbus_message_iter_recurse(&RootIter, &ArrayIter);
				while(dbus_message_iter_get_arg_type(&ArrayIter) == DBUS_TYPE_STRING)
				{
					const char *pName = nullptr;
					dbus_message_iter_get_basic(&ArrayIter, &pName);
					if(pName != nullptr && str_startswith(pName, "org.mpris.MediaPlayer2.") &&
						!BestClientVisualizer::LooksLikeDiscordPlayer(pName))
						vServices.emplace_back(pName);
					if(!dbus_message_iter_next(&ArrayIter))
						break;
				}
			}
			dbus_message_unref(pReply);

			std::sort(vServices.begin(), vServices.end(), [&](const std::string &Left, const std::string &Right) {
				const int LeftScore = MusicServicePriorityScore(Left, Left == m_CurrentService);
				const int RightScore = MusicServicePriorityScore(Right, Right == m_CurrentService);
				if(LeftScore != RightScore)
					return LeftScore > RightScore;
				return Left < Right;
			});
			return vServices;
		}

		bool ReadServiceSnapshot(const std::string &Service, SNowPlayingSnapshot &Out)
		{
			DBusMessage *pReply = CallMethod(Service.c_str(), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "GetAll", "org.mpris.MediaPlayer2.Player");
			if(pReply == nullptr)
				return false;

			Out = SNowPlayingSnapshot();
			Out.m_ServiceId = Service;

			DBusMessageIter RootIter;
			if(!dbus_message_iter_init(pReply, &RootIter) || dbus_message_iter_get_arg_type(&RootIter) != DBUS_TYPE_ARRAY)
			{
				dbus_message_unref(pReply);
				return false;
			}

			DBusMessageIter ArrayIter;
			dbus_message_iter_recurse(&RootIter, &ArrayIter);
			while(dbus_message_iter_get_arg_type(&ArrayIter) == DBUS_TYPE_DICT_ENTRY)
			{
				DBusMessageIter EntryIter;
				DBusMessageIter ValueVariantIter;
				const char *pKey = nullptr;
				if(NextDictEntry(ArrayIter, EntryIter, pKey, ValueVariantIter))
				{
					if(str_comp(pKey, "PlaybackStatus") == 0)
					{
						std::string Status;
						if(VariantToString(ValueVariantIter, Status))
						{
							if(Status == "Playing")
								Out.m_PlaybackState = EMusicPlaybackState::PLAYING;
							else if(Status == "Paused")
								Out.m_PlaybackState = EMusicPlaybackState::PAUSED;
							else
								Out.m_PlaybackState = EMusicPlaybackState::STOPPED;
						}
					}
					else if(str_comp(pKey, "Position") == 0)
					{
						int64_t PositionUs = 0;
						if(VariantToInt64(ValueVariantIter, PositionUs))
							Out.m_PositionMs = std::max<int64_t>(0, PositionUs / 1000);
					}
					else if(str_comp(pKey, "CanGoPrevious") == 0)
						VariantToBool(ValueVariantIter, Out.m_CanPrev);
					else if(str_comp(pKey, "CanGoNext") == 0)
						VariantToBool(ValueVariantIter, Out.m_CanNext);
					else if(str_comp(pKey, "CanPlay") == 0)
					{
						bool CanPlay = false;
						if(VariantToBool(ValueVariantIter, CanPlay))
							Out.m_CanPlayPause = Out.m_CanPlayPause || CanPlay;
					}
					else if(str_comp(pKey, "CanPause") == 0)
					{
						bool CanPause = false;
						if(VariantToBool(ValueVariantIter, CanPause))
							Out.m_CanPlayPause = Out.m_CanPlayPause || CanPause;
					}
					else if(str_comp(pKey, "Metadata") == 0)
						ParseMetadata(ValueVariantIter, Out);
				}

				if(!dbus_message_iter_next(&ArrayIter))
					break;
			}

			dbus_message_unref(pReply);
			Out.m_Valid = Out.m_PlaybackState != EMusicPlaybackState::STOPPED && (!Out.m_Title.empty() || !Out.m_Artist.empty() || !Out.m_Album.empty());
			if(Out.m_Art.m_Key.empty() && Out.m_Art.m_Type == SMusicArt::EType::NONE)
				Out.m_Art.m_Key = Out.m_ServiceId + "|" + Out.m_Title + "|" + Out.m_Artist;
			return Out.m_Valid;
		}

		void SendPlayerMethod(const char *pMethod)
		{
			if(m_CurrentService.empty() || !EnsureConnection())
				return;
			if(DBusMessage *pReply = CallMethod(m_CurrentService.c_str(), "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", pMethod))
				dbus_message_unref(pReply);
		}

		bool SetShuffle(bool Enabled)
		{
			if(m_CurrentService.empty() || !EnsureConnection())
				return false;

			DBusMessage *pMsg = dbus_message_new_method_call(
				m_CurrentService.c_str(),
				"/org/mpris/MediaPlayer2",
				"org.freedesktop.DBus.Properties",
				"Set");
			if(pMsg == nullptr)
				return false;

			const char *pInterface = "org.mpris.MediaPlayer2.Player";
			const char *pProperty = "Shuffle";
			dbus_bool_t ShuffleValue = Enabled ? true : false;

			DBusMessageIter ArgsIter;
			DBusMessageIter VariantIter;
			dbus_message_iter_init_append(pMsg, &ArgsIter);
			if(!dbus_message_iter_append_basic(&ArgsIter, DBUS_TYPE_STRING, &pInterface) ||
				!dbus_message_iter_append_basic(&ArgsIter, DBUS_TYPE_STRING, &pProperty) ||
				!dbus_message_iter_open_container(&ArgsIter, DBUS_TYPE_VARIANT, DBUS_TYPE_BOOLEAN_AS_STRING, &VariantIter) ||
				!dbus_message_iter_append_basic(&VariantIter, DBUS_TYPE_BOOLEAN, &ShuffleValue) ||
				!dbus_message_iter_close_container(&ArgsIter, &VariantIter))
			{
				dbus_message_unref(pMsg);
				return false;
			}

			DBusError Error;
			dbus_error_init(&Error);
			DBusMessage *pReply = dbus_connection_send_with_reply_and_block(m_pConnection, pMsg, 1000, &Error);
			dbus_message_unref(pMsg);
			if(dbus_error_is_set(&Error))
			{
				dbus_error_free(&Error);
				if(pReply != nullptr)
					dbus_message_unref(pReply);
				return false;
			}

			if(pReply != nullptr)
				dbus_message_unref(pReply);
			return true;
		}

		void DisableShuffleForOrderedNavigation()
		{
			if(!ShouldForceOrderedNavigation(m_LastSnapshot))
			{
				m_ShuffleForcedForCurrentService = false;
				return;
			}
			if(m_ShuffleForcedForCurrentService)
				return;

			if(SetShuffle(false))
				m_ShuffleForcedForCurrentService = true;
		}

	public:
		~CLinuxNowPlayingProvider() override
		{
			if(m_pConnection != nullptr)
				dbus_connection_unref(m_pConnection);
		}

		bool Poll(SNowPlayingSnapshot &Out) override
		{
			Out = SNowPlayingSnapshot();
			if(!EnsureConnection())
				return false;

			int BestScore = -1;
			for(const std::string &Service : ListServices())
			{
				SNowPlayingSnapshot Candidate;
				if(!ReadServiceSnapshot(Service, Candidate))
					continue;

				int Score = Candidate.m_PlaybackState == EMusicPlaybackState::PLAYING ? 20 : 10;
				Score += MusicServicePriorityScore(Service, Service == m_CurrentService);
				if(!Candidate.m_Title.empty())
					Score += 2;
				if(!Candidate.m_Artist.empty())
					Score += 1;

				if(Score > BestScore)
				{
					BestScore = Score;
					Out = std::move(Candidate);
				}
			}

			if(BestScore < 0)
			{
				m_CurrentService.clear();
				m_LastSnapshot = SNowPlayingSnapshot();
				m_ShuffleForcedForCurrentService = false;
				return false;
			}

			if(m_CurrentService != Out.m_ServiceId)
				m_ShuffleForcedForCurrentService = false;
			m_CurrentService = Out.m_ServiceId;
			m_LastSnapshot = Out;
			return true;
		}

		void Previous() override
		{
			DisableShuffleForOrderedNavigation();
			SendPlayerMethod("Previous");
		}
		void PlayPause() override { SendPlayerMethod("PlayPause"); }
		void Next() override
		{
			DisableShuffleForOrderedNavigation();
			SendPlayerMethod("Next");
		}
	};
#endif

#if defined(CONF_FAMILY_WINDOWS) && BC_MUSICPLAYER_HAS_WINRT
	namespace WmControl = winrt::Windows::Media::Control;
	namespace WStreams = winrt::Windows::Storage::Streams;

	class CWindowsNowPlayingProvider final : public IMusicPlaybackProvider
	{
		std::thread m_WorkerThread;
		std::mutex m_Mutex;
		std::condition_variable m_Cv;
		bool m_Shutdown = false;
		bool m_PollRequested = true;
		bool m_RequestPrev = false;
		bool m_RequestPlayPause = false;
		bool m_RequestNext = false;
		bool m_HasSnapshot = false;
		SNowPlayingSnapshot m_LatestSnapshot;
		std::chrono::steady_clock::time_point m_SpotifyWindowCheckedAt;
		std::chrono::steady_clock::time_point m_SpotifyWindowScannedAt;
		HWND m_hSpotifyWindow = nullptr;
		bool m_HasSpotifyWindow = false;
		SNowPlayingSnapshot m_SpotifyWindowSnapshot;

		static int64_t ToMilliseconds(winrt::Windows::Foundation::TimeSpan TimeSpan)
		{
			return std::max<int64_t>(0, TimeSpan.count() / 10000);
		}

		static EMusicPlaybackState TranslatePlaybackState(WmControl::GlobalSystemMediaTransportControlsSessionPlaybackStatus Status)
		{
			if(Status == WmControl::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing)
				return EMusicPlaybackState::PLAYING;
			if(Status == WmControl::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused ||
				Status == WmControl::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Opened ||
				Status == WmControl::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Changing)
				return EMusicPlaybackState::PAUSED;
			return EMusicPlaybackState::STOPPED;
		}

		static std::vector<unsigned char> ReadThumbnailBytes(const WStreams::IRandomAccessStreamReference &Thumbnail)
		{
			std::vector<unsigned char> vBytes;
			if(!Thumbnail)
				return vBytes;
			try
			{
				auto Stream = Thumbnail.OpenReadAsync().get();
				const uint64_t Size = Stream.Size();
				if(Size == 0 || Size > MUSIC_ART_MAX_BYTES)
					return vBytes;

				WStreams::DataReader Reader(Stream);
				Reader.LoadAsync((uint32_t)Size).get();
				vBytes.resize((size_t)Size);
				Reader.ReadBytes(winrt::array_view<uint8_t>(vBytes));
			}
			catch(...)
			{
				vBytes.clear();
			}
			return vBytes;
		}

		static std::string SessionId(const WmControl::GlobalSystemMediaTransportControlsSession &Session)
		{
			return Session ? winrt::to_string(Session.SourceAppUserModelId()) : std::string();
		}

		static std::string ProcessNameLower(DWORD ProcessId)
		{
			HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId);
			if(hProcess == nullptr)
				return {};

			wchar_t aPath[1024];
			DWORD PathSize = (DWORD)(sizeof(aPath) / sizeof(aPath[0]));
			std::string Name;
			if(QueryFullProcessImageNameW(hProcess, 0, aPath, &PathSize))
			{
				const wchar_t *pName = wcsrchr(aPath, L'\\');
				Name = winrt::to_string(winrt::hstring(pName != nullptr ? pName + 1 : aPath));
				for(char &Ch : Name)
					Ch = (char)std::tolower((unsigned char)Ch);
			}
			CloseHandle(hProcess);
			return Name;
		}

		static bool ReadSpotifyWindowTitle(HWND hWindow, SNowPlayingSnapshot &Out)
		{
			const int Length = GetWindowTextLengthW(hWindow);
			if(Length <= 0)
				return false;

			std::wstring Text((size_t)Length + 1, L'\0');
			const int Copied = GetWindowTextW(hWindow, Text.data(), (int)Text.size());
			if(Copied <= 0)
				return false;
			Text.resize((size_t)Copied);

			const std::string Title = winrt::to_string(winrt::hstring(Text));
			const size_t Separator = Title.find(" - ");
			if(Separator == std::string::npos)
				return false;

			const std::string Artist = TrimCopy(Title.substr(0, Separator));
			std::string Track = TrimCopy(Title.substr(Separator + 3));
			if(Track.empty())
				return false;

			Out = SNowPlayingSnapshot();
			Out.m_ServiceId = "Spotify";
			Out.m_Title = std::move(Track);
			Out.m_Artist = Artist;
			Out.m_PlaybackState = EMusicPlaybackState::PLAYING;
			Out.m_Art.m_Key = Out.m_ServiceId + "|" + Out.m_Title + "|" + Out.m_Artist;
			Out.m_Valid = true;
			return true;
		}

		struct SSpotifyWindowSearch
		{
			HWND m_hWindow = nullptr;
			size_t m_TitleLength = 0;
		};

		static BOOL CALLBACK FindSpotifyWindowCallback(HWND hWnd, LPARAM Param)
		{
			DWORD ProcessId = 0;
			GetWindowThreadProcessId(hWnd, &ProcessId);
			if(ProcessId == 0 || ProcessNameLower(ProcessId) != "spotify.exe")
				return TRUE;

			SNowPlayingSnapshot Snapshot;
			if(!ReadSpotifyWindowTitle(hWnd, Snapshot))
				return TRUE;

			SSpotifyWindowSearch *pSearch = reinterpret_cast<SSpotifyWindowSearch *>(Param);
			const size_t TitleLength = Snapshot.m_Artist.size() + Snapshot.m_Title.size();
			if(pSearch->m_hWindow == nullptr || TitleLength > pSearch->m_TitleLength)
			{
				pSearch->m_hWindow = hWnd;
				pSearch->m_TitleLength = TitleLength;
			}
			return TRUE;
		}

		static HWND FindSpotifyWindow()
		{
			SSpotifyWindowSearch Search;
			EnumWindows(FindSpotifyWindowCallback, reinterpret_cast<LPARAM>(&Search));
			return Search.m_hWindow;
		}

		bool PollSpotifyWindow(SNowPlayingSnapshot &Out)
		{
			const auto Now = std::chrono::steady_clock::now();
			if(Now - m_SpotifyWindowCheckedAt >= std::chrono::milliseconds(125))
			{
				m_SpotifyWindowCheckedAt = Now;
				if(m_hSpotifyWindow != nullptr && !IsWindow(m_hSpotifyWindow))
					m_hSpotifyWindow = nullptr;
				if(m_hSpotifyWindow == nullptr && Now - m_SpotifyWindowScannedAt >= std::chrono::seconds(1))
				{
					m_SpotifyWindowScannedAt = Now;
					m_hSpotifyWindow = FindSpotifyWindow();
				}
				m_HasSpotifyWindow = m_hSpotifyWindow != nullptr && ReadSpotifyWindowTitle(m_hSpotifyWindow, m_SpotifyWindowSnapshot);
			}

			Out = m_SpotifyWindowSnapshot;
			return m_HasSpotifyWindow;
		}

		static WmControl::GlobalSystemMediaTransportControlsSessionManager RequestManager()
		{
			try
			{
				return WmControl::GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
			}
			catch(...)
			{
				return nullptr;
			}
		}

		template<typename TSession>
		static void DisableShuffleForOrderedNavigation(TSession &&Session, const SNowPlayingSnapshot &Snapshot)
		{
			if(!ShouldForceOrderedNavigation(Snapshot))
				return;
			if constexpr(requires { Session.TryChangeShuffleActiveAsync(false); })
			{
				try
				{
					Session.TryChangeShuffleActiveAsync(false).get();
				}
				catch(...)
				{
				}
			}
		}

		bool QuerySession(const WmControl::GlobalSystemMediaTransportControlsSession &Session, SNowPlayingSnapshot &Out)
		{
			Out = SNowPlayingSnapshot();
			if(!Session)
				return false;

			try
			{
				Out.m_ServiceId = SessionId(Session);

				auto PlaybackInfo = Session.GetPlaybackInfo();
				auto Controls = PlaybackInfo.Controls();
				Out.m_PlaybackState = TranslatePlaybackState(PlaybackInfo.PlaybackStatus());

				Out.m_CanPrev = Controls.IsPreviousEnabled();
				Out.m_CanNext = Controls.IsNextEnabled();
				Out.m_CanPlayPause = Controls.IsPauseEnabled() || Controls.IsPlayEnabled() || Controls.IsPlayPauseToggleEnabled();
			}
			catch(...)
			{
				return false;
			}

			try
			{
				auto Timeline = Session.GetTimelineProperties();
				Out.m_PositionMs = ToMilliseconds(Timeline.Position());
				Out.m_DurationMs = std::max<int64_t>(0, ToMilliseconds(Timeline.EndTime()) - ToMilliseconds(Timeline.StartTime()));
			}
			catch(...)
			{
			}

			try
			{
				auto MediaProps = Session.TryGetMediaPropertiesAsync().get();
				Out.m_Title = winrt::to_string(MediaProps.Title());
				Out.m_Artist = winrt::to_string(MediaProps.Artist());
				Out.m_Album = winrt::to_string(MediaProps.AlbumTitle());
				ApplyBrowserMediaFallbacks(Out.m_Title, Out.m_Artist,
					winrt::to_string(MediaProps.Subtitle()),
					winrt::to_string(MediaProps.AlbumArtist()));

				std::vector<unsigned char> vArtBytes = ReadThumbnailBytes(MediaProps.Thumbnail());
				if(!vArtBytes.empty())
				{
					Out.m_Art.m_Type = SMusicArt::EType::BYTES;
					Out.m_Art.m_Key = Out.m_ServiceId + "|" + Out.m_Title + "|" + Out.m_Artist + "|" + std::to_string(vArtBytes.size());
					Out.m_Art.m_vBytes = std::move(vArtBytes);
				}
				else
				{
					Out.m_Art.m_Key = Out.m_ServiceId + "|" + Out.m_Title + "|" + Out.m_Artist;
				}
			}
			catch(...)
			{
			}

			if(Out.m_Art.m_Key.empty())
				Out.m_Art.m_Key = Out.m_ServiceId + "|" + Out.m_Title + "|" + Out.m_Artist;

			Out.m_Valid =
				Out.m_PlaybackState != EMusicPlaybackState::STOPPED &&
				(!Out.m_Title.empty() || !Out.m_Artist.empty() || !Out.m_Album.empty() || Out.m_CanPlayPause || Out.m_CanPrev || Out.m_CanNext);
			return Out.m_Valid;
		}

		static std::optional<WmControl::GlobalSystemMediaTransportControlsSession> FindTrackedSession(WmControl::GlobalSystemMediaTransportControlsSessionManager &Manager, const std::string &CurrentSessionId)
		{
			if(!Manager || CurrentSessionId.empty())
				return std::nullopt;

			try
			{
				auto Sessions = Manager.GetSessions();
				const uint32_t Count = Sessions.Size();
				for(uint32_t i = 0; i < Count; ++i)
				{
					auto Session = Sessions.GetAt(i);
					if(SessionId(Session) == CurrentSessionId)
						return Session;
				}
			}
			catch(...)
			{
			}
			return std::nullopt;
		}

		static int SessionScore(const SNowPlayingSnapshot &Snapshot, const std::string &CurrentSessionId, const std::string &SystemCurrentSessionId)
		{
			int Score = 0;
			if(Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING)
				Score += 20;
			else if(Snapshot.m_PlaybackState == EMusicPlaybackState::PAUSED)
				Score += 10;

			if(Snapshot.m_ServiceId == CurrentSessionId)
				Score += 5;
			if(Snapshot.m_ServiceId == SystemCurrentSessionId)
				Score += 3;
			if(!Snapshot.m_Title.empty())
				Score += 3;
			if(!Snapshot.m_Artist.empty())
				Score += 2;
			if(!Snapshot.m_Album.empty())
				Score += 1;
			if(Snapshot.m_CanPlayPause)
				Score += 1;
			return Score;
		}

		template<typename TAction>
		static void WithSession(WmControl::GlobalSystemMediaTransportControlsSessionManager &Manager, const std::string &CurrentSessionId, TAction &&Action)
		{
			if(!Manager)
				return;
			try
			{
				auto Session = FindTrackedSession(Manager, CurrentSessionId).value_or(Manager.GetCurrentSession());
				if(Session)
					Action(Session);
			}
			catch(...)
			{
			}
		}

		bool PollSessions(WmControl::GlobalSystemMediaTransportControlsSessionManager &Manager, std::string &CurrentSessionId, SNowPlayingSnapshot &Out)
		{
			Out = SNowPlayingSnapshot();
			if(!Manager)
				return false;

			std::string SystemCurrentSessionId;
			try
			{
				SystemCurrentSessionId = SessionId(Manager.GetCurrentSession());
			}
			catch(...)
			{
			}

			int BestScore = -1;
			try
			{
				auto Sessions = Manager.GetSessions();
				const uint32_t Count = Sessions.Size();
				for(uint32_t i = 0; i < Count; ++i)
				{
					auto Session = Sessions.GetAt(i);
					SNowPlayingSnapshot Candidate;
					if(!QuerySession(Session, Candidate))
						continue;

					const int Score = SessionScore(Candidate, CurrentSessionId, SystemCurrentSessionId);
					if(Score > BestScore)
					{
						BestScore = Score;
						Out = std::move(Candidate);
					}
				}
			}
			catch(...)
			{
				return false;
			}

			SNowPlayingSnapshot SpotifyWindowSnapshot;
			const bool HasSpotifyWindow = PollSpotifyWindow(SpotifyWindowSnapshot);

			if(BestScore < 0)
			{
				if(HasSpotifyWindow)
				{
					Out = std::move(SpotifyWindowSnapshot);
					CurrentSessionId = Out.m_ServiceId;
					return true;
				}

				CurrentSessionId.clear();
				return false;
			}

			if(HasSpotifyWindow &&
				BestClientVisualizer::PlayerSourcePriority(SpotifyWindowSnapshot.m_ServiceId) >
					BestClientVisualizer::PlayerSourcePriority(Out.m_ServiceId))
			{
				Out = std::move(SpotifyWindowSnapshot);
			}

			CurrentSessionId = Out.m_ServiceId;
			return true;
		}

		void StoreSnapshot(const SNowPlayingSnapshot &Snapshot, bool HasSnapshot)
		{
			std::lock_guard<std::mutex> Lock(m_Mutex);
			m_HasSnapshot = HasSnapshot;
			m_LatestSnapshot = HasSnapshot ? Snapshot : SNowPlayingSnapshot();
		}

		void WorkerMain()
		{
			try
			{
				winrt::init_apartment(winrt::apartment_type::multi_threaded);
			}
			catch(...)
			{
				StoreSnapshot(SNowPlayingSnapshot(), false);
				return;
			}

			WmControl::GlobalSystemMediaTransportControlsSessionManager Manager = RequestManager();
			std::string CurrentSessionId;
			SNowPlayingSnapshot LastSnapshot;
			std::string OrderedShuffleSessionId;

			while(true)
			{
				bool PollRequested = false;
				bool RequestPrev = false;
				bool RequestPlayPause = false;
				bool RequestNext = false;
				{
					std::unique_lock<std::mutex> Lock(m_Mutex);
					m_Cv.wait_for(Lock, std::chrono::milliseconds(100), [this]() {
						return m_Shutdown || m_PollRequested || m_RequestPrev || m_RequestPlayPause || m_RequestNext;
					});
					if(m_Shutdown)
						break;

					PollRequested = m_PollRequested;
					RequestPrev = m_RequestPrev;
					RequestPlayPause = m_RequestPlayPause;
					RequestNext = m_RequestNext;
					m_PollRequested = false;
					m_RequestPrev = false;
					m_RequestPlayPause = false;
					m_RequestNext = false;
				}

				if(!Manager)
					Manager = RequestManager();

				if(Manager && RequestPrev)
					WithSession(Manager, CurrentSessionId, [&](auto &&Session) {
						const std::string SessionIdValue = SessionId(Session);
						if(ShouldForceOrderedNavigation(LastSnapshot) && OrderedShuffleSessionId != SessionIdValue)
						{
							DisableShuffleForOrderedNavigation(Session, LastSnapshot);
							OrderedShuffleSessionId = SessionIdValue;
						}
						Session.TrySkipPreviousAsync().get();
					});
				if(Manager && RequestPlayPause)
					WithSession(Manager, CurrentSessionId, [](auto &&Session) { Session.TryTogglePlayPauseAsync().get(); });
				if(Manager && RequestNext)
					WithSession(Manager, CurrentSessionId, [&](auto &&Session) {
						const std::string SessionIdValue = SessionId(Session);
						if(ShouldForceOrderedNavigation(LastSnapshot) && OrderedShuffleSessionId != SessionIdValue)
						{
							DisableShuffleForOrderedNavigation(Session, LastSnapshot);
							OrderedShuffleSessionId = SessionIdValue;
						}
						Session.TrySkipNextAsync().get();
					});

				if(PollRequested || RequestPrev || RequestPlayPause || RequestNext)
				{
					SNowPlayingSnapshot Snapshot;
					const bool HasSnapshot = PollSessions(Manager, CurrentSessionId, Snapshot);
					LastSnapshot = HasSnapshot ? Snapshot : SNowPlayingSnapshot();
					if(!HasSnapshot || !ShouldForceOrderedNavigation(LastSnapshot))
						OrderedShuffleSessionId.clear();
					StoreSnapshot(Snapshot, HasSnapshot);
				}
			}

			winrt::uninit_apartment();
		}

		void QueueAction(bool &Flag)
		{
			{
				std::lock_guard<std::mutex> Lock(m_Mutex);
				Flag = true;
				m_PollRequested = true;
			}
			m_Cv.notify_one();
		}

	public:
		CWindowsNowPlayingProvider()
		{
			m_WorkerThread = std::thread([this]() { WorkerMain(); });
		}

		~CWindowsNowPlayingProvider() override
		{
			{
				std::lock_guard<std::mutex> Lock(m_Mutex);
				m_Shutdown = true;
			}
			m_Cv.notify_one();
			if(m_WorkerThread.joinable())
				m_WorkerThread.join();
		}

		bool Poll(SNowPlayingSnapshot &Out) override
		{
			try
			{
				{
					std::lock_guard<std::mutex> Lock(m_Mutex);
					Out = m_HasSnapshot ? m_LatestSnapshot : SNowPlayingSnapshot();
					m_PollRequested = true;
				}
				m_Cv.notify_one();
				return Out.m_Valid;
			}
			catch(...)
			{
				Out = SNowPlayingSnapshot();
				return false;
			}
		}

		void Previous() override
		{
			QueueAction(m_RequestPrev);
		}

		void PlayPause() override
		{
			QueueAction(m_RequestPlayPause);
		}

		void Next() override
		{
			QueueAction(m_RequestNext);
		}
	};
#endif

	class CNullNowPlayingProvider final : public IMusicPlaybackProvider
	{
	public:
		bool Poll(SNowPlayingSnapshot &Out) override
		{
			Out = SNowPlayingSnapshot();
			return false;
		}

		void Previous() override {}
		void PlayPause() override {}
		void Next() override {}
	};
} // namespace

namespace
{
	struct SMusicPlayerPalette
	{
		ColorRGBA m_Light = ColorRGBA(0.29f, 0.30f, 0.33f, 1.0f);
		ColorRGBA m_Mid = ColorRGBA(0.15f, 0.16f, 0.18f, 1.0f);
		ColorRGBA m_Dark = ColorRGBA(0.07f, 0.08f, 0.09f, 1.0f);
		ColorRGBA m_Glow = ColorRGBA(0.22f, 0.23f, 0.25f, 1.0f);
	};

	struct SArtworkColorAnalysis
	{
		ColorRGBA m_Base = ColorRGBA(0.22f, 0.24f, 0.28f, 1.0f);
		float m_Luminance = 0.22f;
		float m_Saturation = 0.0f;
		bool m_Valid = false;
		bool m_Neutral = true;
	};

	struct SCoverTintResult
	{
		ColorRGBA m_CoverTint = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		std::array<ColorRGBA, COVER_BAR_TINT_CELLS> m_aBarTint{};
		int m_BarCount = 0;
		bool m_HasCoverTint = false;
		bool m_HasBarTint = false;
	};

	struct SMusicPlayerMetrics
	{
		float m_Scale = 1.0f;
		float m_WidthScale = 1.0f;
		float m_CompactW = 0.0f;
		float m_CompactH = 0.0f;
		float m_ExpandedW = 0.0f;
		float m_ExpandedH = 0.0f;
		float m_Rounding = 0.0f;
		CUIRect m_CompactRect{};
		CUIRect m_ExpandedRect{};
		CUIRect m_ViewRect{};
	};

	float MusicPlayerTextScale()
	{
		return std::clamp(g_Config.m_BcMusicPlayerTextScale / 100.0f, 0.7f, 1.5f);
	}

	int MusicPlayerVisualizerColumns()
	{
		return std::clamp(g_Config.m_BcMusicPlayerVisualizerColumns, 5, 10);
	}

	float MusicPlayerVisualizerInnerPadX(bool Compact, float Scale, float WidthScale)
	{
		return (Compact ? 0.82f : 0.15f) * Scale * WidthScale;
	}

	float MusicPlayerVisualizerGap(bool Compact, float Scale, float WidthScale)
	{
		return (Compact ? 0.48f : 0.70f) * Scale * WidthScale + 0.40f * Scale * WidthScale;
	}

	float MusicPlayerVisualizerBarWidth(bool Compact, float Scale, float WidthScale)
	{
		return (Compact ? 1.65f : 1.55f) * Scale * WidthScale;
	}

	float MusicPlayerVisualizerWidth(bool Compact, float Scale, float WidthScale, float ExpandT)
	{
		(void)ExpandT;
		const int NumBars = MusicPlayerVisualizerColumns();
		const float InnerPadX = MusicPlayerVisualizerInnerPadX(Compact, Scale, WidthScale);
		const float Gap = MusicPlayerVisualizerGap(Compact, Scale, WidthScale);
		const float BarW = MusicPlayerVisualizerBarWidth(Compact, Scale, WidthScale);
		return InnerPadX * 2.0f + NumBars * BarW + std::max(0, NumBars - 1) * Gap;
	}

	float MusicPlayerTextColumnCenterX(const CUIRect &View, float CompactH, float Scale, float WidthScale)
	{
		const float VisualW = MusicPlayerVisualizerWidth(true, Scale, WidthScale, 0.0f);
		const float ArtSize = std::max(0.0f, CompactH - 1.7f * Scale);
		const float SideGap = 1.05f * Scale * WidthScale;
		const float TextLeft = View.x + 1.70f * Scale + 0.1f * Scale * WidthScale + ArtSize + SideGap;
		const float TextRight = View.x + View.w - 1.70f * Scale * WidthScale - VisualW - SideGap;
		return (TextLeft + TextRight) * 0.5f;
	}

	std::string MusicPlayerPrimaryText(const SNowPlayingSnapshot &Snapshot)
	{
		return Snapshot.m_Title.empty() ? Localize("No media") : Snapshot.m_Title;
	}

	std::string MusicPlayerReferenceDigits(std::string Text)
	{
		for(char &Char : Text)
		{
			if(Char >= '0' && Char <= '9')
				Char = '8';
		}
		return Text;
	}

	class CMusicPlayerTextWidthCacheEntry
	{
	public:
		std::string m_Text;
		float m_FontSize = -1.0f;
		float m_Width = 0.0f;
	};
	constexpr size_t MUSIC_PLAYER_TEXT_CACHE_SIZE = 64;
	CMusicPlayerTextWidthCacheEntry s_aMusicPlayerTextWidthCache[MUSIC_PLAYER_TEXT_CACHE_SIZE];

	void InvalidateMusicPlayerTextWidthCache()
	{
		for(auto &Entry : s_aMusicPlayerTextWidthCache)
		{
			Entry.m_FontSize = -1.0f;
			Entry.m_Text.clear();
			Entry.m_Width = 0.0f;
		}
	}

	float ComputeMusicPlayerTextWidth(ITextRender *pTextRender, const std::string &Text, float FontSize)
	{
		if(pTextRender == nullptr)
			return FontSize * 5.0f;
		if(Text.empty())
			return 0.0f;

		size_t Hash = std::hash<std::string>{}(Text);
		Hash ^= std::hash<float>{}(FontSize) + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
		size_t Index = Hash % MUSIC_PLAYER_TEXT_CACHE_SIZE;

		if(s_aMusicPlayerTextWidthCache[Index].m_FontSize == FontSize && s_aMusicPlayerTextWidthCache[Index].m_Text == Text)
			return s_aMusicPlayerTextWidthCache[Index].m_Width;

		float Width = pTextRender->TextWidth(FontSize, Text.c_str(), -1, -1.0f);
		s_aMusicPlayerTextWidthCache[Index].m_Text = Text;
		s_aMusicPlayerTextWidthCache[Index].m_FontSize = FontSize;
		s_aMusicPlayerTextWidthCache[Index].m_Width = Width;
		return Width;
	}

	float LyricsBelowTimerFont(float Scale, float TextScale)
	{
		return 5.5f * Scale * TextScale;
	}

	float LyricsBelowTimerPadY(float Scale)
	{
		return 1.15f * Scale;
	}

	float LyricsBelowTimerPadX(float Scale, float WidthScale)
	{
		return 2.8f * Scale * WidthScale;
	}

	float LyricsBelowTimerBlockHeight(float Scale, float TextScale)
	{
		return LyricsBelowTimerFont(Scale, TextScale) + LyricsBelowTimerPadY(Scale) * 2.0f;
	}

	float LyricsBelowTimerFillet(float Scale)
	{
		return 1.85f * Scale;
	}

	void DrawLyricsTimerConcaveJunction(IGraphics *pGraphics, float JunctionX, float JunctionY, float Radius, bool LeftSide, ColorRGBA Color)
	{
		if(pGraphics == nullptr || Radius <= 0.001f || Color.a <= 0.001f)
			return;

		const int NumSegments = 8;
		const float Cx = LeftSide ? (JunctionX - Radius) : (JunctionX + Radius);
		const float Cy = JunctionY + Radius;
		const float Angle0 = -pi / 2.0f;
		const float Angle1 = LeftSide ? 0.0f : -pi;

		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Color);
		for(int i = 0; i < NumSegments; i += 2)
		{
			const float A1 = mix(Angle0, Angle1, i / (float)NumSegments);
			const float A2 = mix(Angle0, Angle1, (i + 1) / (float)NumSegments);
			const float A3 = mix(Angle0, Angle1, (i + 2) / (float)NumSegments);
			const IGraphics::CFreeformItem Item(
				JunctionX, JunctionY,
				Cx + std::cos(A1) * Radius, Cy + std::sin(A1) * Radius,
				Cx + std::cos(A3) * Radius, Cy + std::sin(A3) * Radius,
				Cx + std::cos(A2) * Radius, Cy + std::sin(A2) * Radius);
			pGraphics->QuadsDrawFreeform(&Item, 1);
		}
		pGraphics->QuadsEnd();
	}

	void DrawRoundedRectBottomGap(IGraphics *pGraphics, float X, float Y, float W, float H, float Radius, int Corners, float GapX0, float GapX1, ColorRGBA Color)
	{
		if(pGraphics == nullptr || W <= 0.0f || H <= 0.0f || Color.a <= 0.001f)
			return;

		float R = std::clamp(Radius, 0.0f, std::min(W, H) * 0.5f);
		GapX0 = std::clamp(GapX0, X, X + W);
		GapX1 = std::clamp(GapX1, GapX0, X + W);
		const bool RoundTL = (Corners & IGraphics::CORNER_TL) != 0;
		const bool RoundTR = (Corners & IGraphics::CORNER_TR) != 0;
		const bool RoundBL = (Corners & IGraphics::CORNER_BL) != 0;
		const bool RoundBR = (Corners & IGraphics::CORNER_BR) != 0;

		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Color);

		if(R <= 0.001f || Corners == 0)
		{
			IGraphics::CQuadItem Item(X, Y, W, H);
			pGraphics->QuadsDrawTL(&Item, 1);
			pGraphics->QuadsEnd();
			return;
		}

		const int NumSegments = 8;
		const float SegmentsAngle = pi / 2.0f / (float)NumSegments;
		for(int i = 0; i < NumSegments; i += 2)
		{
			const float A1 = i * SegmentsAngle;
			const float A2 = (i + 1) * SegmentsAngle;
			const float A3 = (i + 2) * SegmentsAngle;
			const float Ca1 = std::cos(A1);
			const float Ca2 = std::cos(A2);
			const float Ca3 = std::cos(A3);
			const float Sa1 = std::sin(A1);
			const float Sa2 = std::sin(A2);
			const float Sa3 = std::sin(A3);

			IGraphics::CFreeformItem aCornerItems[4];
			size_t NumCornerItems = 0;
			if(RoundTL)
			{
				aCornerItems[NumCornerItems++] = IGraphics::CFreeformItem(
					X + R, Y + R,
					X + (1.0f - Ca1) * R, Y + (1.0f - Sa1) * R,
					X + (1.0f - Ca3) * R, Y + (1.0f - Sa3) * R,
					X + (1.0f - Ca2) * R, Y + (1.0f - Sa2) * R);
			}
			if(RoundTR)
			{
				aCornerItems[NumCornerItems++] = IGraphics::CFreeformItem(
					X + W - R, Y + R,
					X + W - R + Ca1 * R, Y + (1.0f - Sa1) * R,
					X + W - R + Ca3 * R, Y + (1.0f - Sa3) * R,
					X + W - R + Ca2 * R, Y + (1.0f - Sa2) * R);
			}
			if(RoundBL && GapX0 > X + R + 0.01f)
			{
				aCornerItems[NumCornerItems++] = IGraphics::CFreeformItem(
					X + R, Y + H - R,
					X + (1.0f - Ca1) * R, Y + H - R + Sa1 * R,
					X + (1.0f - Ca3) * R, Y + H - R + Sa3 * R,
					X + (1.0f - Ca2) * R, Y + H - R + Sa2 * R);
			}
			if(RoundBR && GapX1 < X + W - R - 0.01f)
			{
				aCornerItems[NumCornerItems++] = IGraphics::CFreeformItem(
					X + W - R, Y + H - R,
					X + W - R + Ca1 * R, Y + H - R + Sa1 * R,
					X + W - R + Ca3 * R, Y + H - R + Sa3 * R,
					X + W - R + Ca2 * R, Y + H - R + Sa2 * R);
			}
			if(NumCornerItems > 0)
				pGraphics->QuadsDrawFreeform(aCornerItems, NumCornerItems);
		}

		IGraphics::CQuadItem aQuads[12];
		size_t NumQuads = 0;
		aQuads[NumQuads++] = IGraphics::CQuadItem(X + R, Y, W - R * 2.0f, R);
		aQuads[NumQuads++] = IGraphics::CQuadItem(X, Y + R, R, H - R * 2.0f);
		aQuads[NumQuads++] = IGraphics::CQuadItem(X + W - R, Y + R, R, H - R * 2.0f);

		if(!RoundTL)
			aQuads[NumQuads++] = IGraphics::CQuadItem(X, Y, R, R);
		if(!RoundTR)
			aQuads[NumQuads++] = IGraphics::CQuadItem(X + W, Y, -R, R);
		if(!RoundBL)
			aQuads[NumQuads++] = IGraphics::CQuadItem(X, Y + H, R, -R);
		if(!RoundBR)
			aQuads[NumQuads++] = IGraphics::CQuadItem(X + W, Y + H, -R, -R);

		const float CenterTop = Y + R;
		const float CenterFullH = std::max(0.0f, H - R * 2.0f);
		const float MidLeftW = std::max(0.0f, GapX0 - (X + R));
		const float MidRightW = std::max(0.0f, (X + W - R) - GapX1);
		if(MidLeftW > 0.01f)
			aQuads[NumQuads++] = IGraphics::CQuadItem(X + R, CenterTop, MidLeftW, CenterFullH);
		if(MidRightW > 0.01f)
			aQuads[NumQuads++] = IGraphics::CQuadItem(GapX1, CenterTop, MidRightW, CenterFullH);

		const float BottomY = Y + H - R;
		if(RoundBL)
		{
			const float BottomLeftW = std::max(0.0f, GapX0 - (X + R));
			if(BottomLeftW > 0.01f)
				aQuads[NumQuads++] = IGraphics::CQuadItem(X + R, BottomY, BottomLeftW, R);
		}
		else
		{
			const float FlatLeftW = std::max(0.0f, GapX0 - X);
			if(FlatLeftW > 0.01f)
				aQuads[NumQuads++] = IGraphics::CQuadItem(X, BottomY, FlatLeftW, R);
		}
		if(RoundBR)
		{
			const float BottomRightX = std::max(X + R, GapX1);
			const float BottomRightW = std::max(0.0f, (X + W - R) - BottomRightX);
			if(BottomRightW > 0.01f)
				aQuads[NumQuads++] = IGraphics::CQuadItem(BottomRightX, BottomY, BottomRightW, R);
		}
		else
		{
			const float FlatRightW = std::max(0.0f, X + W - GapX1);
			if(FlatRightW > 0.01f)
				aQuads[NumQuads++] = IGraphics::CQuadItem(GapX1, BottomY, FlatRightW, R);
		}

		pGraphics->QuadsDrawTL(aQuads, NumQuads);
		pGraphics->QuadsEnd();
	}

	CUIRect MakeLyricsTimerTabRect(float TabX, float TabY, float TabWidth, float TabHeight)
	{
		CUIRect Tab;
		Tab.x = TabX;
		Tab.y = TabY;
		Tab.w = TabWidth;
		Tab.h = TabHeight;
		return Tab;
	}

	void DrawMusicPlayerPanelWithTimerTab(IGraphics *pGraphics, const CUIRect &View, float TabXIn, float TabWidth, float TabHeight, float Fillet, float Rounding, ColorRGBA Color, float CanvasWidth, float CanvasHeight)
	{
		if(pGraphics == nullptr || View.w <= 0.0f || View.h <= 0.0f)
			return;

		const float TabW = std::clamp(TabWidth, 0.0f, View.w);
		const float TabH = std::max(0.0f, TabHeight);
		const int BodyCorners = HudLayout::BackgroundCorners(IGraphics::CORNER_ALL, View.x, View.y, View.w, View.h, CanvasWidth, CanvasHeight);
		if(TabW <= 0.01f || TabH <= 0.01f)
		{
			pGraphics->DrawRect(View.x, View.y, View.w, View.h, Color, BodyCorners, Rounding);
			return;
		}

		const float R = std::clamp(Rounding, 0.0f, std::min(View.w, View.h) * 0.5f);
		const float TabX = std::clamp(TabXIn, View.x, std::max(View.x, View.x + View.w - TabW));
		const float JunctionY = View.y + View.h;
		const float TabRounding = std::min(R * 0.75f, TabH * 0.42f);
		const float SafeFillet = std::min(Fillet, TabW * 0.35f);

		DrawRoundedRectBottomGap(pGraphics, View.x, View.y, View.w, View.h, R, BodyCorners, TabX, TabX + TabW, Color);

		const float StemTop = View.y + R;
		const float StemH = std::max(0.0f, JunctionY - StemTop) + TabH;
		const int TabCorners = HudLayout::BackgroundCorners(IGraphics::CORNER_B, TabX, StemTop, TabW, StemH, CanvasWidth, CanvasHeight);
		pGraphics->DrawRect(TabX, StemTop, TabW, StemH, Color, TabCorners, TabRounding);

		if(SafeFillet > 0.05f)
		{
			DrawLyricsTimerConcaveJunction(pGraphics, TabX, JunctionY, SafeFillet, true, Color);
			DrawLyricsTimerConcaveJunction(pGraphics, TabX + TabW, JunctionY, SafeFillet, false, Color);
		}
	}

	std::string FormatMusicPositionMs(int64_t PositionMs)
	{
		const int TotalSec = (int)(std::max<int64_t>(0, PositionMs) / 1000);
		const int Minutes = TotalSec / 60;
		const int Seconds = TotalSec % 60;
		char aBuf[32];
		if(Minutes >= 60)
			str_format(aBuf, sizeof(aBuf), "%d:%02d:%02d", Minutes / 60, Minutes % 60, Seconds);
		else
			str_format(aBuf, sizeof(aBuf), "%d:%02d", Minutes, Seconds);
		return aBuf;
	}

	float ComputeTrackTitleTextSlotWidth(ITextRender *pTextRender, const SNowPlayingSnapshot &Snapshot, float TitleFont, float Scale, float WidthScale)
	{
		const float TextWidth = ComputeMusicPlayerTextWidth(pTextRender, MusicPlayerPrimaryText(Snapshot), TitleFont);
		const float Raw = TextWidth + 3.4f * Scale * WidthScale;
		const float MaxSlot = CMusicPlayerLyrics::LyricsTextSlotWidth(Scale, WidthScale) * 1.25f;
		return std::clamp(Raw, 0.0f, MaxSlot);
	}

	float ComputeMiniTextSlotWidth(ITextRender *pTextRender, const SNowPlayingSnapshot &Snapshot, const SGameTimerDisplay &GameTimer, float TitleFont, float Scale, float WidthScale, bool LyricsEnabled)
	{
		if(LyricsEnabled)
			return CMusicPlayerLyrics::LyricsTextSlotWidth(Scale, WidthScale);

		if(GameTimer.m_Valid && !GameTimer.m_Text.empty())
		{
			const std::string Reference = MusicPlayerReferenceDigits(GameTimer.m_Text);
			const float TextWidth = ComputeMusicPlayerTextWidth(pTextRender, Reference, TitleFont);
			const float Padding = (Reference.size() > 5 ? 3.6f : 4.4f) * Scale * WidthScale;
			return TextWidth + Padding;
		}

		return ComputeTrackTitleTextSlotWidth(pTextRender, Snapshot, TitleFont, Scale, WidthScale);
	}

	float ComputeStableMiniPositionTextSlotWidth(ITextRender *pTextRender, float TitleFont, float Scale, float WidthScale)
	{
		SGameTimerDisplay StableTimer;
		StableTimer.m_Valid = true;
		StableTimer.m_Text = "8:88:88";
		return ComputeMiniTextSlotWidth(pTextRender, SNowPlayingSnapshot(), StableTimer, TitleFont, Scale, WidthScale, false);
	}

	float EaseInOutCubic(float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		return t < 0.5f ? 4.0f * t * t * t : 1.0f - powf(-2.0f * t + 2.0f, 3.0f) * 0.5f;
	}

	float ApproachAnim(float Current, float Target, float Delta, float Speed)
	{
		const float Step = 1.0f - expf(-std::max(0.0f, Speed) * std::max(0.0f, Delta));
		return mix(Current, Target, std::clamp(Step, 0.0f, 1.0f));
	}

	ColorRGBA MixColor(const ColorRGBA &A, const ColorRGBA &B, float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		return ColorRGBA(
			mix(A.r, B.r, t),
			mix(A.g, B.g, t),
			mix(A.b, B.b, t),
			mix(A.a, B.a, t));
	}

	void GetCenteredSquareCrop(int CoverW, int CoverH, int &OutCropX, int &OutCropY, int &OutCropSize)
	{
		OutCropSize = std::min(CoverW, CoverH);
		OutCropX = std::max(0, (CoverW - OutCropSize) / 2);
		OutCropY = std::max(0, (CoverH - OutCropSize) / 2);
	}

	bool IsSoftVisualizerRounding()
	{
		return g_Config.m_BcMusicPlayerVisualizerRounding >= 100;
	}

	bool IsCoverVisualizerColorMode()
	{
		return g_Config.m_BcMusicPlayerColorMode == 1;
	}

	bool IsStaticVisualizerColorMode()
	{
		return g_Config.m_BcMusicPlayerColorMode == 0;
	}

	SCoverTintResult ExtractCoverTints(const CImageInfo &Image, int BarCount)
	{
		SCoverTintResult Result;
		BarCount = std::clamp(BarCount, 1, MUSIC_PLAYER_MAX_VISUALIZER_BARS);
		Result.m_BarCount = BarCount;
		Result.m_aBarTint.fill(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));

		if(Image.m_pData == nullptr || Image.m_Width <= 0 || Image.m_Height <= 0)
			return Result;

		const int CoverW = (int)Image.m_Width;
		const int CoverH = (int)Image.m_Height;
		int CropX = 0;
		int CropY = 0;
		int CropSize = 0;
		GetCenteredSquareCrop(CoverW, CoverH, CropX, CropY, CropSize);
		if(CropSize <= 0)
			return Result;

		const size_t PixelCount = (size_t)CropSize * (size_t)CropSize;
		const size_t Step = std::max<size_t>(1u, PixelCount / COVER_TINT_TARGET_SAMPLES);

		double SumR = 0.0;
		double SumG = 0.0;
		double SumB = 0.0;
		double SumW = 0.0;

		for(size_t Pixel = 0; Pixel < PixelCount; Pixel += Step)
		{
			const int X = CropX + (int)(Pixel % (size_t)CropSize);
			const int Y = CropY + (int)(Pixel / (size_t)CropSize);
			const ColorRGBA PixelColor = Image.PixelColor((size_t)X, (size_t)Y);
			if(PixelColor.a < 0.2f)
				continue;
			const float R = PixelColor.r;
			const float G = PixelColor.g;
			const float B = PixelColor.b;
			const float MaxC = std::max(R, std::max(G, B));
			const float MinC = std::min(R, std::min(G, B));
			const float Chroma = MaxC - MinC;
			const float Luma = R * 0.2126f + G * 0.7152f + B * 0.0722f;
			const float Weight = PixelColor.a * (0.35f + Chroma * 1.6f) * (0.45f + Luma * 0.55f);
			SumR += double(R) * Weight;
			SumG += double(G) * Weight;
			SumB += double(B) * Weight;
			SumW += Weight;
		}

		if(SumW > 1e-7)
		{
			float TintR = (float)(SumR / SumW);
			float TintG = (float)(SumG / SumW);
			float TintB = (float)(SumB / SumW);
			const float MaxTint = std::max(TintR, std::max(TintG, TintB));
			if(MaxTint > 0.001f)
			{
				const float Boost = std::max(1.0f, 0.72f / MaxTint);
				TintR = std::min(1.0f, TintR * Boost);
				TintG = std::min(1.0f, TintG * Boost);
				TintB = std::min(1.0f, TintB * Boost);
			}
			Result.m_CoverTint = ColorRGBA(TintR, TintG, TintB, 1.0f);
			Result.m_HasCoverTint = true;
		}

		int ValidBarTints = 0;
		for(int Bar = 0; Bar < BarCount; ++Bar)
		{
			const int X0 = CropX + (CropSize * Bar) / BarCount;
			const int X1 = CropX + std::max((CropSize * Bar) / BarCount + 1, (CropSize * (Bar + 1)) / BarCount);
			const int StepX = std::max(1, (X1 - X0) / COVER_BAR_TINT_X_SAMPLES);

			for(int Seg = 0; Seg < COVER_BAR_SEGMENTS; ++Seg)
			{
				const int Y0 = CropY + (CropSize * Seg) / COVER_BAR_SEGMENTS;
				const int Y1 = CropY + std::max((CropSize * Seg) / COVER_BAR_SEGMENTS + 1, (CropSize * (Seg + 1)) / COVER_BAR_SEGMENTS);
				const int StepY = std::max(1, (Y1 - Y0) / COVER_BAR_TINT_Y_SAMPLES);

				double BarSumR = 0.0;
				double BarSumG = 0.0;
				double BarSumB = 0.0;
				double BarSumW = 0.0;

				for(int y = Y0; y < Y1; y += StepY)
				{
					for(int x = X0; x < X1; x += StepX)
					{
						const ColorRGBA PixelColor = Image.PixelColor((size_t)x, (size_t)y);
						if(PixelColor.a < 0.15f)
							continue;

						const float R = PixelColor.r;
						const float G = PixelColor.g;
						const float B = PixelColor.b;
						const float MaxC = std::max(R, std::max(G, B));
						const float MinC = std::min(R, std::min(G, B));
						const float Chroma = MaxC - MinC;
						const float Luma = R * 0.2126f + G * 0.7152f + B * 0.0722f;
						const float Weight = PixelColor.a * (0.30f + Chroma * 1.55f) * (0.40f + Luma * 0.60f);
						BarSumR += double(R) * Weight;
						BarSumG += double(G) * Weight;
						BarSumB += double(B) * Weight;
						BarSumW += Weight;
					}
				}

				const int Cell = Bar * COVER_BAR_SEGMENTS + Seg;
				if(BarSumW > 1e-7)
				{
					float BarR = (float)(BarSumR / BarSumW);
					float BarG = (float)(BarSumG / BarSumW);
					float BarB = (float)(BarSumB / BarSumW);
					const float Gray = (BarR + BarG + BarB) / 3.0f;
					const float SatBoost = 1.22f;
					BarR = std::clamp(Gray + (BarR - Gray) * SatBoost, 0.0f, 1.0f);
					BarG = std::clamp(Gray + (BarG - Gray) * SatBoost, 0.0f, 1.0f);
					BarB = std::clamp(Gray + (BarB - Gray) * SatBoost, 0.0f, 1.0f);
					Result.m_aBarTint[Cell] = ColorRGBA(BarR, BarG, BarB, 1.0f);
					ValidBarTints++;
				}
				else
				{
					Result.m_aBarTint[Cell] = Result.m_CoverTint;
				}
			}
		}

		Result.m_HasBarTint = ValidBarTints >= 3;
		return Result;
	}

	void BuildVisualizerBarColors(
		bool UseCoverColor,
		bool HasCoverBarTint,
		bool HasCoverTint,
		int BarCount,
		int SourceBarCount,
		const std::array<ColorRGBA, COVER_BAR_TINT_CELLS> &aCoverBarTint,
		const ColorRGBA &CoverTint,
		std::array<ColorRGBA, COVER_BAR_TINT_CELLS> &aOutColors)
	{
		BarCount = std::clamp(BarCount, 1, MUSIC_PLAYER_MAX_VISUALIZER_BARS);
		SourceBarCount = std::clamp(SourceBarCount, 1, MUSIC_PLAYER_MAX_VISUALIZER_BARS);
		aOutColors.fill(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));

		if(!UseCoverColor || (!HasCoverBarTint && !HasCoverTint))
			return;

		std::array<ColorRGBA, COVER_BAR_TINT_CELLS> aMapped{};
		aMapped.fill(CoverTint);
		for(int Bar = 0; Bar < BarCount; ++Bar)
		{
			const int SrcBar = SourceBarCount <= 1 ? 0 : (Bar * (SourceBarCount - 1) + (BarCount - 1) / 2) / std::max(1, BarCount - 1);
			for(int Seg = 0; Seg < COVER_BAR_SEGMENTS; ++Seg)
			{
				const int SrcCell = SrcBar * COVER_BAR_SEGMENTS + Seg;
				const int DstCell = Bar * COVER_BAR_SEGMENTS + Seg;
				ColorRGBA BaseColor = HasCoverBarTint ? aCoverBarTint[SrcCell] : CoverTint;
				BaseColor.r = BaseColor.r * 0.60f + CoverTint.r * 0.40f;
				BaseColor.g = BaseColor.g * 0.60f + CoverTint.g * 0.40f;
				BaseColor.b = BaseColor.b * 0.60f + CoverTint.b * 0.40f;
				aMapped[DstCell] = BaseColor;
			}
		}

		for(int Bar = 0; Bar < BarCount; ++Bar)
		{
			const int Prev = Bar > 0 ? Bar - 1 : Bar;
			const int Next = Bar + 1 < BarCount ? Bar + 1 : Bar;
			for(int Seg = 0; Seg < COVER_BAR_SEGMENTS; ++Seg)
			{
				const ColorRGBA &P = aMapped[Prev * COVER_BAR_SEGMENTS + Seg];
				const ColorRGBA &C = aMapped[Bar * COVER_BAR_SEGMENTS + Seg];
				const ColorRGBA &N = aMapped[Next * COVER_BAR_SEGMENTS + Seg];
				aOutColors[Bar * COVER_BAR_SEGMENTS + Seg] = ColorRGBA(
					P.r * 0.22f + C.r * 0.56f + N.r * 0.22f,
					P.g * 0.22f + C.g * 0.56f + N.g * 0.22f,
					P.b * 0.22f + C.b * 0.56f + N.b * 0.22f,
					1.0f);
			}
		}
	}

	ColorRGBA BuildVisualizerBarDrawColor(
		bool UseCoverColor,
		bool HasCoverBarTint,
		bool HasCoverTint,
		const std::array<ColorRGBA, COVER_BAR_TINT_CELLS> &aVisualizerBarColors,
		int CellIndex,
		float ContentAlpha)
	{
		ColorRGBA BarColor(1.0f, 1.0f, 1.0f, 1.0f);
		if(!UseCoverColor || (!HasCoverBarTint && !HasCoverTint))
		{
			BarColor.a = 0.8f * ContentAlpha;
			return BarColor;
		}

		BarColor = aVisualizerBarColors[CellIndex];
		const float Luma = BarColor.r * 0.2126f + BarColor.g * 0.7152f + BarColor.b * 0.0722f;
		if(Luma < 0.50f)
		{
			const float Lift = 0.50f / std::max(0.001f, Luma);
			BarColor.r = std::min(1.0f, BarColor.r * Lift);
			BarColor.g = std::min(1.0f, BarColor.g * Lift);
			BarColor.b = std::min(1.0f, BarColor.b * Lift);
		}
		const float BrightBoost = 1.10f;
		BarColor.r = std::min(1.0f, BarColor.r * BrightBoost);
		BarColor.g = std::min(1.0f, BarColor.g * BrightBoost);
		BarColor.b = std::min(1.0f, BarColor.b * BrightBoost);
		BarColor.a = 0.97f * ContentAlpha;
		return BarColor;
	}

	ColorRGBA AverageVisualizerBarColor(
		bool UseCoverColor,
		bool HasCoverBarTint,
		bool HasCoverTint,
		const std::array<ColorRGBA, COVER_BAR_TINT_CELLS> &aVisualizerBarColors,
		int BarIndex,
		float ContentAlpha)
	{
		ColorRGBA BarColor(0.0f, 0.0f, 0.0f, 0.0f);
		for(int Seg = 0; Seg < COVER_BAR_SEGMENTS; ++Seg)
		{
			const ColorRGBA Cell = BuildVisualizerBarDrawColor(
				UseCoverColor,
				HasCoverBarTint,
				HasCoverTint,
				aVisualizerBarColors,
				BarIndex * COVER_BAR_SEGMENTS + Seg,
				ContentAlpha);
			BarColor.r += Cell.r;
			BarColor.g += Cell.g;
			BarColor.b += Cell.b;
			BarColor.a += Cell.a;
		}
		BarColor.r /= COVER_BAR_SEGMENTS;
		BarColor.g /= COVER_BAR_SEGMENTS;
		BarColor.b /= COVER_BAR_SEGMENTS;
		BarColor.a /= COVER_BAR_SEGMENTS;
		return BarColor;
	}

	ColorRGBA ResolveVisualizerBarColor(
		bool UseCoverColor,
		bool UseStaticColor,
		bool HasCoverBarTint,
		bool HasCoverTint,
		const std::array<ColorRGBA, COVER_BAR_TINT_CELLS> &aVisualizerBarColors,
		int BarIndex,
		float ContentAlpha)
	{
		if(UseCoverColor)
		{
			return AverageVisualizerBarColor(
				true,
				HasCoverBarTint,
				HasCoverTint,
				aVisualizerBarColors,
				BarIndex,
				ContentAlpha);
		}

		if(UseStaticColor)
		{
			ColorRGBA BarColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_BcMusicPlayerStaticColor));
			const float Luma = BarColor.r * 0.2126f + BarColor.g * 0.7152f + BarColor.b * 0.0722f;
			if(Luma < 0.50f)
			{
				const float Lift = 0.50f / std::max(0.001f, Luma);
				BarColor.r = std::min(1.0f, BarColor.r * Lift);
				BarColor.g = std::min(1.0f, BarColor.g * Lift);
				BarColor.b = std::min(1.0f, BarColor.b * Lift);
			}
			BarColor.r = std::min(1.0f, BarColor.r * 1.10f);
			BarColor.g = std::min(1.0f, BarColor.g * 1.10f);
			BarColor.b = std::min(1.0f, BarColor.b * 1.10f);
			BarColor.a = 0.97f * ContentAlpha;
			return BarColor;
		}

		return ColorRGBA(1.0f, 1.0f, 1.0f, 0.80f * ContentAlpha);
	}

	float RelativeLuminance(const ColorRGBA &Color)
	{
		return Color.r * 0.2126f + Color.g * 0.7152f + Color.b * 0.0722f;
	}

	float ColorSaturation(const ColorRGBA &Color)
	{
		const float MaxC = std::max(Color.r, std::max(Color.g, Color.b));
		const float MinC = std::min(Color.r, std::min(Color.g, Color.b));
		return MaxC > 0.0f ? (MaxC - MinC) / MaxC : 0.0f;
	}

	static SMusicPlayerPalette BuildPaletteFromAccent(ColorRGBA Accent);
	static ColorRGBA DefaultPreviewAccentForColorMode(int ColorMode);

	ColorRGBA ClampColor(const ColorRGBA &Color)
	{
		return ColorRGBA(
			std::clamp(Color.r, 0.0f, 1.0f),
			std::clamp(Color.g, 0.0f, 1.0f),
			std::clamp(Color.b, 0.0f, 1.0f),
			std::clamp(Color.a, 0.0f, 1.0f));
	}

	SMusicPlayerPalette DefaultMusicPlayerPalette()
	{
		if(g_Config.m_BcMusicPlayerColorMode == 0)
			return BuildPaletteFromAccent(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_BcMusicPlayerStaticColor)));
		return SMusicPlayerPalette();
	}

	ColorRGBA DefaultMusicPlayerAccent()
	{
		if(g_Config.m_BcMusicPlayerColorMode == 0)
			return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_BcMusicPlayerStaticColor));
		return DefaultPreviewAccentForColorMode(g_Config.m_BcMusicPlayerColorMode);
	}

	ColorRGBA DesaturateColor(const ColorRGBA &Color, float Amount)
	{
		const float Gray = RelativeLuminance(Color);
		return ClampColor(MixColor(Color, ColorRGBA(Gray, Gray, Gray, 1.0f), std::clamp(Amount, 0.0f, 1.0f)));
	}

	ColorRGBA SetColorLuminance(ColorRGBA Color, float TargetLuma)
	{
		Color.a = 1.0f;
		TargetLuma = std::clamp(TargetLuma, 0.0f, 1.0f);
		const float CurrentLuma = RelativeLuminance(Color);
		if(absolute(CurrentLuma - TargetLuma) < 0.001f)
			return ClampColor(Color);

		if(TargetLuma > CurrentLuma)
		{
			const float Blend = std::clamp((TargetLuma - CurrentLuma) / std::max(1.0f - CurrentLuma, 0.001f), 0.0f, 1.0f);
			return ClampColor(MixColor(Color, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), Blend));
		}

		const float Blend = std::clamp((CurrentLuma - TargetLuma) / std::max(CurrentLuma, 0.001f), 0.0f, 1.0f);
		return ClampColor(MixColor(Color, ColorRGBA(0.0f, 0.0f, 0.0f, 1.0f), Blend));
	}

	SMusicPlayerPalette BuildPaletteFromAnalysis(const SArtworkColorAnalysis &Analysis)
	{
		if(!Analysis.m_Valid)
			return DefaultMusicPlayerPalette();

		SMusicPlayerPalette Palette;
		if(Analysis.m_Neutral)
		{
			const float Tone = std::clamp(mix(Analysis.m_Luminance, 0.16f, 0.52f), 0.11f, 0.27f);
			const ColorRGBA Base(Tone, Tone, Tone, 1.0f);
			Palette.m_Light = SetColorLuminance(Base, std::clamp(Tone + 0.10f, 0.18f, 0.34f));
			Palette.m_Mid = SetColorLuminance(Base, std::clamp(Tone * 0.82f, 0.10f, 0.20f));
			Palette.m_Dark = SetColorLuminance(Base, std::clamp(Tone * 0.46f, 0.05f, 0.10f));
			Palette.m_Glow = SetColorLuminance(Base, std::clamp(Tone + 0.03f, 0.16f, 0.28f));
			return Palette;
		}

		const float BaseDesaturation = 0.10f + (1.0f - Analysis.m_Saturation) * 0.18f;
		ColorRGBA Base = DesaturateColor(ClampColor(Analysis.m_Base), BaseDesaturation);
		const float LightLuma = std::clamp(0.26f + Analysis.m_Saturation * 0.12f, 0.20f, 0.38f);
		const float MidLuma = std::clamp(LightLuma * 0.56f, 0.10f, 0.21f);
		const float DarkLuma = std::clamp(MidLuma * 0.44f, 0.04f, 0.10f);
		Palette.m_Light = SetColorLuminance(Base, LightLuma);
		Palette.m_Mid = SetColorLuminance(Base, MidLuma);
		Palette.m_Dark = SetColorLuminance(Base, DarkLuma);
		Palette.m_Glow = SetColorLuminance(DesaturateColor(Base, 0.18f), std::clamp(LightLuma + 0.03f, 0.22f, 0.38f));
		return Palette;
	}

	SMusicPlayerPalette BuildPaletteFromAccent(ColorRGBA Accent)
	{
		SArtworkColorAnalysis Analysis;
		Analysis.m_Base = ClampColor(Accent);
		Analysis.m_Luminance = RelativeLuminance(Analysis.m_Base);
		Analysis.m_Saturation = ColorSaturation(Analysis.m_Base);
		Analysis.m_Valid = true;
		Analysis.m_Neutral = Analysis.m_Saturation < 0.11f;
		return BuildPaletteFromAnalysis(Analysis);
	}

	ColorRGBA DefaultPreviewAccentForColorMode(int ColorMode)
	{
		if(ColorMode == 1)
			return ColorRGBA(0.18f, 0.68f, 0.52f, 1.0f);
		return ColorRGBA(0.34f, 0.53f, 0.79f, 1.0f);
	}

	ColorRGBA SelectMusicPlayerAccent(const SArtworkColorAnalysis &Analysis)
	{
		if(IsStaticVisualizerColorMode())
			return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_BcMusicPlayerStaticColor));
		if(!Analysis.m_Valid)
			return DefaultPreviewAccentForColorMode(g_Config.m_BcMusicPlayerColorMode);
		return Analysis.m_Base;
	}

	SArtworkColorAnalysis AnalyzeArtworkBaseColor(const CImageInfo &Image)
	{
		struct SBin
		{
			float m_Weight = 0.0f;
			float m_R = 0.0f;
			float m_G = 0.0f;
			float m_B = 0.0f;
			float m_Luma = 0.0f;
			float m_Saturation = 0.0f;
		};

		if(Image.m_pData == nullptr || Image.m_Width == 0 || Image.m_Height == 0)
			return SArtworkColorAnalysis();

		constexpr int QUANT = 6;
		std::array<SBin, QUANT * QUANT * QUANT> aBins{};
		float TotalWeight = 0.0f;
		float AvgR = 0.0f;
		float AvgG = 0.0f;
		float AvgB = 0.0f;
		float AvgLuma = 0.0f;
		float AvgSaturation = 0.0f;

		const size_t SampleBudget = 4096;
		const size_t PixelCount = Image.m_Width * Image.m_Height;
		const size_t Step = std::max<size_t>(1, (size_t)std::sqrt((double)std::max<size_t>(1, PixelCount / SampleBudget)));

		for(size_t y = 0; y < Image.m_Height; y += Step)
		{
			for(size_t x = 0; x < Image.m_Width; x += Step)
			{
				ColorRGBA Pixel = Image.PixelColor(x, y);
				if(Pixel.a < 0.08f)
					continue;

				const float Value = std::max(Pixel.r, std::max(Pixel.g, Pixel.b));
				const float Saturation = ColorSaturation(Pixel);
				const float Luma = RelativeLuminance(Pixel);
				float Weight = Pixel.a;
				Weight *= 0.55f + 0.45f * std::clamp(Value, 0.0f, 0.95f);
				Weight *= 0.82f + 0.38f * Saturation;
				if(Value > 0.96f && Saturation < 0.08f)
					Weight *= 0.08f;
				if(Value < 0.05f && Saturation > 0.25f)
					Weight *= 0.45f;
				if(Saturation < 0.06f && Luma > 0.78f)
					Weight *= 0.14f;
				if(Weight <= 0.0f)
					continue;

				const int R = std::clamp(round_to_int(Pixel.r * (QUANT - 1)), 0, QUANT - 1);
				const int G = std::clamp(round_to_int(Pixel.g * (QUANT - 1)), 0, QUANT - 1);
				const int B = std::clamp(round_to_int(Pixel.b * (QUANT - 1)), 0, QUANT - 1);
				SBin &Bin = aBins[(R * QUANT + G) * QUANT + B];
				Bin.m_Weight += Weight;
				Bin.m_R += Pixel.r * Weight;
				Bin.m_G += Pixel.g * Weight;
				Bin.m_B += Pixel.b * Weight;
				Bin.m_Luma += Luma * Weight;
				Bin.m_Saturation += Saturation * Weight;

				TotalWeight += Weight;
				AvgR += Pixel.r * Weight;
				AvgG += Pixel.g * Weight;
				AvgB += Pixel.b * Weight;
				AvgLuma += Luma * Weight;
				AvgSaturation += Saturation * Weight;
			}
		}

		if(TotalWeight <= 0.0f)
			return SArtworkColorAnalysis();

		const SBin *pBestBin = nullptr;
		float BestScore = -1.0f;
		const SBin *pBestVividBin = nullptr;
		float BestVividScore = -1.0f;
		for(const SBin &Bin : aBins)
		{
			if(Bin.m_Weight <= 0.0f)
				continue;
			const float BinLuma = Bin.m_Luma / Bin.m_Weight;
			const float BinSaturation = Bin.m_Saturation / Bin.m_Weight;
			const float BinR = Bin.m_R / Bin.m_Weight;
			const float BinG = Bin.m_G / Bin.m_Weight;
			const float BinB = Bin.m_B / Bin.m_Weight;
			const float BinValue = std::max(BinR, std::max(BinG, BinB));
			float Score = Bin.m_Weight * (0.60f + BinSaturation * 1.05f + BinValue * 0.22f + (1.0f - absolute(BinLuma - 0.30f)) * 0.20f);
			if(BinValue < 0.10f)
				Score *= 0.22f;
			else if(BinValue < 0.16f)
				Score *= 0.55f;
			if(pBestBin == nullptr || Score > BestScore)
			{
				pBestBin = &Bin;
				BestScore = Score;
			}

			if(BinSaturation >= 0.16f && BinValue >= 0.14f)
			{
				float VividScore = Bin.m_Weight * (0.26f + BinSaturation * 1.85f + BinValue * 0.72f + (1.0f - absolute(BinLuma - 0.34f)) * 0.22f);
				if(BinValue < 0.18f)
					VividScore *= std::clamp((BinValue - 0.10f) / 0.08f, 0.35f, 1.0f);
				if(pBestVividBin == nullptr || VividScore > BestVividScore)
				{
					pBestVividBin = &Bin;
					BestVividScore = VividScore;
				}
			}
		}

		SArtworkColorAnalysis Analysis;
		Analysis.m_Base = ColorRGBA(
			AvgR / TotalWeight,
			AvgG / TotalWeight,
			AvgB / TotalWeight,
			1.0f);
		Analysis.m_Luminance = AvgLuma / TotalWeight;
		Analysis.m_Saturation = AvgSaturation / TotalWeight;
		Analysis.m_Valid = true;

		float SelectedScore = BestScore;
		if(pBestVividBin != nullptr && (BestVividScore > TotalWeight * 0.018f || BestVividScore > BestScore * 0.18f))
		{
			pBestBin = pBestVividBin;
			SelectedScore = BestVividScore;
		}

		if(pBestBin != nullptr && SelectedScore > TotalWeight * 0.08f)
		{
			Analysis.m_Base = ColorRGBA(
				pBestBin->m_R / pBestBin->m_Weight,
				pBestBin->m_G / pBestBin->m_Weight,
				pBestBin->m_B / pBestBin->m_Weight,
				1.0f);
			Analysis.m_Luminance = pBestBin->m_Luma / pBestBin->m_Weight;
			Analysis.m_Saturation = pBestBin->m_Saturation / pBestBin->m_Weight;
		}

		Analysis.m_Base = ClampColor(Analysis.m_Base);
		Analysis.m_Neutral = Analysis.m_Saturation < 0.11f;
		if(Analysis.m_Neutral)
		{
			const float Tone = std::clamp(Analysis.m_Luminance, 0.06f, 0.26f);
			Analysis.m_Base = ColorRGBA(Tone, Tone, Tone, 1.0f);
		}
		return Analysis;
	}

	CUIRect MakeMusicPlayerRect(float BaseX, float BaseY, float ExpandedW, float Width, float Height, float W, float H)
	{
		CUIRect Rect;
		Rect.w = W;
		Rect.h = H;
		Rect.x = std::clamp(BaseX + (ExpandedW - W) * 0.5f, 0.0f, std::max(0.0f, Width - W));
		Rect.y = std::clamp(BaseY, 0.0f, std::max(0.0f, Height - H));
		return Rect;
	}

	SMusicPlayerMetrics ComputeMusicPlayerMetrics(const HudLayout::SModuleLayout &Layout, float Width, float Height, float SizeT, float PositionTextSlotWidth, float DisplayedTextSlotWidth, float TextScale)
	{
		SMusicPlayerMetrics Metrics;
		Metrics.m_Scale = std::clamp(Layout.m_Scale / 100.0f, 0.25f, 3.0f);
		Metrics.m_WidthScale = Width / std::max(HudLayout::CANVAS_WIDTH, 0.001f);

		const float CompactTitleFont = 6.0f * Metrics.m_Scale * TextScale;
		const float CompactPadY = 1.5f * Metrics.m_Scale;
		Metrics.m_CompactH = std::max(9.0f * Metrics.m_Scale, CompactTitleFont + CompactPadY * 2.0f);

		auto ComputeCompactW = [&](float TextSlotWidth) {
			const float PadX = 2.35f * Metrics.m_Scale * Metrics.m_WidthScale;
			const float CoverGap = 1.35f * Metrics.m_Scale * Metrics.m_WidthScale;
			const float VisualGap = 1.25f * Metrics.m_Scale * Metrics.m_WidthScale;
			const float VisualW = MusicPlayerVisualizerWidth(true, Metrics.m_Scale, Metrics.m_WidthScale, 0.0f);
			const float ArtSize = std::max(0.0f, Metrics.m_CompactH - 1.7f * Metrics.m_Scale);
			const float DesiredWidth = PadX * 2.0f + TextSlotWidth + VisualGap + VisualW + ArtSize + CoverGap;
			return std::min(Width, std::max(18.0f * Metrics.m_Scale * Metrics.m_WidthScale, DesiredWidth));
		};
		Metrics.m_CompactW = ComputeCompactW(DisplayedTextSlotWidth);

		const float BottomExtraH = 14.5f * Metrics.m_Scale * TextScale;
		Metrics.m_ExpandedH = Metrics.m_CompactH + BottomExtraH;
		auto ComputeExpandedW = [&](float TextSlotWidth, float CompactW) {
			(void)TextSlotWidth;
			return CompactW;
		};
		Metrics.m_ExpandedW = ComputeExpandedW(DisplayedTextSlotWidth, Metrics.m_CompactW);
		const float AnchorCompactW = ComputeCompactW(PositionTextSlotWidth);
		const float AnchorExpandedW = ComputeExpandedW(PositionTextSlotWidth, AnchorCompactW);
		Metrics.m_CompactRect = MakeMusicPlayerRect(Layout.m_X, Layout.m_Y, AnchorExpandedW, Width, Height, Metrics.m_CompactW, Metrics.m_CompactH);
		Metrics.m_ExpandedRect = MakeMusicPlayerRect(Layout.m_X, Layout.m_Y, AnchorExpandedW, Width, Height, Metrics.m_ExpandedW, Metrics.m_ExpandedH);
		Metrics.m_ViewRect = MakeMusicPlayerRect(Layout.m_X, Layout.m_Y, AnchorExpandedW, Width, Height, mix(Metrics.m_CompactW, Metrics.m_ExpandedW, SizeT), mix(Metrics.m_CompactH, Metrics.m_ExpandedH, SizeT));
		Metrics.m_Rounding = std::min(5.0f * Metrics.m_Scale, Metrics.m_CompactH * 0.24f);
		return Metrics;
	}

	bool IsPointInsideRect(const CUIRect &Rect, vec2 Pos, float Margin = 0.0f)
	{
		return Pos.x >= Rect.x - Margin && Pos.x <= Rect.x + Rect.w + Margin &&
		       Pos.y >= Rect.y - Margin && Pos.y <= Rect.y + Rect.h + Margin;
	}

	bool RectsOverlap(const CUIRect &A, const CUIRect &B, float Padding = 0.0f)
	{
		return A.x - Padding < B.x + B.w &&
		       A.x + A.w + Padding > B.x &&
		       A.y - Padding < B.y + B.h &&
		       A.y + A.h + Padding > B.y;
	}

	void SnapRectXToPixelGrid(float PixelWidth, float &X, float &W)
	{
		if(PixelWidth <= 0.0f || W <= 0.0f)
			return;

		const float SnappedLeft = roundf(X / PixelWidth) * PixelWidth;
		float SnappedRight = roundf((X + W) / PixelWidth) * PixelWidth;
		if(SnappedRight <= SnappedLeft)
			SnappedRight = SnappedLeft + PixelWidth;
		X = SnappedLeft;
		W = SnappedRight - SnappedLeft;
	}

	float RoundedArtInset(float LocalX, float W, float Radius)
	{
		if(Radius <= 0.0f || W <= 0.0f)
			return 0.0f;

		if(LocalX < Radius)
		{
			const float DeltaX = Radius - LocalX;
			return Radius - sqrtf(std::max(0.0f, Radius * Radius - DeltaX * DeltaX));
		}
		if(LocalX > W - Radius)
		{
			const float DeltaX = LocalX - (W - Radius);
			return Radius - sqrtf(std::max(0.0f, Radius * Radius - DeltaX * DeltaX));
		}
		return 0.0f;
	}

	struct SArtCropProfile
	{
		float m_Left = 0.06f;
		float m_Right = 0.06f;
		float m_Top = 0.06f;
		float m_Bottom = 0.06f;
	};

	SArtCropProfile MusicArtCropProfile(std::string_view ServiceId)
	{
		SArtCropProfile Profile;
		if(BestClientVisualizer::MediaSourceContainsI(ServiceId, "spotify"))
		{
			Profile.m_Left = 0.10f;
			Profile.m_Right = 0.10f;
			Profile.m_Top = 0.08f;
			Profile.m_Bottom = 0.20f;
		}
		return Profile;
	}

	void DrawRoundedTexture(IGraphics *pGraphics, IGraphics::CTextureHandle Texture, const CUIRect &Rect, float Rounding, int TextureWidth, int TextureHeight, const SArtCropProfile &CropProfile)
	{
		if(pGraphics == nullptr || !Texture.IsValid() || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;

		const float Radius = std::min(std::min(Rounding, std::min(Rect.w, Rect.h) * 0.5f), 64.0f);
		constexpr int NumSlices = 32;
		float U0 = 0.0f;
		float U1 = 1.0f;
		float V0 = 0.0f;
		float V1 = 1.0f;
		if(TextureWidth > 0 && TextureHeight > 0)
		{
			if(TextureWidth > TextureHeight)
			{
				const float Visible = TextureHeight / (float)TextureWidth;
				const float Crop = (1.0f - Visible) * 0.5f;
				U0 = Crop;
				U1 = 1.0f - Crop;
			}
			else if(TextureHeight > TextureWidth)
			{
				const float Visible = TextureWidth / (float)TextureHeight;
				const float Crop = (1.0f - Visible) * 0.5f;
				V0 = Crop;
				V1 = 1.0f - Crop;
			}
		}
		const float OriginalU0 = U0;
		const float OriginalU1 = U1;
		const float OriginalV0 = V0;
		const float OriginalV1 = V1;
		U0 = mix(OriginalU0, OriginalU1, std::clamp(CropProfile.m_Left, 0.0f, 0.45f));
		U1 = mix(OriginalU1, OriginalU0, std::clamp(CropProfile.m_Right, 0.0f, 0.45f));
		V0 = mix(OriginalV0, OriginalV1, std::clamp(CropProfile.m_Top, 0.0f, 0.45f));
		V1 = mix(OriginalV1, OriginalV0, std::clamp(CropProfile.m_Bottom, 0.0f, 0.45f));

		pGraphics->TextureSet(Texture);
		pGraphics->QuadsBegin();
		pGraphics->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		for(int i = 0; i < NumSlices; ++i)
		{
			const float SliceT0 = i / (float)NumSlices;
			const float SliceT1 = (i + 1) / (float)NumSlices;
			const float SliceU0 = mix(U0, U1, SliceT0);
			const float SliceU1 = mix(U0, U1, SliceT1);
			const float LocalX0 = Rect.w * SliceT0;
			const float LocalX1 = Rect.w * SliceT1;
			const float Inset0 = RoundedArtInset(LocalX0, Rect.w, Radius);
			const float Inset1 = RoundedArtInset(LocalX1, Rect.w, Radius);
			const float RenderX0 = Rect.x + LocalX0;
			const float RenderX1 = Rect.x + LocalX1;

			const vec2 TopLeft(RenderX0, Rect.y + Inset0);
			const vec2 TopRight(RenderX1, Rect.y + Inset1);
			const vec2 BottomLeft(RenderX0, Rect.y + Rect.h - Inset0);
			const vec2 BottomRight(RenderX1, Rect.y + Rect.h - Inset1);

			const float RenderV0Top = std::clamp((TopLeft.y - Rect.y) / std::max(Rect.h, 0.001f), 0.0f, 1.0f);
			const float RenderV1Top = std::clamp((TopRight.y - Rect.y) / std::max(Rect.h, 0.001f), 0.0f, 1.0f);
			const float RenderV0Bottom = std::clamp((BottomLeft.y - Rect.y) / std::max(Rect.h, 0.001f), 0.0f, 1.0f);
			const float RenderV1Bottom = std::clamp((BottomRight.y - Rect.y) / std::max(Rect.h, 0.001f), 0.0f, 1.0f);
			const float SliceV0Top = mix(V0, V1, RenderV0Top);
			const float SliceV1Top = mix(V0, V1, RenderV1Top);
			const float SliceV0Bottom = mix(V0, V1, RenderV0Bottom);
			const float SliceV1Bottom = mix(V0, V1, RenderV1Bottom);

			pGraphics->QuadsSetSubsetFree(SliceU0, SliceV0Top, SliceU1, SliceV1Top, SliceU0, SliceV0Bottom, SliceU1, SliceV1Bottom);
			const IGraphics::CFreeformItem Item(TopLeft, TopRight, BottomLeft, BottomRight);
			pGraphics->QuadsDrawFreeform(&Item, 1);
		}
		pGraphics->QuadsEnd();
		pGraphics->TextureClear();
	}

	void DrawRoundedFallbackArt(IGraphics *pGraphics, IGraphics::CTextureHandle LogoTexture, const CUIRect &Rect, const SMusicPlayerPalette &Palette, float HoverT, float Scale, float Rounding)
	{
		if(pGraphics == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;

		if(LogoTexture.IsValid() && !LogoTexture.IsNullTexture())
		{
			const float LogoSize = std::min(Rect.w, Rect.h) * 0.96f;
			const CUIRect LogoRect = {
				Rect.x + (Rect.w - LogoSize) * 0.5f,
				Rect.y + (Rect.h - LogoSize) * 0.5f,
				LogoSize,
				LogoSize};

			pGraphics->TextureSet(LogoTexture);
			pGraphics->QuadsBegin();
			pGraphics->SetColor(1.0f, 1.0f, 1.0f, 0.96f + 0.04f * HoverT);
			pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
			const IGraphics::CQuadItem QuadItem(LogoRect.x, LogoRect.y, LogoRect.w, LogoRect.h);
			pGraphics->QuadsDrawTL(&QuadItem, 1);
			pGraphics->QuadsEnd();
			pGraphics->TextureClear();
		}
	}

} // namespace

class CMusicPlayerArtDecodeJob : public IJob
{
	IGraphics *m_pGraphics;
	std::vector<unsigned char> m_vData;
	char m_aContextName[512];
	SMediaDecodedFrames m_DecodedFrames;
	bool m_Success = false;

protected:
	void Run() override
	{
		if(State() == IJob::STATE_ABORTED || m_vData.empty())
			return;

		SMediaDecodeLimits Limits;
		Limits.m_MaxDimension = MUSIC_ART_MAX_DIMENSION;
		Limits.m_MaxFrames = MUSIC_ART_MAX_FRAMES;
		Limits.m_MaxTotalBytes = 12ull * 1024ull * 1024ull;
		Limits.m_MaxAnimationDurationMs = 10000;
		Limits.m_pJob = this;
		m_Success = MediaDecoder::DecodeStaticImageCpu(m_pGraphics, m_vData.data(), m_vData.size(), m_aContextName, m_DecodedFrames, Limits);
		if(!m_Success && State() != IJob::STATE_ABORTED)
			m_Success = MediaDecoder::DecodeAnimatedImageCpu(m_pGraphics, m_vData.data(), m_vData.size(), m_aContextName, m_DecodedFrames, Limits);

		if(State() == IJob::STATE_ABORTED)
		{
			m_Success = false;
			m_DecodedFrames.Free();
		}
	}

public:
	CMusicPlayerArtDecodeJob(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName) :
		m_pGraphics(pGraphics)
	{
		Abortable(true);
		if(pData != nullptr && DataSize > 0)
			m_vData.assign(pData, pData + DataSize);
		str_copy(m_aContextName, pContextName ? pContextName : "", sizeof(m_aContextName));
	}

	~CMusicPlayerArtDecodeJob() override = default;

	bool Success() const { return m_Success; }
	SMediaDecodedFrames &DecodedFrames() { return m_DecodedFrames; }
};

struct SVisualizerLevelInput
{
	bool m_Valid = false;
	EMusicPlaybackState m_PlaybackState = EMusicPlaybackState::STOPPED;
	bool m_HasVisualizer = false;
	BestClientVisualizer::SVisualizerFrame m_Visualizer;
	int64_t m_DurationMs = 0;
	int64_t m_PositionMs = 0;
	std::string m_ServiceId;
	std::string m_Title;
	std::string m_Artist;
	int m_RequestedBars = 2;
	float m_TimeSeconds = 0.0f;
};

static void AdvanceLiveLevels(std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> &aLevels, const BestClientVisualizer::SVisualizerFrame &Frame, int RequestedBars, float Delta)
{
	std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> aTarget{};
	BestClientVisualizer::BuildRenderBars(Frame, aTarget.data(), RequestedBars);

	std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> aShaped{};
	for(int i = 0; i < RequestedBars; ++i)
	{
		const float Prev = i > 0 ? aTarget[i - 1] : aTarget[i];
		const float Next = i + 1 < RequestedBars ? aTarget[i + 1] : aTarget[i];
		aShaped[i] = std::clamp(Prev * 0.02f + aTarget[i] * 0.96f + Next * 0.02f, 0.0f, 1.0f);
	}

	float LevelMin = 1.0f;
	float LevelMax = 0.0f;
	for(int i = 0; i < RequestedBars; ++i)
	{
		LevelMin = std::min(LevelMin, aShaped[i]);
		LevelMax = std::max(LevelMax, aShaped[i]);
	}
	const float LevelRange = LevelMax - LevelMin;
	if(LevelRange > 0.02f)
	{
		for(int i = 0; i < RequestedBars; ++i)
		{
			const float T = (aShaped[i] - LevelMin) / LevelRange;
			aShaped[i] = std::clamp(0.18f + T * 0.82f, 0.0f, 1.0f);
		}
	}

	const float BarsAttack = 1.0f - std::exp(-Delta * VISUALIZER_ATTACK_RATE);
	const float BarsRelease = 1.0f - std::exp(-Delta * VISUALIZER_RELEASE_RATE);
	for(int i = 0; i < MUSIC_PLAYER_MAX_VISUALIZER_BARS; ++i)
	{
		const float Target = i < RequestedBars ? aShaped[i] : 0.0f;
		const float Blend = Target > aLevels[i] ? BarsAttack : BarsRelease;
		aLevels[i] += (Target - aLevels[i]) * Blend;
	}
}

static void AdvanceVisualizerLevels(std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> &aLevels, const SVisualizerLevelInput &Input, float Delta)
{
	const int RequestedBars = std::clamp(Input.m_RequestedBars, 2, MUSIC_PLAYER_MAX_VISUALIZER_BARS);
	SNowPlayingSnapshot Snapshot;
	Snapshot.m_Valid = Input.m_Valid;
	Snapshot.m_PlaybackState = Input.m_PlaybackState;
	Snapshot.m_HasVisualizer = Input.m_HasVisualizer;
	Snapshot.m_Visualizer = Input.m_Visualizer;
	Snapshot.m_DurationMs = Input.m_DurationMs;
	Snapshot.m_PositionMs = Input.m_PositionMs;
	Snapshot.m_ServiceId = Input.m_ServiceId;
	Snapshot.m_Title = Input.m_Title;
	Snapshot.m_Artist = Input.m_Artist;

	const float Smoothing = 0.5f;
	const float FallbackReleaseSpeed = mix(18.0f, 7.5f, Smoothing);
	const bool UseRealtimeVisualizer =
		Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING &&
		Snapshot.m_HasVisualizer &&
		Snapshot.m_Visualizer.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::LIVE;
	if(UseRealtimeVisualizer)
	{
		AdvanceLiveLevels(aLevels, Snapshot.m_Visualizer, RequestedBars, Delta);
		return;
	}

	const bool BackendConnecting = Snapshot.m_HasVisualizer && Snapshot.m_Visualizer.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::CONNECTING;
	const bool BackendSilent = Snapshot.m_HasVisualizer && Snapshot.m_Visualizer.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::SILENT;
	if(BackendConnecting || BackendSilent)
	{
		for(float &Level : aLevels)
			Level = ApproachAnim(Level, 0.0f, Delta, BackendSilent ? FallbackReleaseSpeed * 0.42f : FallbackReleaseSpeed * 0.70f);
		return;
	}

	if(Snapshot.m_PlaybackState != EMusicPlaybackState::PLAYING)
	{
		for(int i = 0; i < MUSIC_PLAYER_MAX_VISUALIZER_BARS; ++i)
		{
			const float Drift = i < RequestedBars ? (0.18f + 0.06f * (0.5f + 0.5f * sinf(Input.m_TimeSeconds * (0.55f + 0.03f * i) * 2.0f * pi + 0.35f * i))) : 0.0f;
			aLevels[i] = ApproachAnim(aLevels[i], Drift, Delta, 4.0f);
		}
		return;
	}

	const float TrackProgress = Snapshot.m_DurationMs > 0 ? std::clamp(Input.m_PositionMs / (float)Snapshot.m_DurationMs, 0.0f, 1.0f) : 0.0f;
	for(int i = 0; i < RequestedBars; ++i)
	{
		const float Target = VisualizerBarTargetLevel(Snapshot, Input.m_TimeSeconds, TrackProgress, i, RequestedBars);
		const float Speed = Target > aLevels[i] ? 11.0f : 6.0f;
		aLevels[i] = ApproachAnim(aLevels[i], Target, Delta, Speed);
	}
	for(int i = RequestedBars; i < MUSIC_PLAYER_MAX_VISUALIZER_BARS; ++i)
		aLevels[i] = ApproachAnim(aLevels[i], 0.0f, Delta, 8.0f);

	std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> aSmoothed = aLevels;
	for(int i = 0; i < RequestedBars; ++i)
	{
		const float Prev = i > 0 ? aLevels[i - 1] : aLevels[i];
		const float Next = i + 1 < RequestedBars ? aLevels[i + 1] : aLevels[i];
		aSmoothed[i] = Prev * 0.24f + aLevels[i] * 0.52f + Next * 0.24f;
	}
	std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> aFinal = aSmoothed;
	for(int i = 0; i < RequestedBars; ++i)
	{
		const float Prev = i > 0 ? aSmoothed[i - 1] : aSmoothed[i];
		const float Next = i + 1 < RequestedBars ? aSmoothed[i + 1] : aSmoothed[i];
		aFinal[i] = Prev * 0.20f + aSmoothed[i] * 0.60f + Next * 0.20f;
	}
	for(int i = RequestedBars; i < MUSIC_PLAYER_MAX_VISUALIZER_BARS; ++i)
		aFinal[i] = aLevels[i];
	aLevels = aFinal;
}

class CVisualizerLevelThread
{
public:
	CVisualizerLevelThread()
	{
		m_aLevels.fill(0.18f);
		m_aPublished.fill(0.18f);
		m_PublishSeq.store(0, std::memory_order_relaxed);
		m_LastStep = std::chrono::steady_clock::now();
		m_Thread = std::thread([this]() { ThreadMain(); });
	}

	~CVisualizerLevelThread()
	{
		Stop();
	}

	void Stop()
	{
		m_Shutdown.store(true, std::memory_order_release);
		m_Cv.notify_all();
		if(m_Thread.joinable())
			m_Thread.join();
	}

	void Reset() REQUIRES_STD_MUTEX_UNLOCKED(m_Mutex)
	{
		if(m_Shutdown.load(std::memory_order_relaxed))
			return;
		{
			std::lock_guard<std::mutex> Lock(m_Mutex);
			m_Reset.store(true, std::memory_order_release);
		}
		m_Cv.notify_one();
	}

	void Submit(SVisualizerLevelInput Input) REQUIRES_STD_MUTEX_UNLOCKED(m_Mutex)
	{
		if(m_Shutdown.load(std::memory_order_relaxed))
			return;
		{
			std::lock_guard<std::mutex> Lock(m_Mutex);
			m_InputQueue.try_enqueue(std::move(Input));
		}
		m_Cv.notify_one();
	}

	std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> Levels() const
	{
		std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> Result{};
		uint32_t Seq1 = 0;
		uint32_t Seq2 = 0;
		do
		{
			Seq1 = m_PublishSeq.load(std::memory_order_acquire);
			int Spins = 0;
			while(Seq1 & 1)
			{
				if(++Spins > 32)
				{
					std::this_thread::yield();
					break;
				}
#if defined(_MSC_VER)
				_mm_pause();
#elif defined(__x86_64__) || defined(__i386__)
				__builtin_ia32_pause();
#else
				std::atomic_thread_fence(std::memory_order_relaxed);
#endif
				Seq1 = m_PublishSeq.load(std::memory_order_acquire);
			}
			Result = m_aPublished;
			std::atomic_thread_fence(std::memory_order_acquire);
			Seq2 = m_PublishSeq.load(std::memory_order_relaxed);
		} while(Seq1 != Seq2);
		return Result;
	}

private:
	void PublishLevels(const std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> &Levels)
	{
		m_PublishSeq.fetch_add(1, std::memory_order_acq_rel);
		m_aPublished = Levels;
		m_PublishSeq.fetch_add(1, std::memory_order_release);
	}

	void ThreadMain()
	{
		while(true)
		{
			SVisualizerLevelInput Input;
			bool HasInput = false;
			bool Reset = false;
			{
				std::unique_lock<std::mutex> Lock(m_Mutex);
				m_Cv.wait(Lock, [&]() {
					return m_Shutdown.load(std::memory_order_relaxed) ||
					       m_Reset.load(std::memory_order_relaxed) ||
					       m_InputQueue.size_approx() > 0;
				});
				if(m_Shutdown.load(std::memory_order_relaxed))
					break;
				Reset = m_Reset.exchange(false, std::memory_order_acq_rel);
			}

			SVisualizerLevelInput Dequeued;
			while(m_InputQueue.try_dequeue(Dequeued))
			{
				Input = std::move(Dequeued);
				HasInput = true;
			}

			const auto Now = std::chrono::steady_clock::now();
			float Delta = std::chrono::duration<float>(Now - m_LastStep).count();
			m_LastStep = Now;
			Delta = std::clamp(Delta, 0.0f, 0.1f);

			if(Reset)
			{
				m_aLevels.fill(0.18f);
				PublishLevels(m_aLevels);
			}
			else if(HasInput)
			{
				AdvanceVisualizerLevels(m_aLevels, Input, Delta);
				PublishLevels(m_aLevels);
			}
		}
	}

	std::thread m_Thread;
	mutable std::mutex m_Mutex;
	std::condition_variable m_Cv;
	std::atomic<bool> m_Shutdown{false};
	std::atomic<bool> m_Reset{false};
	moodycamel::ReaderWriterQueue<SVisualizerLevelInput> m_InputQueue{8};
	std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> m_aLevels{};

	mutable std::atomic<uint32_t> m_PublishSeq{0};
	std::array<float, MUSIC_PLAYER_MAX_VISUALIZER_BARS> m_aPublished{};
	std::chrono::steady_clock::time_point m_LastStep;
};

enum class EProviderCommand
{
	PREVIOUS,
	PLAY_PAUSE,
	NEXT,
};

class CNowPlayingProviderThread
{
public:
	CNowPlayingProviderThread()
	{
		m_Thread = std::thread([this]() { ThreadMain(); });
	}

	~CNowPlayingProviderThread()
	{
		Stop();
	}

	void Stop() REQUIRES_STD_MUTEX_UNLOCKED(m_Mutex)
	{
		{
			std::lock_guard<std::mutex> Lock(m_Mutex);
			if(m_Shutdown)
				return;
			m_Shutdown = true;
		}
		m_Cv.notify_all();
		if(m_Thread.joinable())
			m_Thread.join();
	}

	void SendCommand(EProviderCommand Cmd) REQUIRES_STD_MUTEX_UNLOCKED(m_Mutex)
	{
		{
			std::lock_guard<std::mutex> Lock(m_Mutex);
			if(m_Shutdown)
				return;
			m_vCommands.push_back(Cmd);
		}
		m_Cv.notify_all();
	}

	bool TryDequeueSnapshot(SNowPlayingSnapshot &Out) REQUIRES_STD_MUTEX_UNLOCKED(m_SnapshotMutex)
	{
		std::lock_guard<std::mutex> Lock(m_SnapshotMutex);
		if(!m_HasNewSnapshot)
			return false;
		Out = std::move(m_LatestSnapshot);
		m_HasNewSnapshot = false;
		return true;
	}

private:
	void ThreadMain() REQUIRES_STD_MUTEX_UNLOCKED(m_SnapshotMutex)
	{
		std::unique_ptr<IMusicPlaybackProvider> pProvider;
#if defined(CONF_PLATFORM_LINUX)
#if BC_MUSICPLAYER_HAS_DBUS
		pProvider = std::make_unique<CLinuxNowPlayingProvider>();
#else
		pProvider = std::make_unique<CNullNowPlayingProvider>();
#endif
#elif defined(CONF_FAMILY_WINDOWS) && BC_MUSICPLAYER_HAS_WINRT
		pProvider = std::make_unique<CWindowsNowPlayingProvider>();
#else
		pProvider = std::make_unique<CNullNowPlayingProvider>();
#endif

		while(true)
		{
			std::vector<EProviderCommand> vCommands;
			{
				std::unique_lock<std::mutex> Lock(m_Mutex);
				m_Cv.wait_for(Lock, std::chrono::milliseconds(125), [&]() {
					return m_Shutdown || !m_vCommands.empty();
				});
				if(m_Shutdown)
					break;
				vCommands = std::move(m_vCommands);
				m_vCommands.clear();
			}

			if(pProvider)
			{
				for(EProviderCommand Cmd : vCommands)
				{
					switch(Cmd)
					{
					case EProviderCommand::PREVIOUS: pProvider->Previous(); break;
					case EProviderCommand::PLAY_PAUSE: pProvider->PlayPause(); break;
					case EProviderCommand::NEXT: pProvider->Next(); break;
					}
				}

				SNowPlayingSnapshot Snapshot;
				pProvider->Poll(Snapshot);
				{
					std::lock_guard<std::mutex> Lock(m_SnapshotMutex);
					m_LatestSnapshot = std::move(Snapshot);
					m_HasNewSnapshot = true;
				}
			}
		}

		pProvider.reset();
	}

	std::thread m_Thread;
	std::mutex m_Mutex;
	std::condition_variable m_Cv;
	bool m_Shutdown = false;
	std::vector<EProviderCommand> m_vCommands;
	std::mutex m_SnapshotMutex;
	bool m_HasNewSnapshot = false;
	SNowPlayingSnapshot m_LatestSnapshot;
};

class CMusicPlayer::CImpl
{
public:
	static constexpr int VISUALIZER_BARS = MUSIC_PLAYER_MAX_VISUALIZER_BARS;

	std::unique_ptr<MusicModern::CPlayer> m_pModern, m_pPreview;
	IGraphics::CTextureHandle m_ModernIcons;
	bool m_ModernMode = false;
	int64_t m_FadeOutStart = 0;
	std::unique_ptr<CNowPlayingProviderThread> m_pProviderThread;
	std::unique_ptr<BestClientVisualizer::CRealtimeMusicVisualizer> m_pVisualizer;
	std::unique_ptr<CVisualizerLevelThread> m_pLevelThread;
	SNowPlayingSnapshot m_Snapshot;
	BestClientVisualizer::SVisualizerFrame m_VisualizerData;
	std::array<float, VISUALIZER_BARS> m_aSpectrum{};
	bool m_SpectrumLive = false;
	int64_t m_LastSnapshotTick = 0;
	int64_t m_LastPollTick = 0;
	int64_t m_LastVisualizerPollTick = 0;
	float m_ExpandAnim = 0.0f;
	float m_HoverAnim = 0.0f;
	float m_VisualPositionMs = 0.0f;
	std::string m_VisualTrackKey;
	std::string m_PlaybackTrackKey;
	int64_t m_PlaybackAnchorPositionMs = 0;
	int64_t m_PlaybackAnchorTick = 0;
	int64_t m_LastRawSnapshotPositionMs = -1;
	EMusicPlaybackState m_PlaybackAnchorState = EMusicPlaybackState::STOPPED;
	std::string m_LastArtKey;
	std::string m_LastArtUrl;
	std::string m_LoadedArtTrackKey;
	std::string m_ArtworkLookupKey;
	std::string m_ArtworkRetryKey;
	int64_t m_ArtworkRetryTick = 0;
	std::string m_ArtworkUrlKey;
	std::string m_ArtworkUrl;
	std::shared_ptr<IHttpRequest> m_pArtworkLookupRequest;
	std::shared_ptr<IHttpRequest> m_pArtRequest;
	std::shared_ptr<CMusicPlayerArtDecodeJob> m_pArtDecodeJob;
	std::optional<SMediaDecodedFrames> m_OptArtDecodedFrames;
	int m_ArtUploadIndex = 0;
	std::vector<SMediaFrame> m_vArtFrames;
	bool m_ArtAnimated = false;
	int m_ArtWidth = 0;
	int m_ArtHeight = 0;
	int64_t m_ArtAnimationStart = 0;
	float m_CompactTextSlotWidthAnim = 0.0f;
	float m_LyricsTimerWidthAnim = 0.0f;
	float m_LyricsTimerHeightAnim = 0.0f;
	CMusicPlayer::SHudReservation m_HudReservation;
	SMusicPlayerPalette m_Palette = DefaultMusicPlayerPalette();
	ColorRGBA m_Accent = DefaultMusicPlayerAccent();
	SArtworkColorAnalysis m_LastArtAnalysis;
	ColorRGBA m_CoverTint = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	std::array<ColorRGBA, COVER_BAR_TINT_CELLS> m_aCoverBarTint{};
	std::array<ColorRGBA, COVER_BAR_TINT_CELLS> m_aVisualizerBarColors{};
	int m_CoverTintBarCount = 0;
	bool m_HasCoverTint = false;
	bool m_HasCoverBarTint = false;
	bool m_VisualizerBarColorsInitialized = false;
	int m_LastAppliedColorMode = -1;
	unsigned m_LastAppliedStaticColor = 0;
	bool m_DebugLastProviderValid = false;
	std::string m_DebugLastProviderTrackKey;
	EMusicPlaybackState m_DebugLastProviderPlaybackState = EMusicPlaybackState::STOPPED;
	BestClientVisualizer::EVisualizerBackendStatus m_DebugLastVisualizerBackendStatus = BestClientVisualizer::EVisualizerBackendStatus::FALLBACK;
	bool m_DebugLastVisualizerSignal = false;
	int64_t m_DebugNextVisualizerVerboseTick = 0;
	std::string m_DebugLastRenderPath;
	int64_t m_DebugNextRenderVerboseTick = 0;
	CMusicPlayerLyrics m_Lyrics;
	IGraphics::CTextureHandle m_LogoTexture;
	bool m_LogoLoadAttempted = false;
	float m_LastResolvedHudWidth = 0.0f;
	float m_LastResolvedHudHeight = 0.0f;
	int m_LastResolvedLayoutScale = -1;
	int m_LastResolvedTextScale = -1;
	int m_LastResolvedWindowWidth = -1;

	CImpl()
	{
		m_aCoverBarTint.fill(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
		m_aVisualizerBarColors.fill(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
		m_VisualizerData.m_IsPassiveFallback = true;
		m_VisualizerData.m_BackendStatus = BestClientVisualizer::EVisualizerBackendStatus::FALLBACK;
	}

	void ReleaseModern(IGraphics *pGraphics)
	{
		m_FadeOutStart = 0;
		if(m_pModern)
			m_pModern->Release(pGraphics);
		m_pModern.reset();
	}

	void EnsureBackgroundServices()
	{
		if(!m_pProviderThread)
			m_pProviderThread = std::make_unique<CNowPlayingProviderThread>();
		if(m_ModernMode)
		{
			m_pLevelThread.reset();
			if(g_Config.m_BcMusicPlayerModernShape != MusicModern::SPECTRUM || !g_Config.m_BcMusicPlayerModernMeter)
			{
				if(m_pVisualizer)
				{
					m_pVisualizer.reset();
					m_LastVisualizerPollTick = 0;
					ResetSpectrum();
				}
				return;
			}
		}
		if(!m_pVisualizer)
			m_pVisualizer = std::make_unique<BestClientVisualizer::CRealtimeMusicVisualizer>();
		if(!m_ModernMode && !m_pLevelThread)
			m_pLevelThread = std::make_unique<CVisualizerLevelThread>();
	}

	void ResetSpectrum()
	{
		m_aSpectrum.fill(0);
		m_SpectrumLive = false;
	}

	void UpdateSpectrum(float Delta)
	{
		static_assert(MusicModern::SPECTRUM_BARS <= VISUALIZER_BARS);
		const bool Live = m_Snapshot.m_Valid && m_Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING &&
				  m_VisualizerData.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::LIVE &&
				  m_VisualizerData.m_HasRealtimeSignal && !m_VisualizerData.m_IsPassiveFallback;
		if(Live)
		{
			if(!m_SpectrumLive || g_Config.m_BcMusicPlayerModernMeterMotion)
				AdvanceLiveLevels(m_aSpectrum, m_VisualizerData, MusicModern::SPECTRUM_BARS, Delta);
		}
		else
		{
			for(float &Level : m_aSpectrum)
			{
				Level = ApproachAnim(Level, 0.0f, Delta, 7.0f);
				if(Level < .001f)
					Level = 0;
			}
		}
		m_SpectrumLive = Live;
	}

	void StopBackgroundServices()
	{
		if(m_pLevelThread)
		{
			m_pLevelThread->Stop();
			m_pLevelThread.reset();
		}
		if(m_pProviderThread)
		{
			m_pProviderThread->Stop();
			m_pProviderThread.reset();
		}
		m_pVisualizer.reset();
		m_VisualizerData = BestClientVisualizer::SVisualizerFrame();
		m_VisualizerData.m_IsPassiveFallback = true;
		m_VisualizerData.m_BackendStatus = BestClientVisualizer::EVisualizerBackendStatus::FALLBACK;
		m_LastPollTick = 0;
		m_LastVisualizerPollTick = 0;
	}

	void ResetHudState(bool ClearLyrics = true)
	{
		ResetSpectrum();
		m_ExpandAnim = 0.0f;
		m_HoverAnim = 0.0f;
		m_VisualPositionMs = 0.0f;
		m_VisualTrackKey.clear();
		if(m_pLevelThread)
			m_pLevelThread->Reset();
		m_CompactTextSlotWidthAnim = 0.0f;
		m_LyricsTimerWidthAnim = 0.0f;
		m_LyricsTimerHeightAnim = 0.0f;
		m_HudReservation = CMusicPlayer::SHudReservation();
		m_DebugLastRenderPath.clear();
		m_DebugNextRenderVerboseTick = 0;
		if(ClearLyrics)
			m_Lyrics.ClearActiveTrack();
	}

	void ResetPlaybackAnchor()
	{
		m_PlaybackTrackKey.clear();
		m_PlaybackAnchorPositionMs = 0;
		m_PlaybackAnchorTick = 0;
		m_LastRawSnapshotPositionMs = -1;
		m_PlaybackAnchorState = EMusicPlaybackState::STOPPED;
		m_VisualTrackKey.clear();
		m_VisualPositionMs = 0.0f;
	}

	void DebugLogProviderSnapshot(const SNowPlayingSnapshot &Snapshot)
	{
		if(!MusicPlayerDebugEnabled(1))
			return;

		const std::string TrackKey = Snapshot.m_Valid ? BuildSnapshotTrackKey(Snapshot) : std::string();
		const bool Changed =
			Snapshot.m_Valid != m_DebugLastProviderValid ||
			(Snapshot.m_Valid && (TrackKey != m_DebugLastProviderTrackKey || Snapshot.m_PlaybackState != m_DebugLastProviderPlaybackState));
		if(Changed)
		{
			if(Snapshot.m_Valid)
			{
				MusicPlayerDebugLog(1, "provider", "snapshot valid: service='%s' title='%s' artist='%s' state=%s visualizer=%d",
					Snapshot.m_ServiceId.c_str(), Snapshot.m_Title.c_str(), Snapshot.m_Artist.c_str(),
					MusicPlaybackStateName(Snapshot.m_PlaybackState), Snapshot.m_HasVisualizer ? 1 : 0);
			}
			else
			{
				MusicPlayerDebugLog(1, "provider", "snapshot invalid");
			}
		}
		m_DebugLastProviderValid = Snapshot.m_Valid;
		m_DebugLastProviderTrackKey = TrackKey;
		m_DebugLastProviderPlaybackState = Snapshot.m_PlaybackState;
	}

	void DebugLogProviderPollFailure(bool UsedGrace) const
	{
		MusicPlayerDebugLog(1, "provider", "poll failed: stale_snapshot_grace=%d snapshot_valid=%d",
			UsedGrace ? 1 : 0, m_Snapshot.m_Valid ? 1 : 0);
	}

	void DebugLogVisualizerState(const char *pSource)
	{
		if(!MusicPlayerDebugEnabled(1))
			return;

		const bool StateChanged =
			m_VisualizerData.m_BackendStatus != m_DebugLastVisualizerBackendStatus ||
			m_VisualizerData.m_HasRealtimeSignal != m_DebugLastVisualizerSignal;
		if(StateChanged)
		{
			MusicPlayerDebugLog(1, "visualizer", "%s: backend=%s signal=%d passive=%d peak=%.4f rms=%.4f bins=%s",
				pSource,
				BestClientVisualizer::VisualizerBackendStatusName(m_VisualizerData.m_BackendStatus),
				m_VisualizerData.m_HasRealtimeSignal ? 1 : 0,
				m_VisualizerData.m_IsPassiveFallback ? 1 : 0,
				m_VisualizerData.m_Peak,
				m_VisualizerData.m_Rms,
				MusicVisualizerBinsSummary(m_VisualizerData).c_str());
		}
		if(MusicPlayerDebugEnabled(2) && time_get() >= m_DebugNextVisualizerVerboseTick)
		{
			m_DebugNextVisualizerVerboseTick = time_get() + time_freq();
			MusicPlayerDebugLog(2, "visualizer", "%s periodic: backend=%s signal=%d peak=%.4f rms=%.4f bins=%s",
				pSource,
				BestClientVisualizer::VisualizerBackendStatusName(m_VisualizerData.m_BackendStatus),
				m_VisualizerData.m_HasRealtimeSignal ? 1 : 0,
				m_VisualizerData.m_Peak,
				m_VisualizerData.m_Rms,
				MusicVisualizerBinsSummary(m_VisualizerData).c_str());
		}

		m_DebugLastVisualizerBackendStatus = m_VisualizerData.m_BackendStatus;
		m_DebugLastVisualizerSignal = m_VisualizerData.m_HasRealtimeSignal;
	}

	void DebugLogRenderDecision(const char *pPath, const SNowPlayingSnapshot &Snapshot)
	{
		if(!MusicPlayerDebugEnabled(1))
			return;

		const bool Changed = m_DebugLastRenderPath != pPath;
		if(Changed)
		{
			MusicPlayerDebugLog(1, "render", "path=%s playback=%s has_music=%d backend=%s signal=%d",
				pPath,
				MusicPlaybackStateName(Snapshot.m_PlaybackState),
				Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING ? 1 : 0,
				BestClientVisualizer::VisualizerBackendStatusName(Snapshot.m_Visualizer.m_BackendStatus),
				Snapshot.m_Visualizer.m_HasRealtimeSignal ? 1 : 0);
			m_DebugLastRenderPath = pPath;
		}
		if(MusicPlayerDebugEnabled(2) && time_get() >= m_DebugNextRenderVerboseTick)
		{
			m_DebugNextRenderVerboseTick = time_get() + time_freq();
			MusicPlayerDebugLog(2, "render", "path=%s playback=%s peak=%.4f rms=%.4f",
				pPath,
				MusicPlaybackStateName(Snapshot.m_PlaybackState),
				Snapshot.m_Visualizer.m_Peak,
				Snapshot.m_Visualizer.m_Rms);
		}
	}

	void ClearCoverVisualizerTints()
	{
		m_CoverTint = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		m_aCoverBarTint.fill(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
		m_aVisualizerBarColors.fill(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
		m_CoverTintBarCount = 0;
		m_HasCoverTint = false;
		m_HasCoverBarTint = false;
		m_VisualizerBarColorsInitialized = false;
	}

	void ApplyCoverVisualizerTints(const CImageInfo &Image)
	{
		const SCoverTintResult Result = ExtractCoverTints(Image, MUSIC_PLAYER_MAX_VISUALIZER_BARS);
		m_CoverTint = Result.m_CoverTint;
		m_aCoverBarTint = Result.m_aBarTint;
		m_CoverTintBarCount = Result.m_BarCount;
		m_HasCoverTint = Result.m_HasCoverTint;
		m_HasCoverBarTint = Result.m_HasBarTint;
		m_VisualizerBarColorsInitialized = false;
	}

	const std::array<ColorRGBA, COVER_BAR_TINT_CELLS> &UpdateVisualizerBarColors(int BarCount, float FrameTime, bool UseCoverColor)
	{
		BarCount = std::clamp(BarCount, 1, VISUALIZER_BARS);
		std::array<ColorRGBA, COVER_BAR_TINT_CELLS> aTargetColors{};
		BuildVisualizerBarColors(
			UseCoverColor,
			m_HasCoverBarTint,
			m_HasCoverTint,
			BarCount,
			std::max(1, m_CoverTintBarCount),
			m_aCoverBarTint,
			m_CoverTint,
			aTargetColors);

		if(!m_VisualizerBarColorsInitialized)
		{
			m_aVisualizerBarColors = aTargetColors;
			m_VisualizerBarColorsInitialized = true;
			return m_aVisualizerBarColors;
		}

		const float Blend = 1.0f - std::exp(-FrameTime * 4.0f);
		for(size_t i = 0; i < m_aVisualizerBarColors.size(); ++i)
			m_aVisualizerBarColors[i] = MixColor(m_aVisualizerBarColors[i], aTargetColors[i], Blend);
		return m_aVisualizerBarColors;
	}

	void EnsureLogoTexture(IGraphics *pGraphics)
	{
		if(m_LogoLoadAttempted || pGraphics == nullptr)
			return;
		m_LogoLoadAttempted = true;
		m_LogoTexture = pGraphics->LoadTexture("BestClient/bc_icon.png", IStorage::TYPE_ALL);
	}

	void ResetLogoTexture(IGraphics *pGraphics)
	{
		if(pGraphics != nullptr && m_LogoTexture.IsValid())
			pGraphics->UnloadTexture(&m_LogoTexture);
		m_LogoTexture = IGraphics::CTextureHandle();
		m_LogoLoadAttempted = false;
	}

	void ResetArtwork(IGraphics *pGraphics)
	{
		if(m_pArtRequest)
		{
			m_pArtRequest->Abort();
			m_pArtRequest.reset();
		}
		if(m_pArtDecodeJob)
		{
			m_pArtDecodeJob->Abort();
			m_pArtDecodeJob = nullptr;
		}
		if(m_pArtworkLookupRequest)
		{
			m_pArtworkLookupRequest->Abort();
			m_pArtworkLookupRequest.reset();
		}
		m_ArtworkLookupKey.clear();
		m_ArtworkRetryKey.clear();
		m_ArtworkRetryTick = 0;
		m_ArtworkUrlKey.clear();
		m_ArtworkUrl.clear();
		m_OptArtDecodedFrames.reset();
		m_ArtUploadIndex = 0;
		m_LastArtKey.clear();
		m_LastArtUrl.clear();
		m_LoadedArtTrackKey.clear();
		MediaDecoder::UnloadFrames(pGraphics, m_vArtFrames);
		m_ArtAnimated = false;
		m_ArtWidth = 0;
		m_ArtHeight = 0;
		m_ArtAnimationStart = 0;
		m_LastArtAnalysis = SArtworkColorAnalysis();
		ClearCoverVisualizerTints();
		m_Palette = DefaultMusicPlayerPalette();
		m_Accent = DefaultMusicPlayerAccent();
	}

	void RefreshPaletteForConfig()
	{
		if(m_LastArtAnalysis.m_Valid)
		{
			m_Accent = SelectMusicPlayerAccent(m_LastArtAnalysis);
			m_Palette = BuildPaletteFromAccent(m_Accent);
		}
		else
		{
			m_Accent = DefaultMusicPlayerAccent();
			m_Palette = DefaultMusicPlayerPalette();
		}
	}

	void Reset(IGraphics *pGraphics)
	{
		ReleaseModern(pGraphics);
		if(m_pPreview)
			m_pPreview->Release(pGraphics);
		m_pPreview.reset();
		if(m_ModernIcons.IsValid())
			pGraphics->UnloadTexture(&m_ModernIcons);
		m_Snapshot = SNowPlayingSnapshot();
		m_VisualizerData = BestClientVisualizer::SVisualizerFrame();
		m_LastSnapshotTick = 0;
		m_LastPollTick = 0;
		m_LastVisualizerPollTick = 0;
		ResetHudState();
		ResetPlaybackAnchor();
		ResetArtwork(pGraphics);
		m_Lyrics.Reset();
	}

	void Shutdown(IGraphics *pGraphics)
	{
		StopBackgroundServices();
		Reset(pGraphics);
		ResetLogoTexture(pGraphics);
	}

	void StartArtDecode(CMusicPlayer *pOwner, const unsigned char *pData, size_t DataSize, const char *pContextName)
	{
		if(pOwner == nullptr || pData == nullptr || DataSize == 0 || DataSize > MUSIC_ART_MAX_BYTES)
			return;

		if(m_pArtDecodeJob)
		{
			m_pArtDecodeJob->Abort();
			m_pArtDecodeJob = nullptr;
		}
		m_OptArtDecodedFrames.reset();
		m_ArtUploadIndex = 0;

		m_pArtDecodeJob = std::make_shared<CMusicPlayerArtDecodeJob>(pOwner->Graphics(), pData, DataSize, pContextName);
		pOwner->Engine()->AddJob(m_pArtDecodeJob);
	}

	void UpdateArtDecodeAndUpload(CMusicPlayer *pOwner)
	{
		if(pOwner == nullptr)
			return;

		if(m_pArtDecodeJob && m_pArtDecodeJob->Done())
		{
			if(m_pArtDecodeJob->State() == IJob::STATE_DONE && m_pArtDecodeJob->Success() && !m_pArtDecodeJob->DecodedFrames().Empty())
			{
				const int Width = m_pArtDecodeJob->DecodedFrames().m_Width;
				const int Height = m_pArtDecodeJob->DecodedFrames().m_Height;
				m_OptArtDecodedFrames.emplace(std::move(m_pArtDecodeJob->DecodedFrames()));
				m_ArtUploadIndex = 0;
				m_ArtWidth = Width;
				m_ArtHeight = Height;
				m_ArtAnimated = false;
				m_ArtAnimationStart = 0;

				if(!m_OptArtDecodedFrames->m_vFrames.empty())
				{
					const CImageInfo &ArtImage = m_OptArtDecodedFrames->m_vFrames.front().m_Image;
					const SArtworkColorAnalysis Analysis = AnalyzeArtworkBaseColor(ArtImage);
					m_LastArtAnalysis = Analysis;
					m_Accent = SelectMusicPlayerAccent(Analysis);
					m_Palette = BuildPaletteFromAccent(m_Accent);
					ApplyCoverVisualizerTints(ArtImage);
				}
				else
				{
					m_LastArtAnalysis = SArtworkColorAnalysis();
					ClearCoverVisualizerTints();
					m_Palette = DefaultMusicPlayerPalette();
					m_Accent = DefaultMusicPlayerAccent();
				}
			}
			else
			{
				m_OptArtDecodedFrames.reset();
				m_ArtUploadIndex = 0;
				m_ArtWidth = 0;
				m_ArtHeight = 0;
				m_ArtAnimated = false;
				m_ArtAnimationStart = 0;
				m_LastArtAnalysis = SArtworkColorAnalysis();
				ClearCoverVisualizerTints();
				m_Palette = DefaultMusicPlayerPalette();
				m_Accent = DefaultMusicPlayerAccent();
				MediaDecoder::UnloadFrames(pOwner->Graphics(), m_vArtFrames);
			}
			m_pArtDecodeJob = nullptr;
		}

		if(!m_OptArtDecodedFrames.has_value())
			return;

		SMediaDecodedFrames &DecodedFrames = *m_OptArtDecodedFrames;
		if(DecodedFrames.m_vFrames.empty())
		{
			m_OptArtDecodedFrames.reset();
			m_ArtUploadIndex = 0;
			return;
		}

		const int64_t UploadStart = time_get();
		int UploadedThisFrame = 0;
		while(m_ArtUploadIndex < (int)DecodedFrames.m_vFrames.size())
		{
			if(UploadedThisFrame >= MUSIC_ART_MAX_TEXTURE_UPLOADS_PER_FRAME)
				break;

			const int64_t ElapsedUs = ((time_get() - UploadStart) * 1000000) / time_freq();
			if(ElapsedUs >= MUSIC_ART_TEXTURE_UPLOAD_BUDGET_US)
				break;

			SMediaRawFrame &RawFrame = DecodedFrames.m_vFrames[m_ArtUploadIndex];
			SMediaFrame Frame;
			Frame.m_DurationMs = RawFrame.m_DurationMs;
			Frame.m_Texture = pOwner->Graphics()->LoadTextureRawMove(RawFrame.m_Image, 0, "music_player_art");
			if(!Frame.m_Texture.IsValid())
			{
				m_OptArtDecodedFrames.reset();
				m_ArtUploadIndex = 0;
				MediaDecoder::UnloadFrames(pOwner->Graphics(), m_vArtFrames);
				m_ArtAnimated = false;
				m_ArtAnimationStart = 0;
				m_ArtWidth = 0;
				m_ArtHeight = 0;
				m_LastArtAnalysis = SArtworkColorAnalysis();
				ClearCoverVisualizerTints();
				m_Palette = DefaultMusicPlayerPalette();
				m_Accent = DefaultMusicPlayerAccent();
				return;
			}
			m_vArtFrames.push_back(Frame);
			m_ArtUploadIndex++;
			UploadedThisFrame++;
		}

		const bool Finished = m_ArtUploadIndex >= (int)DecodedFrames.m_vFrames.size();
		if(!Finished)
			return;

		m_OptArtDecodedFrames.reset();
		m_ArtUploadIndex = 0;
		m_ArtAnimated = m_vArtFrames.size() > 1;
		m_ArtAnimationStart = m_ArtAnimated ? time_get() : 0;
		m_LoadedArtTrackKey = BuildSnapshotTrackKey(m_Snapshot);
	}

	static bool ArtIsLoadable(const SMusicArt &Art)
	{
		if(Art.m_Type == SMusicArt::EType::BYTES)
			return !Art.m_vBytes.empty();
		if(Art.m_Type == SMusicArt::EType::URL)
			return !Art.m_Url.empty();
		return false;
	}

	void ProcessArtworkLookup()
	{
		if(!m_pArtworkLookupRequest || !m_pArtworkLookupRequest->Done())
			return;

		std::shared_ptr<IHttpRequest> pRequest = std::move(m_pArtworkLookupRequest);
		const std::string LookupKey = m_ArtworkLookupKey;
		m_ArtworkLookupKey.clear();

		const int StatusCode = pRequest->State() == EHttpState::DONE ? pRequest->StatusCode() : 0;
		if(StatusCode < 200 || StatusCode >= 300)
		{
			m_ArtworkRetryKey = LookupKey;
			m_ArtworkRetryTick = time_get() + time_freq() * MUSIC_ARTWORK_RETRY_DELAY_SECONDS;
			return;
		}

		m_ArtworkRetryKey.clear();
		m_ArtworkRetryTick = 0;

		std::string Url;
		json_value *pRoot = BestClient::ParseHttpJsonBody(*pRequest, 8 * 1024 * 1024);
		if(pRoot != nullptr)
		{
			const json_value *pResults = json_object_get(pRoot, "results");
			const json_value *pFirst = json_array_get(pResults, 0);
			const json_value *pArtwork = json_object_get(pFirst, "artworkUrl100");
			if(pArtwork->type == json_string)
				Url = json_string_get(pArtwork);
			json_value_free(pRoot);
		}

		const size_t SizeMark = Url.find("100x100bb");
		if(SizeMark != std::string::npos)
			Url.replace(SizeMark, 9, "600x600bb");

		if(!LookupKey.empty())
		{
			m_ArtworkUrlKey = LookupKey;
			m_ArtworkUrl = std::move(Url);
		}
	}

	void RequestArtworkLookup(CMusicPlayer *pOwner)
	{
		if(m_pArtworkLookupRequest)
		{
			if(m_ArtworkLookupKey == m_Snapshot.m_Art.m_Key)
				return;
			m_pArtworkLookupRequest->Abort();
			m_pArtworkLookupRequest.reset();
			m_ArtworkLookupKey.clear();
		}

		if(!m_Snapshot.m_Valid ||
			m_Snapshot.m_Art.m_Type != SMusicArt::EType::NONE ||
			m_Snapshot.m_Art.m_Key.empty() ||
			m_Snapshot.m_Title.empty() ||
			m_Snapshot.m_Artist.empty() ||
			m_ArtworkUrlKey == m_Snapshot.m_Art.m_Key)
			return;

		if(m_ArtworkRetryKey == m_Snapshot.m_Art.m_Key && time_get() < m_ArtworkRetryTick)
			return;

		char aEscapedTitle[512];
		char aEscapedArtist[512];
		EscapeUrl(aEscapedTitle, m_Snapshot.m_Title.c_str());
		EscapeUrl(aEscapedArtist, m_Snapshot.m_Artist.c_str());

		char aUrl[2048];
		str_format(aUrl, sizeof(aUrl), "https://itunes.apple.com/search?term=%s+%s&entity=song&limit=1", aEscapedArtist, aEscapedTitle);

		m_pArtworkLookupRequest = HttpGet(aUrl);
		m_pArtworkLookupRequest->MaxResponseSize(1024 * 1024);
		m_pArtworkLookupRequest->Timeout(CTimeout{3000, 6000, 500, 2});
		m_pArtworkLookupRequest->LogProgress(HTTPLOG::SENSITIVE);
		m_pArtworkLookupRequest->FailOnErrorStatus(false);
		m_ArtworkLookupKey = m_Snapshot.m_Art.m_Key;
		pOwner->Http()->Run(m_pArtworkLookupRequest);
	}

	void ClearLoadedArtwork(CMusicPlayer *pOwner)
	{
		if(m_pArtRequest)
		{
			m_pArtRequest->Abort();
			m_pArtRequest.reset();
		}
		if(m_pArtDecodeJob)
		{
			m_pArtDecodeJob->Abort();
			m_pArtDecodeJob = nullptr;
		}
		m_OptArtDecodedFrames.reset();
		m_ArtUploadIndex = 0;
		MediaDecoder::UnloadFrames(pOwner->Graphics(), m_vArtFrames);
		m_ArtAnimated = false;
		m_ArtWidth = 0;
		m_ArtHeight = 0;
		m_ArtAnimationStart = 0;
		m_LoadedArtTrackKey.clear();
		m_LastArtAnalysis = SArtworkColorAnalysis();
		ClearCoverVisualizerTints();
		m_Palette = DefaultMusicPlayerPalette();
		m_Accent = DefaultMusicPlayerAccent();
	}

	void BeginArtLoad(CMusicPlayer *pOwner)
	{
		if(m_Snapshot.m_Art.m_Type == SMusicArt::EType::NONE &&
			m_Snapshot.m_Art.m_Key == m_ArtworkUrlKey && !m_ArtworkUrl.empty())
		{
			m_Snapshot.m_Art.m_Type = SMusicArt::EType::URL;
			m_Snapshot.m_Art.m_Url = m_ArtworkUrl;
		}

		if(m_Snapshot.m_Art.m_Key == m_LastArtKey && m_Snapshot.m_Art.m_Url == m_LastArtUrl &&
			(!m_ModernMode || m_LoadedArtTrackKey.empty() || m_LoadedArtTrackKey == m_PlaybackTrackKey))
			return;

		if(!ArtIsLoadable(m_Snapshot.m_Art))
		{
			if(!m_vArtFrames.empty() && m_LoadedArtTrackKey == BuildSnapshotTrackKey(m_Snapshot))
				return;
			ClearLoadedArtwork(pOwner);
			m_LastArtKey = m_Snapshot.m_Art.m_Key;
			m_LastArtUrl.clear();
			return;
		}

		ClearLoadedArtwork(pOwner);
		m_LastArtKey = m_Snapshot.m_Art.m_Key;
		m_LastArtUrl = m_Snapshot.m_Art.m_Url;

		if(m_Snapshot.m_Art.m_Type == SMusicArt::EType::BYTES)
		{
			StartArtDecode(pOwner, m_Snapshot.m_Art.m_vBytes.data(), m_Snapshot.m_Art.m_vBytes.size(), "music_player_art_bytes");
			return;
		}

		if(IsUrlScheme(m_Snapshot.m_Art.m_Url, "file://"))
		{
			std::vector<uint8_t> vData;
			const std::string Path = FileUrlToPath(m_Snapshot.m_Art.m_Url);
			if(MediaDecoder::ReadImageFile(*pOwner->Storage(), Path.c_str(), IStorage::TYPE_ABSOLUTE, MUSIC_ART_MAX_BYTES, vData))
				StartArtDecode(pOwner, vData.data(), vData.size(), Path.c_str());
			return;
		}

		if(!IsUrlScheme(m_Snapshot.m_Art.m_Url, "https://") && !IsUrlScheme(m_Snapshot.m_Art.m_Url, "http://"))
			return;

		m_pArtRequest = HttpGet(m_Snapshot.m_Art.m_Url.c_str());
		m_pArtRequest->Timeout(CTimeout{2000, 8000, 500, 5});
		m_pArtRequest->MaxResponseSize(MUSIC_ART_MAX_BYTES);
		m_pArtRequest->LogProgress(HTTPLOG::SENSITIVE);
		pOwner->Http()->Run(m_pArtRequest);
	}

	void UpdateArtwork(CMusicPlayer *pOwner)
	{
		BeginArtLoad(pOwner);
		if(m_pArtRequest && m_pArtRequest->State() == EHttpState::DONE)
		{
			std::shared_ptr<IHttpRequest> pFinished = m_pArtRequest;
			m_pArtRequest.reset();
			if(pFinished->StatusCode() < 200 || pFinished->StatusCode() >= 400)
			{
				UpdateArtDecodeAndUpload(pOwner);
				return;
			}

			unsigned char *pData = nullptr;
			size_t DataSize = 0;
			pFinished->Result(&pData, &DataSize);
			StartArtDecode(pOwner, pData, DataSize, "music_player_http_art");
		}

		UpdateArtDecodeAndUpload(pOwner);
	}

	int64_t DisplayPositionMs() const
	{
		int64_t Position = std::max<int64_t>(0, m_PlaybackAnchorPositionMs);
		if(m_PlaybackAnchorState == EMusicPlaybackState::PLAYING && m_PlaybackAnchorTick > 0)
			Position += ((time_get() - m_PlaybackAnchorTick) * 1000) / time_freq();
		if(m_Snapshot.m_DurationMs > 0)
			Position = std::min(Position, m_Snapshot.m_DurationMs);
		return Position;
	}

	void AttachVisualizerData(SNowPlayingSnapshot &Snapshot) const
	{
		Snapshot.m_HasVisualizer = false;
		Snapshot.m_Visualizer = BestClientVisualizer::SVisualizerFrame();
		if(!m_pVisualizer)
			return;

		Snapshot.m_HasVisualizer = true;
		Snapshot.m_Visualizer = m_VisualizerData;
		if(Snapshot.m_Visualizer.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::LIVE)
			Snapshot.m_Visualizer.m_IsPassiveFallback = false;
	}

	void RefreshVisualizerData()
	{
		m_VisualizerData = BestClientVisualizer::SVisualizerFrame();
		if(!m_pVisualizer)
		{
			m_VisualizerData.m_IsPassiveFallback = true;
			m_VisualizerData.m_BackendStatus = BestClientVisualizer::EVisualizerBackendStatus::FALLBACK;
			DebugLogVisualizerState("refresh_disabled");
			return;
		}

		BestClientVisualizer::SVisualizerPlaybackHint Hint;
		Hint.m_ServiceId = m_Snapshot.m_ServiceId;
		Hint.m_Title = m_Snapshot.m_Title;
		Hint.m_Artist = m_Snapshot.m_Artist;
		Hint.m_Playing = m_Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING;
		m_pVisualizer->SetPlaybackHint(Hint);
		m_pVisualizer->PollFrame(m_VisualizerData);
		if(m_VisualizerData.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::LIVE)
			m_VisualizerData.m_IsPassiveFallback = false;
		else if(m_VisualizerData.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::FALLBACK || m_VisualizerData.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::UNAVAILABLE)
			m_VisualizerData.m_IsPassiveFallback = true;
		DebugLogVisualizerState("refresh");
	}

	void RefreshCurrentSnapshotVisualizer()
	{
		if(!m_Snapshot.m_Valid)
			return;
		AttachVisualizerData(m_Snapshot);
	}

	void ApplySnapshot(SNowPlayingSnapshot Snapshot, int64_t Now)
	{
		if(!Snapshot.m_Valid)
		{
			m_Snapshot = SNowPlayingSnapshot();
			m_LastSnapshotTick = 0;
			ResetPlaybackAnchor();
			return;
		}

		const std::string TrackKey = BuildSnapshotTrackKey(Snapshot);
		const int64_t SnapshotPosition = std::clamp<int64_t>(Snapshot.m_PositionMs, 0, std::max<int64_t>(Snapshot.m_DurationMs, Snapshot.m_PositionMs));
		const bool NewTrack = TrackKey != m_PlaybackTrackKey;
		const bool TrackIdentityChanged = NewTrack &&
						  (Snapshot.m_ServiceId != m_Snapshot.m_ServiceId ||
							  Snapshot.m_Title != m_Snapshot.m_Title ||
							  Snapshot.m_Artist != m_Snapshot.m_Artist);
		const bool StateChanged = Snapshot.m_PlaybackState != m_PlaybackAnchorState;
		const int64_t PredictedPosition = DisplayPositionMs();
		const int64_t Drift = SnapshotPosition - PredictedPosition;
		const bool SnapshotMovedBackwards =
			m_LastRawSnapshotPositionMs >= 0 &&
			SnapshotPosition + 500 < m_LastRawSnapshotPositionMs;
		const bool StaleRewind = Drift < -1500 && !SnapshotMovedBackwards;
		const bool NeedsHardResync =
			TrackIdentityChanged ||
			m_PlaybackAnchorTick == 0 ||
			(!StaleRewind && (StateChanged || Drift > 1500 || Drift < -1500));

		if(NeedsHardResync)
		{
			m_PlaybackAnchorPositionMs = SnapshotPosition;
			m_PlaybackAnchorTick = Now;
		}
		else if(Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING)
		{
			const int64_t GentleCorrection = std::clamp<int64_t>(Drift, 0, 120);
			m_PlaybackAnchorPositionMs = std::max<int64_t>(0, PredictedPosition + GentleCorrection);
			m_PlaybackAnchorTick = Now;
		}
		else
		{
			m_PlaybackAnchorPositionMs = std::max<int64_t>(0, PredictedPosition);
			m_PlaybackAnchorTick = Now;
		}

		m_LastRawSnapshotPositionMs = SnapshotPosition;
		m_PlaybackTrackKey = TrackKey;
		m_PlaybackAnchorState = Snapshot.m_PlaybackState;
		m_Snapshot = std::move(Snapshot);
		m_LastSnapshotTick = Now;
	}

	float VisualPositionMs(float Delta)
	{
		const float Target = (float)DisplayPositionMs();
		if(m_PlaybackTrackKey != m_VisualTrackKey)
		{
			m_VisualTrackKey = m_PlaybackTrackKey;
			m_VisualPositionMs = Target;
		}
		else if(m_Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING)
		{
			m_VisualPositionMs = mix(m_VisualPositionMs + std::max(0.0f, Delta) * 1000.0f, Target, std::clamp(Delta * 6.0f, 0.0f, 1.0f));
		}
		else
		{
			m_VisualPositionMs = mix(m_VisualPositionMs, Target, std::clamp(Delta * 10.0f, 0.0f, 1.0f));
		}

		if(m_Snapshot.m_DurationMs > 0)
			m_VisualPositionMs = std::clamp(m_VisualPositionMs, 0.0f, (float)m_Snapshot.m_DurationMs);
		else
			m_VisualPositionMs = std::max(0.0f, m_VisualPositionMs);
		return m_VisualPositionMs;
	}

	void SubmitVisualizerLevels(const SNowPlayingSnapshot &Snapshot, int64_t PositionMs, int RequestedBars)
	{
		if(!m_pLevelThread)
			return;

		RequestedBars = std::clamp(RequestedBars, 2, VISUALIZER_BARS);
		const bool UseRealtimeVisualizer =
			Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING &&
			Snapshot.m_HasVisualizer &&
			Snapshot.m_Visualizer.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::LIVE;
		if(UseRealtimeVisualizer)
			DebugLogRenderDecision("live", Snapshot);
		else if(Snapshot.m_HasVisualizer && Snapshot.m_Visualizer.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::SILENT)
			DebugLogRenderDecision("silent", Snapshot);
		else if(Snapshot.m_HasVisualizer && Snapshot.m_Visualizer.m_BackendStatus == BestClientVisualizer::EVisualizerBackendStatus::CONNECTING)
			DebugLogRenderDecision("connecting", Snapshot);
		else if(Snapshot.m_PlaybackState != EMusicPlaybackState::PLAYING)
			DebugLogRenderDecision("passive_idle", Snapshot);
		else
			DebugLogRenderDecision("fallback_motion", Snapshot);

		SVisualizerLevelInput Input;
		Input.m_Valid = Snapshot.m_Valid;
		Input.m_PlaybackState = Snapshot.m_PlaybackState;
		Input.m_HasVisualizer = Snapshot.m_HasVisualizer;
		Input.m_Visualizer = Snapshot.m_Visualizer;
		Input.m_DurationMs = Snapshot.m_DurationMs;
		Input.m_PositionMs = PositionMs;
		Input.m_ServiceId = Snapshot.m_ServiceId;
		Input.m_Title = Snapshot.m_Title;
		Input.m_Artist = Snapshot.m_Artist;
		Input.m_RequestedBars = RequestedBars;
		Input.m_TimeSeconds = (float)(time_get() / (double)time_freq());
		m_pLevelThread->Submit(std::move(Input));
	}

	std::array<float, VISUALIZER_BARS> VisualizerLevels() const
	{
		if(!m_pLevelThread)
		{
			std::array<float, VISUALIZER_BARS> aLevels{};
			aLevels.fill(0.18f);
			return aLevels;
		}
		return m_pLevelThread->Levels();
	}

	void UpdateHudReservation(CMusicPlayer *pOwner)
	{
		if(!HudLayout::IsEnabled(HudLayout::MODULE_MUSIC_PLAYER) || g_Config.m_BcMusicPlayer == 0 || (g_Config.m_ClFocusMode && g_Config.m_ClFocusModeHideSongPlayer))
		{
			ResetHudState();
			return;
		}

		const float Height = HudLayout::CANVAS_HEIGHT;
		const float Width = Height * pOwner->Graphics()->ScreenAspect();
		const auto Layout = HudLayout::Get(HudLayout::MODULE_MUSIC_PLAYER, Width, Height);
		const SGameTimerDisplay GameTimer = BuildGameTimerDisplay(pOwner->GameClient(), false);
		const float TextScale = MusicPlayerTextScale();
		const float CompactScale = std::clamp(Layout.m_Scale / 100.0f, 0.25f, 3.0f);
		const float CompactWidthScale = Width / std::max(HudLayout::CANVAS_WIDTH, 0.001f);
		const float MiniTitleFont = 6.0f * CompactScale * TextScale;
		const bool LyricsEnabled = g_Config.m_BcMusicPlayerShowLyrics != 0;
		const float MiniTextSlotWidthBase = ComputeMiniTextSlotWidth(pOwner->TextRender(), m_Snapshot, GameTimer, MiniTitleFont, CompactScale, CompactWidthScale, false);
		const float MiniTextSlotWidthLyrics = CMusicPlayerLyrics::LyricsTextSlotWidth(CompactScale, CompactWidthScale);
		float MiniTextSlotWidth = MiniTextSlotWidthBase;
		const CUIRect UiScreen = *pOwner->Ui()->Screen();
		if(UiScreen.w <= 0.0f || UiScreen.h <= 0.0f)
		{
			ResetHudState();
			return;
		}

		const vec2 WindowSize(std::max(1.0f, (float)pOwner->Graphics()->WindowWidth()), std::max(1.0f, (float)pOwner->Graphics()->WindowHeight()));
		const vec2 UiMousePos = pOwner->Ui()->UpdatedMousePos() * vec2(UiScreen.w, UiScreen.h) / WindowSize;
		const vec2 UiToHudScale(Width / UiScreen.w, Height / UiScreen.h);
		const vec2 MousePos = UiMousePos * UiToHudScale;
		const bool ChatActive = pOwner->GameClient()->m_Chat.IsActive();
		const bool ScoreboardCursorActive = pOwner->GameClient()->m_Scoreboard.IsMouseUnlocked();
		const bool AllowInteraction = ChatActive || ScoreboardCursorActive;
		const bool FreezeNonChatLayout = !ChatActive &&
						 (pOwner->GameClient()->GameConsole().IsActive() || pOwner->GameClient()->m_Menus.IsActive());

		const float Delta = std::clamp(pOwner->Client()->RenderFrameTime(), 0.0f, 0.1f);
		if(LyricsEnabled)
		{
			m_Lyrics.TickDisplay(Delta);
			MiniTextSlotWidth = m_Lyrics.PreferredTextSlotWidth(pOwner->TextRender(), MiniTitleFont, MiniTextSlotWidthLyrics, CompactScale, CompactWidthScale);
		}

		const float ProbeT = m_ExpandAnim;
		const float ProbeTextSlotWidth = m_CompactTextSlotWidthAnim > 0.0f ? m_CompactTextSlotWidthAnim : MiniTextSlotWidth;
		const float PositionTextSlotWidth = ComputeStableMiniPositionTextSlotWidth(pOwner->TextRender(), MiniTitleFont, CompactScale, CompactWidthScale);
		const SMusicPlayerMetrics ProbeMetrics = ComputeMusicPlayerMetrics(Layout, Width, Height, ProbeT, PositionTextSlotWidth, ProbeTextSlotWidth, TextScale);
		const CUIRect UiView = HudToUiRect(ProbeMetrics.m_ViewRect, UiScreen, Width, Height);
		const CUIRect UiExpandedRect = HudToUiRect(ProbeMetrics.m_ExpandedRect, UiScreen, Width, Height);
		const float UiMargin = 2.5f * ProbeMetrics.m_Scale * UiScreen.h / Height;
		bool HoverCandidate = false;
		if(AllowInteraction)
		{
			HoverCandidate =
				IsPointInsideRect(ProbeMetrics.m_ViewRect, MousePos, 2.5f * ProbeMetrics.m_Scale) ||
				IsPointInsideRect(UiView, UiMousePos, UiMargin);
			if(!HoverCandidate && (m_ExpandAnim > 0.01f || m_HoverAnim > 0.01f))
			{
				HoverCandidate =
					IsPointInsideRect(ProbeMetrics.m_ExpandedRect, MousePos, 3.0f * ProbeMetrics.m_Scale) ||
					IsPointInsideRect(UiExpandedRect, UiMousePos, UiMargin * 2.0f);
			}
		}

		if(m_CompactTextSlotWidthAnim <= 0.0f)
			m_CompactTextSlotWidthAnim = MiniTextSlotWidth;

		if(!FreezeNonChatLayout)
		{
			const float TargetExpand = HoverCandidate ? 1.0f : 0.0f;
			const float WidthTarget = LyricsEnabled ? MiniTextSlotWidth : (HoverCandidate ? ComputeTrackTitleTextSlotWidth(pOwner->TextRender(), m_Snapshot, MiniTitleFont, CompactScale, CompactWidthScale) : MiniTextSlotWidth);
			const float WidthSpeed = WidthTarget > m_CompactTextSlotWidthAnim ? 10.0f : 8.0f;
			m_CompactTextSlotWidthAnim = ApproachAnim(m_CompactTextSlotWidthAnim, WidthTarget, Delta, WidthSpeed);
			const float TargetGlow = HoverCandidate ? 1.0f : 0.0f;
			m_HoverAnim = ApproachAnim(m_HoverAnim, TargetGlow, Delta, TargetGlow > m_HoverAnim ? 7.5f : 6.0f);
			m_ExpandAnim = ApproachAnim(m_ExpandAnim, TargetExpand, Delta, TargetExpand > m_ExpandAnim ? 6.0f : 5.0f);
		}
		else
		{
			const float WidthTarget = MiniTextSlotWidth;
			const float WidthSpeed = WidthTarget > m_CompactTextSlotWidthAnim ? 10.0f : 8.0f;
			m_CompactTextSlotWidthAnim = ApproachAnim(m_CompactTextSlotWidthAnim, WidthTarget, Delta, WidthSpeed);
			m_ExpandAnim = 0.0f;
			m_HoverAnim = 0.0f;
		}

		const float SizeT = m_ExpandAnim;
		const SMusicPlayerMetrics Metrics = ComputeMusicPlayerMetrics(Layout, Width, Height, SizeT, PositionTextSlotWidth, m_CompactTextSlotWidthAnim, TextScale);

		const float BaseSlotWidth = MiniTextSlotWidthBase;
		const float LyricsSlotWidth = MiniTextSlotWidthLyrics;
		const float WidthSpan = std::max(1.0f, LyricsSlotWidth - BaseSlotWidth);
		const float LyricsWidthPushT = LyricsEnabled ? 1.0f : std::clamp((m_CompactTextSlotWidthAnim - BaseSlotWidth) / WidthSpan, 0.0f, 1.0f);
		const bool WantLyricsTimer = LyricsEnabled && g_Config.m_BcMusicPlayerShowCurrentTime != 0;
		const float TimerHeightTarget = WantLyricsTimer ? LyricsBelowTimerBlockHeight(Metrics.m_Scale, TextScale) : 0.0f;
		const float TimerHeightSpeed = TimerHeightTarget > m_LyricsTimerHeightAnim ? 10.0f : 8.0f;
		m_LyricsTimerHeightAnim = ApproachAnim(m_LyricsTimerHeightAnim, TimerHeightTarget, Delta, TimerHeightSpeed);

		float TimerWidthTarget = 0.0f;
		if(WantLyricsTimer || m_LyricsTimerHeightAnim > 0.01f)
		{
			const std::string TimerText = GameTimer.m_Valid ? GameTimer.m_Text : FormatMusicPositionMs(m_Snapshot.m_PositionMs);
			const float TimerFont = LyricsBelowTimerFont(Metrics.m_Scale, TextScale);
			const float TimerTextW = ComputeMusicPlayerTextWidth(pOwner->TextRender(), TimerText, TimerFont);
			TimerWidthTarget = std::min(Metrics.m_ViewRect.w * 0.92f, TimerTextW + LyricsBelowTimerPadX(Metrics.m_Scale, CompactWidthScale) * 2.0f);
			if(!WantLyricsTimer)
				TimerWidthTarget = m_LyricsTimerWidthAnim > 0.0f ? m_LyricsTimerWidthAnim : TimerWidthTarget;
		}
		if(m_LyricsTimerWidthAnim <= 0.0f && TimerWidthTarget > 0.0f)
			m_LyricsTimerWidthAnim = TimerWidthTarget;
		const float TimerWidthSpeed = TimerWidthTarget > m_LyricsTimerWidthAnim ? 10.0f : 8.0f;
		m_LyricsTimerWidthAnim = ApproachAnim(m_LyricsTimerWidthAnim, WantLyricsTimer ? TimerWidthTarget : (m_LyricsTimerHeightAnim > 0.01f ? TimerWidthTarget : 0.0f), Delta, TimerWidthSpeed);

		CUIRect ReservationRect = Metrics.m_ViewRect;
		if(WantLyricsTimer)
		{
			const float ColumnCenter = MusicPlayerTextColumnCenterX(ReservationRect, Metrics.m_CompactH, Metrics.m_Scale, Metrics.m_WidthScale);
			const float Shift = (ReservationRect.x + ReservationRect.w * 0.5f) - ColumnCenter;
			ReservationRect.x = std::clamp(ReservationRect.x - Shift, 0.0f, std::max(0.0f, Width - ReservationRect.w));
		}
		if(m_LyricsTimerHeightAnim > 0.01f && LyricsWidthPushT > 0.001f)
			ReservationRect.h += m_LyricsTimerHeightAnim * LyricsWidthPushT;

		m_HudReservation.m_Rect = ReservationRect;
		m_HudReservation.m_Visible = true;
		m_HudReservation.m_Active = true;
		m_HudReservation.m_PushAmount = 1.0f;
	}
};

CMusicPlayer::CMusicPlayer() :
	m_pImpl(std::make_unique<CImpl>())
{
}

CMusicPlayer::~CMusicPlayer() = default;

void CMusicPlayer::EnsureImpl()
{
	if(!m_pImpl)
		m_pImpl = std::make_unique<CImpl>();
}

void CMusicPlayer::OnReset()
{
	if constexpr(BestClientPlatform::MOBILE)
		return;
	if(GameClient()->IsReplayScene())
		return;
	InvalidateMusicPlayerTextWidthCache();
	EnsureImpl();
	m_pImpl->Reset(Graphics());
}

void CMusicPlayer::OnShutdown()
{
	if(m_pImpl)
	{
		m_pImpl->Shutdown(Graphics());
		m_pImpl.reset();
	}
}

void CMusicPlayer::OnWindowResize()
{
	InvalidateMusicPlayerTextWidthCache();
	if(m_pImpl)
		m_pImpl->m_Lyrics.ClearLayoutState();
}

CMusicPlayer::SHudReservation CMusicPlayer::HudReservation() const
{
	if(!m_pImpl)
		return SHudReservation();
	return m_pImpl->m_HudReservation;
}

vec2 CMusicPlayer::GetHudPushOffsetForRect(const CUIRect &Rect, float CanvasWidth, float CanvasHeight, float Padding) const
{
	SHudReservation Reservation = HudReservation();
	if(!Reservation.m_Visible || !Reservation.m_Active || Reservation.m_PushAmount <= 0.0f || Rect.w <= 0.0f || Rect.h <= 0.0f || CanvasWidth <= 0.0f || CanvasHeight <= 0.0f)
		return vec2(0.0f, 0.0f);

	const float Gap = std::max(Padding, 2.0f);
	if(g_Config.m_BcMusicPlayerMode && m_pImpl && m_pImpl->m_pModern)
	{
		const auto &Frame = m_pImpl->m_pModern->Frame();
		const auto Box = Frame.Screen(Frame.m_Reserve);
		const double X = CanvasWidth / Frame.m_Params.m_Width;
		const double Y = CanvasHeight / Frame.m_Params.m_Height;
		const CUIRect Bounds{(float)(Box.x * X), (float)(Box.y * Y), (float)(Box.w * X), (float)(Box.h * Y)};
		if(!RectsOverlap(Bounds, Rect, Gap))
			return vec2(0.0f, 0.0f);
		const bool Left = Rect.Center().x < Frame.m_Anchor.x * X;
		const float TargetX = Left ? Bounds.x - Gap - Rect.w : Bounds.x + Bounds.w + Gap;
		return vec2(TargetX - Rect.x, 0.0f);
	}
	if(!RectsOverlap(Reservation.m_Rect, Rect, Gap))
		return vec2(0.0f, 0.0f);

	struct SPushCandidate
	{
		vec2 m_Offset;
		float m_Alignment;
		float m_Distance;
	};
	std::array<SPushCandidate, 4> aCandidates{};
	int CandidateCount = 0;
	const vec2 RectCenter(Rect.x + Rect.w * 0.5f, Rect.y + Rect.h * 0.5f);
	const vec2 PlayerCenter(Reservation.m_Rect.x + Reservation.m_Rect.w * 0.5f, Reservation.m_Rect.y + Reservation.m_Rect.h * 0.5f);
	const vec2 Away = RectCenter - PlayerCenter;
	const float AwayLength = length(Away);

	auto AddCandidate = [&](vec2 Offset) {
		const float TargetX = Rect.x + Offset.x;
		const float TargetY = Rect.y + Offset.y;
		if(TargetX < -0.001f || TargetY < -0.001f || TargetX + Rect.w > CanvasWidth + 0.001f || TargetY + Rect.h > CanvasHeight + 0.001f)
			return;

		const float Distance = length(Offset);
		if(Distance <= 0.001f)
			return;

		const float Alignment = AwayLength > 0.001f ? dot(Offset / Distance, Away / AwayLength) : 0.0f;
		aCandidates[CandidateCount++] = {Offset, Alignment, Distance};
	};

	AddCandidate(vec2(Reservation.m_Rect.x - Gap - Rect.w - Rect.x, 0.0f));
	AddCandidate(vec2(Reservation.m_Rect.x + Reservation.m_Rect.w + Gap - Rect.x, 0.0f));
	AddCandidate(vec2(0.0f, Reservation.m_Rect.y - Gap - Rect.h - Rect.y));
	AddCandidate(vec2(0.0f, Reservation.m_Rect.y + Reservation.m_Rect.h + Gap - Rect.y));
	if(CandidateCount == 0)
		return vec2(0.0f, 0.0f);

	const SPushCandidate *pBest = aCandidates.data();
	for(int i = 1; i < CandidateCount; ++i)
	{
		const SPushCandidate &Candidate = aCandidates[i];
		if(Candidate.m_Distance < pBest->m_Distance - 0.001f ||
			(Candidate.m_Distance <= pBest->m_Distance + 0.001f && Candidate.m_Alignment > pBest->m_Alignment))
			pBest = &Candidate;
	}
	return pBest->m_Offset * Reservation.m_PushAmount;
}

CUIRect CMusicPlayer::GetHudEditorRect(bool ForcePreview) const
{
	if(!m_pImpl)
		return CUIRect{};
	if(g_Config.m_BcMusicPlayerMode)
		return m_pImpl->m_pModern ? MusicModern::ToHud(Graphics(), m_pImpl->m_pModern->Compact(Graphics()).m_Editor) : CUIRect{};
	if(!ForcePreview)
	{
		const SHudReservation Reservation = HudReservation();
		if(Reservation.m_Visible)
			return Reservation.m_Rect;
	}

	const float Height = HudLayout::CANVAS_HEIGHT;
	const float Width = Height * Graphics()->ScreenAspect();
	const CScreenRect PreviousScreen = Graphics()->GetScreen();
	Graphics()->MapScreenToSize(Width, Height);
	const auto Layout = HudLayout::Get(HudLayout::MODULE_MUSIC_PLAYER, Width, Height);
	const float TextScale = MusicPlayerTextScale();
	const float LayoutScale = std::clamp(Layout.m_Scale / 100.0f, 0.25f, 3.0f);
	const float LayoutWidthScale = Width / std::max(HudLayout::CANVAS_WIDTH, 0.001f);
	const float MiniTitleFont = 6.0f * LayoutScale * TextScale;
	const SGameTimerDisplay GameTimer = BuildGameTimerDisplay(GameClient(), true);
	SNowPlayingSnapshot PreviewSnapshot;
	PreviewSnapshot.m_Title = "Blinding Lights";
	const bool LyricsEnabled = g_Config.m_BcMusicPlayerShowLyrics != 0;
	const float MiniTextSlotWidth = ComputeMiniTextSlotWidth(TextRender(), PreviewSnapshot, GameTimer, MiniTitleFont, LayoutScale, LayoutWidthScale, LyricsEnabled);
	const float PositionTextSlotWidth = ComputeStableMiniPositionTextSlotWidth(TextRender(), MiniTitleFont, LayoutScale, LayoutWidthScale);
	const SMusicPlayerMetrics Metrics = ComputeMusicPlayerMetrics(Layout, Width, Height, 0.0f, PositionTextSlotWidth, MiniTextSlotWidth, TextScale);
	Graphics()->MapScreen(PreviousScreen);
	return Metrics.m_ViewRect;
}

void CMusicPlayer::RenderHudEditor(bool ForcePreview)
{
	if constexpr(BestClientPlatform::MOBILE)
		return;
	if(g_Config.m_BcMusicPlayerMode)
	{
		if(m_pImpl && m_pImpl->m_pModern)
			m_pImpl->m_pModern->Render(Graphics(), true, std::max(.25f, HudLayout::AlphaFactor(HudLayout::MODULE_MUSIC_PLAYER)));
		return;
	}
	RenderMusicPlayer(ForcePreview);
}

bool CMusicPlayer::NeedsMapProgress() const
{
	return !BestClientPlatform::MOBILE && g_Config.m_BcMusicPlayerMode && g_Config.m_BcMusicPlayer &&
	       HudLayout::IsEnabled(HudLayout::MODULE_MUSIC_PLAYER) &&
	       (g_Config.m_BcMusicPlayerModernRing != 0 || g_Config.m_BcMusicPlayerModernPrimary == MusicModern::MAP || g_Config.m_BcMusicPlayerModernSecondary == MusicModern::MAP);
}

void CMusicPlayer::ResetModern()
{
	if(m_pImpl && m_pImpl->m_pModern)
		m_pImpl->m_pModern->ResetAngles();
	if(m_pImpl && m_pImpl->m_pPreview)
		m_pImpl->m_pPreview->ResetAngles();
}

void CMusicPlayer::SetModernRotation(bool Active)
{
	if(m_pImpl && m_pImpl->m_pModern)
		m_pImpl->m_pModern->m_Rotating = Active;
}

bool CMusicPlayer::RotateModern(vec2 Mouse, bool Begin, double &Offset)
{
	if(!m_pImpl || !m_pImpl->m_pModern)
		return false;
	const auto Frame = m_pImpl->m_pModern->Compact(Graphics());
	const auto &V = Frame.m_Params;
	if((V.m_Shape != MusicModern::ORBIT && V.m_Shape != MusicModern::SATELLITES) || (!V.m_aField[0] && !V.m_aField[1]))
		return false;
	if(Begin)
		m_pImpl->m_pModern->m_RotationOrigin = Frame.m_Center;
	const MusicModern::SPoint Pointer{Mouse.x * V.m_Width / (300 * Graphics()->ScreenAspect()), Mouse.y * V.m_Height / 300};
	const auto Local = (Pointer - m_pImpl->m_pModern->m_RotationOrigin) * (1 / Frame.m_Scale);
	const double Angle = std::atan2(Local.y, Local.x) * 180 / MusicModern::PI;
	if(Begin)
	{
		if(Local.Length() <= Frame.m_Half + 1)
			return false;
		Offset = V.m_Angle - Angle;
		SetModernRotation(true);
	}
	if(Local.Length() > Frame.m_Half / 2)
	{
		auto &Saved = V.m_Shape == MusicModern::ORBIT ? g_Config.m_BcMusicPlayerModernOrbitAngle : g_Config.m_BcMusicPlayerModernSatAngle;
		Saved = (int)std::round(Angle + Offset + 720) % 360;
	}
	return true;
}

vec2 CMusicPlayer::ModernAnchor() const
{
	if(!m_pImpl || !m_pImpl->m_pModern)
		return {};
	const auto Anchor = m_pImpl->m_pModern->Compact(Graphics()).m_Anchor;
	const auto Rect = MusicModern::ToHud(Graphics(), {Anchor.x, Anchor.y, 0, 0});
	return {Rect.x, Rect.y};
}

MusicModern::SMedia CMusicPlayer::ModernMedia(bool Preview)
{
	auto &Impl = *m_pImpl;
	MusicModern::SMedia Media;
	auto &D = Media.m_Display;
	const auto &Snapshot = Impl.m_Snapshot;
	if(g_Config.m_BcMusicPlayerModernPrimary == MusicModern::TIMER || g_Config.m_BcMusicPlayerModernSecondary == MusicModern::TIMER)
	{
		const auto Timer = BuildGameTimerDisplay(GameClient(), Preview);
		if(Timer.m_Valid)
			Media.m_Timer = Timer.m_Text;
	}
	float Progress;
	if(!Preview && NeedsMapProgress() && GameClient()->m_FinishPrediction.MapProgress(Progress))
		Media.m_MapProgress = Progress;
	Media.m_Valid = Snapshot.m_Valid;
	if(Snapshot.m_Valid)
	{
		Media.m_TrackKey = Impl.m_PlaybackTrackKey;
		Media.m_Duration = Snapshot.m_DurationMs;
		Media.m_Position = Impl.DisplayPositionMs();
		D.m_Playing = Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING;
		D.m_Title = Snapshot.m_Title;
		D.m_Artist = Snapshot.m_Artist;
		D.m_aEnabled[0] = Snapshot.m_CanPrev && Impl.m_pProviderThread;
		D.m_aEnabled[1] = Snapshot.m_CanPlayPause && Impl.m_pProviderThread;
		D.m_aEnabled[2] = Snapshot.m_CanNext && Impl.m_pProviderThread;
		int64_t Position, End;
		if(g_Config.m_BcMusicPlayerModernLyrics)
		{
			if(const auto *pLine = Impl.m_Lyrics.CurrentSyncedLine(Position, End))
			{
				D.m_Line = pLine->m_Text;
				D.m_Progress = MusicModern::Unit((double)(Position - pLine->m_StartMs) / (End - pLine->m_StartMs));
				if(D.m_Playing)
					D.m_LineAlpha = MusicModern::Ease((End - Position) / 165.);
			}
		}
	}
	const bool HasCover = Snapshot.m_Valid && !Impl.m_vArtFrames.empty() && Impl.m_LoadedArtTrackKey == Impl.m_PlaybackTrackKey;
	if(HasCover && g_Config.m_BcMusicPlayerModernPicture &&
		MediaDecoder::GetCurrentFrameTexture(Impl.m_vArtFrames, Impl.m_ArtAnimated, Impl.m_ArtAnimationStart, Media.m_Texture))
	{
		Media.m_ArtKey = Impl.m_LastArtKey + std::to_string(Impl.m_vArtFrames.front().m_Texture.Id());
		Media.m_ArtWidth = Impl.m_ArtWidth;
		Media.m_ArtHeight = Impl.m_ArtHeight;
	}
	else
	{
		Impl.EnsureLogoTexture(Graphics());
		Media.m_Texture = Impl.m_LogoTexture;
		Media.m_ArtKey = "logo";
	}
	D.m_Tone = {255, 130, 139};
	if(!g_Config.m_BcMusicPlayerModernColor || (HasCover && Impl.m_LastArtAnalysis.m_Valid))
	{
		const auto Color = g_Config.m_BcMusicPlayerModernColor ? Impl.m_LastArtAnalysis.m_Base : color_cast<ColorRGBA>(ColorHSLA(g_Config.m_BcMusicPlayerModernFixed));
		D.m_Tone = {Color.r * 255., Color.g * 255., Color.b * 255.};
	}
	if(g_Config.m_BcMusicPlayerModernShape == MusicModern::SPECTRUM && g_Config.m_BcMusicPlayerModernMeter)
		std::copy_n(Impl.m_aSpectrum.begin(), D.m_aBars.size(), D.m_aBars.begin());
	if(Preview)
	{
		Media.m_MapProgress = .34;
		if(!Media.m_Valid)
		{
			Media.m_Valid = true;
			Media.m_TrackKey = "modern-preview";
			Media.m_Duration = 143000;
			Media.m_Position = 81000 + (time_get() % (time_freq() * 60)) * 1000 / time_freq();
			D.m_Playing = true;
			D.m_Title = BcLocalize("Lunar route");
			D.m_Artist = BcLocalize("Northern lights");
			if(g_Config.m_BcMusicPlayerModernLyrics)
			{
				D.m_Line = BcLocalize("The city fades behind us");
				D.m_Progress = (Media.m_Position % 6000) / 6000.;
			}
			for(bool &Enabled : D.m_aEnabled)
				Enabled = true;
		}
	}
	return Media;
}

void CMusicPlayer::RenderModernIcon(int Index, const CUIRect &Rect, ColorRGBA Color)
{
	EnsureImpl();
	auto &Texture = m_pImpl->m_ModernIcons;
	using MusicModern::CRenderer;
	if(!Texture.IsValid())
	{
		CRenderer Atlas(nullptr, nullptr);
		Atlas.PaintIcons();
		CImageInfo Image;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		Image.m_Width = Atlas.m_Width;
		Image.m_Height = Atlas.m_Height;
		Image.AllocateFillZero();
		mem_copy(Image.m_pData, Atlas.m_vPixels.data(), Atlas.m_vPixels.size() * sizeof(uint32_t));
		Texture = Graphics()->LoadTextureRawMove(Image, 0, "music_player_modern_icons");
	}
	Graphics()->TextureSet(Texture);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(Color);
	Graphics()->QuadsSetSubset((float)Index / CRenderer::ICON_COUNT, 0, (float)(Index + 1) / CRenderer::ICON_COUNT, 1);
	IGraphics::CQuadItem Item(Rect.x, Rect.y, Rect.w, Rect.h);
	Graphics()->QuadsDrawTL(&Item, 1);
	Graphics()->QuadsEnd();
	Graphics()->TextureClear();
	Graphics()->SetColor(1, 1, 1, 1);
}

void CMusicPlayer::RenderModernPreview(const CUIRect &Area)
{
	EnsureImpl();
	auto &Player = m_pImpl->m_pPreview;
	if(!Player)
		Player = std::make_unique<MusicModern::CPlayer>(TextRender());
	const auto *pScreen = Ui()->Screen();
	const double X = Graphics()->ScreenWidth() / pScreen->w, Y = Graphics()->ScreenHeight() / pScreen->h;
	const MusicModern::SRect Preview{Area.x * X, Area.y * Y, Area.w * X, Area.h * Y};
	const bool Hover = Ui()->MouseHovered(&Area) && !Ui()->IsPopupOpen();
	Player->Update(GameClient(), ModernMedia(true), Hover, Preview);
	Ui()->ClipEnable(&Area);
	Player->Render(Graphics(), false, HudLayout::AlphaFactor(HudLayout::MODULE_MUSIC_PLAYER));
	Ui()->ClipDisable();
}

void CMusicPlayer::UpdateModern()
{
	auto &Impl = *m_pImpl;
	Impl.m_HudReservation = {};
	auto ReserveHud = [&]() {
		const auto &Frame = Impl.m_pModern->Frame();
		auto &Reservation = Impl.m_HudReservation;
		Reservation.m_Rect = MusicModern::ToHud(Graphics(), Frame.Screen(Frame.m_Reserve));
		Reservation.m_Active = Reservation.m_Visible = true;
		Reservation.m_PushAmount = 1.0f;
		Reservation.m_ShowsGameTimer = true;
	};
	const bool Editor = GameClient()->m_HudEditor.IsActive();
	const bool Online = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool HudVisible = Online &&
				g_Config.m_ClShowhud && HudLayout::Alpha(HudLayout::MODULE_MUSIC_PLAYER) > 0 &&
				!(g_Config.m_ClFocusMode && g_Config.m_ClFocusModeHideSongPlayer);
	const bool Visible = HudVisible && g_Config.m_BcMusicPlayer && HudLayout::IsEnabled(HudLayout::MODULE_MUSIC_PLAYER);
	if(!Visible && !Editor)
	{
		if(Impl.m_FadeOutStart && Impl.m_pModern && !g_Config.m_BcMusicPlayer && HudVisible && time_get() - Impl.m_FadeOutStart < time_freq() / 5)
		{
			ReserveHud();
			return;
		}
		if(!g_Config.m_BcMusicPlayer && Impl.m_pModern)
			Impl.ResetArtwork(Graphics());
		Impl.ReleaseModern(Graphics());
		return;
	}
	if(Impl.m_FadeOutStart)
		Impl.ReleaseModern(Graphics());
	if(!Impl.m_pModern)
		Impl.m_pModern = std::make_unique<MusicModern::CPlayer>(TextRender());
	auto Media = ModernMedia(false);
	const bool Interactive = Visible && !Editor && static_cast<IEngineGraphics *>(Graphics())->WindowActive() && !GameClient()->m_Menus.IsActive() && !GameClient()->GameConsole().IsActive() &&
				 !Ui()->IsPopupOpen() && (GameClient()->m_Chat.IsActive() || GameClient()->m_Scoreboard.IsMouseUnlocked());
	const int Command = Impl.m_pModern->Update(GameClient(), std::move(Media), Interactive);
	if(Command >= 0 && Impl.m_pProviderThread)
	{
		const EProviderCommand aCommands[] = {EProviderCommand::PREVIOUS, EProviderCommand::PLAY_PAUSE, EProviderCommand::NEXT};
		Impl.m_pProviderThread->SendCommand(aCommands[Command]);
	}
	if(Visible && !Editor)
		ReserveHud();
}

void CMusicPlayer::OnUpdate()
{
	if constexpr(BestClientPlatform::MOBILE)
		return;
	if(GameClient()->IsReplayScene() && (!GameClient()->ReplayViewer() || Client()->DemoPlayer_IsRenderingInGame()))
		return;
	EnsureImpl();
	const bool Modern = g_Config.m_BcMusicPlayerMode != 0;
	if(Modern != m_pImpl->m_ModernMode)
	{
		m_pImpl->ResetHudState(false);
		m_pImpl->ReleaseModern(Graphics());
		m_pImpl->m_ModernMode = Modern;
	}
	if(g_Config.m_BcMusicPlayer == 0)
	{
		if(m_pImpl->m_pProviderThread || m_pImpl->m_pVisualizer || m_pImpl->m_pLevelThread || m_pImpl->m_Snapshot.m_Valid)
		{
			const bool HadSnapshot = m_pImpl->m_Snapshot.m_Valid;
			if(Modern && m_pImpl->m_HudReservation.m_Visible && !GameClient()->m_HudEditor.IsActive())
				m_pImpl->m_FadeOutStart = time_get();
			m_pImpl->StopBackgroundServices();
			m_pImpl->ResetHudState();
			m_pImpl->m_Lyrics.Disable();
			if(Modern && (!m_pImpl->m_pModern || GameClient()->m_HudEditor.IsActive()))
				m_pImpl->ResetArtwork(Graphics());
			if(HadSnapshot)
				m_pImpl->ApplySnapshot(SNowPlayingSnapshot(), time_get());
		}
		if(Modern)
			UpdateModern();
		return;
	}

	m_pImpl->EnsureBackgroundServices();
	if(!Modern)
	{
		const float HudHeight = HudLayout::CANVAS_HEIGHT;
		const float HudWidth = HudHeight * Graphics()->ScreenAspect();
		HudLayout::TryApplyMusicPlayerLegacyPositionFix(HudWidth, HudHeight, TextRender());
		if(!HudLayout::HasPositionOverride(HudLayout::MODULE_MUSIC_PLAYER))
		{
			const auto Layout = HudLayout::Get(HudLayout::MODULE_MUSIC_PLAYER, HudWidth, HudHeight);
			const int LayoutScaleInt = (int)Layout.m_Scale;
			const int TextScaleInt = g_Config.m_BcMusicPlayerTextScale;
			const int WindowWidth = Graphics()->WindowWidth();

			if(m_pImpl->m_LastResolvedHudWidth != HudWidth || m_pImpl->m_LastResolvedHudHeight != HudHeight ||
				m_pImpl->m_LastResolvedLayoutScale != LayoutScaleInt || m_pImpl->m_LastResolvedTextScale != TextScaleInt ||
				m_pImpl->m_LastResolvedWindowWidth != WindowWidth)
			{
				m_pImpl->m_LastResolvedHudWidth = HudWidth;
				m_pImpl->m_LastResolvedHudHeight = HudHeight;
				m_pImpl->m_LastResolvedLayoutScale = LayoutScaleInt;
				m_pImpl->m_LastResolvedTextScale = TextScaleInt;
				m_pImpl->m_LastResolvedWindowWidth = WindowWidth;

				const float TextScale = MusicPlayerTextScale();
				const float LayoutScale = std::clamp(Layout.m_Scale / 100.0f, 0.25f, 3.0f);
				const float LayoutWidthScale = HudWidth / std::max(HudLayout::CANVAS_WIDTH, 0.001f);
				const float MiniTitleFont = 6.0f * LayoutScale * TextScale;
				const float PositionTextSlotWidth = ComputeStableMiniPositionTextSlotWidth(TextRender(), MiniTitleFont, LayoutScale, LayoutWidthScale);
				const SMusicPlayerMetrics Metrics = ComputeMusicPlayerMetrics(Layout, HudWidth, HudHeight, 0.0f, PositionTextSlotWidth, PositionTextSlotWidth, TextScale);
				const float Nudge = 2.5f * HudWidth / std::max(1.0f, (float)WindowWidth);
				HudLayout::SetMusicPlayerResolvedDefaultX((HudWidth - Metrics.m_ExpandedW) * 0.5f + Nudge, HudWidth);
			}
		}
		g_Config.m_BcMusicPlayerColorMode = std::clamp(g_Config.m_BcMusicPlayerColorMode, 0, 1);
		if(m_pImpl->m_LastAppliedColorMode != g_Config.m_BcMusicPlayerColorMode ||
			m_pImpl->m_LastAppliedStaticColor != g_Config.m_BcMusicPlayerStaticColor)
		{
			m_pImpl->m_LastAppliedColorMode = g_Config.m_BcMusicPlayerColorMode;
			m_pImpl->m_LastAppliedStaticColor = g_Config.m_BcMusicPlayerStaticColor;
			m_pImpl->RefreshPaletteForConfig();
		}
	}
	const int64_t Now = time_get();
	if(m_pImpl->m_pVisualizer &&
		(m_pImpl->m_LastVisualizerPollTick == 0 || Now - m_pImpl->m_LastVisualizerPollTick >= time_freq() / 60))
	{
		m_pImpl->RefreshVisualizerData();
		m_pImpl->RefreshCurrentSnapshotVisualizer();
		if(Modern)
		{
			const float Delta = m_pImpl->m_LastVisualizerPollTick ? std::clamp((Now - m_pImpl->m_LastVisualizerPollTick) / (float)time_freq(), 0.0f, 0.1f) : 1.0f / 60;
			m_pImpl->UpdateSpectrum(Delta);
		}
		m_pImpl->m_LastVisualizerPollTick = Now;
	}
	if(m_pImpl->m_pProviderThread)
	{
		SNowPlayingSnapshot Snapshot;
		if(m_pImpl->m_pProviderThread->TryDequeueSnapshot(Snapshot))
		{
			m_pImpl->m_LastPollTick = Now;
			if(Snapshot.m_Valid)
			{
				m_pImpl->AttachVisualizerData(Snapshot);
				m_pImpl->DebugLogProviderSnapshot(Snapshot);
				m_pImpl->ApplySnapshot(std::move(Snapshot), Now);
			}
			else
			{
				const bool UseStaleSnapshotGrace = m_pImpl->m_Snapshot.m_Valid && Now - m_pImpl->m_LastSnapshotTick <= time_freq() * 2;
				m_pImpl->DebugLogProviderPollFailure(UseStaleSnapshotGrace);
				if(UseStaleSnapshotGrace)
					m_pImpl->RefreshCurrentSnapshotVisualizer();
				else
					m_pImpl->ApplySnapshot(SNowPlayingSnapshot(), Now);
			}
		}
	}

	m_pImpl->ProcessArtworkLookup();
	m_pImpl->RequestArtworkLookup(this);
	m_pImpl->UpdateArtwork(this);
	const bool LyricsAllowed = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
	if(LyricsAllowed && (Modern ? g_Config.m_BcMusicPlayerModernLyrics : g_Config.m_BcMusicPlayerShowLyrics) && m_pImpl->m_Snapshot.m_Valid)
	{
		m_pImpl->m_Lyrics.Update(
			Http(),
			m_pImpl->m_Snapshot.m_Title.c_str(),
			m_pImpl->m_Snapshot.m_Artist.c_str(),
			m_pImpl->m_Snapshot.m_Album.c_str(),
			m_pImpl->m_Snapshot.m_DurationMs,
			m_pImpl->DisplayPositionMs(),
			m_pImpl->m_Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING);
	}
	else
	{
		m_pImpl->m_Lyrics.Disable();
	}
	if(Modern)
		UpdateModern();
	else
		m_pImpl->UpdateHudReservation(this);
}

void CMusicPlayer::OnRender()
{
	if constexpr(BestClientPlatform::MOBILE)
		return;
	if(GameClient()->IsReplayScene() && (!GameClient()->ReplayViewer() || Client()->DemoPlayer_IsRenderingInGame()))
		return;
	if(!m_pImpl)
		return;
	if(g_Config.m_BcMusicPlayerMode)
	{
		if(m_pImpl->m_pModern && (m_pImpl->m_HudReservation.m_Visible || m_pImpl->m_FadeOutStart) && !GameClient()->m_HudEditor.IsActive())
		{
			const float Fade = m_pImpl->m_FadeOutStart ? (float)(1 - MusicModern::CssEase(5.0 * (time_get() - m_pImpl->m_FadeOutStart) / time_freq())) : 1.0f;
			m_pImpl->m_pModern->Render(Graphics(), false, Fade * HudLayout::AlphaFactor(HudLayout::MODULE_MUSIC_PLAYER));
		}
		return;
	}
	m_pImpl->m_HudReservation.m_ShowsGameTimer = false;
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	RenderMusicPlayer(false);
}

void CMusicPlayer::RenderMusicPlayer(bool ForcePreview)
{
	if(!m_pImpl)
		return;
	if(!ForcePreview && !HudLayout::IsEnabled(HudLayout::MODULE_MUSIC_PLAYER))
		return;
	if(!ForcePreview && g_Config.m_BcMusicPlayer == 0)
		return;
	if(!ForcePreview && g_Config.m_ClFocusMode && g_Config.m_ClFocusModeHideSongPlayer)
		return;

	SNowPlayingSnapshot Snapshot = m_pImpl->m_Snapshot;
	if(ForcePreview)
	{
		Snapshot = SNowPlayingSnapshot();
		Snapshot.m_Valid = true;
		Snapshot.m_Title = "Blinding Lights";
		Snapshot.m_Artist = "The Weeknd";
		Snapshot.m_Album = "After Hours";
		Snapshot.m_DurationMs = 200000;
		Snapshot.m_PositionMs = 101000;
		Snapshot.m_PlaybackState = EMusicPlaybackState::PLAYING;
		Snapshot.m_CanPrev = true;
		Snapshot.m_CanPlayPause = true;
		Snapshot.m_CanNext = true;
	}

	const float Height = HudLayout::CANVAS_HEIGHT;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreenToSize(Width, Height);
	const auto Layout = HudLayout::Get(HudLayout::MODULE_MUSIC_PLAYER, Width, Height);
	const float ModuleAlpha = HudLayout::AlphaFactor(HudLayout::MODULE_MUSIC_PLAYER);
	const SGameTimerDisplay GameTimer = BuildGameTimerDisplay(GameClient(), ForcePreview);
	const float TextScale = MusicPlayerTextScale();
	const float LayoutScale = std::clamp(Layout.m_Scale / 100.0f, 0.25f, 3.0f);
	const float LayoutWidthScale = Width / std::max(HudLayout::CANVAS_WIDTH, 0.001f);
	const float MiniTitleFont = 6.0f * LayoutScale * TextScale;
	const bool LyricsEnabled = !ForcePreview && g_Config.m_BcMusicPlayerShowLyrics != 0;
	const float MiniTextSlotWidth = ComputeMiniTextSlotWidth(TextRender(), Snapshot, GameTimer, MiniTitleFont, LayoutScale, LayoutWidthScale, LyricsEnabled);
	const int NumBars = MusicPlayerVisualizerColumns();

	const CUIRect UiScreen = *Ui()->Screen();
	const vec2 WindowSize(std::max(1.0f, (float)Graphics()->WindowWidth()), std::max(1.0f, (float)Graphics()->WindowHeight()));
	const float PixelWidth = Width / WindowSize.x;
	const vec2 UiMousePos = Ui()->UpdatedMousePos() * vec2(UiScreen.w, UiScreen.h) / WindowSize;
	const vec2 UiToHudScale(Width / std::max(UiScreen.w, 1.0f), Height / std::max(UiScreen.h, 1.0f));
	const vec2 MousePos = UiMousePos * UiToHudScale;
	const bool AllowInteraction = !ForcePreview && (GameClient()->m_Chat.IsActive() || GameClient()->m_Scoreboard.IsMouseUnlocked());

	const float ExpandT = ForcePreview ? 0.0f : m_pImpl->m_ExpandAnim;
	const float HoverT = ForcePreview ? 1.0f : BCUiAnimations::EaseOutCubic(m_pImpl->m_HoverAnim);
	const float Delta = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.1f);
	const float AnimatedTextSlotWidth = ForcePreview ?
						    MiniTextSlotWidth :
						    (m_pImpl->m_CompactTextSlotWidthAnim > 0.0f ? m_pImpl->m_CompactTextSlotWidthAnim : MiniTextSlotWidth);
	const float PositionTextSlotWidth = ComputeStableMiniPositionTextSlotWidth(TextRender(), MiniTitleFont, LayoutScale, LayoutWidthScale);
	const SMusicPlayerMetrics Metrics = ComputeMusicPlayerMetrics(Layout, Width, Height, ExpandT, PositionTextSlotWidth, AnimatedTextSlotWidth, TextScale);
	const bool CompactMiniLayout = ExpandT < 0.001f &&
				       absolute(Metrics.m_ViewRect.w - Metrics.m_CompactRect.w) < 0.001f &&
				       absolute(Metrics.m_ViewRect.h - Metrics.m_CompactRect.h) < 0.001f;
	const float BottomReveal = std::clamp((Metrics.m_ViewRect.h - Metrics.m_CompactH) / std::max(0.001f, Metrics.m_ExpandedH - Metrics.m_CompactH), 0.0f, 1.0f);
	const float TextT = CompactMiniLayout ? 1.0f : BCUiAnimations::EaseOutCubic(std::clamp((BottomReveal - 0.12f) / 0.88f, 0.0f, 1.0f));
	const float ControlsT = BCUiAnimations::EaseOutCubic(std::clamp((BottomReveal - 0.18f) / 0.82f, 0.0f, 1.0f));
	const float Scale = Metrics.m_Scale;
	const float WidthScale = Metrics.m_WidthScale;
	CUIRect View = Metrics.m_ViewRect;
	SnapRectXToPixelGrid(PixelWidth, View.x, View.w);
	const float UiFontScale = UiScreen.h / std::max(Height, 1.0f);

	const SMusicPlayerPalette Palette = ForcePreview ?
						    BuildPaletteFromAccent(g_Config.m_BcMusicPlayerColorMode == 0 ? color_cast<ColorRGBA>(ColorHSLA(g_Config.m_BcMusicPlayerStaticColor)) : DefaultPreviewAccentForColorMode(g_Config.m_BcMusicPlayerColorMode)) :
						    m_pImpl->m_Palette;
	const bool CoverColorMode = IsCoverVisualizerColorMode();
	const bool StaticVisualizerColorMode = IsStaticVisualizerColorMode();
	const ColorRGBA PanelColor = HudExtras::PANEL_COLOR.WithMultipliedAlpha(ModuleAlpha);
	ColorRGBA GlowColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
	const float OuterPad = 0.42f * Scale + HoverT * 0.48f * Scale;
	const float LyricsTimerFooterH = (!ForcePreview && LyricsEnabled) ? m_pImpl->m_LyricsTimerHeightAnim : ((LyricsEnabled && g_Config.m_BcMusicPlayerShowCurrentTime != 0) ? LyricsBelowTimerBlockHeight(Scale, TextScale) : 0.0f);
	const float LyricsTimerTabW = (!ForcePreview && LyricsEnabled) ? m_pImpl->m_LyricsTimerWidthAnim : 0.0f;
	const bool DrawLyricsTimerTab = LyricsTimerFooterH > 0.05f && (ForcePreview || LyricsTimerTabW > 0.05f);
	bool LockLyricsTimerAnchor = false;
	float LyricsTimerAnchorX = 0.0f;
	if(LyricsEnabled && g_Config.m_BcMusicPlayerShowCurrentTime != 0)
	{
		LockLyricsTimerAnchor = true;
		LyricsTimerAnchorX = MusicPlayerTextColumnCenterX(View, Metrics.m_CompactH, Scale, WidthScale);
		float Shift = (View.x + View.w * 0.5f) - LyricsTimerAnchorX;
		if(PixelWidth > 0.0f)
			Shift = roundf(Shift / PixelWidth) * PixelWidth;
		View.x = std::clamp(View.x - Shift, 0.0f, std::max(0.0f, Width - View.w));
	}

	if(GlowColor.a > 0.001f)
	{
		const float GlowH = View.h + (DrawLyricsTimerTab ? LyricsTimerFooterH * 0.55f : 0.0f);
		const int Corners = HudLayout::BackgroundCorners(IGraphics::CORNER_ALL, View.x - OuterPad, View.y - OuterPad, View.w + OuterPad * 2.0f, GlowH + OuterPad * 2.0f, Width, Height);
		Graphics()->DrawRect(View.x - OuterPad, View.y - OuterPad, View.w + OuterPad * 2.0f, GlowH + OuterPad * 2.0f, GlowColor, Corners, Metrics.m_Rounding + OuterPad);
	}
	CUIRect Content = View;
	Content.Margin(1.70f * Scale, &Content);

	const bool RenderVisualizer = true;
	const float TopBandH = Metrics.m_CompactH;
	const float TopBandY = View.y;
	const float BottomBandY = View.y + TopBandH;
	const float BottomBandH = std::max(0.0f, View.h - TopBandH);
	const float VisualW = MusicPlayerVisualizerWidth(true, Scale, WidthScale, 0.0f);
	const float VisualH = std::max(0.0f, TopBandH - 1.8f * Scale);
	const float ArtSize = std::max(0.0f, TopBandH - 1.7f * Scale);
	const float SideGap = 1.05f * Scale * WidthScale;
	const float CoverPad = SideGap;
	const float VisualPad = SideGap;
	const float ArtLeftInset = 0.1f * Scale * WidthScale;
	const float VisualRightInset = 1.70f * Scale * WidthScale;
	CUIRect ArtRect = {Content.x + ArtLeftInset, TopBandY + (TopBandH - ArtSize) * 0.5f, ArtSize, ArtSize};
	CUIRect VisualRect = RenderVisualizer ?
				     CUIRect{View.x + View.w - VisualRightInset - VisualW, TopBandY + (TopBandH - VisualH) * 0.5f, VisualW, VisualH} :
				     CUIRect{View.x + View.w, TopBandY, 0.0f, 0.0f};
	CUIRect TextArea = Content;
	TextArea.x = ArtRect.x + ArtRect.w + CoverPad;
	TextArea.w = RenderVisualizer ? std::max(0.0f, VisualRect.x - VisualPad - TextArea.x) : std::max(0.0f, Content.x + Content.w - TextArea.x);
	CUIRect LayoutTextArea = TextArea;
	if(CompactMiniLayout && !LyricsEnabled)
	{
		const float MiniTextInset = 0.35f * Scale * WidthScale;
		const float MiniTextRightInset = 0.25f * Scale * WidthScale;
		LayoutTextArea.x += MiniTextInset;
		LayoutTextArea.w = std::max(0.0f, LayoutTextArea.w - MiniTextInset - MiniTextRightInset);
		const float MiniSlotWidth = std::max(0.0f, AnimatedTextSlotWidth + 0.20f * Scale * WidthScale);
		LayoutTextArea.w = std::min(LayoutTextArea.w, MiniSlotWidth);
	}
	const float LyricsColumnCenterX = TextArea.x + TextArea.w * 0.5f;

	const float LyricsTimerCenterX = LockLyricsTimerAnchor ? LyricsTimerAnchorX : LyricsColumnCenterX;
	if(DrawLyricsTimerTab)
	{
		const float TabW = ForcePreview ? std::min(View.w * 0.45f, LyricsBelowTimerFont(Scale, TextScale) * 6.5f) : LyricsTimerTabW;
		const float TabX = LyricsTimerCenterX - TabW * 0.5f;
		DrawMusicPlayerPanelWithTimerTab(Graphics(), View, TabX, TabW, LyricsTimerFooterH, LyricsBelowTimerFillet(Scale), Metrics.m_Rounding, PanelColor, Width, Height);
	}
	else
	{
		const int Corners = HudLayout::BackgroundCorners(IGraphics::CORNER_ALL, View.x, View.y, View.w, View.h, Width, Height);
		Graphics()->DrawRect(View.x, View.y, View.w, View.h, PanelColor, Corners, Metrics.m_Rounding);
	}

	const float ArtRounding = std::min(2.4f * Scale, ArtRect.w * 0.22f);
	IGraphics::CTextureHandle ArtTexture;
	if(ArtRect.w > 0.0f &&
		!m_pImpl->m_vArtFrames.empty() &&
		MediaDecoder::GetCurrentFrameTexture(m_pImpl->m_vArtFrames, m_pImpl->m_ArtAnimated, m_pImpl->m_ArtAnimationStart, ArtTexture) &&
		ArtTexture.IsValid())
	{
		Graphics()->DrawRect(ArtRect.x, ArtRect.y, ArtRect.w, ArtRect.h, MixColor(Palette.m_Mid, Palette.m_Dark, 0.42f).WithAlpha(0.38f + 0.08f * HoverT), IGraphics::CORNER_ALL, ArtRounding);
		DrawRoundedTexture(Graphics(), ArtTexture, ArtRect, ArtRounding, m_pImpl->m_ArtWidth, m_pImpl->m_ArtHeight, MusicArtCropProfile(Snapshot.m_ServiceId));
	}
	else if(ArtRect.w > 0.0f)
	{
		Graphics()->DrawRect(ArtRect.x, ArtRect.y, ArtRect.w, ArtRect.h, MixColor(Palette.m_Mid, Palette.m_Dark, 0.42f).WithAlpha(0.38f + 0.08f * HoverT), IGraphics::CORNER_ALL, ArtRounding);
		m_pImpl->EnsureLogoTexture(Graphics());
		DrawRoundedFallbackArt(Graphics(), m_pImpl->m_LogoTexture, ArtRect, Palette, HoverT, Scale, ArtRounding);
	}

	const CUIRect UiViewRect = HudToUiRect(View, UiScreen, Width, Height);
	const bool PlayerHovered = ForcePreview ||
				   (IsPointInsideRect(View, MousePos, 1.5f * Scale) || IsPointInsideRect(UiViewRect, UiMousePos, 1.5f * Scale * UiFontScale));
	const std::string TrackTitle = MusicPlayerPrimaryText(Snapshot);
	const bool ShowGameTimer = !LyricsEnabled && Snapshot.m_Title.empty() && GameTimer.m_Valid && (CompactMiniLayout || !PlayerHovered);
	const bool ShowLyricsLine = LyricsEnabled && (!m_pImpl->m_Lyrics.HasSyncedLines() || ExpandT < 0.25f);
	const std::string Title = ShowGameTimer ? GameTimer.m_Text : TrackTitle;
	const std::string Artist = Snapshot.m_Artist.empty() ? Localize("Unknown artist") : Snapshot.m_Artist;
	const float TitleFont = (ShowLyricsLine ? 6.0f : (CompactMiniLayout ? 6.0f : (ShowGameTimer ? 6.6f : 5.25f))) * Scale * TextScale;
	const float ArtistFont = 3.45f * Scale * TextScale;
	const bool ShowArtist = BottomBandH > 1.5f * Scale && TextT > 0.20f;
	CUIRect TitleRect = LayoutTextArea;
	TitleRect.h = TitleFont + (CompactMiniLayout ? 1.2f : 1.8f) * Scale;
	TitleRect.y = TopBandY + (TopBandH - TitleRect.h) * 0.5f;

	const float BottomPadX = 2.0f * Scale * WidthScale;
	const float BottomPadTop = 0.9f * Scale;
	const float ArtistLineH = ArtistFont + 1.1f * Scale;
	CUIRect ArtistRect = {
		View.x + BottomPadX,
		BottomBandY + BottomPadTop,
		std::max(0.0f, View.w - BottomPadX * 2.0f),
		ArtistLineH};
	if(ShowGameTimer)
	{
		const float PixelHeight = Height / WindowSize.y;
		TitleRect.x += 2.0f * PixelWidth;
		TitleRect.y -= 1.0f * PixelHeight;
	}

	const float VisualPositionMs = ForcePreview ? (float)Snapshot.m_PositionMs : m_pImpl->VisualPositionMs(Delta);
	const float PositionMs = VisualPositionMs;

	if(RenderVisualizer)
		m_pImpl->SubmitVisualizerLevels(Snapshot, (int64_t)PositionMs, NumBars);

	if(RenderVisualizer)
	{
		const float ClipXScale = Graphics()->ScreenWidth() / Width;
		const float ClipYScale = Graphics()->ScreenHeight() / Height;
		Graphics()->ClipEnable(
			(int)(View.x * ClipXScale),
			(int)(TopBandY * ClipYScale),
			(int)(View.w * ClipXScale) + 1,
			(int)(TopBandH * ClipYScale) + 1);

		const bool SoftRounding = IsSoftVisualizerRounding();
		const float VisualInnerPadX = MusicPlayerVisualizerInnerPadX(true, Scale, WidthScale);
		const float VisualInnerPadY = std::max(0.8f, 0.9f * Scale);
		const float VisualInnerW = std::max(0.0f, VisualRect.w - VisualInnerPadX * 2.0f);
		const float VisualInnerH = std::max(0.0f, VisualRect.h - VisualInnerPadY * 2.0f);
		const float Gap = MusicPlayerVisualizerGap(true, Scale, WidthScale);
		const float BarWMax = MusicPlayerVisualizerBarWidth(true, Scale, WidthScale);
		const float BarW = std::max(PixelWidth, std::min(BarWMax, (VisualInnerW - Gap * (NumBars - 1)) / std::max(1.0f, (float)NumBars)));
		const float BarsTotalW = NumBars * BarW + (NumBars - 1) * Gap;
		const float BarsStartX = VisualRect.x + VisualInnerPadX + std::max(0.0f, (VisualInnerW - BarsTotalW) * 0.5f);
		const float LaneH = std::max(2.8f * Scale, VisualInnerH);
		const float LaneY = VisualRect.y + VisualInnerPadY + (VisualInnerH - LaneH) * 0.5f;
		const float BaseMidY = LaneY + LaneH * 0.5f;
		const int VisualizerMode = std::clamp(g_Config.m_BcMusicPlayerVisualizerMode, 0, 2);
		const bool CenterMode = VisualizerMode == 1;
		const bool UpMode = VisualizerMode == 2;
		const bool UseCoverVisualizerColor = CoverColorMode && (m_pImpl->m_HasCoverTint || m_pImpl->m_HasCoverBarTint);
		const float ContentAlpha = std::clamp(0.86f + 0.08f * HoverT, 0.0f, 1.0f);
		const std::array<ColorRGBA, COVER_BAR_TINT_CELLS> &aVisualizerBarColors = m_pImpl->UpdateVisualizerBarColors(NumBars, Delta, UseCoverVisualizerColor);
		const float BarsMaxHalf = std::max(0.95f, VisualInnerH * 0.48f);
		const float BarsDotHalf = std::max(0.55f, std::min(BarsMaxHalf, BarW * 0.42f));
		float DrawW = SoftRounding ? BarW : std::max(PixelWidth, BarW * 0.82f);
		float SlotStep = BarW + Gap;
		float BarsOriginX = BarsStartX;
		float BarInsetX = (BarW - DrawW) * 0.5f;
		if(!SoftRounding && PixelWidth > 0.0f)
		{
			DrawW = std::max(PixelWidth, roundf(DrawW / PixelWidth) * PixelWidth);
			SlotStep = std::max(DrawW, roundf(SlotStep / PixelWidth) * PixelWidth);
			BarsOriginX = roundf(BarsStartX / PixelWidth) * PixelWidth;
			BarInsetX = roundf(((BarW - DrawW) * 0.5f) / PixelWidth) * PixelWidth;
		}
		const float BarRounding = SoftRounding ? (DrawW * 0.5f) : 0.0f;

		const std::array<float, CImpl::VISUALIZER_BARS> aVisualizerLevels = m_pImpl->VisualizerLevels();
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		for(int i = 0; i < NumBars; ++i)
		{
			const float Activity = std::clamp(aVisualizerLevels[i], 0.0f, 1.0f);
			const float HalfLen = BarsDotHalf + (BarsMaxHalf - BarsDotHalf) * Activity;
			const float FullH = HalfLen * 2.0f;
			const float BX = BarsOriginX + i * SlotStep + BarInsetX;
			float BY = BaseMidY - HalfLen;
			if(!CenterMode)
				BY = UpMode ? LaneY : (LaneY + LaneH - FullH);

			ColorRGBA BarColor = ResolveVisualizerBarColor(
				UseCoverVisualizerColor,
				StaticVisualizerColorMode,
				m_pImpl->m_HasCoverBarTint,
				m_pImpl->m_HasCoverTint,
				aVisualizerBarColors,
				i,
				ContentAlpha);
			Graphics()->SetColor(BarColor);
			Graphics()->DrawRectExt(BX, BY, DrawW, FullH, BarRounding, IGraphics::CORNER_ALL);
		}
		Graphics()->QuadsEnd();
		Graphics()->ClipDisable();
	}

	const float ControlsRenderT = ControlsT;
	CUIRect PrevRect;
	CUIRect PlayRect;
	CUIRect NextRect;
	{
		const float ButtonsPad = BottomPadX;
		const float ButtonGap = 1.15f * Scale * WidthScale;
		const float ButtonRowTop = ArtistRect.y + ArtistRect.h + 0.55f * Scale;
		const float ButtonRowBottom = View.y + View.h - 0.85f * Scale;
		const float ButtonRowH = std::max(4.8f * Scale * TextScale, ButtonRowBottom - ButtonRowTop);
		const float ButtonsAreaW = std::max(0.0f, View.w - ButtonsPad * 2.0f);
		const float ButtonW = std::max(0.0f, (ButtonsAreaW - ButtonGap * 2.0f) / 3.0f);
		const float ButtonH = std::min(ButtonRowH, 7.2f * Scale * TextScale);
		const float ButtonsY = ButtonRowTop + std::max(0.0f, (ButtonRowH - ButtonH) * 0.5f);
		PrevRect = {View.x + ButtonsPad, ButtonsY, ButtonW, ButtonH};
		PlayRect = {PrevRect.x + ButtonW + ButtonGap, ButtonsY, ButtonW, ButtonH};
		NextRect = {PlayRect.x + ButtonW + ButtonGap, ButtonsY, ButtonW, ButtonH};
	}
	const CUIRect UiPrevRect = HudToUiRect(PrevRect, UiScreen, Width, Height);
	const CUIRect UiPlayRect = HudToUiRect(PlayRect, UiScreen, Width, Height);
	const CUIRect UiNextRect = HudToUiRect(NextRect, UiScreen, Width, Height);
	const bool ControlsInteractive = AllowInteraction && ControlsT > 0.45f && BottomBandH > 1.0f * Scale;
	const bool Clicked = ControlsInteractive && (Ui()->MouseButtonClicked(0) || Input()->KeyPress(KEY_MOUSE_1));
	const float HitMargin = 1.8f * Scale;
	const float UiHitMargin = 1.8f * Scale * UiFontScale;
	const bool PrevHovered = ControlsInteractive && Snapshot.m_CanPrev &&
				 (IsPointInsideRect(PrevRect, MousePos, HitMargin) || IsPointInsideRect(UiPrevRect, UiMousePos, UiHitMargin));
	const bool PlayHovered = ControlsInteractive && Snapshot.m_CanPlayPause &&
				 (IsPointInsideRect(PlayRect, MousePos, HitMargin) || IsPointInsideRect(UiPlayRect, UiMousePos, UiHitMargin));
	const bool NextHovered = ControlsInteractive && Snapshot.m_CanNext &&
				 (IsPointInsideRect(NextRect, MousePos, HitMargin) || IsPointInsideRect(UiNextRect, UiMousePos, UiHitMargin));

	if(m_pImpl->m_pProviderThread)
	{
		if(Clicked && PrevHovered)
			m_pImpl->m_pProviderThread->SendCommand(EProviderCommand::PREVIOUS);
		if(Clicked && PlayHovered)
			m_pImpl->m_pProviderThread->SendCommand(EProviderCommand::PLAY_PAUSE);
		if(Clicked && NextHovered)
			m_pImpl->m_pProviderThread->SendCommand(EProviderCommand::NEXT);
	}

	const CUIRect UiTextArea = HudToUiRect(LayoutTextArea, UiScreen, Width, Height);
	const CUIRect UiTitleRect = HudToUiRect(TitleRect, UiScreen, Width, Height);
	const CUIRect UiArtistRect = HudToUiRect(ArtistRect, UiScreen, Width, Height);

	SLabelProperties Props;
	Props.m_EllipsisAtEnd = true;
	Props.m_MaxWidth = UiTextArea.w;

	CUIRect BelowTimerHud{};
	std::string BelowTimerText;
	bool ShowBelowGameTimer = false;
	const bool ShowLyricsTimer = DrawLyricsTimerTab;
	if(ShowLyricsTimer)
	{
		ShowBelowGameTimer = GameTimer.m_Valid;
		BelowTimerText = ShowBelowGameTimer ? GameTimer.m_Text : FormatMusicPositionMs((int64_t)PositionMs);
		const float TabW = ForcePreview ? std::min(View.w * 0.45f, LyricsBelowTimerFont(Scale, TextScale) * 6.5f) : std::max(LyricsTimerTabW, 1.0f);
		BelowTimerHud = MakeLyricsTimerTabRect(LyricsTimerCenterX - TabW * 0.5f, View.y + View.h, TabW, LyricsTimerFooterH);
	}
	if(!ForcePreview)
		m_pImpl->m_HudReservation.m_ShowsGameTimer = ShowGameTimer || ShowBelowGameTimer;

	Ui()->MapScreen();
	const float UiTitleFont = TitleFont * UiFontScale;
	if(ShowLyricsLine)
	{
		m_pImpl->m_Lyrics.Render(TextRender(), Ui(), UiTitleRect, UiTitleFont, Delta);
	}
	else
	{
		ColorRGBA TitleColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f).WithAlpha(0.98f);
		if(ShowGameTimer && GameTimer.m_Warning)
			TitleColor = ColorRGBA(1.0f, 0.25f, 0.25f, GameTimer.m_Blink ? 0.5f : 1.0f);
		TextRender()->TextColor(TitleColor);
		const float TitleWidth = TextRender()->TextWidth(UiTitleFont, Title.c_str(), -1, -1.0f);
		if(ShowGameTimer)
		{
			if(CompactMiniLayout)
			{
				if(TitleWidth > UiTitleRect.w)
				{
					CUIRect ClipRect = UiTitleRect;
					Ui()->ClipEnable(&ClipRect);
					const float CenteredX = ClipRect.x + (ClipRect.w - TitleWidth) * 0.5f;
					TextRender()->Text(CenteredX, ClipRect.y + (ClipRect.h - UiTitleFont) * 0.5f, UiTitleFont, Title.c_str(), -1.0f);
					Ui()->ClipDisable();
				}
				else
				{
					TextRender()->Text(UiTitleRect.x + (UiTitleRect.w - TitleWidth) * 0.5f, UiTitleRect.y + (UiTitleRect.h - UiTitleFont) * 0.5f, UiTitleFont, Title.c_str(), -1.0f);
				}
			}
			else if(TitleWidth > UiTitleRect.w)
			{
				CUIRect ClipRect = UiTitleRect;
				Ui()->ClipEnable(&ClipRect);
				const float RightAlignedX = ClipRect.x + ClipRect.w - TitleWidth;
				TextRender()->Text(RightAlignedX, ClipRect.y + (ClipRect.h - UiTitleFont) * 0.5f, UiTitleFont, Title.c_str(), -1.0f);
				Ui()->ClipDisable();
			}
			else
			{
				TextRender()->Text(UiTitleRect.x + UiTitleRect.w - TitleWidth, UiTitleRect.y + (UiTitleRect.h - UiTitleFont) * 0.5f, UiTitleFont, Title.c_str(), -1.0f);
			}
		}
		else
		{
			const float ScrollThreshold = UiTitleRect.w - 2.0f * UiFontScale;
			if(TitleWidth > ScrollThreshold)
			{
				CUIRect ClipRect = UiTitleRect;
				Ui()->ClipEnable(&ClipRect);
				const float Overflow = TitleWidth - ClipRect.w;
				const float PauseTime = 0.65f;
				const float TravelTime = std::max(1.4f, Overflow / std::max(18.0f * UiFontScale, 1.0f));
				const float Segment = TravelTime + PauseTime;
				const float Cycle = Segment * 2.0f;
				const float T = fmodf((float)(time_get() / (double)time_freq()), Cycle);
				float Offset = 0.0f;
				if(T < Segment)
				{
					const float MoveT = std::clamp((T - PauseTime) / std::max(TravelTime, 0.001f), 0.0f, 1.0f);
					Offset = -Overflow * EaseInOutCubic(MoveT);
				}
				else
				{
					const float BackT = T - Segment;
					const float MoveT = std::clamp((BackT - PauseTime) / std::max(TravelTime, 0.001f), 0.0f, 1.0f);
					Offset = -Overflow * (1.0f - EaseInOutCubic(MoveT));
				}
				TextRender()->Text(ClipRect.x + Offset, ClipRect.y + (ClipRect.h - UiTitleFont) * 0.5f, UiTitleFont, Title.c_str(), -1.0f);
				Ui()->ClipDisable();
			}
			else
			{
				Ui()->DoLabel(&UiTitleRect, Title.c_str(), UiTitleFont, TEXTALIGN_MC, Props);
			}
		}
	}
	if(LyricsEnabled && ShowLyricsTimer)
	{
		const CUIRect UiBelowTimer = HudToUiRect(BelowTimerHud, UiScreen, Width, Height);
		const float BelowFontUi = LyricsBelowTimerFont(Scale, TextScale) * UiFontScale;
		const float HeightT = std::clamp(LyricsTimerFooterH / std::max(0.001f, LyricsBelowTimerBlockHeight(Scale, TextScale)), 0.0f, 1.0f);
		ColorRGBA BelowColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.92f * HeightT);
		if(ShowBelowGameTimer && GameTimer.m_Warning)
			BelowColor = ColorRGBA(1.0f, 0.25f, 0.25f, (GameTimer.m_Blink ? 0.5f : 1.0f) * HeightT);
		TextRender()->TextColor(BelowColor);
		const float BelowWidth = TextRender()->TextWidth(BelowFontUi, BelowTimerText.c_str(), -1, -1.0f);
		TextRender()->Text(
			UiBelowTimer.x + (UiBelowTimer.w - BelowWidth) * 0.5f,
			UiBelowTimer.y + (UiBelowTimer.h - BelowFontUi) * 0.5f,
			BelowFontUi,
			BelowTimerText.c_str(),
			-1.0f);
	}
	if(ShowArtist)
	{
		SLabelProperties ArtistProps = Props;
		ArtistProps.m_MaxWidth = UiArtistRect.w;
		TextRender()->TextColor(MixColor(Palette.m_Light, ColorRGBA(0.78f, 0.81f, 0.86f, 1.0f), 0.35f).WithAlpha(0.94f * TextT));
		Ui()->DoLabel(&UiArtistRect, Artist.c_str(), ArtistFont * UiFontScale, TEXTALIGN_MC, ArtistProps);
	}
	if(ControlsRenderT > 0.001f && BottomBandH > 1.0f * Scale)
	{
		auto RenderButtonIcon = [&](const CUIRect &Rect, const char *pIcon, bool Enabled, bool Hovered) {
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			ColorRGBA IconColor = Enabled ? MixColor(ColorRGBA(0.90f, 0.92f, 0.96f, 1.0f), ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), Hovered ? 0.65f : 0.0f) : ColorRGBA(0.46f, 0.49f, 0.54f, 1.0f);
			IconColor.a = Enabled ? ControlsRenderT * (Hovered ? 1.0f : 0.88f) : ControlsRenderT * 0.72f;
			TextRender()->TextColor(IconColor);
			const float IconScale = Hovered ? 0.98f : 0.92f;
			Ui()->DoLabel(&Rect, pIcon, Rect.h * IconScale, TEXTALIGN_MC);
			TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		};
		RenderButtonIcon(UiPrevRect, FontIcon::BACKWARD_STEP, Snapshot.m_CanPrev, PrevHovered);
		RenderButtonIcon(UiPlayRect, Snapshot.m_PlaybackState == EMusicPlaybackState::PLAYING ? FontIcon::PAUSE : FontIcon::PLAY, Snapshot.m_CanPlayPause, PlayHovered);
		RenderButtonIcon(UiNextRect, FontIcon::FORWARD_STEP, Snapshot.m_CanNext, NextHovered);
	}

	Graphics()->MapScreenToSize(Width, Height);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
}

float MusicPlayerLegacyHudAnchorOffsetCanvasX(ITextRender *pTextRender, int LayoutScale, float HudWidth, float TextScale, bool *pOutReady)
{
	if(pOutReady)
		*pOutReady = false;
	if(!pTextRender)
		return 0.0f;

	const float Width = std::max(HudWidth, 1.0f);
	const float Scale = std::clamp(LayoutScale / 100.0f, 0.25f, 3.0f);
	const float WidthScale = Width / std::max(HudLayout::CANVAS_WIDTH, 0.001f);
	const float TitleFont = 6.0f * Scale * TextScale;
	const float PositionTextSlotWidth = ComputeStableMiniPositionTextSlotWidth(pTextRender, TitleFont, Scale, WidthScale);
	if(PositionTextSlotWidth < TitleFont * 2.0f)
		return 0.0f;

	const int NumBars = MusicPlayerVisualizerColumns();
	const float BarGaps = (float)std::max(0, NumBars - 1);
	const float MiniVisualW = (0.82f * 2.0f + NumBars * 1.65f + BarGaps * 0.88f) * Scale * WidthScale;
	const float CompactH = std::max(9.0f * Scale, TitleFont + 3.0f * Scale);
	const float ArtSize = std::max(0.0f, CompactH - 1.7f * Scale);
	const float CompactW = std::min(Width, std::max(18.0f * Scale * WidthScale,
						       (2.35f * 2.0f + 1.25f + 1.35f) * Scale * WidthScale + PositionTextSlotWidth + MiniVisualW + ArtSize));
	const float ExpandedArtSize = std::min(25.0f * Scale - 1.6f * Scale, 15.4f * Scale);
	const float ExpandedVisualW = (0.15f * 2.0f + NumBars * 1.55f + BarGaps * 1.10f + 1.6f) * Scale * WidthScale;
	const float ExpandedTextLeftInset = (1.7f + 1.25f) * Scale * WidthScale + ExpandedArtSize;
	const float ExpandedTextRightInset = 3.1f * Scale * WidthScale + ExpandedVisualW;
	float AnchorExpandedW = std::max(104.0f * Scale * WidthScale, PositionTextSlotWidth + 2.0f * std::max(ExpandedTextLeftInset, ExpandedTextRightInset));
	AnchorExpandedW = std::min(Width, std::max(CompactW, AnchorExpandedW));

	if(pOutReady)
		*pOutReady = true;
	return 0.5f * (AnchorExpandedW - CompactW) * (HudLayout::CANVAS_WIDTH / Width);
}
