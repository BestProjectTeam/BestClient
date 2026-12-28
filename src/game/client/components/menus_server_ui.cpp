#include "menus.h"

#include <base/net.h>
#include <base/str.h>

#include <engine/shared/config.h>

#include <game/client/components/bestclient/ui_theme/style.h>
#include <game/client/components/bestclient/ui_theme/widgets.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>

using namespace ServerUi;
namespace
{
	constexpr size_t LABEL_HEADER = MAX_ITEMS;
	constexpr size_t LABEL_ADDRESS = MAX_ITEMS + 1;
	constexpr size_t LABEL_CONTROL = MAX_ITEMS + 2;
	constexpr size_t LABEL_STATUS = MAX_ITEMS + 3;
	constexpr size_t LABEL_PAGES = MAX_ITEMS + 4;
	constexpr size_t NUM_LABELS = LABEL_PAGES + MAX_PAGES;
}
void CMenus::InvalidateServerUiFocus()
{
	m_ServerUiRenderConn = -1;
	m_ServerUiRenderEpoch = 0;
	m_ServerUiPage = 0;
	m_ServerUiScroll.Reset();
	m_ServerUiBlockClick = true;
	if(m_MenuActive && m_GamePage == PAGE_SERVER_UI)
	{
		Ui()->SetHotItem(nullptr);
		Ui()->SetActiveItem(nullptr);
	}
	if(m_ServerUiLabels.AreRectsInit())
	{
		for(size_t i = 0; i < NUM_LABELS; ++i)
		{
			auto *pRect = m_ServerUiLabels.Rect(i);
			TextRender()->DeleteTextContainer(pRect->m_UITextContainer);
			pRect->Reset();
		}
	}
}
void CMenus::RenderServerUi(CUIRect MainView)
{
	if(MainView.w < 150.0f || MainView.h < 120.0f)
	{
		InvalidateServerUiFocus();
		return;
	}
	const int Conn = g_Config.m_ClDummy;
	auto &UiClient = GameClient()->m_ServerUi;
	UiClient.Expire(*Client(), Conn);
	const auto &S = UiClient.Session(Conn);
	if(!S.Offered())
	{
		InvalidateServerUiFocus();
		m_GamePage = PAGE_GAME;
		return;
	}
	if(!m_ServerUiLabels.AreRectsInit())
		m_ServerUiLabels.Init(Ui(), NUM_LABELS);
	const bool ConnChanged = m_ServerUiRenderConn != Conn;
	if(ConnChanged || m_ServerUiRenderEpoch != S.m_Epoch)
	{
		Ui()->SetHotItem(nullptr);
		Ui()->SetActiveItem(nullptr);
		m_ServerUiBlockClick = true;
		if(ConnChanged)
		{
			m_ServerUiPage = 0;
			m_ServerUiScroll.Reset();
		}
		m_ServerUiRenderConn = Conn;
		m_ServerUiRenderEpoch = S.m_Epoch;
		// Streamed labels cache text and dimensions; invalidate on semantic changes.
		for(size_t i = 0; i < NUM_LABELS; ++i)
		{
			auto *pRect = m_ServerUiLabels.Rect(i);
			TextRender()->DeleteTextContainer(pRect->m_UITextContainer);
			pRect->Reset();
		}
	}
	const bool InputBlocked = GameClient()->GameConsole().IsActive() || GameClient()->m_Chat.IsActive() || Ui()->IsPopupOpen() || GameClient()->m_AspectRatio.ConfirmWantsInput();
	if(InputBlocked)
	{
		m_ServerUiBlockClick = true;
		Ui()->SetHotItem(nullptr);
		Ui()->SetActiveItem(nullptr);
	}
	else if(!Ui()->MouseButton(0) && !Ui()->MouseButton(1) && !Ui()->MouseButton(2))
		m_ServerUiBlockClick = false;
	const bool CanInteract = !m_ServerUiBlockClick && !InputBlocked && m_MenuActive && Client()->State() == IClient::STATE_ONLINE;
	const uint64_t Epoch = S.m_Epoch;
	const uint32_t Revision = S.m_Revision;
	const auto Label = [&](size_t Index, const CUIRect &Rect, const char *pText, float Size, int Align) {
		SLabelProperties Props;
		Props.m_MaxWidth = std::max(1.0f, Rect.w);
		Props.m_MinimumFontSize = Size;
		Props.m_EllipsisAtEnd = true;
		Props.m_EnableWidthCheck = false;
		Ui()->DoLabelStreamed(*m_ServerUiLabels.Rect(Index), &Rect, pText, Size, Align, Props);
	};
	const auto Button = [&](CButtonContainer &Id, size_t LabelIndex, const CUIRect &Rect, const char *pText, bool Enabled, bool Emphasis = false) {
		const float Alpha = Enabled ? (Emphasis ? 0.65f : 0.4f) * Ui()->ButtonColorMul(&Id) : 0.16f;
		BestClientUiTheme::DrawUiButton(&Rect, ColorRGBA(1.0f, 1.0f, 1.0f, Alpha), Enabled && (Ui()->CheckActiveItem(&Id) || Ui()->HotItem() == &Id), IGraphics::CORNER_ALL, 5.0f);
		CUIRect Text;
		Rect.Margin(3.0f, &Text);
		Label(LabelIndex, Text, pText, 13.0f, TEXTALIGN_MC);
		return Enabled && Ui()->DoButtonLogic(&Id, 0, &Rect, BUTTONFLAG_LEFT);
	};

	MainView.Margin(12.0f, &MainView);
	const float Width = std::min(MainView.w, 480.0f);
	MainView.VMargin((MainView.w - Width) / 2.0f, &MainView);
	MainView.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.45f), IGraphics::CORNER_ALL, 8.0f);
	MainView.Margin(12.0f, &MainView);
	CUIRect Header, Address, Control;
	MainView.HSplitTop(32.0f, &Header, &MainView);
	Header.VSplitRight(100.0f, &Header, &Control);
	Label(LABEL_HEADER, Header, Localize("Server interface"), 19.0f, TEXTALIGN_ML);
	if(S.Enabled() && Button(m_ServerUiControlButton, LABEL_CONTROL, Control, Localize("Disable"), CanInteract))
	{
		UiClient.Disable(*Client(), Conn, Epoch);
		InvalidateServerUiFocus();
		return;
	}
	MainView.HSplitTop(23.0f, &Address, &MainView);
	char aAddress[NETADDR_MAXSTRSIZE];
	net_addr_str(&Client()->ServerAddress(), aAddress, sizeof(aAddress), true);
	char aServer[NETADDR_MAXSTRSIZE + 64];
	str_format(aServer, sizeof(aServer), "%s: %s (%s)", Localize("Server"), aAddress, Conn == IClient::CONN_MAIN ? "MAIN" : "DUMMY");
	Label(LABEL_ADDRESS, Address, aServer, 13.0f, TEXTALIGN_ML);
	MainView.HSplitTop(8.0f, nullptr, &MainView);
	if(!S.Enabled())
	{
		CUIRect Status, Enable;
		MainView.HSplitTop(26.0f, &Status, &MainView);
		Label(LABEL_STATUS, Status, Localize("This server offers optional interactive content."), 14.0f, TEXTALIGN_ML);
		MainView.HSplitTop(8.0f, nullptr, &MainView);
		MainView.HSplitTop(30.0f, &Enable, &MainView);
		Enable.VSplitLeft(std::min(180.0f, Enable.w), &Enable, nullptr);
		if(Button(m_ServerUiControlButton, LABEL_CONTROL, Enable, Localize("Enable server UI"), CanInteract, true))
		{
			UiClient.Enable(*Client(), Conn, Epoch);
			InvalidateServerUiFocus();
		}
		return;
	}
	const SDocument &Doc = S.m_Active;
	if(!Doc.m_NumPages)
	{
		CUIRect Status;
		MainView.HSplitTop(28.0f, &Status, &MainView);
		Label(LABEL_STATUS, Status, Localize("Waiting for a server document..."), 14.0f, TEXTALIGN_ML);
		return;
	}
	bool PageExists = false;
	for(size_t i = 0; i < Doc.m_NumPages; ++i)
		PageExists |= Doc.m_aPages[i].m_Id == m_ServerUiPage;
	if(!PageExists)
	{
		m_ServerUiPage = Doc.m_aPages[0].m_Id;
		m_ServerUiScroll.Reset();
	}
	CUIRect Tabs;
	MainView.HSplitTop(28.0f, &Tabs, &MainView);
	const float TabWidth = Tabs.w / Doc.m_NumPages;
	for(size_t i = 0; i < Doc.m_NumPages; ++i)
	{
		CUIRect Tab;
		Tabs.VSplitLeft(TabWidth, &Tab, &Tabs);
		Tab.VMargin(2.0f, &Tab);
		const auto &P = Doc.m_aPages[i];
		if(Button(m_aServerUiPageButtons[i], LABEL_PAGES + i, Tab, Doc.Text(P.m_Title), CanInteract, P.m_Id == m_ServerUiPage) && P.m_Id != m_ServerUiPage)
		{
			m_ServerUiPage = P.m_Id;
			m_ServerUiScroll.Reset();
			m_ServerUiBlockClick = true;
			Ui()->SetHotItem(nullptr);
			Ui()->SetActiveItem(nullptr);
			return;
		}
	}
	MainView.HSplitTop(8.0f, nullptr, &MainView);
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollUnit = 60.0f;
	m_ServerUiScroll.Begin(&MainView, &ScrollParams);
	float Offset = 0.0f;
	for(size_t i = 0; i < Doc.m_NumItems; ++i)
	{
		const auto &I = Doc.m_aItems[i];
		if(I.m_Page != m_ServerUiPage)
			continue;
		const float Height = I.m_Kind == EKind::SEPARATOR ? 13.0f : I.m_Kind == EKind::PROGRESS ? 42.0f :
													  30.0f;
		CUIRect Row{MainView.x, MainView.y + Offset, MainView.w, Height};
		Offset += Height + 4.0f;
		if(!m_ServerUiScroll.AddRect(Row))
			continue;
		if(I.m_Flags & INDENT)
			Row.VSplitLeft(16.0f, nullptr, &Row);
		const bool Enabled = CanInteract && !(I.m_Flags & DISABLED);
		const bool Emphasis = (I.m_Flags & EMPHASIS) != 0;
		Ui()->ClipEnable(&Row);
		bool Click = false;
		uint8_t Value = 0;
		switch(I.m_Kind)
		{
		case EKind::LABEL:
			Label(i, Row, Doc.Text(I.m_Text), Emphasis ? 17.0f : 14.0f, TEXTALIGN_ML);
			break;
		case EKind::SECTION:
			Row.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.12f), IGraphics::CORNER_ALL, 4.0f);
			Row.VMargin(6.0f, &Row);
			Label(i, Row, Doc.Text(I.m_Text), 15.0f, TEXTALIGN_ML);
			break;
		case EKind::BUTTON:
			Click = Button(m_aServerUiItemButtons[i], i, Row, Doc.Text(I.m_Text), Enabled, Emphasis);
			break;
		case EKind::CHECKBOX:
		{
			CUIRect Box, Text;
			Row.VSplitLeft(Row.h, &Box, &Text);
			Box.Margin(4.0f, &Box);
			BestClientUiTheme::DrawUiCheckbox(&Box, ColorRGBA(1.0f, 1.0f, 1.0f, Enabled ? 0.35f : 0.15f), false, IGraphics::CORNER_ALL, 3.0f);
			if(I.m_Value)
				BestClientUiTheme::DrawCheckBoxChecked(&Box, 1.0f);
			Label(i, Text, Doc.Text(I.m_Text), 14.0f, TEXTALIGN_ML);
			Click = Enabled && Ui()->DoButtonLogic(&m_aServerUiItemButtons[i], 0, &Row, BUTTONFLAG_LEFT);
			Value = I.m_Value ? 0 : 1;
			break;
		}
		case EKind::PROGRESS:
		{
			CUIRect Text, Bar, Fill;
			Row.HSplitTop(19.0f, &Text, &Bar);
			char aText[MAX_TEXT + 16];
			str_format(aText, sizeof(aText), "%s  %u%%", Doc.Text(I.m_Text), static_cast<unsigned>(I.m_Value));
			Label(i, Text, aText, 13.0f, TEXTALIGN_ML);
			Bar.Margin(3.0f, &Bar);
			Bar.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.35f), IGraphics::CORNER_ALL, 4.0f);
			Bar.VSplitLeft(Bar.w * I.m_Value / 100.0f, &Fill, nullptr);
			if(Fill.w > 0)
				Fill.Draw(ColorRGBA(0.36f, 0.75f, 0.52f, 0.9f), IGraphics::CORNER_ALL, 4.0f);
			break;
		}
		case EKind::SEPARATOR:
			Row.HMargin(5.5f, &Row);
			Row.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), IGraphics::CORNER_ALL, 1.0f);
			break;
		}
		Ui()->ClipDisable();
		// A click is tied to the exact physical connection/document captured at render.
		if(Click && CanInteract && g_Config.m_ClDummy == Conn && m_GamePage == PAGE_SERVER_UI && m_MenuActive)
			UiClient.Action(*Client(), Conn, Epoch, Revision, I.m_Page, I.m_Id, Value);
	}
	m_ServerUiScroll.End();
}
