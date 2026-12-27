#include "nick_style.h"

#include <base/str.h>

#include <engine/shared/packer.h>

#include <generated/protocol.h>

#include <game/teamscore.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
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

	unsigned NewRevision(unsigned &Revision)
	{
		if(++Revision == 0)
			++Revision;
		return Revision;
	}

	bool ValidLabel(std::string_view Label, int MaxChars)
	{
		if(Label.empty())
			return false;
		const char *p = Label.data();
		while(p < Label.data() + Label.size())
		{
			const int Ch = str_utf8_decode(&p);
			if(--MaxChars < 0 || (Ch != ' ' && str_utf8_isspace(Ch)) || (Ch >= 0x7f && Ch <= 0x9f) ||
				Ch == 0xad || Ch == 0x61c || (Ch >= 0x2065 && Ch <= 0x2069) || (Ch >= 0xe0000 && Ch <= 0xe007f))
				return false;
		}
		return true;
	}

	bool ReadColor(std::string_view Word, ColorRGBA &Color)
	{
		int Value;
		if(Word.size() != 6 || !ReadNumber(Word, Value, 16))
			return false;
		Color = ColorRGBA((unsigned)Value);
		return true;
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
	for(auto &Group : m_aGroups)
		Group = {};
	m_Sorting = 1;
	m_Definitions = 0;
	m_DefinitionWindowEnd = 0;
}

void CBcNickStyles::Expire(double GameTime)
{
	for(auto &Slot : m_aSlots)
	{
		if(!Slot.m_Groups)
			continue;
		for(uint32_t Bits = Slot.m_Groups; Bits; Bits &= Bits - 1)
		{
			const int Index = std::countr_zero(Bits);
			if(GameTime >= Slot.m_aUntil[Index])
				Slot.m_Groups &= ~(1u << Index);
		}
		if(!Slot.m_Groups)
			Slot.m_Membership = 0;
	}
}

void CBcNickStyles::CSlot::UpdateWindow(double Now)
{
	if(Now >= m_WindowEnd)
	{
		m_WindowEnd = Now + 1.0;
		m_Attempts = 0;
		m_GroupAttempts = 0;
	}
}

void CBcNickStyles::CSlot::ClearOwner()
{
	m_Style = {};
	m_Groups = 0;
	m_Membership = 0;
	m_aOwner[0] = '\0';
}

void CBcNickStyles::Receive(CUnpacker &Unpacker, double Now, unsigned &NextRevision, double GameTime, bool DemoPlayback)
{
	const unsigned char *pStart = Unpacker.GetRaw(0);
	if(!pStart)
		return;
	const unsigned char *pEnd = Unpacker.CompleteData() + Unpacker.CompleteSize();
	if(pEnd - pStart > MAX_GROUP_COMMAND_LENGTH + 1 + (DemoPlayback ? 3 : 0))
		return;
	const char *pCommand = Unpacker.GetString(0);
	const unsigned char *pAfter = Unpacker.GetRaw(0);
	if(!pAfter || pAfter - pStart > MAX_GROUP_COMMAND_LENGTH + 1)
		return;
	if(pAfter != pEnd)
	{
		if(!DemoPlayback || Unpacker.CompleteSize() % 4 != 0 || pEnd - pAfter > 3 ||
			!std::all_of(pAfter, pEnd, [](unsigned char Byte) { return Byte == 0; }))
			return;
	}
	std::string_view Command(pCommand, pAfter - pStart - 1);
	const auto Type = NextWord(Command);
	if(Type == "nickgroup")
	{
		ReceiveGroup(Command, Now, NextRevision, GameTime);
		return;
	}
	int ClientId;
	if(Type != "nickstyle" || pAfter - pStart > MAX_COMMAND_LENGTH + 1 || !ReadNumber(NextWord(Command), ClientId) || ClientId >= MAX_CLIENTS)
		return;

	CSlot &Slot = m_aSlots[ClientId];
	Slot.UpdateWindow(Now);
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
	Style->m_Revision = NewRevision(NextRevision);
	if(!Slot.Active())
		Slot.m_aOwner[0] = '\0';
	Slot.m_Style = std::move(*Style);
	Slot.m_Expires = Now + 3.0;
}

int CBcNickStyles::FindGroup(std::string_view Name) const
{
	for(int i = 0; i < MAX_GROUPS; ++i)
		if(m_aGroups[i].m_Name == Name)
			return i;
	return -1;
}

