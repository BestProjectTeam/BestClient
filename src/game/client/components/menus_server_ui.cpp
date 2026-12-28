#include "menus.h"

#include <base/net.h>
#include <base/secure.h>

#include <engine/message.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/gameclient.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <climits>

using namespace ServerUi;

namespace
{
	CButtonContainer s_aaButtons[2][MAX_ITEMS];
	CScrollRegion s_aScroll[2][MAX_PAGES];

	void CancelItemPress(CUi *pUi, int Conn)
	{
		for(auto &Button : s_aaButtons[Conn])
		{
			if(pUi->ActiveItem() == &Button)
				pUi->SetActiveItem(nullptr);
			if(pUi->HotItem() == &Button || pUi->NextHotItem() == &Button)
				pUi->SetHotItem(nullptr);
		}
	}

	void SendUi(IClient *pClient, int Conn, int Type, std::initializer_list<int> Fields)
	{
		CMsgPacker Msg(Type);
		for(int Value : Fields)
			Msg.AddInt(Value);
		pClient->SendMsg(Conn, &Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH);
	}
}

void CMenus::ResetServerMenu(int Conn)
{
	m_aServerMenus[Conn] = {};
	for(auto &Scroll : s_aScroll[Conn])
		Scroll.Reset();
	if(m_ServerMenuConn == Conn)
	{
		m_ServerMenuConn = -1;
		if(m_GamePage == PAGE_SERVER_UI)
			m_GamePage = PAGE_GAME;
	}
}

void CMenus::UpdateServerMenus()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	const int Conn = g_Config.m_ClDummy;
	if(m_ServerMenuConn != Conn)
	{
		for(auto &Other : m_aServerMenus)
		{
			Other.m_CameraReady = false;
			Other.m_CameraRequest = {};
			Other.m_CameraStart = {};
		}
		if(m_GamePage == PAGE_SERVER_UI || (m_GamePage == PAGE_GAME && m_ServerMenuConn >= 0 && m_aServerMenus[m_ServerMenuConn].m_Nonce))
		{
			Ui()->SetActiveItem(nullptr);
			Ui()->SetHotItem(nullptr);
		}
		m_ServerMenuConn = Conn;
	}
	for(int i = 0; i < 2; ++i)
	{
		auto &Menu = m_aServerMenus[i];
		if(!Menu.m_Probed && (i == 0 || Client()->DummyConnected()))
		{
			Menu.m_Probed = true;
			SendUi(Client(), i, NETMSGTYPE_CL_SERVERUIPROBE, {VERSION, ALL_CAPS});
		}
		if(Menu.m_Nonce)
			Menu.m_Session.Expire(TClock::now());
	}
	if(m_GamePage == PAGE_SERVER_UI && !m_aServerMenus[Conn].m_Offered)
		m_GamePage = PAGE_GAME;
}

