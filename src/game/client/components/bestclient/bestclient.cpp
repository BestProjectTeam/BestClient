/* Copyright © 2026 BestProject Team */
#include "bestclient.h"

#include "audio_pack.h"
#include "chat_qol.h"
#include "clientindicator/version_label.h"
#include "http_json.h"
#include "platform_support.h"

#include <base/color.h>
#include <base/fs.h>
#include <base/io.h>
#include <base/log.h>
#include <base/process.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client/updater.h>
#include <engine/console.h>
#include <engine/editor.h>
#include <engine/friends.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/input.h>
#include <engine/shared/bestclient_client_marker.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>
#include <engine/shared/protocol.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/components/bestclient/fx/own_tee.h>
#include <game/client/components/bestclient/ui_theme/style.h>
#include <game/client/components/mapimages.h>
#include <game/client/components/menus.h>
#include <game/client/components/skins.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#if defined(CONF_PLATFORM_LINUX) && defined(SDL_VIDEO_DRIVER_X11)
#include <engine/client/backend_sdl.h>

#include <X11/Xlib.h>
#include <langinfo.h>

#include <clocale>
#include <cstdlib>
#undef Status
#endif
#if defined(CONF_FAMILY_UNIX) && !defined(CONF_PLATFORM_ANDROID)
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#endif

#if defined(CONF_PLATFORM_LINUX) && defined(SDL_VIDEO_DRIVER_X11)
static const char *FindX11LocaleFallback()
{
	for(const char *pName : {"", "C.UTF-8", "en_US.UTF-8"})
	{
		locale_t Locale = newlocale(LC_ALL_MASK, pName, nullptr);
		if(!Locale)
			continue;
		const bool Utf8 = str_comp_nocase(nl_langinfo_l(CODESET, Locale), "UTF-8") == 0;
		freelocale(Locale);
		if(Utf8)
			return *pName ? pName : nullptr;
	}
	return nullptr;
}

static bool IsX11InputMethodMissing(const char *pModifiers)
{
	const char *pMethod = str_startswith(pModifiers, "@im=");
	if(!pMethod || !*pMethod || str_comp(pMethod, "none") == 0 || str_comp(pMethod, "local") == 0)
		return false;

	void *pX11 = SDL_LoadObject("libX11.so.6");
	if(!pX11)
		return false;
	const auto InitThreads = reinterpret_cast<decltype(&XInitThreads)>(SDL_LoadFunction(pX11, "XInitThreads"));
	const auto OpenDisplay = reinterpret_cast<decltype(&XOpenDisplay)>(SDL_LoadFunction(pX11, "XOpenDisplay"));
	const auto CloseDisplay = reinterpret_cast<decltype(&XCloseDisplay)>(SDL_LoadFunction(pX11, "XCloseDisplay"));
	const auto InternAtom = reinterpret_cast<decltype(&XInternAtom)>(SDL_LoadFunction(pX11, "XInternAtom"));
	const auto GetSelectionOwner = reinterpret_cast<decltype(&XGetSelectionOwner)>(SDL_LoadFunction(pX11, "XGetSelectionOwner"));
	bool Missing = false;
	if(InitThreads && OpenDisplay && CloseDisplay && InternAtom && GetSelectionOwner && InitThreads())
	{
		Display *pDisplay = OpenDisplay(nullptr);
		if(pDisplay)
		{
			const std::string Selection = std::string("@server=") + pMethod;
			const Atom Server = InternAtom(pDisplay, Selection.c_str(), True);
			Missing = Server == None || GetSelectionOwner(pDisplay, Server) == None;
			CloseDisplay(pDisplay);
		}
	}
	SDL_UnloadObject(pX11);
	return Missing;
}

int BestClientInitSdlVideo()
{
#if defined(BC_STARTUP_X11)
	XInitThreads();
#endif
	const char *pDisplay = std::getenv("DISPLAY");
	const char *pDriver = SDL_GetHint("SDL_VIDEODRIVER");
	if(!pDisplay || !*pDisplay || (pDriver && *pDriver && !str_startswith_nocase(pDriver, "x11")))
		return SDL_InitSubSystem(SDL_INIT_VIDEO);

	const char *pFallback = FindX11LocaleFallback();
	const char *pModifiers = std::getenv("XMODIFIERS");
	const std::string Modifiers = pModifiers ? pModifiers : "";
	const bool UseLocalInput = IsX11InputMethodMissing(Modifiers.c_str());
	const char *pLocale = std::getenv("LC_ALL");
	const bool HadLocale = pLocale != nullptr;
	const std::string OriginalLocale = pLocale ? pLocale : "";
	const bool OverrideLocale = pFallback && setenv("LC_ALL", pFallback, 1) == 0;
	const bool OverrideModifiers = UseLocalInput && setenv("XMODIFIERS", "@im=none", 1) == 0;

	const int Result = SDL_InitSubSystem(SDL_INIT_VIDEO);

	if(OverrideModifiers)
		setenv("XMODIFIERS", Modifiers.c_str(), 1);
	if(OverrideLocale)
	{
		if(HadLocale)
			setenv("LC_ALL", OriginalLocale.c_str(), 1);
		else
			unsetenv("LC_ALL");
	}
	return Result;
}
#endif

IGraphics::CTextureHandle CMenus::LoadEntitiesPreview(const char *pName)
{
	const bool Default = str_comp(pName, "default") == 0;
	char aFolder[IO_MAX_PATH_LENGTH];
	if(Default)
		str_copy(aFolder, "editor/entities_clear");
	else
		str_format(aFolder, sizeof(aFolder), "assets/entities/%s", pName);

	const bool IsFolder = Default || Storage()->FolderExists(aFolder, IStorage::TYPE_ALL);
	char aPath[IO_MAX_PATH_LENGTH];
	IGraphics::CTextureHandle Texture;
	for(int i = 0; i < MAP_IMAGE_MOD_TYPE_COUNT; ++i)
	{
		if(IsFolder)
		{
			str_format(aPath, sizeof(aPath), "%s/%s.png", aFolder, gs_apModEntitiesNames[i]);
			Texture = Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL);
			if(Texture.IsValid() && !Texture.IsNullTexture())
				return Texture;
		}
		if(!Default && i == MAP_IMAGE_MOD_TYPE_DDNET)
		{
			str_format(aPath, sizeof(aPath), "%s.png", aFolder);
			Texture = Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL);
			if(!IsFolder || (Texture.IsValid() && !Texture.IsNullTexture()))
				return Texture;
		}
	}
	return Texture;
}

bool BestClientShouldEnchant(const CGameClient *pGameClient, int ClientId, bool Weapon)
{
	if(!g_Config.m_BcEnchantment || ClientId < 0 || !(Weapon ? g_Config.m_BcEnchantmentWeapon : g_Config.m_BcEnchantmentSkin))
		return false;
	const int Players = Weapon ? g_Config.m_BcEnchantmentWeaponPlayers : g_Config.m_BcEnchantmentPlayers;
	const bool Local = ClientId == pGameClient->m_Snap.m_LocalClientId;
	return Players == 2 || Local == (Players == 0);
}

void BestClientSetSkinPreview(CTeeRenderInfo &Info, float AnimationTime)
{
	Info.m_EnchantmentTime = g_Config.m_BcEnchantment && g_Config.m_BcEnchantmentSkin ? AnimationTime : -1.0f;
	Info.m_EnchantmentPreview = true;
}

namespace
{
	constexpr int GLINT_GRID = 20;

	float GlintTile(vec2 Pos)
	{
		static constexpr char s_aaTile[][9] = {
			"12000463",
			"45000133",
			"36400001",
			"01472000",
			"00143003",
			"20001251",
			"43000173",
			"16200015",
		};
		const int X = static_cast<int>(std::floor(Pos.x));
		const int Y = static_cast<int>(std::floor(Pos.y));
		const auto Sample = [&](int Dx, int Dy) {
			return (s_aaTile[(Y + Dy) & 7][(X + Dx) & 7] - '0') / 7.0f;
		};
		const float Fx = Pos.x - X, Fy = Pos.y - Y;
		return mix(mix(Sample(0, 0), Sample(1, 0), Fx), mix(Sample(0, 1), Sample(1, 1), Fx), Fy);
	}

	float GlintCoverage(vec2 Pos, float Time, float Size, int Pattern)
	{
		switch(Pattern)
		{
		case 0:
		{
			const float Base = GlintTile(vec2(Pos.x * 5.0f + Time, Pos.y * 8.0f - Time * 1.5f));
			const float Flecks = GlintTile(vec2(-Pos.y * 9.0f + Time * 1.75f, Pos.x * 6.0f + Time * 0.75f));
			const float Grain = Base * 0.75f + Flecks * 0.48f;
			return std::clamp((Grain - 0.19f / Size) * 1.7f, 0.0f, 1.0f);
		}
		case 3:
		{
			Pos.x -= Time * 0.15f;
			const float CellY = std::floor(Pos.y);
			Pos.x += CellY * 0.381966f;
			const float CellX = std::floor(Pos.x);
			const float X = std::abs(Pos.x - CellX - 0.5f);
			const float Y = std::abs(Pos.y - CellY - 0.5f);
			const float Twinkle = 0.76f + 0.24f * std::cos(Time * 1.8f + CellX * 2.4f + CellY * 1.9f);
			const float Radius = Size * Twinkle * 0.35f;
			return Twinkle * std::max(0.0f, 1.0f - (std::max(X, Y) + 2.8f * std::min(X, Y)) / Radius);
		}
		default:
		{
			float Phase = Pos.y - Time * 0.22f;
			if(Pattern == 2)
				Phase += 0.19f * std::sin(Pos.x * pi * 2.0f + Time * 0.6f);
			return std::max(0.0f, 1.0f - std::abs(Phase - std::round(Phase)) / (0.20f * Size));
		}
		}
	}

	struct SGlintPattern
	{
		float m_aaCoverage[GLINT_GRID + 1][GLINT_GRID + 1];
		float m_Time = -1.0f;
		int m_Pattern = -1;
		int m_Angle = -1;
		int m_Size = -1;
		int m_Density = -1;
		int m_Blur = -1;