void CBcNickStyles::Assign(std::string_view Action, int Id, std::string_view Command, double Now, unsigned &NextRevision, double GameTime)
{
	CSlot &Slot = m_aSlots[Id];
	if(Action == "reset")
	{
		if(NextWord(Command).empty())
		{
			Slot.m_Groups = 0;
			Slot.m_Membership = 0;
		}
		return;
	}
	Slot.UpdateWindow(Now);
	if(Slot.m_GroupAttempts >= 8)
		return;
	++Slot.m_GroupAttempts;
	auto Names = NextWord(Command);
	uint32_t Mask = 0;
	while(true)
	{
		const auto Name = Names.substr(0, Names.find(','));
		if(Name.empty())
			return;
		const int Index = FindGroup(Name);
		if(Index < 0)
			return;
		Mask |= 1u << Index;
		if(Name.size() == Names.size())
			break;
		Names.remove_prefix(Name.size() + 1);
	}
	const auto Duration = NextWord(Command);
	int Seconds = 0;
	if(!Duration.empty() && (Action == "remove" || !ReadNumber(Duration, Seconds) || Seconds < 1 || Seconds > 31536000))
		return;
	if(!NextWord(Command).empty())
		return;

	const uint32_t Groups = Action == "set" ? Mask : Action == "add" ? (Slot.m_Groups | Mask) : (Slot.m_Groups & ~Mask);
	if(Action != "remove")
	{
		const double Until = Seconds ? GameTime + Seconds : std::numeric_limits<double>::infinity();
		for(uint32_t Bits = Mask; Bits; Bits &= Bits - 1)
			Slot.m_aUntil[std::countr_zero(Bits)] = Until;
	}
	if(Groups == Slot.m_Groups)
		return;
	if(!Slot.Active())
	{
		Slot.m_aOwner[0] = '\0';
		Slot.m_Expires = Now + 3.0;
	}
	Slot.m_Groups = Groups;
	if(!Groups)
		Slot.m_Membership = 0;
	else if(!Slot.m_Membership)
		Slot.m_Membership = NewRevision(NextRevision);
}

void CBcNickStyles::ReceiveGroup(std::string_view Command, double Now, unsigned &NextRevision, double GameTime)
{
	const auto Action = NextWord(Command);
	const auto Target = NextWord(Command);
	if(Target.empty())
		return;
	if(Action == "set" || Action == "add" || Action == "remove" || Action == "reset")
	{
		int Id;
		if(!ReadNumber(Target, Id) || Id >= MAX_CLIENTS)
			return;
		Assign(Action, Id, Command, Now, NextRevision, GameTime);
		return;
	}

	if(Now >= m_DefinitionWindowEnd)
	{
		m_DefinitionWindowEnd = Now + 1.0;
		m_Definitions = 0;
	}
	if(m_Definitions >= 512)
		return;
	++m_Definitions;
	if(Action == "sorting")
	{
		int Mode;
		if(ReadNumber(Target, Mode) && Mode <= 2 && NextWord(Command).empty())
			m_Sorting = Mode;
		return;
	}
	if(Target.size() > 24 || Target.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string_view::npos)
		return;
	int Index = FindGroup(Target);
	if(Action == "create")
	{
		if(Index >= 0 || !NextWord(Command).empty())
			return;
		Index = FindGroup({});
		if(Index >= 0)
		{
			m_aGroups[Index].m_Name = Target;
			m_aGroups[Index].m_Revision = NewRevision(NextRevision);
		}
		return;
	}
	if(Index < 0)
		return;
	auto &Group = m_aGroups[Index];
	if(Action == "delete")
	{
		if(!NextWord(Command).empty())
			return;
		Group = {};
		for(auto &Slot : m_aSlots)
		{
			Slot.m_Groups &= ~(1u << Index);
			if(!Slot.m_Groups)
				Slot.m_Membership = 0;
		}
		return;
	}

	if(Group.SetProperty(Action, Command))
	{
		Group.m_Revision = NewRevision(NextRevision);
		Group.m_Style.m_Revision = Group.m_Revision;
	}
}

bool CBcNickGroup::SetProperty(std::string_view Action, std::string_view Command)
{
	Command.remove_prefix(std::min(Command.size(), Command.find_first_not_of(' ')));
	if(Action == "style")
	{
		auto Style = Command == "reset" ? std::optional<CBcNickStyle>(CBcNickStyle{}) : CBcNickStyle::Parse(Command);
		if(!Style || m_Style.SameEffect(*Style))
			return false;
		m_Style = std::move(*Style);
	}
	else if(Action == "prefix" || Action == "suffix" || Action == "description")
	{
		const bool Description = Action == "description";
		if(Command.size() > (Description ? 128u : 24u) || !ValidLabel(Command, Description ? 96 : 12))
			return false;
		const auto Text = Command == "-" ? std::string_view{} : Command;
		if(Description)
		{
			if(Text == m_aDescription)
				return false;
			std::copy(Text.begin(), Text.end(), m_aDescription);
			m_aDescription[Text.size()] = '\0';
		}
		else
		{
			auto &Label = Action == "prefix" ? m_Prefix : m_Suffix;
			if(Label == Text)
				return false;
			Label = Text;
		}
	}
	else if(Action == "prefix_color" || Action == "suffix_color" || Action == "background")
	{
		ColorRGBA Color;
		if(!ReadColor(NextWord(Command), Color))
			return false;
		if(Action == "background")
		{
			int Percent;
			if(!ReadNumber(NextWord(Command), Percent) || Percent > 100)
				return false;
			Color.a = Percent / 100.0f;
		}
		auto &Current = Action == "background" ? m_Background : Action == "prefix_color" ? m_PrefixColor : m_SuffixColor;
		if(!NextWord(Command).empty() || Color == Current)
			return false;
		Current = Color;
	}
	else if(Action == "priority")
	{
		int Priority;
		if(!ReadNumber(NextWord(Command), Priority) || Priority > 1000 || !NextWord(Command).empty() || Priority == m_Priority)
			return false;
		m_Priority = Priority;
	}
	else if(Action == "display")
	{
		int Display = 0;
		while(true)
		{
			const auto Part = Command.substr(0, Command.find(','));
			if(Part == "nameplate")
				Display |= CBcNickGroup::NAMEPLATE;
			else if(Part == "scoreboard")
				Display |= CBcNickGroup::SCOREBOARD;
			else if(Part == "chat")
				Display |= CBcNickGroup::CHAT;
			else if(Part == "killfeed")
				Display |= CBcNickGroup::KILLFEED;
			else if(Part == "hud")
				Display |= CBcNickGroup::HUD;
			else
				return false;
			if(Part.size() == Command.size())
				break;
			Command.remove_prefix(Part.size() + 1);
		}
		if(Display == m_Display)
			return false;
		m_Display = Display;
	}
	else
		return false;
	return true;
}

