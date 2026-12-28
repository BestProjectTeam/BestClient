/* Copyright © 2026 BestProject Team */
#include "gradient.h"

#include <base/math.h>

#include <engine/console.h>
#include <engine/demo.h>
#include <engine/shared/config.h>
#include <engine/shared/packer.h>

#include <generated/protocol.h>

#include <game/client/gameclient.h>
#include <game/client/ui.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

extern void (*BCGradient_ApplyEverythingHook)(CTextCursor *pCursor, const char *pText, int Length);
void (*BCGradient_ApplyEverythingHook)(CTextCursor *pCursor, const char *pText, int Length) = nullptr;

namespace
{
	constexpr int DEMO_STATE_FRAGMENT_SIZE = 1500;

	class CDemoNickStylePacker : public CAbstractPacker
	{
		unsigned char m_aBuffer[CBcNickStyles::MAX_DEMO_STATE_SIZE];

	public:
		CDemoNickStylePacker() :
			CAbstractPacker(m_aBuffer, sizeof(m_aBuffer))
		{
			Reset();
		}
	};

	CBcGradient *s_pActiveGradient = nullptr;
	CGameClient *s_pGameClient = nullptr;

	ColorRGBA ConfigColor(unsigned ConfigValue)
	{
		return color_cast<ColorRGBA>(ColorHSLA(ConfigValue, true));
	}

	void CollectCustomColors(std::vector<ColorRGBA> &vColors)
	{
		vColors.clear();
		const int Count = std::clamp(g_Config.m_BcNameplateGradientColorCount, 2, 4);
		vColors.push_back(ConfigColor(g_Config.m_BcNameplateGradientColor1));
		vColors.push_back(ConfigColor(g_Config.m_BcNameplateGradientColor2));
		if(Count >= 3)
			vColors.push_back(ConfigColor(g_Config.m_BcNameplateGradientColor3));
		if(Count >= 4)
			vColors.push_back(ConfigColor(g_Config.m_BcNameplateGradientColor4));
	}

	std::vector<STextColorSplit> BuildMultiColorSplits(const char *pText, const std::function<ColorRGBA(float)> &SampleColor)
	{
		std::vector<STextColorSplit> vSplits;
		size_t Size, Count;
		str_utf8_stats(pText, str_length(pText) + 1, SIZE_MAX, &Size, &Count);
		if(Count == 0)
			return vSplits;

		vSplits.reserve(Count);
		const char *pStr = pText;
		for(size_t i = 0; i < Count; i++)
		{
			int ByteOffset = (int)(pStr - pText);
			const char *pPrev = pStr;
			str_utf8_decode(&pStr);
			int ByteLen = (int)(pStr - pPrev);
			const float t = Count == 1 ? 0.5f : (float)i / (float)(Count - 1);
			vSplits.emplace_back(ByteOffset, ByteLen, SampleColor(t));
		}
		return vSplits;
	}
} // namespace

void CBcGradient::OnConsoleInit()
{
	Console()->Chain("bc_server_nickname_styles", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
		pfnCallback(pResult, pCallbackUserData);
		if(pResult->NumArguments() && !g_Config.m_BcServerNicknameStyles)
			static_cast<CBcGradient *>(pUserData)->OnReset(); }, this);
}

void CBcGradient::ReceiveNickStyle(int Conn, CUnpacker &Unpacker)
{
	if(!g_Config.m_BcServerNicknameStyles || Conn < 0 || Conn >= NUM_DUMMIES)
		return;
	const bool Demo = Client()->State() == IClient::STATE_DEMOPLAYBACK;
	double Time = Client()->GlobalTime();
	if(Demo)
	{
		const auto *pInfo = DemoPlayer()->BaseInfo();
		const int Tick = pInfo->m_CurrentTick >= 0 ? pInfo->m_CurrentTick : pInfo->m_FirstTick;
		Time = (double)std::max(0, Tick) / Client()->GameTickSpeed();
	}
	m_aNickStyles[Conn].Receive(Unpacker, Time, m_NextRevision, Time, Demo);
}