		void Update(float Time, int Pattern, int Angle, int Size, int Density, int Blur)
		{
			if(m_Time == Time && m_Pattern == Pattern && m_Angle == Angle && m_Size == Size && m_Density == Density && m_Blur == Blur)
				return;
			m_Time = Time;
			m_Pattern = Pattern;
			m_Angle = Angle;
			m_Size = Size;
			m_Density = Density;
			m_Blur = Blur;
			const vec2 Along = direction(m_Angle * pi / 180.0f);
			const vec2 Across(-Along.y, Along.x);
			for(int Y = 0; Y <= GLINT_GRID; ++Y)
			{
				for(int X = 0; X <= GLINT_GRID; ++X)
				{
					const vec2 Offset = (vec2(X, Y) / (float)GLINT_GRID - vec2(0.5f, 0.5f)) * (float)m_Density;
					m_aaCoverage[Y][X] = GlintCoverage(vec2(dot(Offset, Along), dot(Offset, Across)), Time, m_Size / 100.0f, m_Pattern);
				}
			}
			if(Blur == 0)
				return;

			float aaHorizontal[GLINT_GRID + 1][GLINT_GRID + 1] = {};
			for(int Y = 0; Y <= GLINT_GRID; ++Y)
			{
				for(int X = 0; X <= GLINT_GRID; ++X)
				{
					for(int Dx = -2; Dx <= 2; ++Dx)
						aaHorizontal[Y][X] += m_aaCoverage[Y][std::clamp(X + Dx, 0, GLINT_GRID)] * (3 - std::abs(Dx));
				}
			}
			const float Strength = Blur / 100.0f;
			for(int Y = 0; Y <= GLINT_GRID; ++Y)
			{
				for(int X = 0; X <= GLINT_GRID; ++X)
				{
					float Sum = 0.0f;
					for(int Dy = -2; Dy <= 2; ++Dy)
						Sum += aaHorizontal[std::clamp(Y + Dy, 0, GLINT_GRID)][X] * (3 - std::abs(Dy));
					m_aaCoverage[Y][X] = mix(m_aaCoverage[Y][X], Sum / 81.0f, Strength);
				}
			}
		}
	};
}

void BestClientDrawGlint(IGraphics *pGraphics, vec2 Center, vec2 Size, float Angle, float AnimationTime, float Alpha, int Flip, const CDataSprite *pSprite, bool Weapon, bool Preview)
{
	if(!Weapon && !g_Config.m_BcEnchantmentSkin)
		return;
	vec2 UvMin(0.0f, 0.0f), UvMax(1.0f, 1.0f);
	if(pSprite)
	{
		const vec2 Grid(pSprite->m_pSet->m_Gridx, pSprite->m_pSet->m_Gridy);
		constexpr float Inset = 0.5f / 32.0f;
		UvMin = vec2(pSprite->m_X + Inset, pSprite->m_Y + Inset) / Grid;
		UvMax = vec2(pSprite->m_X + pSprite->m_W - Inset, pSprite->m_Y + pSprite->m_H - Inset) / Grid;
	}
	if(Flip & IGraphics::SPRITE_FLAG_FLIP_X)
		std::swap(UvMin.x, UvMax.x);
	if(Flip & IGraphics::SPRITE_FLAG_FLIP_Y)
		std::swap(UvMin.y, UvMax.y);

	const ColorHSLA Color(Weapon ? g_Config.m_BcEnchantmentWeaponColor : g_Config.m_BcEnchantmentColor, true);
	const ColorRGBA Tint = color_cast<ColorRGBA>(Color).WithMultipliedAlpha(Alpha);
	if(Tint.a <= 0.0f)
		return;
	static SGlintPattern s_aPatterns[2];
	SGlintPattern &Pattern = s_aPatterns[Weapon];
	const int Speed = Weapon ? g_Config.m_BcEnchantmentWeaponSpeed : g_Config.m_BcEnchantmentSpeed;
	const int Density = Weapon ? g_Config.m_BcEnchantmentWeaponDensity : g_Config.m_BcEnchantmentDensity;
	Pattern.Update(AnimationTime * (Speed / 100.0f),
		Weapon ? g_Config.m_BcEnchantmentWeaponPattern : g_Config.m_BcEnchantmentPattern,
		Weapon ? g_Config.m_BcEnchantmentWeaponAngle : g_Config.m_BcEnchantmentAngle,
		Weapon ? g_Config.m_BcEnchantmentWeaponSize : g_Config.m_BcEnchantmentSize,
		Density, Weapon ? g_Config.m_BcEnchantmentWeaponBlur : g_Config.m_BcEnchantmentBlur);
	const vec2 Axis = direction(Angle);
	const int PreviewStride = Preview ? (Density <= 2 && Pattern.m_Pattern != 3 ? 4 : 2) : 1;
	const int StrideX = std::max(PreviewStride, Size.x <= 32.0f && Density <= 2 ? 2 : 1);
	const int StrideY = std::max(PreviewStride, Size.y <= 32.0f && Density <= 2 ? 2 : 1);
	const vec2 Grid(GLINT_GRID / StrideX, GLINT_GRID / StrideY);
	const vec2 StepX = Axis * (Size.x / Grid.x);
	const vec2 StepY = vec2(-Axis.y, Axis.x) * (Size.y / Grid.y);
	const vec2 Origin = Center - (StepX * Grid.x + StepY * Grid.y) * 0.5f;
	const vec2 UvStep = (UvMax - UvMin) / Grid;

	const bool White = Color.l == 1.0f;
	pGraphics->QuadsBegin(White);
	for(int Y = 0; Y < GLINT_GRID; Y += StrideY)
	{
		const float Row = (float)(Y / StrideY);
		const vec2 RowStart = Origin + StepY * Row;
		for(int X = 0; X < GLINT_GRID; X += StrideX)
		{
			const float *pTop = &Pattern.m_aaCoverage[Y][X];
			const float *pBottom = &Pattern.m_aaCoverage[Y + StrideY][X];
			if(std::max({pTop[0], pTop[StrideX], pBottom[0], pBottom[StrideX]}) < 0.025f)
				continue;
			const float Column = (float)(X / StrideX);
			const vec2 TopLeft = RowStart + StepX * Column;
			const vec2 Uv = UvMin + UvStep * vec2(Column, Row);
			pGraphics->QuadsSetSubsetFree(Uv.x, Uv.y, Uv.x + UvStep.x, Uv.y, Uv.x, Uv.y + UvStep.y, Uv.x + UvStep.x, Uv.y + UvStep.y);
			pGraphics->SetColor4(Tint.WithMultipliedAlpha(pTop[0]), Tint.WithMultipliedAlpha(pTop[StrideX]), Tint.WithMultipliedAlpha(pBottom[StrideX]), Tint.WithMultipliedAlpha(pBottom[0]));
			const IGraphics::CFreeformItem Cell(TopLeft, TopLeft + StepX, TopLeft + StepY, TopLeft + StepX + StepY);
			pGraphics->QuadsDrawFreeform(&Cell, 1);
		}
	}
	pGraphics->QuadsEnd();
	pGraphics->QuadsSetRotation(Angle);
	pGraphics->SetColor(1.0f, 1.0f, 1.0f, Alpha);
}

#if defined(CONF_FAMILY_WINDOWS)
extern "C" __declspec(dllimport) int __stdcall CloseHandle(void *Handle);
#endif

bool BestClientOpenDemoInNewClient(IStorage *pStorage, const char *pAbsoluteDemoPath)
{
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS)
	(void)pStorage;
	(void)pAbsoluteDemoPath;
	return false;
#else
	if(pStorage == nullptr || pAbsoluteDemoPath == nullptr || pAbsoluteDemoPath[0] == '\0' || str_endswith(pAbsoluteDemoPath, ".demo") == nullptr)
		return false;

	char aBinaryPath[IO_MAX_PATH_LENGTH];
	aBinaryPath[0] = '\0';
	pStorage->GetBinaryPathAbsolute(PLAT_CLIENT_EXEC, aBinaryPath, sizeof(aBinaryPath));
	if(aBinaryPath[0] == '\0' || !fs_is_file(aBinaryPath))
	{
		log_error("client", "Failed to open demo in a second client: '%s'", pAbsoluteDemoPath);
		return false;
	}
#if defined(CONF_FAMILY_WINDOWS)
	if(str_endswith(aBinaryPath, ".exe") == nullptr)
	{
		log_error("client", "Failed to open demo in a second client: '%s'", pAbsoluteDemoPath);
		return false;
	}
#endif

	const char *apArguments[] = {
		pAbsoluteDemoPath,
		"cl_save_settings 0",
		"bc_discord_rpc 0",
		"logfile \"\"",
		"cl_input_fifo \"\"",
	};

#if defined(CONF_FAMILY_WINDOWS)
	PROCESS Process = process_execute(aBinaryPath, EShellExecuteWindowState::FOREGROUND, apArguments, std::size(apArguments));
	if(Process == INVALID_PROCESS)
	{
		log_error("client", "Failed to open demo in a second client: '%s'", pAbsoluteDemoPath);
		return false;
	}
	CloseHandle(Process);
	return true;
#elif defined(CONF_FAMILY_UNIX)
	const char *apArgv[std::size(apArguments) + 2];
	apArgv[0] = aBinaryPath;
	for(size_t i = 0; i < std::size(apArguments); ++i)
		apArgv[i + 1] = apArguments[i];
	apArgv[std::size(apArguments) + 1] = nullptr;

	const pid_t Pid = fork();
	if(Pid < 0)
	{
		log_error("client", "Failed to open demo in a second client: '%s'", pAbsoluteDemoPath);
		return false;
	}
	if(Pid == 0)
	{
		const pid_t GrandChild = fork();
		if(GrandChild == 0)
		{
			execvp(aBinaryPath, (char **)apArgv);
			_exit(127);
		}
		_exit(GrandChild < 0 ? 1 : 0);
	}

	int Status = 0;
	while(waitpid(Pid, &Status, 0) < 0)
	{
		if(errno != EINTR)
		{
			log_error("client", "Failed to open demo in a second client: '%s'", pAbsoluteDemoPath);
			return false;
		}
	}
	if(!WIFEXITED(Status) || WEXITSTATUS(Status) != 0)
	{
		log_error("client", "Failed to open demo in a second client: '%s'", pAbsoluteDemoPath);
		return false;
	}
	return true;
#else
	(void)apArguments;
	return false;
#endif
#endif
}

