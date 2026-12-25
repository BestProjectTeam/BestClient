#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_STARTUP_ANIMATION_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_STARTUP_ANIMATION_H

#include <base/detect.h>

class IGraphics;
class IStorage;
struct SDL_Window;

namespace BestClientStartup
{
#if defined(CONF_FAMILY_WINDOWS) || (defined(CONF_PLATFORM_LINUX) && defined(BC_STARTUP_X11))
	bool Supported();
	bool Start(IStorage *pStorage, int DisplayIndex);
	void Attach(SDL_Window *pWindow);
	void Loading(float Progress);
	bool Active();
	bool Hidden();
	void Stage(const char *pName);
	void OnFrame(IGraphics *pGraphics);
	void Stop();
#else
	inline bool Supported() { return false; }
	inline bool Start(IStorage *, int) { return false; }
	inline void Attach(SDL_Window *) {}
	inline void Loading(float) {}
	inline bool Active() { return false; }
	inline bool Hidden() { return false; }
	inline void Stage(const char *) {}
	inline void OnFrame(IGraphics *) {}
	inline void Stop() {}
#endif
}

#endif