void CMenus::ReceiveServerMenu(int Conn, int Msg, CUnpacker &Unpacker)
{
	if(Client()->State() != IClient::STATE_ONLINE || Conn < 0 || Conn > 1)
		return;
	auto &Menu = m_aServerMenus[Conn];
	const auto Now = TClock::now();
	const auto *pData = Unpacker.GetRaw(0);
	const int Size = Unpacker.CompleteSize() - (pData - Unpacker.CompleteData());
	if(!Menu.m_Probed || !Menu.m_Traffic.Accept(Now, Size) || !m_ServerMenuTotal.Accept(Now, Size))
		return;
	const std::span<const unsigned char> Payload(pData, Size);
	if(Msg == NETMSGTYPE_SV_SERVERUIOFFER)
	{
		int aOffer[2];
		if(!Menu.m_Offered && ReadFields(Payload, aOffer) && aOffer[0] == VERSION && (aOffer[1] & CAP_MENU))
		{
			Menu.m_Available = aOffer[1] & ALL_CAPS;
			Menu.m_Offered = true;
		}
		return;
	}
	if(!Menu.m_Nonce)
		return;
	if(Msg == NETMSGTYPE_SV_SERVERUICLEAR)
	{
		int aClear[1];
		if(ReadFields(Payload, aClear) && aClear[0] == Menu.m_Nonce)
			ResetServerMenu(Conn);
		return;
	}
	if(Msg == NETMSGTYPE_SV_SERVERUIWORLD)
	{
		if(Menu.m_WorldBudget.Take(Now) && Menu.m_World.Decode(Payload, Menu.m_Nonce, Menu.m_Session.Revision(), Menu.m_Caps))
			Menu.m_WorldUntil = Now + std::chrono::milliseconds(1800);
		return;
	}
	if(Msg == NETMSGTYPE_SV_SERVERUIMODULES)
	{
		if(Menu.m_Caps == CAP_MENU || !Menu.m_Modules.Decode(Payload, Menu.m_Nonce, Menu.m_Session.Revision(), Menu.m_Caps))
			return;
		Menu.m_EventTime = Now;
		if(Menu.m_Modules.m_Event == EEvent::CAMERA && Conn == g_Config.m_ClDummy && Menu.m_CameraRequest > Now)
		{
			Menu.m_CameraReady = true;
			Menu.m_CameraRequest = {};
		}
		return;
	}
	if(Msg == NETMSGTYPE_SV_SERVERUIDELTA)
	{
		if(Menu.m_Caps == CAP_MENU)
			return;
		if(!Menu.m_Traffic.m_Updates.Take(Now) || !m_ServerMenuTotal.m_Updates.Take(Now) || !Menu.m_Session.ApplyDelta(Payload))
			RequestServerRefresh(Conn);
		else if(Conn == g_Config.m_ClDummy && IsActive())
			CancelItemPress(Ui(), Conn);
		return;
	}
	if(Msg == NETMSGTYPE_SV_SERVERUIBEGIN && (!Menu.m_Traffic.m_Updates.Take(Now) || !m_ServerMenuTotal.m_Updates.Take(Now)))
		return;
	const auto Type = Msg == NETMSGTYPE_SV_SERVERUIBEGIN ? EMessage::BEGIN : (Msg == NETMSGTYPE_SV_SERVERUICHUNK ? EMessage::CHUNK : EMessage::COMMIT);
	if(!Menu.m_Session.Receive(Type, Payload, Now))
	{
		if(Type == EMessage::COMMIT && Menu.m_Caps != CAP_MENU)
			RequestServerRefresh(Conn);
		return;
	}
	if(Type == EMessage::COMMIT)
	{
		if(Menu.m_Page >= (int)Menu.m_Session.Active().Pages().size())
			Menu.m_Page = 0;
		if(Conn == g_Config.m_ClDummy && IsActive())
			CancelItemPress(Ui(), Conn);
	}
}