int CBestClient::HudFramesPerSecond(float FrameTimeAverage)
{
	if(!g_Config.m_BcDisplayMaxFps)
		return round_to_int(1.0f / FrameTimeAverage);

	constexpr float WindowDuration = 0.5f;
	const float FrameTime = std::max(Client()->RenderFrameTime(), 0.000001f);
	m_HudMaxFpsShortest = std::min(m_HudMaxFpsShortest, FrameTime);
	m_HudMaxFpsWindow += FrameTime;
	if(m_HudMaxFpsWindow >= WindowDuration)
	{
		m_HudMaxFps = std::clamp(round_to_int(1.0f / m_HudMaxFpsShortest), 1, 99999);
		m_HudMaxFpsWindow = 0.0f;
		m_HudMaxFpsShortest = 1.0f;
	}
	return m_HudMaxFps;
}

void CBestClient::UpdateGoresMode()
{
	if(!g_Config.m_BcGoresMode || !GameClient()->ViewLocalCharacter())
	{
		m_GoresHeavyWeapon = false;
		return;
	}

	const int CurWeapon = GameClient()->ViewLocalCharacter()->m_Weapon;
	m_GoresHeavyWeapon = CurWeapon == WEAPON_GRENADE || CurWeapon == WEAPON_LASER || CurWeapon == WEAPON_SHOTGUN;
	if(g_Config.m_BcGoresModeDisableIfWeapons && m_GoresHeavyWeapon)
		return;

	if(CurWeapon == WEAPON_HAMMER)
		GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = WEAPON_GUN + 1;
}

void CBestClient::OnGoresFireInput(int Pressed)
{
	if(!g_Config.m_BcGoresMode)
		return;
	if(g_Config.m_BcGoresModeDisableIfWeapons && m_GoresHeavyWeapon)
		return;

	int *pPrevWeapon = &GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy].m_PrevWeapon;
	if(((*pPrevWeapon) & 1) != Pressed)
		(*pPrevWeapon)++;
	*pPrevWeapon &= INPUT_STATE_MASK;
	GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = 0;
}

bool BestClientShouldMuteOthersHookSound(int SoundId, bool MuteEnabled, bool LocalJustGrabbed)
{
	if(!MuteEnabled)
		return false;
	if(SoundId == SOUND_HOOK_ATTACH_GROUND || SoundId == SOUND_HOOK_NOATTACH)
		return true;
	if(SoundId == SOUND_HOOK_ATTACH_PLAYER && !LocalJustGrabbed)
		return true;
	return false;
}

bool BestClientShouldMuteOthersHammerHitSound(bool MuteEnabled, bool IsOtherPlayer)
{
	return MuteEnabled && IsOtherPlayer;
}

bool BestClientShouldMuteOthersHammerWorldSound(int SoundId, bool MuteEnabled, bool IsOtherPlayer)
{
	if(!BestClientShouldMuteOthersHammerHitSound(MuteEnabled, IsOtherPlayer))
		return false;
	return SoundId == SOUND_HAMMER_HIT;
}

bool BestClientShouldMuteOthersAirJumpSound(bool MuteEnabled, bool IsOtherPlayer)
{
	return MuteEnabled && IsOtherPlayer;
}

void BestClientPlayAirJump(CGameClient *pGameClient, int ClientId, vec2 Pos, float Alpha, float Volume)
{
	const bool OtherPlayer = !BcIsOwnTee(pGameClient, ClientId);
	if(g_Config.m_BcAirJump && g_Config.m_BcAirJumpHideParticles && !OtherPlayer)
	{
		if(g_Config.m_SndGame && !BestClientShouldMuteOthersAirJumpSound(g_Config.m_BcMuteOthersAirJump, OtherPlayer))
			pGameClient->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_PLAYER_AIRJUMP, Volume, Pos);
		return;
	}
	pGameClient->m_Effects.AirJump(Pos, Alpha, Volume, OtherPlayer);
}

void BestClientPlayHammerHit(CGameClient *pGameClient, vec2 Pos, float Alpha, float Volume, int ClientId)
{
	if(g_Config.m_BcHammerSlash && g_Config.m_BcHammerHideParticles && BcIsOwnTee(pGameClient, ClientId))
	{
		if(g_Config.m_SndGame)
			pGameClient->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_HAMMER_HIT, Volume, Pos);
		return;
	}
	pGameClient->m_Effects.HammerHit(Pos, Alpha, Volume, !BcIsOwnTee(pGameClient, ClientId));
}

bool BestClientIsLocalHammerHitEvent(vec2 HitPos, bool LocalJustFired, vec2 LocalPos, float Radius)
{
	if(!LocalJustFired)
		return false;
	return distance(HitPos, LocalPos) <= Radius;
}

void BestClientApplyMenuFont(ITextRender *pTextRender)
{
	if(!pTextRender)
		return;
	if(g_Config.m_BcMenuUiStyle && g_Config.m_BcMenuUiBetterFont)
		pTextRender->SetCustomFace(BESTCLIENT_BETTER_FONT_FACE);
	else
		pTextRender->SetCustomFace(g_Config.m_TcCustomFont);
}

void BestClientRefreshMenuFont(CGameClient *pGameClient)
{
	if(!pGameClient)
		return;
	BestClientApplyMenuFont(pGameClient->TextRender());
	pGameClient->TextRender()->OnPreWindowResize();
	pGameClient->OnWindowResize();
	if(pGameClient->Editor())
		pGameClient->Editor()->OnWindowResize();
	pGameClient->TextRender()->OnWindowResize();
	pGameClient->m_MapImages.SetTextureScale(101);
	pGameClient->m_MapImages.SetTextureScale(g_Config.m_ClTextEntitiesSize);
}

void CBestClient::SaveUiThemeFileCallback(IConfigManager *, void *pUserData)
{
	CBestClient *pThis = static_cast<CBestClient *>(pUserData);
	BestClientUiTheme::SaveFile(pThis->Storage());
}

void CBestClient::SaveChatMutePartsCallback(IConfigManager *pConfigManager, void *pUserData)
{
	const auto *pThis = static_cast<CBestClient *>(pUserData);
	for(const std::string &Part : pThis->m_vChatMuteParts)
	{
		char aLine[sizeof("mute_part \"\"") + 2 * MAX_NAME_LENGTH] = "mute_part \"";
		char *pEnd = aLine + str_length(aLine);
		str_escape(&pEnd, Part.c_str(), aLine + sizeof(aLine) - 2);
		str_append(aLine, "\"");
		pConfigManager->WriteLine(aLine, ConfigDomain::BESTCLIENT);
	}
}

bool CBestClient::IsChatMutedByNamePart(int ClientId, int Team) const
{
	if(m_vChatMuteParts.empty() || ClientId < 0 || ClientId >= MAX_CLIENTS || Team == TEAM_WHISPER_SEND)
		return false;
	const CGameClient *pGameClient = GameClient();
	if(BcIsOwnTee(pGameClient, ClientId))
		return false;

	const char *pName = pGameClient->m_aClients[ClientId].m_aName;
	return std::any_of(m_vChatMuteParts.begin(), m_vChatMuteParts.end(), [pName](const std::string &Part) {
		return str_utf8_find_nocase(pName, Part.c_str()) != nullptr;
	});
}

bool CBestClient::SetChatMutePart(const char *pPart, bool Muted)
{
	if(!str_utf8_check(pPart) || str_has_cc(pPart) || str_length(pPart) >= MAX_NAME_LENGTH || *str_utf8_skip_whitespaces(pPart) == '\0')
		return false;

	const auto It = std::find_if(m_vChatMuteParts.begin(), m_vChatMuteParts.end(), [pPart](const std::string &Part) {
		return str_utf8_comp_nocase(Part.c_str(), pPart) == 0;
	});
	if(Muted && It == m_vChatMuteParts.end())
		m_vChatMuteParts.emplace_back(pPart);
	else if(!Muted && It != m_vChatMuteParts.end())
		m_vChatMuteParts.erase(It);
	return true;
}

void CBestClient::OnInit()
{
	m_MenuMediaBackground.Init(Graphics(), Storage());
	m_AnimatedSkin.Init(Graphics(), Storage());
	BestClientApplyMenuFont(TextRender());
	BestClientUiTheme::LoadFile(Storage());
}

void CBestClient::RenderSeasonalButtonSnow(const CUIRect &Button)
{
	const float Outset = Button.h * 0.08f;
	const CUIRect Snow{Button.x - Outset, Button.y - Button.h * 0.26f, Button.w + 2.0f * Outset, Button.h * 0.73f};
	DrawSeasonalButtonDecoration(Snow, {0.0f, 0.0f, 1.0f, 0.375f});
}

void CBestClient::RenderSeasonalBestClientTabOrnament(const CUIRect &Button, const SUIAnimator *pAnimator)
{
	if(Client()->State() != IClient::STATE_OFFLINE)
		return;

	float Right = Button.x + Button.w;
	float Top = Button.y;
	if(pAnimator)
	{
		Right += pAnimator->m_Value * (pAnimator->m_XOffset + pAnimator->m_WOffset);
		Top += pAnimator->m_Value * pAnimator->m_YOffset;
	}
	const float Size = std::min(Button.h, 23.0f);
	const float Left = std::min(Right - Size * 0.5f, Ui()->Screen()->w - Size * (27.0f / 32.0f));
	const CUIRect Ornament{Left, Top - Size * (3.0f / 32.0f), Size, Size};
	DrawSeasonalButtonDecoration(Ornament, {0.0f, 0.375f, 32.0f / 1024.0f, 0.125f});
}

void CBestClient::DrawSeasonalButtonDecoration(const CUIRect &Rect, const CUIRect &TextureRect)
{
	if(!g_Config.m_BcSeasonalDecorations)
		return;
	if(!m_SeasonalButtonsTexture.IsValid())
		m_SeasonalButtonsTexture = Graphics()->LoadTexture("BestClient/seasonal_buttons.png", IStorage::TYPE_ALL, IGraphics::TEXLOAD_NO_MIPMAPS);
	if(!m_SeasonalButtonsTexture.IsValid() || m_SeasonalButtonsTexture.IsNullTexture())
		return;

	Graphics()->BlendNormal();
	Graphics()->TextureSet(m_SeasonalButtonsTexture);
	Graphics()->QuadsBegin();
	Graphics()->QuadsSetSubset(TextureRect.x, TextureRect.y, TextureRect.x + TextureRect.w, TextureRect.y + TextureRect.h);
	const IGraphics::CQuadItem Quad(Rect.x, Rect.y, Rect.w, Rect.h);
	Graphics()->QuadsDrawTL(&Quad, 1);
	Graphics()->QuadsEnd();
	Graphics()->TextureClear();
}