void CBcGradient::RecordDemoState(IDemoRecorder &Recorder, int Conn) const
{
	if(!g_Config.m_BcServerNicknameStyles || Conn < 0 || Conn >= NUM_DUMMIES)
		return;
	CDemoNickStylePacker State;
	m_aNickStyles[Conn].PackDemo(State, NickStyleTime());
	if(State.Error())
		return;
	for(int Offset = 0; Offset < State.Size(); Offset += DEMO_STATE_FRAGMENT_SIZE)
	{
		CPacker Packer;
		Packer.Reset();
		Packer.AddInt(0);
		g_UuidManager.PackUuid(NETMSGTYPE_DE_NICKSTYLESTATE, &Packer);
		const int Size = std::min(DEMO_STATE_FRAGMENT_SIZE, State.Size() - Offset);
		Packer.AddInt(State.Size());
		Packer.AddInt(Offset);
		Packer.AddInt(Size);
		Packer.AddRaw(State.Data() + Offset, Size);
		if(!Packer.Error())
			Recorder.RecordMessage(Packer.Data(), Packer.Size());
	}
}

void CBcGradient::ReceiveDemoState(CUnpacker &Unpacker)
{
	if(!g_Config.m_BcServerNicknameStyles || Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;
	const int TotalSize = Unpacker.GetInt();
	const int Offset = Unpacker.GetInt();
	const int Size = Unpacker.GetInt();
	if(Unpacker.Error() || TotalSize <= 0 || TotalSize > CBcNickStyles::MAX_DEMO_STATE_SIZE ||
		Offset < 0 || Offset >= TotalSize || Offset % DEMO_STATE_FRAGMENT_SIZE != 0 ||
		Size != std::min(DEMO_STATE_FRAGMENT_SIZE, TotalSize - Offset))
		return;
	const unsigned char *pData = Unpacker.GetRaw(Size);
	const unsigned char *pAfter = Unpacker.GetRaw(0);
	const unsigned char *pEnd = Unpacker.CompleteData() + Unpacker.CompleteSize();
	if(!pData || !pAfter || Unpacker.CompleteSize() % 4 != 0 || pEnd - pAfter > 3 ||
		!std::all_of(pAfter, pEnd, [](unsigned char Byte) { return Byte == 0; }))
		return;
	const int Tick = Client()->GameTick(0);
	if(Offset == 0)
	{
		m_vDemoState.clear();
		m_DemoStateSize = TotalSize;
		m_DemoStateTick = Tick;
	}
	if(m_DemoStateTick != Tick || m_DemoStateSize != TotalSize || Offset != (int)m_vDemoState.size())
		return;
	m_vDemoState.insert(m_vDemoState.end(), pData, pData + Size);
	if((int)m_vDemoState.size() != TotalSize)
		return;
	CUnpacker State;
	State.Reset(m_vDemoState.data(), TotalSize);
	const double Time = std::max(0.0, (double)Tick / Client()->GameTickSpeed());
	const bool Valid = m_aNickStyles[IClient::CONN_MAIN].UnpackDemo(State, m_NextRevision, Time);
	m_vDemoState.clear();
	m_DemoStateSize = 0;
	if(!Valid)
		return;
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		const auto &Player = GameClient()->m_aClients[i];
		const char *pName = Client()->IsSixup() ? Client()->m_TranslationContext.m_aClients[i].m_aName : Player.m_aName;
		m_aNickStyles[IClient::CONN_MAIN].Observe(i, Player.m_Active ? pName : nullptr, Time);
	}
}

void CBcGradient::OnReset()
{
	m_vDemoState.clear();
	m_DemoStateSize = 0;
	m_DemoStateTick = -1;
	for(auto &Styles : m_aNickStyles)
		Styles.Clear();
}

void CBcGradient::OnDummyDisconnect()
{
	m_aNickStyles[IClient::CONN_DUMMY].Clear();
}

void CBcGradient::OnNewSnapshot()
{
	if(!g_Config.m_BcServerNicknameStyles || m_NextRevision == 0)
		return;
	const int Conn = g_Config.m_ClDummy;
	const double Now = Client()->State() == IClient::STATE_DEMOPLAYBACK ? std::max(0.0, (double)Client()->GameTick(0) / Client()->GameTickSpeed()) : Client()->GlobalTime();
	const bool HasDummy = Client()->DummyConnected();
	const double GameTime = Now;
	m_aNickStyles[Conn].Expire(GameTime);
	if(HasDummy)
		m_aNickStyles[!Conn].Expire(GameTime);
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		const auto &Player = GameClient()->m_aClients[i];
		m_aNickStyles[Conn].Observe(i, Player.m_Active ? Player.m_aName : nullptr, Now);
		if(HasDummy && m_aNickStyles[!Conn].Pending(i))
		{
			const auto *pInfo = static_cast<const CNetObj_ClientInfo *>(Client()->SnapFindCurrentItem(!Conn, NETOBJTYPE_CLIENTINFO, i));
			char aName[MAX_NAME_LENGTH] = {};
			if(pInfo)
				IntsToStr(pInfo->m_aName, std::size(pInfo->m_aName), aName, std::size(aName));
			m_aNickStyles[!Conn].Observe(i, aName, Now);
		}
	}
}

