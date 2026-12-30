/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_PLATFORM_SUPPORT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_PLATFORM_SUPPORT_H

#include <base/detect.h>

namespace BestClientPlatform
{
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS)
	inline constexpr bool MOBILE = true;
#else
	inline constexpr bool MOBILE = false;
#endif
}

#endif