void CBestClient::OnConsoleInit()
{
	IConfigManager *pConfigManager = Kernel()->RequestInterface<IConfigManager>();
	m_SkinFolders.OnConsoleInit(GameClient(), pConfigManager);
	if(pConfigManager)
	{
		pConfigManager->RegisterCallback(SaveUiThemeFileCallback, this, ConfigDomain::BESTCLIENT);
		pConfigManager->RegisterCallback(SaveChatMutePartsCallback, this, ConfigDomain::BESTCLIENT);
	}

	Console()->Register("mute_part", "s[fragment]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUserData) {
		auto *pThis = static_cast<CBestClient *>(pUserData);
		if(!pThis->SetChatMutePart(pResult->GetString(0), true))
			pThis->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mute_part", "Enter a non-blank nickname fragment that fits in a player name."); }, this, "Mute chat from players whose nickname contains this fragment, ignoring case");

	Console()->Register("unmute_part", "s[fragment]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUserData) {
		auto *pThis = static_cast<CBestClient *>(pUserData);
		pThis->SetChatMutePart(pResult->GetString(0), false); }, this, "Remove a nickname fragment from chat mute");

	Console()->Register("bc_saves", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUserData) {
		CBestClient *pThis = static_cast<CBestClient *>(pUserData);
		CChatQoL::ListSavesForCurrentMap(pThis->GameClient()->m_Chat); }, this, "List team saves for the current map in chat");
}

void CBestClient::OnMapLoad()
{
	CChatQoL::ClearSavesChatOnMapChange(GameClient());
	m_SavesNotifySchedule = true;
	m_SavesNotifyDeadline = 0;
}

void CBestClient::UpdateAbsoluteMenuCursor(bool MenuActive)
{
#if !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_IOS)
	const bool UseSystemCursor = g_Config.m_BcAbsoluteCursor && MenuActive && !g_Config.m_ClEditor;
	if(!UseSystemCursor)
	{
		if(m_AbsoluteMenuCursor)
		{
			m_AbsoluteMenuCursor = false;
			if(m_PreviousMenuCursorVisibility >= 0)
				SDL_ShowCursor(m_PreviousMenuCursorVisibility);
			if(!g_Config.m_ClEditor && !GameClient()->m_GameConsole.IsActive())
				Input()->MouseModeRelative();
		}
		return;
	}

	const SDL_Window *pKeyboardWindow = SDL_GetKeyboardFocus();
	if(!pKeyboardWindow)
		return;

	if(!m_AbsoluteMenuCursor)
	{
		m_PreviousMenuCursorVisibility = SDL_ShowCursor(SDL_QUERY);
		Input()->MouseModeAbsolute();
		SDL_SetCursor(SDL_GetDefaultCursor());
		m_AbsoluteMenuCursor = true;
	}
	else if(SDL_GetRelativeMouseMode() == SDL_TRUE)
		Input()->MouseModeAbsolute();

	if(!Ui()->m_AutoScroll.HidesCursor() && SDL_ShowCursor(SDL_QUERY) == SDL_DISABLE)
		SDL_ShowCursor(SDL_ENABLE);

	if(Ui()->Enabled() && SDL_GetMouseFocus() == pKeyboardWindow && !Ui()->CheckMouseLock())
	{
		const vec2 Delta = Input()->NativeMousePos() - Ui()->UpdatedMousePos();
		Ui()->OnCursorMove(Delta.x, Delta.y);
	}
#else
	(void)MenuActive;
#endif
}

void CBestClient::OnGunpackLoaded(const char *pPath)
{
	m_SharedGunpacks.OnAssetLoaded(pPath);
}

IGraphics::CTextureHandle CBestClient::HeldWeaponTexture(int ClientId, int Weapon, bool Ghost)
{
	return m_SharedGunpacks.WeaponTexture(*GameClient(), ClientId, Weapon, Ghost);
}

CSharedGunpacks::SHookTextures CBestClient::HookTextures(int ClientId)
{
	return m_SharedGunpacks.HookTextures(*GameClient(), ClientId);
}

IGraphics::CTextureHandle CBestClient::SpectatedCursorTexture(int ClientId, int Weapon)
{
	return m_SharedGunpacks.SpectatedCursorTexture(*GameClient(), ClientId, Weapon);
}

void CBestClient::OnNewSnapshot()
{
	UpdateLocalKillProtection();
	if(!GameClient()->m_Snap.m_pLocalCharacter)
		m_HoldKillKey = KEY_UNKNOWN;
	m_SharedGunpacks.OnNewSnapshot(*GameClient());
	m_Titles.OnNewSnapshot(*GameClient());
}

void CBestClient::OnStateChange(int NewState, int OldState)
{
	m_SharedGunpacks.OnStateChange(*GameClient(), NewState);
	m_Titles.OnStateChange(*GameClient(), NewState);
}

void CBestClient::OnUpdate()
{
	UpdateHoldKill();
	if(!g_Config.m_BcSeasonalDecorations && m_SeasonalButtonsTexture.IsValid())
		Graphics()->UnloadTexture(&m_SeasonalButtonsTexture);
	m_SharedGunpacks.OnUpdate(*GameClient());
	m_Titles.OnUpdate(*GameClient());
	m_AnimatedSkin.Update();
	UpdateFindHours();
	m_Changelog.Update();

	if(!g_Config.m_BcNotifySavesOnMap || Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		m_SavesNotifySchedule = false;
		m_SavesNotifyDeadline = 0;
		return;
	}

	if(Client()->State() != IClient::STATE_ONLINE)
		return;

	if(m_SavesNotifySchedule)
	{
		m_SavesNotifySchedule = false;
		m_SavesNotifyDeadline = time_get() + time_freq() * 2;
	}

	if(m_SavesNotifyDeadline > 0 && time_get() >= m_SavesNotifyDeadline)
	{
		m_SavesNotifyDeadline = 0;
		CChatQoL::NotifySavesOnMapLoad(GameClient());
	}
}

void CBestClient::OnShutdown()
{
	Graphics()->UnloadTexture(&m_SeasonalButtonsTexture);
	m_SharedGunpacks.OnShutdown(*GameClient());
	m_Titles.OnShutdown(*GameClient());
	m_AnimatedSkin.Shutdown();
	m_Changelog.Shutdown();
	ResetFindHours();
	m_MenuMediaBackground.Shutdown();
	m_SavesNotifySchedule = false;
	m_SavesNotifyDeadline = 0;
}

void CBestClient::OnReset()
{
	m_VoteAnnouncement.clear();
	m_SixupVoteCaller = -1;
	for(auto &State : m_aLocalKillProtection)
		State = {};
	m_LocalKillProtectionWasEnabled = g_Config.m_BcLocalKillProtection;
	m_HoldKillKey = KEY_UNKNOWN;
	ResetFindHours();
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		m_aAutoTeamLockLastTeam[Dummy] = TEAM_FLOCK;
		m_aAutoTeamLockDeadlineTick[Dummy] = 0;
		m_aAutoTeamLockPending[Dummy] = false;
	}
	m_SpecMovedActiveTick = -1;
	m_SpecMovedLastTick = -1;
	m_SpecMovedNotifyTime = -999.0f;
	m_DynamicCameraClientId = -1;
	m_DynamicCameraAngle = 0.0f;
	m_DynamicCameraRotation = {};
	if(!m_SavesNotifySchedule)
		m_SavesNotifyDeadline = 0;
}

static constexpr std::string_view VOTE_OPTION_PREFIX = "' called vote to change server option '";

void CBestClient::OnMessage(int MsgType, void *pRawMsg)
{
	if(g_Config.m_BcLocalKillProtection && Client()->State() == IClient::STATE_ONLINE)
		UpdateLocalKillProtectionMessage(MsgType, pRawMsg);
	if(MsgType != NETMSGTYPE_SV_CHAT || !g_Config.m_TcAutoVoteWhenFar || Client()->IsSixup() || Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	const auto *pMsg = static_cast<const CNetMsg_Sv_Chat *>(pRawMsg);
	if(pMsg->m_ClientId != -1)
		return;

	const std::string_view Message = pMsg->m_pMessage;
	if(Message.starts_with('\'') && Message.find(VOTE_OPTION_PREFIX) != std::string_view::npos)
		m_VoteAnnouncement = Message;
}

static std::string_view VoteCallerName(std::string_view Message, std::string_view Description)
{
	const auto Pos = Message.find(VOTE_OPTION_PREFIX);
	if(Pos == std::string_view::npos || Pos <= 1)
		return {};

	const auto Option = Message.substr(Pos + VOTE_OPTION_PREFIX.size());
	if(!Option.starts_with(Description))
		return {};

	const auto Tail = Option.substr(Description.size());
	if(Tail != "'" && !(Tail.starts_with("' (") && Tail.ends_with(')')))
		return {};
	return Message.substr(1, Pos - 1);
}

int CBestClient::TakeVoteCaller(const char *pDescription)
{
	const std::string Announcement = std::exchange(m_VoteAnnouncement, {});
	const int SixupCaller = std::exchange(m_SixupVoteCaller, -1);
	if(!g_Config.m_TcAutoVoteWhenFar || !pDescription[0])
		return -1;

	if(SixupCaller >= 0)
		return GameClient()->m_aStats[SixupCaller].IsActive() ? SixupCaller : -1;

	const auto Name = VoteCallerName(Announcement, pDescription);
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(!GameClient()->m_aStats[i].IsActive())
			continue;
		if(!Name.empty())
		{
			if(Name == GameClient()->m_aClients[i].m_aName)
				return i;
			continue;
		}

		char aName[MAX_NAME_LENGTH + 3];
		str_format(aName, sizeof(aName), "'%s'", GameClient()->m_aClients[i].m_aName);
		if(str_find_nocase(pDescription, aName))
			return i;
	}
	return -1;
}