double CBcGradient::NickStyleTime() const
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return std::max(0.0, ((double)Client()->PrevGameTick(0) + Client()->IntraGameTickSincePrev(0)) / Client()->GameTickSpeed());
	return Client()->GlobalTime();
}

const CBcNickStyle *CBcGradient::NickStyle(int ClientId) const
{
	return g_Config.m_BcServerNicknameStyles ? m_aNickStyles[g_Config.m_ClDummy].Get(ClientId) : nullptr;
}

const CBcNickGroup *CBcGradient::Group(int ClientId, int Display) const
{
	if(!Membership(ClientId))
		return nullptr;
	return m_aNickStyles[g_Config.m_ClDummy].Group(ClientId, Display, NickStyleTime());
}

unsigned CBcGradient::Membership(int ClientId) const
{
	return g_Config.m_BcServerNicknameStyles ? m_aNickStyles[g_Config.m_ClDummy].Membership(ClientId) : 0;
}

void CBcGradient::ScoreboardOrder(const CNetObj_PlayerInfo **ppPlayers) const
{
	const auto &Snap = GameClient()->m_Snap;
	const auto &Styles = m_aNickStyles[g_Config.m_ClDummy];
	if(g_Config.m_BcServerNicknameStyles && g_Config.m_BcServerGroupSorting && m_NextRevision && Styles.Sorting())
	{
		int aTeams[MAX_CLIENTS];
		for(int i = 0; i < MAX_CLIENTS; ++i)
			aTeams[i] = GameClient()->m_Teams.Team(i);
		std::copy_n(Styles.Sorting() == 1 ? Snap.m_apInfoByScore : Snap.m_apInfoByDDTeamScore, MAX_CLIENTS, ppPlayers);
		if(Styles.Sort(ppPlayers, aTeams, NickStyleTime()))
			return;
	}
	std::copy_n(Snap.m_apInfoByDDTeamScore, MAX_CLIENTS, ppPlayers);
}

const char *CBcGroupText::Apply(CTextCursor &Cursor, const char *pOriginal) const
{
	if(!Active())
		return pOriginal;
	Cursor.m_vColorSplits = m_vSplits;
	for(auto &Split : Cursor.m_vColorSplits)
		Split.m_CharIndex += Cursor.m_CharCount;
	return m_Text.c_str();
}

bool CBcGradient::UpdateEventText(CBcGroupText &Cache, int ClientId, int Display, const char *pName, std::optional<ColorRGBA> Color) const
{
	const bool SamePlayer = Cache.m_Membership && Cache.m_Membership == Membership(ClientId);
	const auto *pGroup = SamePlayer ? Group(ClientId, Display) : nullptr;
	const bool WarColor = pGroup && Display == CBcNickGroup::CHAT && g_Config.m_TcWarList && g_Config.m_TcWarListChat && GameClient()->m_WarList.GetAnyWar(ClientId);
	if(WarColor)
		Color = GameClient()->m_WarList.GetPriorityColor(ClientId);
	return UpdateGroupText(Cache, pGroup, pName, Color, nullptr, WarColor);
}

