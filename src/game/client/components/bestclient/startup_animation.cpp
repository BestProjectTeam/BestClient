#include "startup_animation.h"

#if defined(CONF_FAMILY_WINDOWS) || (defined(CONF_PLATFORM_LINUX) && defined(BC_STARTUP_X11))
#include <base/io.h>
#include <base/log.h>
#include <base/math.h>
#include <base/time.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#if defined(CONF_FAMILY_WINDOWS)
#undef NOGDI
#endif
#include <SDL.h>
#include <SDL_syswm.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#if defined(BC_STARTUP_X11)
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#endif

using namespace std::chrono_literals;

namespace
{
	class CSplash
	{
#if defined(CONF_FAMILY_WINDOWS)
		HWND m_Splash = nullptr;
		HDC m_Dc = nullptr;
		HBITMAP m_Bitmap = nullptr;
#else
		Display *m_pDisplay = nullptr;
		Window m_Splash = None;
		XImage *m_pImage = nullptr;
		Atom m_Opacity = None;
#endif
		uint32_t *m_pPixels = nullptr;
		std::vector<uint32_t> m_vDark;
		std::vector<uint32_t> m_vColor;
		int m_Size = 0;

		void PreparePixels(const uint8_t *pImage)
		{
			const size_t Pixels = size_t(m_Size) * m_Size;
			m_vDark.resize(Pixels);
			m_vColor.resize(Pixels);
			const int Rim = std::max(1, m_Size / 45);
			int aOffsets[16];
			for(int k = 0; k < 16; ++k)
			{
				const float Angle = k * pi / 8.0f;
				aOffsets[k] = (int)std::round(std::sin(Angle) * Rim) * m_Size + (int)std::round(std::cos(Angle) * Rim);
			}
			for(int y = Rim; y < m_Size - Rim; ++y)
			{
				for(int x = Rim; x < m_Size - Rim; ++x)
				{
					const int Index = y * m_Size + x;
					const uint8_t *p = pImage + 4 * Index;
					const int Alpha = p[3];
					int Outer = Alpha;
					if(Alpha < 255)
					{
						for(int Offset : aOffsets)
							Outer = std::max(Outer, (int)pImage[4 * (Index + Offset) + 3]);
					}
					auto Pixel = [&](int Red, int Green, int Blue) {
						const int Border = Outer - Alpha;
						return (uint32_t(Outer) << 24) | ((Red * Alpha + 22 * Border) / 255 << 16) |
						       ((Green * Alpha + 23 * Border) / 255 << 8) | ((Blue * Alpha + 30 * Border) / 255);
					};
					m_vDark[Index] = Pixel(48, 49, 55);
					m_vColor[Index] = Pixel(p[0], p[1], p[2]);
				}
			}
		}

		void Fill(float Progress, float Phase)
		{
			const float Center = m_Size * (0.9375f - 0.875f * Progress);
			const float Amplitude = 0.03f * m_Size;
			const int Top = (int)(Center - Amplitude);
			const int Bottom = (int)(Center + Amplitude) + 1;
			const size_t BottomOffset = size_t(Bottom) * m_Size;
			std::memcpy(m_pPixels, m_vDark.data(), size_t(Top) * m_Size * sizeof(uint32_t));
			std::memcpy(m_pPixels + BottomOffset, m_vColor.data() + BottomOffset, (m_vColor.size() - BottomOffset) * sizeof(uint32_t));
			for(int x = 0; x < m_Size; ++x)
			{
				const float Level = Center + Amplitude * std::sin(10.75f * x / m_Size - Phase);
				for(int y = Top; y < Bottom; ++y)
				{
					const int Index = y * m_Size + x;
					m_pPixels[Index] = y < (int)Level ? m_vDark[Index] : m_vColor[Index];
				}
				const int Edge = (int)Level * m_Size + x;
				const int Weight = (int)((Level - (int)Level) * 256);
				uint32_t Pixel = m_vDark[Edge] & 0xff000000;
				for(int Shift = 0; Shift < 24; Shift += 8)
				{
					const int Dark = (m_vDark[Edge] >> Shift) & 255;
					const int Color = (m_vColor[Edge] >> Shift) & 255;
					Pixel |= ((Dark * Weight + Color * (256 - Weight)) >> 8) << Shift;
				}
				m_pPixels[Edge] = Pixel;
			}
		}