void CBestClient::UpdateDynamicCamera()
{
	if(!g_Config.m_BcDynamicCamera && m_DynamicCameraClientId < 0)
		return;

	const auto &Snap = GameClient()->m_Snap;
	const int Width = Graphics()->ScreenWidth();
	const int Height = Graphics()->ScreenHeight();
	if(!g_Config.m_BcDynamicCamera || Client()->State() != IClient::STATE_ONLINE || GameClient()->ViewSpecInfo().m_Active || !GameClient()->m_Camera.ZoomAllowed() ||
		!GameClient()->ViewLocalCharacter() || Snap.m_LocalClientId < 0 || Width <= 0 || Height <= 0)
	{
		m_DynamicCameraClientId = -1;
		m_DynamicCameraAngle = 0.0f;
		m_DynamicCameraRotation = {};
		return;
	}
	if(m_DynamicCameraClientId != Snap.m_LocalClientId)
	{
		m_DynamicCameraClientId = Snap.m_LocalClientId;
		m_DynamicCameraAngle = 0.0f;
	}

	float VelocityX = GameClient()->ViewLocalCharacter()->m_VelX / 256.0f;
	if(GameClient()->Predict())
		VelocityX = GameClient()->m_PredictedChar.m_Vel.x;
	if(GameClient()->IsWorldPaused())
		VelocityX = 0.0f;

	const float MaxAngle = g_Config.m_BcDynamicCameraStrength * (pi / 180.0f);
	const float TargetAngle = std::clamp(-VelocityX / 5.0f, -1.0f, 1.0f) * MaxAngle;
	const float Rate = 2.0f + 2.0f * g_Config.m_BcDynamicCameraSpeed;
	const float Blend = -std::expm1(-Rate * Client()->RenderFrameTime());
	m_DynamicCameraAngle = mix(m_DynamicCameraAngle, TargetAngle, Blend);
	m_DynamicCameraAngle = std::clamp(m_DynamicCameraAngle, -MaxAngle, MaxAngle);
	if(std::abs(m_DynamicCameraAngle - TargetAngle) < 0.0001f)
		m_DynamicCameraAngle = TargetAngle;
	if(m_DynamicCameraAngle == 0.0f)
	{
		m_DynamicCameraRotation = {};
		return;
	}

	const float Aspect = Width / (float)Height;
	const float Cos = std::cos(m_DynamicCameraAngle);
	const float Sin = std::sin(m_DynamicCameraAngle);
	m_DynamicCameraRotation = {Cos, Sin / Aspect, Sin * Aspect};
}

void CBestClient::PrepareDynamicCamera(const CComponent *pComponent)
{
	if(pComponent == &GameClient()->m_Background)
		Graphics()->SetScreenRotation(m_DynamicCameraRotation);
	else if(pComponent == &GameClient()->m_MusicPlayer)
		Graphics()->SetScreenRotation({});
}

vec2 CBestClient::DynamicCameraCursorPosition(const CScreenRect &ScreenRect, vec2 Target) const
{
	if(!m_DynamicCameraRotation.Active())
		return Target;
	const vec2 Center = (ScreenRect.m_TopLeft + ScreenRect.m_BottomRight) * 0.5f;
	return Center + m_DynamicCameraRotation.Apply((Target - Center) / ScreenRect.Size()) * ScreenRect.Size();
}

void CBestClient::OnClientNameChanged(int ClientId, const char *pNewName, const char *pNewClan)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pNewName || !pNewClan)
		return;
	if(ClientId == GameClient()->m_Snap.m_LocalClientId)
		return;
	for(int LocalId : GameClient()->m_aLocalIds)
	{
		if(ClientId == LocalId)
			return;
	}

	CGameClient::CClientData &ClientData = GameClient()->m_aClients[ClientId];
	if(ClientData.m_aName[0] == '\0')
		return;
	if(str_comp(ClientData.m_aName, pNewName) == 0 && str_comp(ClientData.m_aClan, pNewClan) == 0)
		return;

	IFriends *pFoes = GameClient()->Foes();
	if(!pFoes || !pFoes->IsFriend(ClientData.m_aName, ClientData.m_aClan, true))
		return;

	pFoes->RemoveFriend(ClientData.m_aName, ClientData.m_aClan);
	pFoes->AddFriend(pNewName, pNewClan);
}

void CBestClient::OnLocalKillProtectionDummyDisconnect()
{
	m_aLocalKillProtection[1] = {};
}

void CBestClient::UpdateLocalKillProtection()
{
	if(!g_Config.m_BcLocalKillProtection)
	{
		if(m_LocalKillProtectionWasEnabled)
		{
			for(auto &State : m_aLocalKillProtection)
				State = {};
			m_LocalKillProtectionWasEnabled = false;
		}
		return;
	}
	if(Client()->State() != IClient::STATE_ONLINE)
		return;

	const bool EnabledDuringPlay = !m_LocalKillProtectionWasEnabled;
	m_LocalKillProtectionWasEnabled = true;
	const auto &Snap = GameClient()->m_Snap;
	const bool HasRaceTime = Snap.m_pGameInfoObj && (Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME);
	if(!HasRaceTime && !GameClient()->m_GameInfo.m_Race)
		return;

	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		auto &State = m_aLocalKillProtection[Dummy];
		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		if((Dummy == 1 && !Client()->DummyConnected()) || ClientId < 0 || ClientId >= MAX_CLIENTS)
		{
			State = {};
			continue;
		}
		const bool Active = Dummy == g_Config.m_ClDummy;
		if(Active && ClientId != Snap.m_LocalClientId)
			continue;
		const int64_t Tick = Client()->GameTick(Dummy);
		// A newly connected dummy cannot have a race older than its connection.
		// Only enabling protection mid-session leaves the initial age unknown.
		if(EnabledDuringPlay || !State.Tracks(ClientId))
			State.Observe(ClientId, Tick, std::nullopt, EnabledDuringPlay);
		const auto &Player = GameClient()->m_aClients[ClientId];
		if(Player.m_Team == TEAM_SPECTATORS)
		{
			State.EndLife(ClientId);
			continue;
		}
		if((Active && Snap.m_SpecInfo.m_Active) || Player.m_Paused || Player.m_Spec)
			continue;
		if(!Snap.m_aCharacters[ClientId].m_Active)
		{
			if(Active)
				State.EndLife(ClientId);
			continue;
		}
		std::optional<int64_t> RaceStart;
		if(Active && HasRaceTime)
			RaceStart = -static_cast<int64_t>(Snap.m_pGameInfoObj->m_WarmupTimer);
		State.Observe(ClientId, Tick, RaceStart, EnabledDuringPlay);
	}
}

void CBestClient::UpdateLocalKillProtectionMessage(int MsgType, const void *pRawMsg)
{
	if(MsgType != NETMSGTYPE_SV_KILLMSG && MsgType != NETMSGTYPE_SV_KILLMSGTEAM && MsgType != NETMSGTYPE_SV_RACEFINISH &&
		MsgType != NETMSGTYPE_SV_DDRACETIME && MsgType != NETMSGTYPE_SV_DDRACETIMELEGACY)
		return;
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		auto &State = m_aLocalKillProtection[Dummy];
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || !State.Tracks(ClientId))
			continue;
		if((MsgType == NETMSGTYPE_SV_KILLMSG && static_cast<const CNetMsg_Sv_KillMsg *>(pRawMsg)->m_Victim == ClientId) ||
			(MsgType == NETMSGTYPE_SV_KILLMSGTEAM && static_cast<const CNetMsg_Sv_KillMsgTeam *>(pRawMsg)->m_Team == GameClient()->m_Teams.Team(ClientId)))
			State.EndLife(ClientId);
		else if(MsgType == NETMSGTYPE_SV_RACEFINISH && static_cast<const CNetMsg_Sv_RaceFinish *>(pRawMsg)->m_ClientId == ClientId)
			State.Finish(Client()->GameTick(Dummy));
		else if(Dummy == g_Config.m_ClDummy && ClientId == GameClient()->m_Snap.m_LocalClientId && !GameClient()->m_Snap.m_SpecInfo.m_Active &&
			((MsgType == NETMSGTYPE_SV_DDRACETIME && static_cast<const CNetMsg_Sv_DDRaceTime *>(pRawMsg)->m_Finish) ||
				(MsgType == NETMSGTYPE_SV_DDRACETIMELEGACY && static_cast<const CNetMsg_Sv_DDRaceTimeLegacy *>(pRawMsg)->m_Finish)))
			State.Finish(Client()->GameTick(Dummy));
	}
}

bool CBestClient::LocalKillProtectionActive(int Dummy) const
{
	const auto &Snap = GameClient()->m_Snap;
	const bool Active = Dummy == g_Config.m_ClDummy;
	if(!g_Config.m_BcLocalKillProtection || Client()->State() != IClient::STATE_ONLINE || GameClient()->m_FastPractice.Enabled() ||
		GameClient()->m_Training.Active() || (Dummy == 1 && !Client()->DummyConnected()))
		return false;
	if(Active && (!Snap.m_pLocalCharacter || Snap.m_SpecInfo.m_Active || !Snap.m_pGameInfoObj))
		return false;

	const int ClientId = GameClient()->m_aLocalIds[Dummy];
	if(!Active && ClientId >= 0 && ClientId < MAX_CLIENTS && GameClient()->m_aClients[ClientId].m_Team == TEAM_SPECTATORS)
		return false;

	const int64_t CurrentTick = Client()->GameTick(Dummy);
	const int64_t Threshold = static_cast<int64_t>(g_Config.m_BcLocalKillProtectionMinutes) * 60 * Client()->GameTickSpeed();
	std::optional<int64_t> RaceStart;
	if(Active && ClientId == Snap.m_LocalClientId && (Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME))
		RaceStart = -static_cast<int64_t>(Snap.m_pGameInfoObj->m_WarmupTimer);
	return m_aLocalKillProtection[Dummy].ProtectedForTarget(ClientId, CurrentTick, Threshold, RaceStart, GameClient()->m_GameInfo.m_Race, m_LocalKillProtectionWasEnabled);
}

bool CBestClient::HandleKillBind()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return false;

	const auto &Binds = GameClient()->m_Binds;
	const bool Protected = LocalKillProtectionActive(g_Config.m_ClDummy);
	if(Binds.m_BindPressKey != KEY_UNKNOWN && (g_Config.m_BcHoldKill || Protected))
	{
		if(Binds.m_BindRepeat || !Binds.m_HandlingNewBind)
			return true;
		if(g_Config.m_BcHoldKill && GameClient()->m_Snap.m_pLocalCharacter)
		{
			m_HoldKillKey = Binds.m_BindPressKey;
			m_HoldKillClientId = GameClient()->m_Snap.m_LocalClientId;
			m_HoldKillDeadline = time_get() + time_freq() * g_Config.m_BcHoldKillDelay;
		}
	}
	if(Protected)
		GameClient()->Echo(BcLocalize("Local Kill Protection enabled. If you really want to kill, type /kill"));
	return Protected;
}

