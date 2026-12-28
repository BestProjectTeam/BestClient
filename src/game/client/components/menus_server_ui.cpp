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
		if(m_GamePage == PAGE_SERVER_UI)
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
			SendUi(Client(), i, NETMSGTYPE_CL_SERVERUIPROBE, {VERSION, CAP_MENU});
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
		if(ReadFields(Payload, aOffer) && aOffer[0] == VERSION && aOffer[1] == CAP_MENU)
			Menu.m_Offered = true;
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
	if(Msg == NETMSGTYPE_SV_SERVERUIBEGIN && (!Menu.m_Traffic.m_Updates.Take(Now) || !m_ServerMenuTotal.m_Updates.Take(Now)))
		return;
	const auto Type = Msg == NETMSGTYPE_SV_SERVERUIBEGIN ? EMessage::BEGIN : (Msg == NETMSGTYPE_SV_SERVERUICHUNK ? EMessage::CHUNK : EMessage::COMMIT);
	if(Menu.m_Session.Receive(Type, Payload, Now) && Type == EMessage::COMMIT)
	{
		if(Menu.m_Page >= (int)Menu.m_Session.Active().Pages().size())
			Menu.m_Page = 0;
		if(Conn == g_Config.m_ClDummy && m_GamePage == PAGE_SERVER_UI)
			CancelItemPress(Ui(), Conn);
	}
}

void CMenus::RenderServerMenu(CUIRect View)
{
	const int Conn = g_Config.m_ClDummy;
	auto &Menu = m_aServerMenus[Conn];
	if(!Menu.m_Offered || !IsActive() || Client()->State() != IClient::STATE_ONLINE)
		return;
	CUIRect Header, Title, Address, Control, Row;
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
	const auto Now = TClock::now();
	if(DoButton_Menu(&s_aControl[Conn], Menu.m_Nonce ? BcLocalize("Disable") : BcLocalize("Enable"), 0, &Control))
	{
		if(Menu.m_Nonce)
		{
			SendUi(Client(), Conn, NETMSGTYPE_CL_SERVERUIDISABLE, {Menu.m_Nonce});
			Menu.m_Nonce = 0;
			Menu.m_Session.Reset();
			Menu.m_Page = 0;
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
			SendUi(Client(), Conn, NETMSGTYPE_CL_SERVERUIENABLE, {VERSION, Menu.m_Nonce, CAP_MENU});
		}
	}
	View.HSplitTop(14.0f, nullptr, &View);
	View.Draw(ColorRGBA(0.03f, 0.06f, 0.10f, 0.85f), IGraphics::CORNER_ALL, 9.0f);
	View.Margin(20.0f, &View);
	if(!Menu.m_Session.Revision())
	{
		Ui()->DoLabel(&View, Menu.m_Nonce ? BcLocalize("Waiting for server…") : BcLocalize("Enable to view this server's menu for this connection."), 16.0f, TEXTALIGN_MC);
		return;
	}
	const auto &Doc = Menu.m_Session.Active();
	const auto Pages = Doc.Pages();
	const auto &Page = Pages[Menu.m_Page];
	View.VMargin(std::max(0.0f, (View.w - 540.0f) / 2), &View);
	View.HSplitTop(32.0f, &Row, &View);
	if(Pages.size() > 1)
	{
		CUIRect Next;
		Row.VSplitRight(132.0f, &Row, &Next);
		static CButtonContainer s_aNext[2];
		if(DoButton_Menu(&s_aNext[Conn], Menu.m_Page ? BcLocalize("Previous page") : BcLocalize("Next page"), 0, &Next))
		{
			Menu.m_Page = 1 - Menu.m_Page;
			return;
		}
	}
	Ui()->DoLabel(&Row, Doc.Text(Page.m_Title), 22.0f, TEXTALIGN_ML);
	View.HSplitTop(12.0f, nullptr, &View);
	auto &Scroll = s_aScroll[Conn][Menu.m_Page];
	Scroll.Begin(&View);
	const int First = Menu.m_Page ? Pages[0].m_NumItems : 0;
	for(int i = First; i < First + Page.m_NumItems; ++i)
	{
		const auto &Item = Doc.Items()[i];
		const char *pText = Doc.Text(Item.m_Caption);
		Row = View;
		Row.h = Item.m_Kind == EKind::PROGRESS ? 48.0f : 32.0f;
		View.y += Row.h + 10.0f;
		if(!Scroll.AddRect(Row))
			continue;
		auto *pButton = &s_aaButtons[Conn][i];
		bool Click = false;
		int Value = 0;
		switch(Item.m_Kind)
		{
		case EKind::LABEL:
			Ui()->DoLabel(&Row, pText, 15.0f, TEXTALIGN_ML);
			break;
		case EKind::BUTTON:
			Click = DoButton_Menu(pButton, pText, 0, &Row);
			break;
		case EKind::CHECKBOX:
			Click = DoButton_CheckBox(pButton, pText, Item.m_Value, &Row);
			Value = 1 - Item.m_Value;
			break;
		case EKind::SEPARATOR:
			Row.HMargin(15.0f, &Row);
			Row.Draw(ColorRGBA(1, 1, 1, 0.25f), 0, 0);
			break;
		case EKind::PROGRESS:
		{
			CUIRect Bar, Amount;
			Row.HSplitBottom(12.0f, &Row, &Bar);
			Row.VSplitRight(90.0f, &Row, &Amount);
			char aValue[16];
			str_format(aValue, sizeof(aValue), "%d / 100", Item.m_Value);
			Ui()->DoLabel(&Row, pText, 17.0f, TEXTALIGN_ML);
			Ui()->DoLabel(&Amount, aValue, 17.0f, TEXTALIGN_MR);
			Bar.Draw(ColorRGBA(1, 1, 1, 0.15f), IGraphics::CORNER_ALL, 6);
			if(Item.m_Value)
			{
				Bar.w *= Item.m_Value / 100.0f;
				Bar.Draw(ColorRGBA(0.23f, 0.83f, 0.75f, 1), IGraphics::CORNER_ALL, std::min(6.0f, Bar.w / 2));
			}
			break;
		}
		}
		if(Click && Conn == g_Config.m_ClDummy && Menu.m_Seq < INT_MAX && Menu.m_Traffic.m_Clicks.Take(Now) && m_ServerMenuTotal.m_Clicks.Take(Now))
			SendUi(Client(), Conn, NETMSGTYPE_CL_SERVERUIACTION, {Menu.m_Nonce, Menu.m_Session.Revision(), Page.m_Id, Item.m_Id, ++Menu.m_Seq, Value});
	}
	Scroll.End();
}
