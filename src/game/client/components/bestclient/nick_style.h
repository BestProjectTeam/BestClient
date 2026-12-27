/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_NICK_STYLE_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_NICK_STYLE_H

#include <base/color.h>

#include <engine/shared/protocol.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class CAbstractPacker;
class CUnpacker;
struct CNetObj_PlayerInfo;

class CBcNickStyle
{
	enum class EEffect
	{
		RESET,
		COLOR,
		GRADIENT,
		RAINBOW,
		ANIMATED_GRADIENT,
		COLOR_FADE,
		PULSE,
		WAVE,
		SHINE
	};

	struct CFormat
	{
		std::string_view m_Name;
		EEffect m_Effect;
		size_t m_MinColors;
		size_t m_MaxColors;
		bool m_Period;
		bool m_Direction;
	};
	static constexpr CFormat ms_aFormats[] = {
		{"color", EEffect::COLOR, 1, 1, false, false},
		{"gradient", EEffect::GRADIENT, 2, 16, false, false},
		{"rainbow", EEffect::RAINBOW, 0, 0, true, true},
		{"animated_gradient", EEffect::ANIMATED_GRADIENT, 2, 16, true, true},
		{"color_fade", EEffect::COLOR_FADE, 2, 16, true, false},
		{"pulse", EEffect::PULSE, 1, 1, true, false},
		{"wave", EEffect::WAVE, 2, 2, true, true},
		{"shine", EEffect::SHINE, 2, 2, true, true},
	};

	EEffect m_Effect = EEffect::RESET;
	std::vector<ColorRGBA> m_vColors;
	int m_PeriodMs = 0;
	bool m_Left = false;

public:
	unsigned m_Revision = 0;

	static std::optional<CBcNickStyle> Parse(std::string_view Command);
	void PackDemo(CAbstractPacker &Packer) const;
	static std::optional<CBcNickStyle> UnpackDemo(CUnpacker &Unpacker);
	static ColorRGBA SampleColorStops(const std::vector<ColorRGBA> &vColors, float Position, bool Loop = true);
	bool SameEffect(const CBcNickStyle &Other) const;
	bool Active() const { return m_Effect != EEffect::RESET; }
	float Phase(double Time) const;
	ColorRGBA Sample(float Position, float Phase) const;
};

struct CBcNickGroup
{
	enum
	{
		NAMEPLATE = 1,
		SCOREBOARD = 2,
		CHAT = 4,
		KILLFEED = 8,
		HUD = 16,
	};

	std::string m_Name;
	std::string m_Prefix;
	std::string m_Suffix;
	char m_aDescription[129] = {};
	ColorRGBA m_PrefixColor = ColorRGBA(0xffffffu);
	ColorRGBA m_SuffixColor = ColorRGBA(0xffffffu);
	ColorRGBA m_Background;
	CBcNickStyle m_Style;
	int m_Priority = 0;
	int m_Display = NAMEPLATE | SCOREBOARD | HUD;
	unsigned m_Revision = 0;
	bool SetProperty(std::string_view Action, std::string_view Command);
};

class CBcNickStyles
{
	static constexpr int MAX_GROUPS = 32;
	struct CSlot
	{
		CBcNickStyle m_Style;
		char m_aOwner[MAX_NAME_LENGTH] = {};
		double m_Expires = 0;
		double m_WindowEnd = 0;
		int m_Attempts = 0;
		int m_GroupAttempts = 0;
		uint32_t m_Groups = 0;
		double m_aUntil[MAX_GROUPS] = {};
		unsigned m_Membership = 0;

		bool Active() const { return m_Style.Active() || m_Groups; }
		void UpdateWindow(double Now);
		void ClearOwner();
	};
	CSlot m_aSlots[MAX_CLIENTS];
	CBcNickGroup m_aGroups[MAX_GROUPS];
	int m_Sorting = 1;
	int m_Definitions = 0;
	double m_DefinitionWindowEnd = 0;

	int FindGroup(std::string_view Name) const;
	void Assign(std::string_view Action, int Id, std::string_view Command, double Now, unsigned &NextRevision, double GameTime);
	void ReceiveGroup(std::string_view Command, double Now, unsigned &NextRevision, double GameTime);

public:
	static constexpr int MAX_COMMAND_LENGTH = 160;
	static constexpr int MAX_GROUP_COMMAND_LENGTH = 256;
	static constexpr int MAX_DEMO_STATE_SIZE = 48 * 1024;
	void PackDemo(CAbstractPacker &Packer, double GameTime) const;
	bool UnpackDemo(CUnpacker &Unpacker, unsigned &NextRevision, double GameTime);
	void Clear();
	void Expire(double GameTime);
	void Receive(CUnpacker &Unpacker, double Now, unsigned &NextRevision, double GameTime, bool DemoPlayback = false);
	void Observe(int ClientId, const char *pName, double Now);
	bool Pending(int ClientId) const;
	const CBcNickStyle *Get(int ClientId) const;
	const CBcNickGroup *Group(int ClientId, int Display, double GameTime) const;
	unsigned Membership(int ClientId) const;
	bool Sort(const CNetObj_PlayerInfo **ppPlayers, const int *pTeams, double GameTime) const;
	int Sorting() const { return m_Sorting; }
};

#endif