bool CBestClient::HandleCopiedKillBind(int Dummy)
{
	if(!LocalKillProtectionActive(Dummy))
		return false;

	const auto &Binds = GameClient()->m_Binds;
	if(Binds.m_BindPressKey == KEY_UNKNOWN || (!Binds.m_BindRepeat && Binds.m_HandlingNewBind))
		GameClient()->Echo(BcLocalize("Copied kill blocked by Local Kill Protection. Switch tees and type /kill to confirm"));
	return true;
}

void CBestClient::OnChatCommandSent(const char *pLine)
{
	const char *pRest = str_startswith_nocase(pLine, "/kill");
	if(!pRest || *str_skip_whitespaces_const(pRest) || !LocalKillProtectionActive(g_Config.m_ClDummy))
		return;

	m_HoldKillKey = KEY_UNKNOWN;
	CNetMsg_Cl_Kill Msg;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);
}

void CBestClient::OnBindRelease(int Key)
{
	if(Key == m_HoldKillKey)
		m_HoldKillKey = KEY_UNKNOWN;
}

void CBestClient::UpdateHoldKill()
{
	if(m_HoldKillKey == KEY_UNKNOWN)
		return;

	if(!g_Config.m_BcHoldKill || Client()->State() != IClient::STATE_ONLINE ||
		!Input()->KeyIsPressed(m_HoldKillKey) || !static_cast<IEngineGraphics *>(Graphics())->WindowActive() ||
		GameClient()->m_aLocalIds[g_Config.m_ClDummy] != m_HoldKillClientId ||
		GameClient()->m_FastPractice.Enabled() || GameClient()->m_Menus.IsActive() ||
		GameClient()->m_GameConsole.IsActive() || GameClient()->m_Chat.IsActive())
	{
		m_HoldKillKey = KEY_UNKNOWN;
		return;
	}

	if(time_get() >= m_HoldKillDeadline)
	{
		m_HoldKillKey = KEY_UNKNOWN;
		GameClient()->m_Chat.SendChat(0, "/kill");
	}
}

void CBestClient::UpdateAutoTeamLock()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		{
			m_aAutoTeamLockLastTeam[Dummy] = TEAM_FLOCK;
			m_aAutoTeamLockDeadlineTick[Dummy] = 0;
			m_aAutoTeamLockPending[Dummy] = false;
		}
		return;
	}

	const int Dummy = g_Config.m_ClDummy;
	const int ClientId = GameClient()->m_aLocalIds[Dummy];
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
	{
		m_aAutoTeamLockLastTeam[Dummy] = TEAM_FLOCK;
		m_aAutoTeamLockDeadlineTick[Dummy] = 0;
		m_aAutoTeamLockPending[Dummy] = false;
		return;
	}

	const int Team = GameClient()->m_Teams.Team(ClientId);
	const bool TeamCanBeLocked = Team > TEAM_FLOCK && Team < TEAM_SUPER;
	const bool LastTeamCanBeLocked = m_aAutoTeamLockLastTeam[Dummy] > TEAM_FLOCK && m_aAutoTeamLockLastTeam[Dummy] < TEAM_SUPER;

	if(!g_Config.m_BcAutoTeamLock)
	{
		m_aAutoTeamLockLastTeam[Dummy] = Team;
		m_aAutoTeamLockDeadlineTick[Dummy] = 0;
		m_aAutoTeamLockPending[Dummy] = false;
		return;
	}

	if(TeamCanBeLocked && (!LastTeamCanBeLocked || Team != m_aAutoTeamLockLastTeam[Dummy]))
	{
		const int DelayTicks = g_Config.m_BcAutoTeamLockDelay * Client()->GameTickSpeed();
		m_aAutoTeamLockDeadlineTick[Dummy] = (int64_t)Client()->GameTick(Dummy) + DelayTicks;
		m_aAutoTeamLockPending[Dummy] = true;
	}
	else if(!TeamCanBeLocked)
	{
		m_aAutoTeamLockDeadlineTick[Dummy] = 0;
		m_aAutoTeamLockPending[Dummy] = false;
	}

	if(m_aAutoTeamLockPending[Dummy] && TeamCanBeLocked && Client()->GameTick(Dummy) >= m_aAutoTeamLockDeadlineTick[Dummy])
	{
		GameClient()->m_Chat.SendChat(0, "/lock 1");
		m_aAutoTeamLockPending[Dummy] = false;
	}

	m_aAutoTeamLockLastTeam[Dummy] = Team;
}

void CBestClient::UpdateSpecMovedNotify()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		m_SpecMovedActiveTick = -1;
		return;
	}

	if(!GameClient()->ViewSpecInfo().m_Active)
	{
		m_SpecMovedActiveTick = -1;
		m_SpecMovedNotifyTime = -999.0f;
		return;
	}

	const int LocalId = GameClient()->m_Snap.m_LocalClientId;
	if(LocalId < 0 || LocalId >= MAX_CLIENTS)
	{
		m_SpecMovedActiveTick = -1;
		return;
	}

	const auto &CharInfo = GameClient()->ViewCharacter(LocalId);
	if(!CharInfo.m_Active)
	{
		m_SpecMovedActiveTick = -1;
		return;
	}

	const int CurrentTick = Client()->GameTick(0);

	if(m_SpecMovedActiveTick < 0)
		m_SpecMovedActiveTick = CurrentTick;

	if(CurrentTick <= m_SpecMovedActiveTick + 3)
		return;

	if(m_SpecMovedLastTick == CurrentTick)
		return;
	m_SpecMovedLastTick = CurrentTick;

	if(CharInfo.m_Cur.m_X != CharInfo.m_Prev.m_X || CharInfo.m_Cur.m_Y != CharInfo.m_Prev.m_Y)
	{
		constexpr float Duration = 2.5f;
		const float Age = Client()->LocalTime() - m_SpecMovedNotifyTime;
		if(Age < 0.0f || Age >= Duration)
			m_SpecMovedNotifyTime = Client()->LocalTime();
	}
}

void CBestClient::RenderSpecMovedNotify()
{
	if(!g_Config.m_BcSpecMovedNotify || !GameClient()->ViewSpecInfo().m_Active)
		return;

	constexpr float Duration = 2.5f;
	constexpr float FadeIn = 0.12f;
	constexpr float FadeOut = 0.5f;

	const float Now = Client()->LocalTime();
	const float Age = Now - m_SpecMovedNotifyTime;
	if(Age < 0.0f || Age > Duration)
		return;

	if(GameClient()->m_Scoreboard.IsActive() || GameClient()->m_Menus.IsActive())
		return;

	const float In = std::clamp(Age / FadeIn, 0.0f, 1.0f);
	const float Out = Age > Duration - FadeOut ? std::clamp((Duration - Age) / FadeOut, 0.0f, 1.0f) : 1.0f;
	const float Alpha = In * Out;
	if(Alpha <= 0.0f)
		return;

	const float Width = 300.0f * Graphics()->ScreenAspect();
	constexpr float Height = 300.0f;
	constexpr float FontSize = 9.0f;
	const char *pText = g_Config.m_BcSpecMovedNotifyText;
	if(pText[0] == '\0')
		pText = "you moved in game";
	const float TextW = TextRender()->TextWidth(FontSize, pText, -1, -1.0f);
	const float X = Width * 0.5f - TextW * 0.5f;
	const float Y = Height * 0.58f;

	TextRender()->TextColor(1.0f, 0.15f, 0.15f, Alpha);
	TextRender()->Text(X, Y, FontSize, pText, -1.0f);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

float BestClientTeeRenderSize(const CGameClient *pGameClient, int ClientId)
{
	if(ClientId >= 0)
	{
		for(int LocalId : pGameClient->m_aLocalIds)
		{
			if(LocalId == ClientId)
				return 64.0f * g_Config.m_TcTeeScale / 100.0f;
		}
	}
	return 64.0f;
}

void BestClientRenderRealHitbox(IGraphics *pGraphics, CGameClient *pGameClient, int ClientId, vec2 Position)
{
	if(!pGraphics || !pGameClient || !g_Config.m_BcShowRealHitbox)
		return;
	if(ClientId < 0 || pGameClient->ViewSpecInfo().m_Active)
		return;
	if(ClientId != pGameClient->m_aLocalIds[g_Config.m_ClDummy])
		return;

	pGraphics->TextureClear();
	pGraphics->QuadsBegin();
	pGraphics->SetColor(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_BcShowRealHitboxColor, true)));
	pGraphics->DrawCircle(Position.x, Position.y, 2.0f, 12);
	pGraphics->QuadsEnd();
}

void BestClientRenderVotePercentages(CUi *pUi, ITextRender *pTextRender, const CUIRect &Bars, int Yes, int No, int Total)
{
	if(!pUi || !pTextRender || !g_Config.m_BcShowVotePercentage || Total <= 0)
		return;

	const int YesPct = (Yes * 100 + Total / 2) / Total;
	const int NoPct = (No * 100 + Total / 2) / Total;
	const float FontSize = Bars.h;
	char aBuf[16];

	str_format(aBuf, sizeof(aBuf), "%d%%", YesPct);
	pTextRender->TextColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
	pUi->DoLabel(&Bars, aBuf, FontSize, TEXTALIGN_ML);

	str_format(aBuf, sizeof(aBuf), "%d%%", NoPct);
	pUi->DoLabel(&Bars, aBuf, FontSize, TEXTALIGN_MR);

	pTextRender->TextColor(pTextRender->DefaultTextColor());
}

static int BestClientIndicatorImage(bool Developer, bool Fake, bool Light, bool Ego)
{
	if(Developer)
		return IMAGE_BCDEVICON;
	if(Fake)
		return IMAGE_BCFAKEICON;
	if(Ego)
		return IMAGE_BCEGOICON;
	return Light ? IMAGE_BCLIGHTICON : IMAGE_BCICON;
}