bool CBcGradient::UpdateGroupText(CBcGroupText &Cache, const CBcNickGroup *pGroup, const char *pName, std::optional<ColorRGBA> Color, const CBcNickStyle *pPersonal, bool KeepColor, int LeadingLength) const
{
	const bool Labels = pGroup && g_Config.m_BcServerGroupPrefixes && (!pGroup->m_Prefix.empty() || !pGroup->m_Suffix.empty());
	const auto *pStyle = KeepColor ? nullptr : pPersonal;
	if(!KeepColor && !pStyle && pGroup && pGroup->m_Style.Active())
		pStyle = &pGroup->m_Style;
	if((!Labels && !pStyle) || !pName[0])
	{
		Cache.m_GroupRevision = pGroup ? pGroup->m_Revision : 0;
		Cache.m_Labels = Labels;
		if(!Cache.Active())
			return false;
		Cache.m_Text.clear();
		Cache.m_vSplits.clear();
		return true;
	}

	const unsigned GroupRevision = pGroup ? pGroup->m_Revision : 0;
	const unsigned StyleRevision = pStyle ? pStyle->m_Revision : 0;
	const double Now = Client()->GlobalTime();
	const bool Changed = !Cache.Active() || Cache.m_Name != pName || Cache.m_GroupRevision != GroupRevision ||
			     Cache.m_StyleRevision != StyleRevision || Cache.m_Labels != Labels || Cache.m_BaseColor != Color || Cache.m_LeadingLength != LeadingLength;
	if(!Changed && (!pStyle || Now - Cache.m_LastUpdate < 1.0 / 30.0))
		return false;
	const float Phase = pStyle ? pStyle->Phase(NickStyleTime()) : -1.0f;
	const float Diff = absolute(Phase - Cache.m_Phase);
	if(!Changed && std::min(Diff, 1.0f - Diff) < 0.015f)
		return false;

	Cache.m_Name = pName;
	Cache.m_LeadingLength = LeadingLength;
	Cache.m_GroupRevision = GroupRevision;
	Cache.m_StyleRevision = StyleRevision;
	Cache.m_Labels = Labels;
	Cache.m_Phase = Phase;
	Cache.m_LastUpdate = Now;
	Cache.m_BaseColor = Color;
	Cache.m_Text.assign(pName, LeadingLength);
	Cache.m_vSplits.clear();
	if(LeadingLength && Color)
		Cache.m_vSplits.emplace_back(0, LeadingLength, *Color);
	pName += LeadingLength;
	if(Labels && !pGroup->m_Prefix.empty())
	{
		Cache.m_vSplits.emplace_back((int)Cache.m_Text.size(), (int)pGroup->m_Prefix.size() + 1, pGroup->m_PrefixColor);
		Cache.m_Text += pGroup->m_Prefix;
		Cache.m_Text += " ";
	}
	const int Offset = (int)Cache.m_Text.size();
	Cache.m_Text += pName;
	if(pStyle)
	{
		for(const auto &Split : BuildNickStyleSplits(pName, *pStyle, Phase))
			Cache.m_vSplits.emplace_back(Offset + Split.m_CharIndex, Split.m_Length, Split.m_Color);
	}
	else if(Color && pName[0])
		Cache.m_vSplits.emplace_back(Offset, (int)Cache.m_Name.size() - LeadingLength, *Color);
	if(Labels && !pGroup->m_Suffix.empty())
	{
		Cache.m_vSplits.emplace_back((int)Cache.m_Text.size(), (int)pGroup->m_Suffix.size() + 1, pGroup->m_SuffixColor);
		Cache.m_Text += " ";
		Cache.m_Text += pGroup->m_Suffix;
	}
	return true;
}

std::vector<STextColorSplit> CBcGradient::BuildNickStyleSplits(const char *pText, const CBcNickStyle &Style, float Phase)
{
	return BuildMultiColorSplits(pText, [&](float Position) {
		return Style.Sample(Position, Phase);
	});
}