void CMenus::RenderServerMenu(CUIRect View)
{
	const int Conn = g_Config.m_ClDummy;
	auto &Menu = m_aServerMenus[Conn];
	if(!Menu.m_Offered || Client()->State() != IClient::STATE_ONLINE)
		return;
	CUIRect Header, Title, Address, Control, Row;
	const bool Interactive = IsActive();
	const auto Now = TClock::now();
	if(Interactive && m_GamePage == PAGE_SERVER_UI)
	{
		View.HSplitTop(82.0f, &View, nullptr);
		View.Draw(ms_ColorTabbarActive, IGraphics::CORNER_B, 10.0f);
		View.Margin(18.0f, &View);
		View.HSplitTop(46.0f, &Header, &View);
		Header.VSplitRight(120.0f, &Header, &Control);
		Control.HMargin(9.0f, &Control);
		Header.HSplitTop(26.0f, &Title, &Address);
		Ui()->DoLabel(&Title, BcLocalize("Server interface"), 21.0f, TEXTALIGN_ML);
		char aAddr[128], aConnection[160];
		net_addr_str(&Client()->ServerAddress(), aAddr, sizeof(aAddr), true);
		str_format(aConnection, sizeof(aConnection), "%s   /   %s", aAddr, Conn ? "Dummy" : "Main");
		Ui()->DoLabel(&Address, aConnection, 13.0f, TEXTALIGN_ML);
		static CButtonContainer s_aControl[2];
		if(DoButton_Menu(&s_aControl[Conn], Menu.m_Nonce ? BcLocalize("Disable") : BcLocalize("Enable"), 0, &Control))
		{
			if(Menu.m_Nonce)
			{
				SendUi(Client(), Conn, NETMSGTYPE_CL_SERVERUIDISABLE, {Menu.m_Nonce});
				const auto Available = Menu.m_Available;
				const auto Caps = Menu.m_Caps;
				const auto Traffic = Menu.m_Traffic;
				Menu = {};
				Menu.m_Probed = Menu.m_Offered = true;
				Menu.m_Available = Available;
				Menu.m_Caps = Caps;
				Menu.m_Traffic = Traffic;
				for(auto &Scroll : s_aScroll[Conn])
					Scroll.Reset();
			}
			else if(Menu.m_Traffic.m_Clicks.Take(Now) && m_ServerMenuTotal.m_Clicks.Take(Now))
			{
				unsigned Random;
				secure_random_fill(&Random, sizeof(Random));
				Menu.m_Nonce = 1 + Random % INT_MAX;
				Menu.m_Seq = 0;
				Menu.m_Session.Reset(Menu.m_Nonce);
				SendUi(Client(), Conn, NETMSGTYPE_CL_SERVERUIENABLE, {VERSION, Menu.m_Nonce, Menu.m_Caps});
			}
		}
		RenderServerPermissions(*Ui()->Screen());
	}
	if(!Menu.m_Session.Revision())
		return;
	if(Menu.m_Caps != CAP_MENU && Menu.m_Modules.m_Revision == Menu.m_Session.Revision())
		RenderServerModules();
	if(Menu.m_CameraStart != TClock::time_point{} || (Interactive && !IsActive()))
		return;
	const auto &Doc = Menu.m_Session.Active();
	const auto Pages = Doc.Pages();
	const auto &Page = Pages[Menu.m_Page];
	const int First = Menu.m_Page ? Pages[0].m_NumItems : 0;
	const auto Items = Doc.Items();
	const auto Height = [](EKind Kind) {
		switch(Kind)
		{
		case EKind::PROGRESS: return 34.0f;
		case EKind::SEPARATOR: return 8.0f;
		case EKind::LABEL: return 18.0f;
		default: return 23.0f;
		}
	};
	float ContentHeight = 0;
	for(int i = First; i < First + Page.m_NumItems; ++i)
		ContentHeight += Height(Items[i].m_Kind) + 5.0f;

	const auto &Screen = *Ui()->Screen();
	const float Width = std::min(284.0f, Screen.w * 0.36f);
	View = {Screen.x + Screen.w - Width - 12.0f, Screen.y + 124.0f, Width, 65.0f + std::min(ContentHeight, 242.0f)};
	const ColorRGBA Accent(0.23f, 0.83f, 0.75f, 1);
	View.Draw(ColorRGBA(0.035f, 0.065f, 0.105f, 0.91f), IGraphics::CORNER_ALL, 9.0f);
	View.Margin(11.0f, &View);
	View.HSplitTop(15.0f, &Row, &View);
	CUIRect Badge;
	Row.VSplitRight(52.0f, &Row, &Badge);
	Badge.Draw(ColorRGBA(0.13f, 0.45f, 0.44f, 0.75f), IGraphics::CORNER_ALL, 5.0f);
	Ui()->DoLabel(&Badge, Conn ? "Dummy" : "Main", 10.0f, TEXTALIGN_MC);
	Ui()->DoLabel(&Row, BcLocalize("Server interface"), 10.0f, TEXTALIGN_ML);
	View.HSplitTop(28.0f, &Row, &View);
	if(Pages.size() > 1)
	{
		CUIRect Next;
		Row.VSplitRight(50.0f, &Row, &Next);
		Next.HMargin(5.0f, &Next);
		static CButtonContainer s_aNext[2];
		Next.Draw(ColorRGBA(1, 1, 1, Interactive ? 0.21f : 0.09f), IGraphics::CORNER_ALL, 4);
		Ui()->DoLabel(&Next, Menu.m_Page ? "2 / 2  ›" : "1 / 2  ›", 11, TEXTALIGN_MC);
		if(Interactive && Ui()->DoButtonLogic(&s_aNext[Conn], 0, &Next, BUTTONFLAG_LEFT))
		{
			Menu.m_Page = 1 - Menu.m_Page;
			return;
		}
	}
	Ui()->DoLabel(&Row, Doc.Text(Page.m_Title), 16.0f, TEXTALIGN_ML);
	auto &Scroll = s_aScroll[Conn][Menu.m_Page];
	const bool Scrolling = Interactive && ContentHeight > View.h;
	if(Scrolling)
		Scroll.Begin(&View);
	const float Bottom = View.y + View.h;
	for(int i = First; i < First + Page.m_NumItems; ++i)
	{
		const auto &Item = Items[i];
		const char *pText = Doc.Text(Item.m_Caption);
		Row = View;
		Row.h = Height(Item.m_Kind);
		View.y += Row.h + 5.0f;
		if(Scrolling && !Scroll.AddRect(Row))
			continue;
		if(!Scrolling && Row.y + Row.h > Bottom)
			break;
		auto *pButton = &s_aaButtons[Conn][i];
		bool Click = false;
		int Value = 0;
		switch(Item.m_Kind)
		{
		case EKind::LABEL:
			Ui()->DoLabel(&Row, pText, 11.0f, TEXTALIGN_ML);
			break;
		case EKind::BUTTON:
			Row.Draw(ColorRGBA(1, 1, 1, Interactive && Ui()->HotItem() == pButton ? 0.31f : 0.15f), IGraphics::CORNER_ALL, 5.0f);
			Ui()->DoLabel(&Row, pText, 13.0f, TEXTALIGN_MC);
			Click = Interactive && Ui()->DoButtonLogic(pButton, 0, &Row, BUTTONFLAG_LEFT);
			break;
		case EKind::CHECKBOX:
		{
			CUIRect Box, Caption;
			Row.VSplitLeft(15, &Box, &Caption);
			Caption.VSplitLeft(7, nullptr, &Caption);
			Box.HMargin(4, &Box);
			Box.Draw(ColorRGBA(1, 1, 1, 0.2f), IGraphics::CORNER_ALL, 3);
			if(Item.m_Value)
			{
				Box.Margin(3, &Box);
				Box.Draw(Accent, IGraphics::CORNER_ALL, 2);
			}
			Ui()->DoLabel(&Caption, pText, 12, TEXTALIGN_ML);
			Click = Interactive && Ui()->DoButtonLogic(pButton, 0, &Row, BUTTONFLAG_LEFT);
			Value = 1 - Item.m_Value;
			break;
		}
		case EKind::SEPARATOR:
			Row.HMargin(3.5f, &Row);
			Row.Draw(ColorRGBA(1, 1, 1, 0.25f), 0, 0);
			break;
		case EKind::PROGRESS:
		{
			CUIRect Bar, Amount;
			Row.HSplitBottom(7.0f, &Row, &Bar);
			Row.VSplitRight(74.0f, &Row, &Amount);
			char aValue[16];
			str_format(aValue, sizeof(aValue), "%d / 100", Item.m_Value);
			Ui()->DoLabel(&Row, pText, 13.0f, TEXTALIGN_ML);
			Ui()->DoLabel(&Amount, aValue, 13.0f, TEXTALIGN_MR);
			Bar.Draw(ColorRGBA(1, 1, 1, 0.15f), IGraphics::CORNER_ALL, 3.5f);
			if(Item.m_Value)
			{
				Bar.w *= Item.m_Value / 100.0f;
				Bar.Draw(Accent, IGraphics::CORNER_ALL, std::min(3.5f, Bar.w / 2));
			}
			break;
		}
		}
		if(Click && Conn == g_Config.m_ClDummy && Menu.m_Seq < INT_MAX && Menu.m_Traffic.m_Clicks.Take(Now) && m_ServerMenuTotal.m_Clicks.Take(Now))
			SendUi(Client(), Conn, NETMSGTYPE_CL_SERVERUIACTION, {Menu.m_Nonce, Menu.m_Session.Revision(), Page.m_Id, Item.m_Id, ++Menu.m_Seq, Value});
	}
	if(Scrolling)
		Scroll.End();
}