int CClientIndicator::PlayerIndicatorImage(int ClientId, bool *pIsBestClient) const
{
	const bool ValidClientId = ClientId >= 0 && ClientId < MAX_CLIENTS;
	const bool IsBestClient = ValidClientId && IsPlayerBestClient(ClientId);
	if(pIsBestClient)
		*pIsBestClient = IsBestClient;
	if(IsBestClient)
	{
		const bool Developer = IsPlayerDeveloper(ClientId);
		const bool Fake = !Developer && IsPlayerFakeVersion(ClientId);
		const bool CheckEdition = !Developer && !Fake;
		char aVersion[64];
		const bool Ego = CheckEdition && GetPlayerVersionLabel(ClientId, aVersion, sizeof(aVersion)) && str_comp(aVersion, BESTCLIENT_EGO_VERSION) == 0;
		const bool Light = CheckEdition && !Ego && IsPlayerLightEdition(ClientId);
		return BestClientIndicatorImage(Developer, Fake, Light, Ego);
	}
	if(!g_Config.m_BcClientIndicatorDetectOtherClients || !ValidClientId)
		return -1;

	const auto &ClientData = GameClient()->m_aClients[ClientId];
	return ClientData.m_Active && BestClientHasRushieMarker(ClientData.m_ColorBody, ClientData.m_ColorFeet) ? IMAGE_BCRUSHIEICON : -1;
}

int CClientIndicator::BrowserPlayerIndicatorImage(const CServerInfo::CClient &Player)
{
	return BestClientIndicatorImage(Player.m_BestClientDeveloper, Player.m_BestClientFake, Player.m_BestClientLight, Player.m_BestClientEgo);
}

int CClientIndicator::ServerIndicatorImage(const CServerInfo &Server)
{
	if(Server.m_NumBestClientPlayers == 0)
		return -1;
	if(Server.m_NumBestClientDeveloperPlayers == Server.m_NumBestClientPlayers)
		return IMAGE_BCDEVICON;
	const int Original = Server.m_NumBestClientOriginalPlayers;
	const int Light = Server.m_NumBestClientLightPlayers;
	const int Ego = Server.m_NumBestClientEgoPlayers;
	if(Original == 0 && Light == 0 && Ego == 0)
		return IMAGE_BCFAKEICON;
	if(Original >= Light && Original >= Ego)
		return IMAGE_BCICON;
	return Light >= Ego ? IMAGE_BCLIGHTICON : IMAGE_BCEGOICON;
}

void BestClientRenderIndicatorIcon(IGraphics *pGraphics, const CUIRect &Rect, bool Developer, bool Fake, bool Light, ColorRGBA Color)
{
	BestClientRenderIndicatorImage(pGraphics, Rect, BestClientIndicatorImage(Developer, Fake, Light, false), Color);
}

void BestClientRenderIndicatorImage(IGraphics *pGraphics, const CUIRect &Rect, int ImageId, ColorRGBA Color)
{
	if(!pGraphics || ImageId < 0 || ImageId >= NUM_IMAGES)
		return;

	pGraphics->TextureSet(g_pData->m_aImages[ImageId].m_Id);
	pGraphics->QuadsBegin();
	pGraphics->SetColor(Color);
	pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
	const IGraphics::CQuadItem Quad(Rect.x, Rect.y, Rect.w, Rect.h);
	pGraphics->QuadsDrawTL(&Quad, 1);
	pGraphics->QuadsEnd();
	pGraphics->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void BestClientRenderRushieIcon(IGraphics *pGraphics, const CUIRect &Rect)
{
	BestClientRenderIndicatorImage(pGraphics, Rect, IMAGE_BCRUSHIEICON);
}

int CBestClient::ClientSideSkinSlot(int ClientId) const
{
	if(!in_range(ClientId, MAX_CLIENTS - 1) || Client()->State() != IClient::STATE_ONLINE || Client()->IsSixup())
		return -1;

	if(ClientId == GameClient()->m_aLocalIds[0])
		return 0;
	return ClientId == GameClient()->m_aLocalIds[1] ? 1 : -1;
}

void CBestClient::ApplyClientSideSkinForSlot(CTeeRenderInfo &RenderInfo, int Slot)
{
	if(Slot < 0 || Client()->IsSixup())
		return;

	const char *pSkinName = Slot == 0 ? g_Config.m_BcPlayerClientSideSkin : g_Config.m_BcDummyClientSideSkin;
	if(pSkinName[0] == '\0')
		return;

	if(const CSkin *pSkin = GameClient()->m_Skins.FindOrNullptr(pSkinName))
		RenderInfo.Apply(pSkin);
}

CTeeRenderInfo CBestClient::TeeRenderInfoForClient(int ClientId)
{
	if(!in_range(ClientId, MAX_CLIENTS - 1))
		return {};

	CTeeRenderInfo Info = GameClient()->m_aClients[ClientId].m_RenderInfo;
	ApplyClientSideSkinForSlot(Info, ClientSideSkinSlot(ClientId));
	return Info;
}

CTeeRenderInfo CBestClient::TeeRenderInfoForEvent(const CManagedTeeRenderInfo &Info)
{
	CTeeRenderInfo RenderInfo = Info.TeeRenderInfo();
	ApplyClientSideSkinForSlot(RenderInfo, Info.ClientSideSkinSlot());
	return RenderInfo;
}

std::shared_ptr<CManagedTeeRenderInfo> CGameClient::CreateManagedTeeRenderInfo(const CClientData &Client, int ClientId)
{
	auto pInfo = CreateManagedTeeRenderInfo(Client.m_RenderInfo, Client.ToSkinDescriptor());
	pInfo->m_ClientSideSkinSlot = m_BestClient.ClientSideSkinSlot(ClientId);
	return pInfo;
}

bool CBestClient::ApplyFrozenSkin(CTeeRenderInfo &RenderInfo, bool Frozen)
{
	if(!Frozen || g_Config.m_BcFrozenSkin[0] == '\0' || GameClient()->m_GameInfo.m_NoSkinChangeForFrozen)
		return false;

	const CSkin *pSkin = GameClient()->m_Skins.FindOrNullptr(g_Config.m_BcFrozenSkin);
	if(pSkin == nullptr)
		return false;

	const float Brightness = 1.0f - g_Config.m_BcFrozenSkinDarken / 100.0f;
	RenderInfo.m_aSixup[g_Config.m_ClDummy].Reset();
	RenderInfo.Apply(pSkin);
	RenderInfo.m_CustomColoredSkin = false;
	RenderInfo.m_ColorBody = ColorRGBA(Brightness, Brightness, Brightness);
	RenderInfo.m_ColorFeet = ColorRGBA(Brightness, Brightness, Brightness);
	return true;
}

bool CBestClient::UseDefaultFreezeColor(int ClientId, bool Frozen) const
{
	return g_Config.m_BcDisableColoredFreezeForSelf && Frozen && ClientId == GameClient()->m_Snap.m_LocalClientId;
}

void CBestClient::EnsureAudioDefaultPack()
{
	const char *pDefaultDir = "assets/audio/default";
	if(Storage()->FolderExists(pDefaultDir, IStorage::TYPE_SAVE))
		return;

	Storage()->CreateFolder("assets", IStorage::TYPE_SAVE);
	Storage()->CreateFolder("assets/audio", IStorage::TYPE_SAVE);
	if(!Storage()->CreateFolder(pDefaultDir, IStorage::TYPE_SAVE))
		return;

	auto CopySound = [](const char *pName, int IsDir, int, void *pUser) {
		auto *pStorage = static_cast<IStorage *>(pUser);
		if(IsDir || !str_endswith(pName, ".wv"))
			return 0;

		char aSrc[IO_MAX_PATH_LENGTH];
		str_format(aSrc, sizeof(aSrc), "audio/%s", pName);

		void *pData;
		unsigned DataSize;
		if(!BcAudioPack::ReadDefault(pStorage, aSrc, IStorage::TYPE_ALL, &pData, &DataSize))
			return 0;

		char aDst[IO_MAX_PATH_LENGTH];
		char aDstFull[IO_MAX_PATH_LENGTH];
		str_format(aDst, sizeof(aDst), "assets/audio/default/%s", pName);
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, aDst, aDstFull, sizeof(aDstFull));

		IOHANDLE File = io_open(aDstFull, IOFLAG_WRITE);
		if(File)
		{
			io_write(File, pData, DataSize);
			io_close(File);
		}
		free(pData);
		return 0;
	};

	char aAudioDir[IO_MAX_PATH_LENGTH];
	Storage()->GetBinaryPath("data/audio", aAudioDir, sizeof(aAudioDir));
	if(fs_is_dir(aAudioDir))
		fs_listdir(aAudioDir, CopySound, IStorage::TYPE_ABSOLUTE, Storage());
	else
		Storage()->ListDirectory(IStorage::TYPE_ALL, "audio", CopySound, Storage());
}

namespace
{
	bool JsonIntField(const json_value *pValue, int *pOut)
	{
		if(!pValue || pValue == &json_value_none || !pOut)
			return false;
		if(pValue->type == json_integer && pValue->u.integer >= 0 && pValue->u.integer <= std::numeric_limits<int>::max())
		{
			*pOut = (int)pValue->u.integer;
			return true;
		}
		if(pValue->type == json_double && pValue->u.dbl >= 0 && pValue->u.dbl <= std::numeric_limits<int>::max())
		{
			*pOut = (int)pValue->u.dbl;
			return true;
		}
		return false;
	}
}

void CBestClient::ResetFindHours()
{
	if(m_pFindHoursTask)
	{
		m_pFindHoursTask->Abort();
		m_pFindHoursTask = nullptr;
	}
}

void CBestClient::FetchFindHours(const char *pName)
{
	if(!pName || pName[0] == '\0')
		return;
	if(m_pFindHoursTask && !m_pFindHoursTask->Done())
	{
		GameClient()->Echo(Localize("Request already in progress"));
		return;
	}

	str_copy(m_aFindHoursPlayer, pName, sizeof(m_aFindHoursPlayer));

	char aEncoded[256];
	EscapeUrl(aEncoded, sizeof(aEncoded), pName);
	char aUrl[512];
	str_format(aUrl, sizeof(aUrl), "https://ddstats.tw/player/json?player=%s", aEncoded);

	m_pFindHoursTask = HttpGet(aUrl);
	m_pFindHoursTask->MaxResponseSize(2 * 1024 * 1024);
	m_pFindHoursTask->Timeout(CTimeout{20000, 0, 500, 10});
	m_pFindHoursTask->LogProgress(HTTPLOG::SENSITIVE);
	m_pFindHoursTask->FailOnErrorStatus(false);
	Http()->Run(m_pFindHoursTask);
}