		bool Draw(uint8_t Opacity)
		{
#if defined(CONF_FAMILY_WINDOWS)
			POINT Source{};
			SIZE Size{m_Size, m_Size};
			BLENDFUNCTION Blend{AC_SRC_OVER, 0, Opacity, AC_SRC_ALPHA};
			return UpdateLayeredWindow(m_Splash, nullptr, nullptr, &Size, m_Dc, &Source, 0, &Blend, ULW_ALPHA) != FALSE;
#else
			const unsigned long Alpha = Opacity * 0x01010101UL;
			XChangeProperty(m_pDisplay, m_Splash, m_Opacity, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<const unsigned char *>(&Alpha), 1);
			XPutImage(m_pDisplay, m_Splash, DefaultGC(m_pDisplay, DefaultScreen(m_pDisplay)), m_pImage, 0, 0, 0, 0, m_Size, m_Size);
			XFlush(m_pDisplay);
			return true;
#endif
		}

	public:
		~CSplash()
		{
#if defined(CONF_FAMILY_WINDOWS)
			if(m_Splash)
				DestroyWindow(m_Splash);
			if(m_Dc)
				DeleteDC(m_Dc);
			if(m_Bitmap)
				DeleteObject(m_Bitmap);
#else
			if(m_pImage)
				XDestroyImage(m_pImage);
			if(m_pDisplay)
				XCloseDisplay(m_pDisplay);
#endif
		}