void CBcNickStyles::Observe(int ClientId, const char *pName, double Now)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CSlot &Slot = m_aSlots[ClientId];
	if(!Slot.Active())
		return;

	if(Slot.m_aOwner[0])
	{
		if(!pName || str_comp(Slot.m_aOwner, pName) != 0)
			Slot.ClearOwner();
	}
	else if(Now >= Slot.m_Expires)
		Slot.ClearOwner();
	else if(pName && pName[0])
		str_copy(Slot.m_aOwner, pName);
}

bool CBcNickStyles::Pending(int ClientId) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aSlots[ClientId].Active() && !m_aSlots[ClientId].m_aOwner[0];
}

const CBcNickStyle *CBcNickStyles::Get(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return nullptr;
	const CSlot &Slot = m_aSlots[ClientId];
	return Slot.m_Style.Active() && Slot.m_aOwner[0] ? &Slot.m_Style : nullptr;
}

unsigned CBcNickStyles::Membership(int ClientId) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS ? m_aSlots[ClientId].m_Membership : 0;
}

const CBcNickGroup *CBcNickStyles::Group(int ClientId, int Display, double GameTime) const
{
	if(!Membership(ClientId))
		return nullptr;
	const auto &Slot = m_aSlots[ClientId];
	if(!Slot.m_aOwner[0])
		return nullptr;
	const CBcNickGroup *pBest = nullptr;
	for(uint32_t Bits = Slot.m_Groups; Bits; Bits &= Bits - 1)
	{
		const int Index = std::countr_zero(Bits);
		const auto &Candidate = m_aGroups[Index];
		if(GameTime >= Slot.m_aUntil[Index])
			continue;
		if(!pBest || Candidate.m_Priority > pBest->m_Priority ||
			(Candidate.m_Priority == pBest->m_Priority && Candidate.m_Name < pBest->m_Name))
			pBest = &Candidate;
	}
	return pBest && (pBest->m_Display & Display) ? pBest : nullptr;
}

bool CBcNickStyles::Sort(const CNetObj_PlayerInfo **ppPlayers, const int *pTeams, double GameTime) const
{
	if(!m_Sorting)
		return false;
	int aPriority[MAX_CLIENTS] = {};
	int aTeamPriority[NUM_DDRACE_TEAMS] = {};
	int Count = 0;
	bool Any = false;
	for(; Count < MAX_CLIENTS && ppPlayers[Count]; ++Count)
	{
		const int Id = ppPlayers[Count]->m_ClientId;
		const auto *pGroup = Group(Id, CBcNickGroup::SCOREBOARD, GameTime);
		if(!pGroup || !pGroup->m_Priority || ppPlayers[Count]->m_Team == TEAM_SPECTATORS)
			continue;
		Any = true;
		aPriority[Id] = pGroup->m_Priority;
		const int Team = pTeams[Id];
		if(Team > TEAM_FLOCK && Team < NUM_DDRACE_TEAMS)
			aTeamPriority[Team] = std::max(aTeamPriority[Team], pGroup->m_Priority);
	}
	if(!Any)
		return false;
	auto Priority = [&](int Id) {
		const int Team = pTeams[Id];
		return m_Sorting == 2 && Team > TEAM_FLOCK && Team < NUM_DDRACE_TEAMS ? aTeamPriority[Team] : aPriority[Id];
	};
	std::stable_sort(ppPlayers, ppPlayers + Count, [&](const auto *pLeft, const auto *pRight) {
		return Priority(pLeft->m_ClientId) > Priority(pRight->m_ClientId);
	});
	return true;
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
