#ifndef ENGINE_SHARED_BESTCLIENT_CLIENT_MARKER_H
#define ENGINE_SHARED_BESTCLIENT_CLIENT_MARKER_H

#include <cstdint>

constexpr bool BestClientHasRushieMarker(int ColorBody, int ColorFeet)
{
	return (std::uint32_t(ColorBody) >> 24) == 4 && (std::uint32_t(ColorFeet) >> 24) == 0;
}

#endif
