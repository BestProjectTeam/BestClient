#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_MUSIC_PLAYER_PROVIDER_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_MUSIC_PLAYER_PROVIDER_H

#include "visualizer/types.h"

#include <base/detect.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace BestClientMusic
{
	constexpr size_t MUSIC_ART_MAX_BYTES = 8ull * 1024ull * 1024ull;

	enum class EMusicPlaybackState
	{
		STOPPED,
		PAUSED,
		PLAYING,
	};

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

	class IMusicPlaybackProvider
	{
	public:
		virtual ~IMusicPlaybackProvider() = default;

		virtual bool Poll(SNowPlayingSnapshot &Out) = 0;
		virtual void Previous() = 0;
		virtual void PlayPause() = 0;
		virtual void Next() = 0;
	};

#if defined(CONF_PLATFORM_MACOS)
	std::unique_ptr<IMusicPlaybackProvider> CreateMacNowPlayingProvider();
#endif
}

#endif
