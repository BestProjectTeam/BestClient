#include "nick_style.h"

#include <base/str.h>

#include <engine/shared/packer.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace
{
	std::string_view NextWord(std::string_view &Text)
	{
		const size_t Start = Text.find_first_not_of(' ');
		Text.remove_prefix(std::min(Start, Text.size()));
		const std::string_view Word = Text.substr(0, Text.find(' '));
		Text.remove_prefix(Word.size());
		return Word;
	}

	bool ReadNumber(std::string_view Word, int &Value, int Base = 10)
	{
		if(Word.empty() || Word.front() == '-')
			return false;
		const char *pEnd = Word.data() + Word.size();
		const auto Result = std::from_chars(Word.data(), pEnd, Value, Base);
		return Result.ec == std::errc() && Result.ptr == pEnd;
	}

	ColorRGBA Blend(const ColorRGBA &A, const ColorRGBA &B, float Amount)
	{
		return ColorRGBA(mix(A.r, B.r, Amount), mix(A.g, B.g, Amount), mix(A.b, B.b, Amount));
	}
}

std::optional<CBcNickStyle> CBcNickStyle::Parse(std::string_view Command)
{
	CBcNickStyle Style;

	struct CFormat
	{
		std::string_view m_Name;
		EEffect m_Effect;
		size_t m_MinColors;
		size_t m_MaxColors;
		bool m_Period;
		bool m_Direction;
	};
	static constexpr CFormat s_aFormats[] = {
		{"color", EEffect::COLOR, 1, 1, false, false},
		{"gradient", EEffect::GRADIENT, 2, 16, false, false},
		{"rainbow", EEffect::RAINBOW, 0, 0, true, true},
		{"animated_gradient", EEffect::ANIMATED_GRADIENT, 2, 16, true, true},
		{"color_fade", EEffect::COLOR_FADE, 2, 16, true, false},
		{"pulse", EEffect::PULSE, 1, 1, true, false},
		{"wave", EEffect::WAVE, 2, 2, true, true},
		{"shine", EEffect::SHINE, 2, 2, true, true},
	};
	const auto *pFormat = std::ranges::find(s_aFormats, NextWord(Command), &CFormat::m_Name);
	if(pFormat == std::end(s_aFormats))
		return std::nullopt;
	Style.m_Effect = pFormat->m_Effect;

	if(pFormat->m_MaxColors > 0)
	{
		auto Colors = NextWord(Command);
		while(true)
		{
			const auto Hex = Colors.substr(0, Colors.find(','));
			int Rgb;
			if(Hex.size() != 6 || !ReadNumber(Hex, Rgb, 16) || Style.m_vColors.size() >= pFormat->m_MaxColors)
				return std::nullopt;
			Style.m_vColors.emplace_back((unsigned)Rgb);
			if(Hex.size() == Colors.size())
				break;
			Colors.remove_prefix(Hex.size() + 1);
		}
		if(Style.m_vColors.size() < pFormat->m_MinColors)
			return std::nullopt;
	}

	if(pFormat->m_Period && (!ReadNumber(NextWord(Command), Style.m_PeriodMs) || Style.m_PeriodMs < 250 || Style.m_PeriodMs > 60000))
		return std::nullopt;
	if(pFormat->m_Direction)
	{
		const auto Direction = NextWord(Command);
		if(Direction != "left" && Direction != "right")
			return std::nullopt;
		Style.m_Left = Direction == "left";
	}
	if(!NextWord(Command).empty())
		return std::nullopt;
	return Style;
}

bool CBcNickStyle::SameEffect(const CBcNickStyle &Other) const
{
	return m_Effect == Other.m_Effect && m_PeriodMs == Other.m_PeriodMs && m_Left == Other.m_Left && m_vColors == Other.m_vColors;
}

void CBcNickStyles::Clear()
{
	for(auto &Slot : m_aSlots)
		Slot = {};
}

