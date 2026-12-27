#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_NICK_STYLE_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_NICK_STYLE_H

#include <base/color.h>

#include <engine/shared/protocol.h>

#include <optional>
#include <string_view>
#include <vector>

class CUnpacker;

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

	EEffect m_Effect = EEffect::RESET;
	std::vector<ColorRGBA> m_vColors;
	int m_PeriodMs = 0;
	bool m_Left = false;

public:
	unsigned m_Revision = 0;

	static std::optional<CBcNickStyle> Parse(std::string_view Parameters);
	static ColorRGBA SampleColorStops(const std::vector<ColorRGBA> &vColors, float Position, bool Loop = true);
	bool SameEffect(const CBcNickStyle &Other) const;
	bool Active() const { return m_Effect != EEffect::RESET; }
	float Phase(double Time) const;
	ColorRGBA Sample(float Position, float Phase) const;
};

class CBcNickStyles
{
	struct CSlot
	{
		CBcNickStyle m_Style;
		char m_aOwner[MAX_NAME_LENGTH] = {};
		double m_Expires = 0;
		double m_WindowEnd = 0;
		int m_Attempts = 0;
	};
	CSlot m_aSlots[MAX_CLIENTS];

public:
	static constexpr int MAX_COMMAND_LENGTH = 160;
	void Clear();
	void Receive(CUnpacker &Unpacker, double Now, unsigned &NextRevision);
	void Observe(int ClientId, const char *pName, double Now);
	bool Pending(int ClientId) const;
	const CBcNickStyle *Get(int ClientId) const;
};

#endif