void CBestClient::UpdateFindHours()
{
	if(!m_pFindHoursTask || !m_pFindHoursTask->Done())
		return;

	std::shared_ptr<IHttpRequest> pTask = std::move(m_pFindHoursTask);
	if(pTask->State() != EHttpState::DONE || pTask->StatusCode() != 200)
	{
		if(pTask->State() != EHttpState::ABORTED)
			GameClient()->Echo(Localize("Find hours failed"));
		return;
	}

	json_value *pRoot = BestClient::ParseHttpJson(*pTask, 16 * 1024 * 1024);
	int Seconds = 0;
	int Points = 0;
	bool Ok = false;
	if(pRoot && pRoot->type == json_object)
	{
		const json_value *pGeneral = json_object_get(pRoot, "general_activity");
		const json_value *pProfile = json_object_get(pRoot, "profile");
		if(pGeneral && pGeneral != &json_value_none && pGeneral->type == json_object &&
			pProfile && pProfile != &json_value_none && pProfile->type == json_object)
		{
			Ok = JsonIntField(json_object_get(pGeneral, "total_seconds_played"), &Seconds) &&
			     JsonIntField(json_object_get(pProfile, "points"), &Points);
		}
	}
	if(pRoot)
		json_value_free(pRoot);

	if(!Ok)
	{
		GameClient()->Echo(Localize("Find hours failed"));
		return;
	}

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), Localize("Player %s has %d hours and %d points"), m_aFindHoursPlayer, Seconds / 3600, Points);
	GameClient()->Echo(aBuf);
}

void CBestClient::CopyPlayerSkin(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	const CGameClient::CClientData &ClientData = GameClient()->m_aClients[ClientId];
	if(ClientData.m_aSkinName[0] == '\0')
	{
		GameClient()->Echo(Localize("No skin found"));
		return;
	}

	if(g_Config.m_ClDummy)
	{
		str_copy(g_Config.m_ClDummySkin, ClientData.m_aSkinName, sizeof(g_Config.m_ClDummySkin));
		g_Config.m_ClDummyUseCustomColor = ClientData.m_UseCustomColor;
		g_Config.m_ClDummyColorBody = ClientData.m_ColorBody;
		g_Config.m_ClDummyColorFeet = ClientData.m_ColorFeet;
		GameClient()->SendDummyInfo(false);
	}
	else
	{
		str_copy(g_Config.m_ClPlayerSkin, ClientData.m_aSkinName, sizeof(g_Config.m_ClPlayerSkin));
		g_Config.m_ClPlayerUseCustomColor = ClientData.m_UseCustomColor;
		g_Config.m_ClPlayerColorBody = ClientData.m_ColorBody;
		g_Config.m_ClPlayerColorFeet = ClientData.m_ColorFeet;
		GameClient()->SendInfo(false);
	}

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), Localize("Copied skin from %s"), ClientData.m_aName);
	GameClient()->Echo(aBuf);
}

bool CBestClient::CanCopyGunpack(int ClientId) const
{
	return m_SharedGunpacks.CanCopy(*GameClient(), ClientId);
}

void CBestClient::CopyGunpack(int ClientId)
{
	m_SharedGunpacks.Copy(*GameClient(), ClientId);
}

float BestClientScoreboardPlayerPopupHeight(const CGameClient *pGameClient, bool IsLocal, bool IsSpectatorRow, int ClientId, bool ShowCopyGunpack)
{
	constexpr float OuterPopupPadding = 2.0f * (1.0f + 4.0f);
	constexpr float InnerMargin = 10.0f;
	constexpr float LabelHeight = 12.0f;
	constexpr float ItemSpacing = 2.0f;
	constexpr float ButtonHeight = 17.5f;
	constexpr float QuickActionHeight = 25.0f + ItemSpacing * 2.0f;
	constexpr float ButtonRow = ButtonHeight + ItemSpacing * 2.0f;

	int ExtraButtonRows = 0;
	const int LocalId = pGameClient->m_aLocalIds[g_Config.m_ClDummy];
	const int LocalTeam = LocalId >= 0 && LocalId < MAX_CLIENTS ? pGameClient->m_Teams.Team(LocalId) : TEAM_FLOCK;
	const int TargetTeam = ClientId >= 0 && ClientId < MAX_CLIENTS ? pGameClient->m_Teams.Team(ClientId) : TEAM_FLOCK;
	const bool LocalInTeam = LocalTeam != TEAM_FLOCK && LocalTeam != TEAM_SUPER;
	const bool TargetInTeam = TargetTeam != TEAM_FLOCK && TargetTeam != TEAM_SUPER;
	const bool LocalIsTarget = LocalId == ClientId;
	if(LocalInTeam || TargetInTeam)
	{
		if(LocalInTeam && LocalTeam == TargetTeam)
			ExtraButtonRows++;
		if(TargetInTeam && LocalTeam != TargetTeam)
			ExtraButtonRows++;
		if(LocalInTeam && TargetTeam != LocalTeam)
			ExtraButtonRows++;
		if(!LocalIsTarget && LocalInTeam && TargetTeam == LocalTeam)
			ExtraButtonRows++;
		if(LocalInTeam && LocalTeam == TargetTeam)
			ExtraButtonRows++;
	}

	int ButtonRows = 7;
	if(ShowCopyGunpack)
		ButtonRows++;
	if(!IsSpectatorRow)
		ButtonRows++;
	if(!BestClientPlatform::MOBILE && !IsLocal && g_Config.m_BcVoiceChatEnable)
		ButtonRows += 2;
	ButtonRows += ExtraButtonRows;

	float Height = OuterPopupPadding + InnerMargin + LabelHeight;
	if(!IsLocal)
		Height += QuickActionHeight * 2.0f;
	Height += ButtonRows * ButtonRow;
	if(ExtraButtonRows != 0)
		Height += ItemSpacing * 4.0f;
	return Height;
}

CNetObj_PlayerInput CControls::FastInputSnapshot(int Dummy) const
{
	CNetObj_PlayerInput Input = m_aInputData[Dummy];
	if(Dummy == g_Config.m_ClDummy)
	{
		const bool LeftPressed = m_aInputDirectionLeft[Dummy] != 0;
		const bool RightPressed = m_aInputDirectionRight[Dummy] != 0;
		Input.m_Direction = GameClient()->m_SnapTap.ResolveMovementDirection(Dummy, LeftPressed, RightPressed, false);
		ApplyInputDebounce(Dummy, Input);
	}
	return Input;
}

bool CGameClient::IsSnapshotMapReady() const
{
	return m_Layers.GameLayer() && m_Collision.GameLayer() && m_Collision.GetWidth() > 0 && m_Collision.GetHeight() > 0;
}

bool CGameClient::IsMeowClientInputMode() const
{
	return m_MeowInput.IsActive() || m_SnowInput.IsActive() || m_NextInput.IsActive();
}

const CNetObj_PlayerInput &CGameClient::FastInput(int Dummy) const
{
	if(m_MeowInput.IsActive())
		return m_MeowInput.Input(Dummy);
	if(m_SnowInput.IsActive())
		return m_SnowInput.Input(Dummy);
	if(m_NextInput.IsActive())
		return m_NextInput.Input(Dummy);
	return m_Controls.m_aFastInput[Dummy];
}

int CGameClient::MeowClientSelfTicks(bool SnowHookLogic) const
{
	if(m_MeowInput.IsActive())
		return m_MeowInput.SelfTickOffset();
	if(m_SnowInput.IsActive())
		return SnowHookLogic ? m_SnowInput.HookTickOffset() : m_SnowInput.PredictionTickOffset();
	if(m_NextInput.IsActive())
		return m_NextInput.SelfTickOffset();
	return 0;
}

int CGameClient::MeowClientOthersTicks(bool SnowHookLogic) const
{
	if(m_MeowInput.IsActive())
		return m_MeowInput.OthersTickOffset();
	if(m_SnowInput.Others())
		return SnowHookLogic ? m_SnowInput.HookTickOffset() : m_SnowInput.PredictionTickOffset();
	if(m_NextInput.IsActive())
		return m_NextInput.OthersTickOffset();
	return 0;
}

const CGameClient::CSnapState::CSpectateInfo &CGameClient::ViewSpecInfo() const
{
	if(m_Snap.m_SpecInfo.m_Active && m_FastPractice.Playing())
	{
		static const CSnapState::CSpectateInfo s_PlayerView{};
		return s_PlayerView;
	}
	return m_FastPractice.LocalSpectating() ? m_PracticeSpecInfo : m_Snap.m_SpecInfo;
}

void CCamera::RestorePracticeCursor(int Conn)
{
	if(m_CamType != CAMTYPE_SPEC)
		return;
	auto &Controls = GameClient()->m_Controls;
	Controls.m_aMousePos[Conn] = m_aLastPos[Conn];
	Controls.m_aMouseInputType[Conn] = CControls::EMouseInputType::AUTOMATED;
	m_CamType = CAMTYPE_PLAYER;
}

const CGameClient::CSnapState::CCharacterInfo &CGameClient::ViewCharacter(int Id) const
{
	if(m_FastPractice.IsPracticeParticipant(Id))
		return m_aPracticeViews[Id == m_FastPractice.ControlledPracticeId() ? g_Config.m_ClDummy : !g_Config.m_ClDummy];
	return m_Snap.m_aCharacters[Id];
}

const CNetObj_Character *CGameClient::ViewLocalCharacter() const
{
	if(!m_FastPractice.Active())
		return m_Snap.m_pLocalCharacter;
	return m_FastPractice.Playing() ? &ViewCharacter(m_FastPractice.ControlledPracticeId()).m_Cur : nullptr;
}

bool CGameClient::ViewFrozen(int Id) const
{
	const auto &Data = m_aClients[Id];
	if(m_FastPractice.IsPracticeParticipant(Id))
		return Data.m_Predicted.m_FreezeEnd != 0 || Data.m_Predicted.m_DeepFrozen;
	return Data.m_FreezeEnd > 0 || Data.m_DeepFrozen;
}