bool CBcGradient::AppliesTo(int ClientId, const CGameClient *pGameClient)
{
	const int Target = g_Config.m_BcNameplateGradientTarget;
	if(Target == BC_GRADIENT_TARGET_ALL || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return true;

	bool Own = false;
	if(pGameClient->Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		Own = ClientId == (pGameClient->ViewSpecInfo().m_Active ? pGameClient->ViewSpecInfo().m_SpectatorId : pGameClient->m_Snap.m_LocalClientId);
	}
	else
	{
		for(const int LocalId : pGameClient->m_aLocalIds)
		{
			if(ClientId == LocalId)
				Own = true;
		}
	}

	return Own == (Target == BC_GRADIENT_TARGET_OWN);
}

float CBcGradient::AnimatePhase(double GlobalTime)
{
	return (float)std::fmod(GlobalTime * (g_Config.m_BcNameplateGradientAnimateSpeed / 100.0), 1.0);
}

ColorRGBA CBcGradient::SampleRainbow(float Hue)
{
	return color_cast<ColorRGBA>(ColorHSLA(std::fmod(Hue, 1.0f), 1.0f, 0.5f));
}

void CBcGradient::GetSkinToneColors(int ClientId, const CGameClient *pGameClient, ColorRGBA &Body, ColorRGBA &Feet)
{
	Body = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	Feet = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	const CBcGradient *pGradient = &pGameClient->m_BcGradient;
	if(g_Config.m_BcNameplateGradientSkin && pGradient->m_aHasOriginal[ClientId])
	{
		Body = pGradient->m_aOriginalBody[ClientId];
		Feet = pGradient->m_aOriginalFeet[ClientId];
		return;
	}

	const auto &RenderInfo = pGameClient->m_aClients[ClientId].m_RenderInfo;
	if(RenderInfo.m_CustomColoredSkin)
	{
		Body = RenderInfo.m_ColorBody;
		Feet = RenderInfo.m_ColorFeet;
	}
	else
	{
		Body = RenderInfo.m_BloodColor;
		Feet = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	}
}

void CBcGradient::GetAnimatedEndpointColors(int ClientId, const CGameClient *pGameClient, float Phase, ColorRGBA &Color1, ColorRGBA &Color2)
{
	switch(g_Config.m_BcNameplateGradientMode)
	{
	case BC_GRADIENT_MODE_CUSTOM:
	{
		std::vector<ColorRGBA> vColors;
		CollectCustomColors(vColors);
		Color1 = CBcNickStyle::SampleColorStops(vColors, Phase);
		Color2 = CBcNickStyle::SampleColorStops(vColors, std::fmod(Phase + 0.5f, 1.0f));
		break;
	}
	case BC_GRADIENT_MODE_RAINBOW:
		Color1 = SampleRainbow(Phase);
		Color2 = SampleRainbow(Phase + 0.33f);
		break;
	default:
	{
		ColorRGBA Body, Feet;
		GetSkinToneColors(ClientId, pGameClient, Body, Feet);
		const float Wave = 0.5f + 0.5f * std::cos(2.0f * pi * Phase);
		Color1 = ColorRGBA(
			Body.r + Wave * (Feet.r - Body.r),
			Body.g + Wave * (Feet.g - Body.g),
			Body.b + Wave * (Feet.b - Body.b),
			1.0f);
		Color2 = Feet;
		break;
	}
	}
}

std::vector<STextColorSplit> CBcGradient::BuildAnimatedColorSplits(const char *pText, const ColorRGBA &Color1, const ColorRGBA &Color2, float Phase)
{
	return BuildMultiColorSplits(pText, [&](float t) {
		const float Wave = 0.5f + 0.5f * std::cos(2.0f * pi * (t - Phase));
		return ColorRGBA(
			Color1.r + Wave * (Color2.r - Color1.r),
			Color1.g + Wave * (Color2.g - Color1.g),
			Color1.b + Wave * (Color2.b - Color1.b),
			1.0f);
	});
}

std::vector<STextColorSplit> CBcGradient::BuildAnimatedTextSplits(const char *pText, int ClientId, CGameClient *pGameClient, float Phase)
{
	switch(g_Config.m_BcNameplateGradientMode)
	{
	case BC_GRADIENT_MODE_CUSTOM:
	{
		std::vector<ColorRGBA> vColors;
		CollectCustomColors(vColors);
		return BuildMultiColorSplits(pText, [&](float t) {
			const float Shifted = std::fmod(t - Phase + 1.0f, 1.0f);
			return CBcNickStyle::SampleColorStops(vColors, Shifted);
		});
	}
	case BC_GRADIENT_MODE_RAINBOW:
		return BuildMultiColorSplits(pText, [&](float t) {
			return SampleRainbow(t * 0.75f + Phase);
		});
	default:
	{
		ColorRGBA Body, Feet;
		GetSkinToneColors(ClientId, pGameClient, Body, Feet);
		return BuildAnimatedColorSplits(pText, Body, Feet, Phase);
	}
	}
}

void CBcGradient::ApplyEverythingGradient(CTextCursor *pCursor, const char *pText, int Length, CGameClient *pGameClient)
{
	if(!g_Config.m_BcNameplateGradientEverything || pCursor == nullptr || pText == nullptr || !pCursor->m_vColorSplits.empty())
		return;

	char aText[512];
	if(Length < 0)
		Length = str_length(pText);
	Length = std::min(Length, (int)sizeof(aText) - 1);
	str_copy(aText, pText, Length + 1);

	const int LocalId = pGameClient->m_Snap.m_LocalClientId;
	const float Phase = AnimatePhase(pGameClient->Client()->GlobalTime());
	const int CharOffset = pCursor->m_CharCount;
	const std::vector<STextColorSplit> vSplits = BuildAnimatedTextSplits(aText, LocalId, pGameClient, Phase);
	pCursor->m_vColorSplits.clear();
	pCursor->m_vColorSplits.reserve(vSplits.size());
	for(const STextColorSplit &Split : vSplits)
		pCursor->m_vColorSplits.emplace_back(CharOffset + Split.m_CharIndex, Split.m_Length, Split.m_Color);
}

static void GradientEverythingHook(CTextCursor *pCursor, const char *pText, int Length)
{
	if(s_pGameClient == nullptr)
		return;
	CBcGradient::ApplyEverythingGradient(pCursor, pText, Length, s_pGameClient);
}

void CBcGradient::OnInit()
{
	s_pActiveGradient = this;
	s_pGameClient = GameClient();
	BCGradient_ApplyEverythingHook = GradientEverythingHook;
}

void CBcGradient::OnShutdown()
{
	if(s_pActiveGradient == this)
	{
		s_pActiveGradient = nullptr;
		s_pGameClient = nullptr;
		BCGradient_ApplyEverythingHook = nullptr;
	}
}

void CBcGradient::RefreshCachedText()
{
	Ui()->OnElementsReset();
	GameClient()->m_Chat.RebuildChat();
	GameClient()->m_NamePlates.ResetNamePlates();
	GameClient()->m_Hud.ResetHudContainers();
	GameClient()->m_Scoreboard.ResetTexts();
	GameClient()->m_InfoMessages.OnWindowResize();
	GameClient()->m_Broadcast.OnWindowResize();
}

void CBcGradient::OnRender()
{
	const int Everything = g_Config.m_BcNameplateGradientEverything;
	const int Nick = g_Config.m_BcNameplateGradient;
	const int Clan = g_Config.m_BcNameplateGradientClan;
	const int Target = g_Config.m_BcNameplateGradientTarget;
	const int Mode = g_Config.m_BcNameplateGradientMode;
	const int ColorCount = g_Config.m_BcNameplateGradientColorCount;
	const int AnimateSpeed = g_Config.m_BcNameplateGradientAnimateSpeed;
	const unsigned CfgColor1 = g_Config.m_BcNameplateGradientColor1;
	const unsigned CfgColor2 = g_Config.m_BcNameplateGradientColor2;
	const unsigned CfgColor3 = g_Config.m_BcNameplateGradientColor3;
	const unsigned CfgColor4 = g_Config.m_BcNameplateGradientColor4;

	bool NeedRefresh = false;
	if(m_LastEverything >= 0)
	{
		if(Everything != m_LastEverything || Nick != m_LastNick || Clan != m_LastClan || Target != m_LastTarget)
			NeedRefresh = true;
		else if(Everything && (Mode != m_LastMode || ColorCount != m_LastColorCount || AnimateSpeed != m_LastAnimateSpeed || CfgColor1 != m_LastColor1 || CfgColor2 != m_LastColor2 || CfgColor3 != m_LastColor3 || CfgColor4 != m_LastColor4))
			NeedRefresh = true;
	}

	m_LastEverything = Everything;
	m_LastNick = Nick;
	m_LastClan = Clan;
	m_LastTarget = Target;
	m_LastMode = Mode;
	m_LastColorCount = ColorCount;
	m_LastAnimateSpeed = AnimateSpeed;
	m_LastColor1 = CfgColor1;
	m_LastColor2 = CfgColor2;
	m_LastColor3 = CfgColor3;
	m_LastColor4 = CfgColor4;

	if(NeedRefresh)
		RefreshCachedText();

	std::fill(std::begin(m_aHasOriginal), std::end(m_aHasOriginal), false);

	if(!g_Config.m_BcNameplateGradientSkin)
		return;

	const float Phase = AnimatePhase(Client()->GlobalTime());
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(!GameClient()->ViewCharacter(i).m_Active || !AppliesTo(i, GameClient()))
			continue;

		GameClient()->m_aClients[i].UpdateRenderInfo();
		const auto &BaseInfo = GameClient()->m_aClients[i].m_RenderInfo;
		if(BaseInfo.m_CustomColoredSkin)
		{
			m_aOriginalBody[i] = BaseInfo.m_ColorBody;
			m_aOriginalFeet[i] = BaseInfo.m_ColorFeet;
		}
		else
		{
			m_aOriginalBody[i] = BaseInfo.m_BloodColor;
			m_aOriginalFeet[i] = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		}
		m_aHasOriginal[i] = true;

		CTeeRenderInfo *pRenderInfo = &GameClient()->m_aClients[i].m_RenderInfo;
		ColorRGBA Endpoint1, Endpoint2;
		GetAnimatedEndpointColors(i, GameClient(), Phase, Endpoint1, Endpoint2);
		pRenderInfo->m_ColorBody = Endpoint1;
		pRenderInfo->m_ColorFeet = Endpoint2;
		pRenderInfo->m_CustomColoredSkin = true;
	}
}