void CBcNickStyles::Receive(CUnpacker &Unpacker, double Now, unsigned &NextRevision)
{
	const unsigned char *pStart = Unpacker.GetRaw(0);
	if(!pStart)
		return;
	const unsigned char *pEnd = Unpacker.CompleteData() + Unpacker.CompleteSize();
	if(pEnd - pStart > MAX_COMMAND_LENGTH + 1)
		return;
	const char *pCommand = Unpacker.GetString(0);
	if(Unpacker.Error() || Unpacker.GetRaw(0) != pEnd)
		return;
	std::string_view Command(pCommand, pEnd - pStart - 1);
	int ClientId;
	if(NextWord(Command) != "nickstyle" || !ReadNumber(NextWord(Command), ClientId) || ClientId >= MAX_CLIENTS)
		return;

	CSlot &Slot = m_aSlots[ClientId];
	if(Now >= Slot.m_WindowEnd)
	{
		Slot.m_WindowEnd = Now + 1.0;
		Slot.m_Attempts = 0;
	}
	auto Parameters = Command;
	if(NextWord(Parameters) == "reset")
	{
		if(NextWord(Parameters).empty() && Slot.m_Style.Active())
			Slot.m_Style = {};
		return;
	}
	if(Slot.m_Attempts >= 4)
		return;
	++Slot.m_Attempts;

	auto Style = CBcNickStyle::Parse(Command);
	if(!Style || Slot.m_Style.SameEffect(*Style))
		return;
	if(++NextRevision == 0)
		++NextRevision;
	Style->m_Revision = NextRevision;
	if(!Slot.m_Style.Active())
		Slot.m_aOwner[0] = '\0';
	Slot.m_Style = std::move(*Style);
	Slot.m_Expires = Now + 3.0;
}

void CBcNickStyles::Observe(int ClientId, const char *pName, double Now)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CSlot &Slot = m_aSlots[ClientId];
	if(!Slot.m_Style.Active())
		return;

	if(Slot.m_aOwner[0])
	{
		if(!pName || str_comp(Slot.m_aOwner, pName) != 0)
			Slot.m_Style = {};
	}
	else if(Now >= Slot.m_Expires)
		Slot.m_Style = {};
	else if(pName && pName[0])
		str_copy(Slot.m_aOwner, pName);
}

bool CBcNickStyles::Pending(int ClientId) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aSlots[ClientId].m_Style.Active() && !m_aSlots[ClientId].m_aOwner[0];
}

const CBcNickStyle *CBcNickStyles::Get(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return nullptr;
	const CSlot &Slot = m_aSlots[ClientId];
	return Slot.m_Style.Active() && Slot.m_aOwner[0] ? &Slot.m_Style : nullptr;
}

float CBcNickStyle::Phase(double Time) const
{
	return m_PeriodMs == 0 ? 0.0f : (float)std::fmod(Time * 1000.0 / m_PeriodMs, 1.0);
}

ColorRGBA CBcNickStyle::SampleColorStops(const std::vector<ColorRGBA> &vColors, float Position, bool Loop)
{
	if(vColors.empty())
		return ColorRGBA(1.0f, 1.0f, 1.0f);
	const int Count = (int)vColors.size();
	const float Scaled = Loop ? (Position - std::floor(Position)) * Count : Position * (Count - 1);
	const int Index = (int)Scaled % Count;
	return Blend(vColors[Index], vColors[(Index + 1) % Count], Scaled - std::floor(Scaled));
}

ColorRGBA CBcNickStyle::Sample(float Position, float Phase) const
{
	const float Shift = Position * 0.75f + (m_Left ? Phase : -Phase);
	switch(m_Effect)
	{
	case EEffect::COLOR:
		return m_vColors[0];
	case EEffect::GRADIENT:
		return SampleColorStops(m_vColors, Position, false);
	case EEffect::RAINBOW:
		return color_cast<ColorRGBA>(ColorHSLA(Shift - std::floor(Shift), 1.0f, 0.5f));
	case EEffect::ANIMATED_GRADIENT:
		return SampleColorStops(m_vColors, Shift);
	case EEffect::COLOR_FADE:
		return SampleColorStops(m_vColors, Phase);
	case EEffect::PULSE:
		return Blend(m_vColors[0], ColorRGBA(0.0f, 0.0f, 0.0f), 0.35f * (1.0f - std::cos(2.0f * pi * Phase)));
	case EEffect::WAVE:
		return Blend(m_vColors[0], m_vColors[1], 0.5f + 0.5f * std::cos(2.0f * pi * Shift));
	case EEffect::SHINE:
	{
		const float Center = (m_Left ? 1.0f - Phase : Phase) * 1.4f - 0.2f;
		const float Amount = std::max(0.0f, 1.0f - std::abs(Position - Center) * 5.0f);
		return Blend(m_vColors[0], m_vColors[1], Amount);
	}
	case EEffect::RESET:
		return ColorRGBA(1.0f, 1.0f, 1.0f);
	}
	return ColorRGBA(1.0f, 1.0f, 1.0f);
}