		bool Create(CImageInfo &Image, const SDL_Rect &Bounds)
		{
			m_Size = std::clamp(std::min(Bounds.w, Bounds.h) * 28 / 100, 64, 768);
			ResizeImage(Image, m_Size, m_Size);
			PreparePixels(Image.m_pData);

#if defined(CONF_FAMILY_WINDOWS)
			BITMAPINFO Info{};
			Info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			Info.bmiHeader.biWidth = m_Size;
			Info.bmiHeader.biHeight = -m_Size;
			Info.bmiHeader.biPlanes = 1;
			Info.bmiHeader.biBitCount = 32;
			m_Dc = CreateCompatibleDC(nullptr);
			if(!m_Dc)
				return false;
			void *pPixels = nullptr;
			m_Bitmap = CreateDIBSection(m_Dc, &Info, DIB_RGB_COLORS, &pPixels, nullptr, 0);
			if(!m_Bitmap || !SelectObject(m_Dc, m_Bitmap))
				return false;
			m_pPixels = static_cast<uint32_t *>(pPixels);
			m_Splash = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
				L"STATIC", L"", WS_POPUP, Bounds.x + (Bounds.w - m_Size) / 2, Bounds.y + (Bounds.h - m_Size) / 2,
				m_Size, m_Size, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
#else
			m_pDisplay = XOpenDisplay(nullptr);
			if(!m_pDisplay)
				return false;
			const int XScreenIndex = DefaultScreen(m_pDisplay);
			Visual *pVisual = DefaultVisual(m_pDisplay, XScreenIndex);
			const int Depth = DefaultDepth(m_pDisplay, XScreenIndex);
			int Major, Minor;
			if(!XShapeQueryVersion(m_pDisplay, &Major, &Minor) || (Major == 1 && Minor < 1) || Depth != 24 ||
				pVisual->red_mask != 0xff0000 || pVisual->green_mask != 0xff00 || pVisual->blue_mask != 0xff)
				return false;
			m_pImage = XCreateImage(m_pDisplay, pVisual, Depth, ZPixmap, 0, nullptr, m_Size, m_Size, 32, 0);
			if(!m_pImage || m_pImage->bits_per_pixel != 32 || m_pImage->bytes_per_line != m_Size * 4)
				return false;
			m_pImage->data = static_cast<char *>(std::malloc(size_t(m_Size) * m_pImage->bytes_per_line));
			if(!m_pImage->data)
				return false;
			m_pPixels = reinterpret_cast<uint32_t *>(m_pImage->data);
			XSetWindowAttributes Attributes{};
			Attributes.override_redirect = True;
			m_Splash = XCreateWindow(m_pDisplay, RootWindow(m_pDisplay, XScreenIndex), Bounds.x + (Bounds.w - m_Size) / 2,
				Bounds.y + (Bounds.h - m_Size) / 2, m_Size, m_Size, 0, Depth, InputOutput, pVisual, CWOverrideRedirect, &Attributes);
			m_Opacity = XInternAtom(m_pDisplay, "_NET_WM_WINDOW_OPACITY", False);
			std::vector<XRectangle> vShape;
			for(int y = 0; y < m_Size; ++y)
			{
				int x = 0;
				while(x < m_Size)
				{
					while(x < m_Size && m_vDark[y * m_Size + x] < 0x80000000u)
						++x;
					const int Begin = x;
					while(x < m_Size && m_vDark[y * m_Size + x] >= 0x80000000u)
						++x;
					if(x > Begin)
						vShape.push_back({(short)Begin, (short)y, (unsigned short)(x - Begin), 1});
				}
			}
			if(vShape.empty())
				return false;
			XShapeCombineRectangles(m_pDisplay, m_Splash, ShapeBounding, 0, 0, vShape.data(), (int)vShape.size(), ShapeSet, YXBanded);
			XShapeCombineRectangles(m_pDisplay, m_Splash, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
#endif
			if(!m_Splash)
				return false;
			std::memcpy(m_pPixels, m_vDark.data(), m_vDark.size() * sizeof(uint32_t));
			if(!Draw(0))
				return false;
#if defined(CONF_FAMILY_WINDOWS)
			ShowWindow(m_Splash, SW_SHOWNOACTIVATE);
#else
			XMapRaised(m_pDisplay, m_Splash);
			XFlush(m_pDisplay);
#endif
			return true;
		}

		bool Animate(const std::stop_token &Stop, const std::atomic<float> &Loading, std::atomic<bool> &Filled)
		{
			const auto Start = time_get_nanoseconds();
			auto Last = Start + 180ms;
			float Progress = 0.0f;
			float Phase = 0.0f;
			while(!Stop.stop_requested())
			{
#if defined(CONF_FAMILY_WINDOWS)
				MSG Message;
				while(PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
				{
					if(Message.message == WM_QUIT)
						return false;
					DispatchMessageW(&Message);
				}
#endif

				const auto Now = time_get_nanoseconds();
				if(Now < Start + 180ms)
				{
					if(!Draw((uint8_t)(255 * ((Now - Start) / 180.0ms))))
						return false;
				}
				else if(Progress < 1.0f)
				{
					const float Step = std::min((float)((Now - Last) / 760.0ms), 0.04f);
					Last = Now;
					const float Target = Loading.load();
					const float Limit = Target >= 1.0f ? 1.0f : 0.77f + 0.16f * Target;
					const float Speed = Target >= 1.0f ? 1.0f : std::clamp((Limit - Progress) * 3.0f, 0.0f, 1.0f);
					Progress = std::min(Progress + Step * Speed, 1.0f);
					Phase += Step * (3.0f + 4.0f * Speed);
					Fill(Progress, Phase);
					if(!Draw(255))
						return false;
					if(Progress >= 1.0f)
						Filled = true;
				}
				std::this_thread::sleep_for(8333us - (time_get_nanoseconds() - Now));
			}
			return true;
		}
	};

	class CStartupAnimation
	{
		std::atomic<float> m_Loading{0.0f};
		std::atomic<bool> m_Failed{false};
		std::atomic<bool> m_Filled{false};
		std::chrono::nanoseconds m_LastFrame{};
		std::chrono::nanoseconds m_Reveal{};
		std::jthread m_Thread;

#if defined(CONF_FAMILY_WINDOWS)
		bool PrepareWindow()
		{
			m_WindowMode = SDL_GetWindowFlags(m_pWindow) & (SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_BORDERLESS);
			if(m_WindowMode & SDL_WINDOW_FULLSCREEN)
			{
				SDL_DisplayMode Mode;
				if(SDL_GetWindowDisplayMode(m_pWindow, &Mode) != 0)
					return false;
				if(SDL_SetWindowFullscreen(m_pWindow, 0) != 0)
					return false;
				int Width, Height;
				SDL_GetWindowSize(m_pWindow, &Width, &Height);
				if(Width != Mode.w || Height != Mode.h)
				{
					SDL_SetWindowSize(m_pWindow, Mode.w, Mode.h);
					const int Center = SDL_WINDOWPOS_CENTERED_DISPLAY(g_Config.m_GfxScreen);
					SDL_SetWindowPosition(m_pWindow, Center, Center);
				}
			}
			if(m_WindowMode & SDL_WINDOW_BORDERLESS)
				SDL_SetWindowBordered(m_pWindow, SDL_TRUE);
			return true;
		}
#endif

		bool ClipWindow(float Progress) const
		{
#if defined(CONF_FAMILY_WINDOWS)
			RECT Rect;
			if(!GetWindowRect(m_Game, &Rect))
				return false;
			RECT Area{0, 0, Rect.right - Rect.left, Rect.bottom - Rect.top};
			if(m_WindowMode)
			{
				POINT Origin{};
				if(!GetClientRect(m_Game, &Area) || !ClientToScreen(m_Game, &Origin))
					return false;
				OffsetRect(&Area, Origin.x - Rect.left, Origin.y - Rect.top);
			}
			const int X = (Area.right - Area.left) / 2;
			const int Y = (Area.bottom - Area.top) / 2;
#else
			int Width, Height;
			SDL_GetWindowSize(m_pWindow, &Width, &Height);
			const int X = Width / 2;
			const int Y = Height / 2;
#endif
			const int Radius = std::max(1, (int)std::ceil(std::hypot(X, Y) * Progress));
#if defined(CONF_FAMILY_WINDOWS)
			const int CenterX = Area.left + X;
			const int CenterY = Area.top + Y;
			HRGN Region = CreateEllipticRgn(CenterX - Radius, CenterY - Radius, CenterX + Radius, CenterY + Radius);
			if(!Region)
				return false;
			if(m_WindowMode)
			{
				HRGN Bounds = CreateRectRgnIndirect(&Area);
				const bool Clipped = Bounds && CombineRgn(Region, Region, Bounds, RGN_AND) != ERROR;
				if(Bounds)
					DeleteObject(Bounds);
				if(!Clipped)
				{
					DeleteObject(Region);
					return false;
				}
			}
			if(SetWindowRgn(m_Game, Region, TRUE))
				return true;
			DeleteObject(Region);
			return false;
#else
			std::vector<XRectangle> vRows;
			vRows.reserve(Height);
			for(int y = std::max(0, Y - Radius); y < std::min(Height, Y + Radius); ++y)
			{
				const int Half = (int)std::sqrt((double)Radius * Radius - (double)(Y - y) * (Y - y));
				const int Left = std::max(0, X - Half);
				const int Right = std::min(Width, X + Half + 1);
				vRows.push_back({(short)Left, (short)y, (unsigned short)(Right - Left), 1});
			}
			XShapeCombineRectangles(m_pDisplay, m_Game, ShapeBounding, 0, 0, vRows.data(), (int)vRows.size(), ShapeSet, YXBanded);
			XFlush(m_pDisplay);
			return true;
#endif
		}

	public:
		SDL_Window *m_pWindow = nullptr;
#if defined(CONF_FAMILY_WINDOWS)
		HWND m_Game = nullptr;
		Uint32 m_WindowMode = 0;
#else
		Display *m_pDisplay = nullptr;
		Window m_Game = None;
#endif

		~CStartupAnimation()
		{
#if defined(CONF_FAMILY_WINDOWS)
			if(m_WindowMode & SDL_WINDOW_BORDERLESS)
				SDL_SetWindowBordered(m_pWindow, SDL_FALSE);
			if((m_WindowMode & SDL_WINDOW_FULLSCREEN) && SDL_SetWindowFullscreen(m_pWindow, m_WindowMode & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0)
				log_error("startup", "Failed to restore fullscreen: %s", SDL_GetError());
			if(m_LastFrame != 0ns)
				SetWindowRgn(m_Game, nullptr, TRUE);
#else
			if(m_LastFrame == 0ns)
				return;
			XShapeCombineMask(m_pDisplay, m_Game, ShapeBounding, 0, 0, None, ShapeSet);
			XFlush(m_pDisplay);
#endif
		}

		bool Hidden() const
		{
			return m_LastFrame == 0ns;
		}

		void Loading(float Progress)
		{
			if(m_Loading < 1.0f)
				m_Loading = std::clamp(Progress, 0.0f, 0.99f);
		}

		bool Start(IStorage *pStorage, int DisplayIndex)
		{
			SDL_Rect Bounds;
			if(SDL_GetDisplayBounds(DisplayIndex, &Bounds) != 0)
				return false;
			const char *pPath = "BestClient/startup.png";
			CImageInfo Image;
			int Incompatible;
			if(!CImageLoader::LoadPng(pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL), pPath, Image, Incompatible) ||
				Image.m_Format != CImageInfo::FORMAT_RGBA || Image.m_Width != Image.m_Height)
				return false;

			m_Thread = std::jthread([this, Bounds, SplashImage = std::move(Image)](const std::stop_token &Stop) mutable {
				CSplash Splash;
				if(!Splash.Create(SplashImage, Bounds) || !Splash.Animate(Stop, m_Loading, m_Filled))
					m_Failed = true;
			});
			return true;
		}

		bool Update(IGraphics *pGraphics)
		{
			if(m_Failed)
				return false;
			if(m_LastFrame == 0ns)
			{
				if(m_Loading < 1.0f)
				{
					m_Loading = 1.0f;
					BestClientStartup::Stage("first frame submitted");
				}
				if(!m_Filled)
					return true;
				pGraphics->WaitForIdle();
#if defined(CONF_FAMILY_WINDOWS)
				if(!PrepareWindow())
					return false;
#endif
				if(!ClipWindow(0.0f))
					return false;
				SDL_ShowWindow(m_pWindow);
				m_LastFrame = time_get_nanoseconds();
				return true;
			}

			if(m_Reveal == 0ns)
			{
				pGraphics->WaitForIdle();
				m_Thread.request_stop();
				BestClientStartup::Stage("menu reveal");
			}
			const auto Now = time_get_nanoseconds();
			m_Reveal += std::min<std::chrono::nanoseconds>(Now - m_LastFrame, 16ms);
			m_LastFrame = Now;
			if(m_Reveal >= 200ms)
			{
				BestClientStartup::Stage("menu visible");
				return false;
			}
			return ClipWindow((float)(m_Reveal / 200.0ms));
		}
	};

	std::unique_ptr<CStartupAnimation> s_pAnimation;
}

bool BestClientStartup::Supported()
{
#if defined(CONF_FAMILY_WINDOWS)
	return true;
#elif defined(SDL_VIDEO_DRIVER_X11)
	const char *pDriver = SDL_GetCurrentVideoDriver();
	if(!pDriver || std::strcmp(pDriver, "x11") != 0)
		return false;

	const char *pWaylandDisplay = std::getenv("WAYLAND_DISPLAY");
	const char *pWaylandSocket = std::getenv("WAYLAND_SOCKET");
	const char *pSessionType = std::getenv("XDG_SESSION_TYPE");
	const bool WaylandSession = (pWaylandDisplay && *pWaylandDisplay) || (pWaylandSocket && *pWaylandSocket) ||
				    (pSessionType && SDL_strcasecmp(pSessionType, "wayland") == 0);
	return !WaylandSession;
#else
	return false;
#endif
}

bool BestClientStartup::Start(IStorage *pStorage, int DisplayIndex)
{
	if(!g_Config.m_BcAnimations || !g_Config.m_BcStartupAnimation || !Supported())
		return false;
	if(!s_pAnimation)
	{
		auto pAnimation = std::make_unique<CStartupAnimation>();
		if(!pAnimation->Start(pStorage, DisplayIndex))
			return false;
		s_pAnimation = std::move(pAnimation);
	}
	return true;
}

void BestClientStartup::Attach(SDL_Window *pWindow)
{
	if(!s_pAnimation)
		return;
	SDL_SysWMinfo Info{};
	SDL_VERSION(&Info.version);
	if(SDL_GetWindowWMInfo(pWindow, &Info))
	{
#if defined(CONF_FAMILY_WINDOWS)
		if(Info.subsystem == SDL_SYSWM_WINDOWS)
		{
			s_pAnimation->m_Game = Info.info.win.window;
			s_pAnimation->m_pWindow = pWindow;
			return;
		}
#elif defined(SDL_VIDEO_DRIVER_X11)
		int EventBase, ErrorBase;
		if(Info.subsystem == SDL_SYSWM_X11 && XShapeQueryExtension(Info.info.x11.display, &EventBase, &ErrorBase))
		{
			s_pAnimation->m_pDisplay = Info.info.x11.display;
			s_pAnimation->m_Game = Info.info.x11.window;
			s_pAnimation->m_pWindow = pWindow;
			return;
		}
#endif
	}
	Stop();
	SDL_ShowWindow(pWindow);
}

void BestClientStartup::Loading(float Progress)
{
	if(s_pAnimation)
		s_pAnimation->Loading(Progress);
}

bool BestClientStartup::Active()
{
	return s_pAnimation != nullptr;
}

bool BestClientStartup::Hidden()
{
	return s_pAnimation && s_pAnimation->Hidden();
}

void BestClientStartup::Stage(const char *pName)
{
	static std::chrono::nanoseconds s_Last{};
	const auto Now = time_get_nanoseconds();
	log_debug("startup", "%s: %.0f ms (total %.0f ms)", pName, (double)((Now - s_Last) / 1.0ms), (double)(Now / 1.0ms));
	s_Last = Now;
}

void BestClientStartup::OnFrame(IGraphics *pGraphics)
{
	if(s_pAnimation && !s_pAnimation->Update(pGraphics))
	{
#if defined(CONF_FAMILY_WINDOWS)
		if(s_pAnimation->m_WindowMode)
			pGraphics->WaitForIdle();
#endif
		Stop();
	}
}

void BestClientStartup::Stop()
{
	SDL_Window *pWindow = s_pAnimation ? s_pAnimation->m_pWindow : nullptr;
	s_pAnimation.reset();
	if(pWindow && (SDL_GetWindowFlags(pWindow) & SDL_WINDOW_HIDDEN))
		SDL_ShowWindow(pWindow);
}
#endif
