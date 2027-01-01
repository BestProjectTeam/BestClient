/* Copyright © 2026 BestProject Team */
#include <base/io.h>
#include <base/math.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/updater.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/animstate.h>
#include <game/client/bc_menu_badges.h>
#include <game/client/bc_ui_animations.h>
#include <game/client/components/bestclient/bestclient.h>
#include <game/client/components/bestclient/changelog.h>
#include <game/client/components/bestclient/cursor_trail.h>
#include <game/client/components/bestclient/fast_actions.h>
#include <game/client/components/bestclient/gradient.h>
#include <game/client/components/bestclient/media_decoder.h>
#include <game/client/components/bestclient/menu_media_background.h>
#include <game/client/components/bestclient/music_player_modern_layout.h>
#include <game/client/components/bestclient/physicball.h>
#include <game/client/components/bestclient/platform_support.h>
#include <game/client/components/bestclient/settings_search.h>
#include <game/client/components/bestclient/startup_animation.h>
#include <game/client/components/bestclient/training/training_catalog.h>
#include <game/client/components/bestclient/training/training_editor.h>
#include <game/client/components/bestclient/ui_theme/style.h>
#include <game/client/components/bestclient/ui_theme/widgets.h>
#include <game/client/components/hud_layout.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

// bestclient
enum
{
	BESTCLIENT_TAB_VISUALS = 0,
	BESTCLIENT_TAB_GAMEPLAY,
	BESTCLIENT_TAB_OTHERS,
	BESTCLIENT_TAB_CONFIGS,
	BESTCLIENT_TAB_INFO,
	NUM_BESTCLIENT_TABS,
};

static int s_CurBestClientTab = BESTCLIENT_TAB_VISUALS;
static bool s_ShowBestClientFun = false;

float CMenus::FrozenSkinSettingsHeight()
{
	return 2.0f + 20.0f + 20.0f + 2.0f + 20.0f;
}

void CMenus::RenderFrozenSkinSettings(CUIRect &View)
{
	constexpr int MaxDarken = 70;
	CUIRect Label, Button;

	bool UnknownSkin = false;
	if(g_Config.m_BcFrozenSkin[0] != '\0')
	{
		const CSkins::CSkinContainer *pSkinContainer = GameClient()->m_Skins.FindContainerOrNullptr(g_Config.m_BcFrozenSkin);
		UnknownSkin = pSkinContainer == nullptr ||
			      pSkinContainer->State() == CSkins::CSkinContainer::EState::NOT_FOUND ||
			      pSkinContainer->State() == CSkins::CSkinContainer::EState::ERROR;
	}

	View.HSplitTop(2.0f, nullptr, &View);
	View.HSplitTop(20.0f, &Label, &View);
	if(UnknownSkin)
		TextRender()->TextColor(ColorRGBA(1.0f, 0.35f, 0.35f, 1.0f));
	Ui()->DoLabel(&Label, Localize("Frozen skin"), 14.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	View.HSplitTop(20.0f, &Button, &View);
	static CLineInput s_FrozenSkinInput(g_Config.m_BcFrozenSkin, sizeof(g_Config.m_BcFrozenSkin));
	Ui()->DoClearableEditBox(&s_FrozenSkinInput, &Button, 14.0f);
	Ui()->DoToolTip(&s_FrozenSkinInput, &Button, Localize("Skin to show on frozen players, empty keeps the default behavior"));

	View.HSplitTop(2.0f, nullptr, &View);
	CUIRect ScrollBar, ValueLabel;
	View.HSplitTop(20.0f, &ScrollBar, &View);

	const bool NewScrollbar = BestClientUiTheme::IsNewScrollbar();
	if(!NewScrollbar)
		ScrollBar.VSplitRight(35.0f, &ScrollBar, &ValueLabel);

	char aValueBuf[32];
	str_format(aValueBuf, sizeof(aValueBuf), "%d%%", g_Config.m_BcFrozenSkinDarken);
	g_Config.m_BcFrozenSkinDarken = CUi::ms_LinearScrollbarScale.ToAbsolute(
		Ui()->DoScrollbarH(&g_Config.m_BcFrozenSkinDarken, &ScrollBar, CUi::ms_LinearScrollbarScale.ToRelative(g_Config.m_BcFrozenSkinDarken, 0, MaxDarken), nullptr, NewScrollbar ? aValueBuf : nullptr),
		0, MaxDarken);

	if(!NewScrollbar)
	{
		str_format(aValueBuf, sizeof(aValueBuf), "%d%%", g_Config.m_BcFrozenSkinDarken);
		Ui()->DoLabel(&ValueLabel, aValueBuf, ValueLabel.h * CUi::ms_FontmodHeight * 0.8f, TEXTALIGN_MR);
	}
}

void CMenus::RenderClientSideSkinSettings(const CUIRect &View)
{
	static CLineInput s_PlayerSkinInput(g_Config.m_BcPlayerClientSideSkin, sizeof(g_Config.m_BcPlayerClientSideSkin));
	static CLineInput s_DummySkinInput(g_Config.m_BcDummyClientSideSkin, sizeof(g_Config.m_BcDummyClientSideSkin));
	CLineInput &SkinInput = m_Dummy ? s_DummySkinInput : s_PlayerSkinInput;

	CUIRect Label, Input;
	View.HSplitMid(&Label, &Input);
	BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcPlayerClientSideSkin, &View);
	Ui()->DoLabel(&Label, BcLocalize("Client-side skin"), 14.0f, TEXTALIGN_ML);
	Ui()->DoClearableEditBox(&SkinInput, &Input, 14.0f);
}

void CMenus::SetBestClientSettingsTab(int Tab)
{
	if(Tab < BESTCLIENT_TAB_VISUALS || Tab >= NUM_BESTCLIENT_TABS)
		Tab = BESTCLIENT_TAB_VISUALS;
	s_CurBestClientTab = Tab;
}

int CMenus::GetBestClientSettingsTab() const
{
	return s_CurBestClientTab;
}

void CMenus::OpenBestClientFun()
{
	s_CurBestClientTab = BESTCLIENT_TAB_INFO;
	s_ShowBestClientFun = true;
}

void CMenus::CloseBestClientFun()
{
	s_ShowBestClientFun = false;
}

void CMenus::FinishWelcomeToStylePicker()
{
	m_Popup = g_Config.m_BcShowStylePicker ? POPUP_STYLE_PICKER : POPUP_NONE;
}

void CMenus::OpenPrivacyPopup(bool Configure)
{
	m_aPrivacyOptions[0] = g_Config.m_BcClientIndicatorEnabled && g_Config.m_BcClientIndicatorServerAddress[0] != '\0';
	m_aPrivacyOptions[1] = g_Config.m_BcVoiceChatEnable;
	m_aPrivacyOptions[2] = g_Config.m_BcTitles;
	m_aPrivacyOptions[3] = g_Config.m_BcSharedGunpacks;
	m_aPrivacyOptions[4] = g_Config.m_BcMultiMappingEnabled;
	m_aPrivacyOptions[5] = g_Config.m_BcMastersrv;
	Ui()->ClosePopupMenus();
	Ui()->SetActiveItem(nullptr);
	m_Popup = Configure ? POPUP_PRIVACY_SETTINGS : POPUP_PRIVACY;
}

void CMenus::RenderPrivacyPopup(CUIRect Screen)
{
	const bool Configure = m_Popup == POPUP_PRIVACY_SETTINGS;
	const float Width = std::min(Configure ? 550.0f : 500.0f, Screen.w - 24.0f);
	const float Height = Configure ? (BestClientPlatform::MOBILE ? 326.0f : 352.0f) : 206.0f;
	CUIRect Box = {Screen.x + (Screen.w - Width) / 2.0f, Screen.y + (Screen.h - Height) / 2.0f, Width, Height};
	Box.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f), IGraphics::CORNER_ALL, 15.0f);
	Box.Margin(16.0f, &Box);
	CUIRect Title, Content, Buttons, Row;
	Box.HSplitTop(24.0f, &Title, &Box);
	Ui()->DoLabel(&Title, Configure ? BcLocalize("Online services") : BcLocalize("Privacy"), 21.0f, TEXTALIGN_MC);
	Box.HSplitTop(10.0f, nullptr, &Box);
	Box.HSplitBottom(26.0f, &Content, &Buttons);
	CUIRect Back, Continue;
	Buttons.VSplitMid(&Continue, &Back, 8.0f);

	static CButtonContainer s_Back;
	static CButtonContainer s_Continue;
	static CButtonContainer s_Policy;
	if(Configure)
	{
		Content.HSplitTop(20.0f, &Row, &Content);
		Ui()->DoLabel(&Row, BcLocalize("Choose which BestClient services you want to use."), 13.0f, TEXTALIGN_MC, {.m_MaxWidth = Row.w});
		Content.HSplitTop(16.0f, &Row, &Content);
		Ui()->DoLabel(&Row, BcLocalize("Functions on the left, transmitted data on the right."), 12.0f, TEXTALIGN_MC, {.m_MaxWidth = Row.w});
		Content.HSplitTop(8.0f, nullptr, &Content);
		const char *apNames[] = {BcLocalize("Client Indicator"), BcLocalize("Voice Chat"), BcLocalize("Animated Titles"), BcLocalize("Shared Gunpacks"), BcLocalize("MultiMapping"), BcLocalize("BestClient server list")};
		const char *apDescriptions[] = {BcLocalize("Nickname, server, client information"), BcLocalize("Nickname, server, voice"), BcLocalize("Nickname, server, title"), BcLocalize("Nickname, server, textures"), BcLocalize("Nickname, map and edits (when connected)"), BcLocalize("IP address when requesting the list")};
		for(int Index = 0; Index < 6; ++Index)
		{
			if(BestClientPlatform::MOBILE && Index == 1)
				continue;
			Content.HSplitTop(20.0f, &Row, &Content);
			CUIRect Check, Description;
			Row.VSplitLeft(std::min(210.0f, Row.w * 0.46f), &Check, &Description);
			if(DoButton_CheckBox(&m_aPrivacyOptions[Index], apNames[Index], m_aPrivacyOptions[Index], &Check))
				m_aPrivacyOptions[Index] ^= 1;
			Ui()->DoLabel(&Description, apDescriptions[Index], 11.0f, TEXTALIGN_MR, {.m_MaxWidth = Description.w});
			Content.HSplitTop(6.0f, nullptr, &Content);
		}
		Content.HSplitTop(16.0f, &Row, &Content);
		Ui()->DoLabel(&Row, BcLocalize("You can change these choices later in BestClient settings."), 11.0f, TEXTALIGN_MC, {.m_MaxWidth = Row.w});
		Content.HSplitTop(4.0f, nullptr, &Content);
		Content.HSplitTop(20.0f, &Row, &Content);
		Row.VMargin(std::min(140.0f, Row.w * 0.25f), &Row);
		if(DoButton_Menu(&s_Policy, BcLocalize("Privacy Policy"), 0, &Row))
			Client()->ViewLink("https://github.com/BestProjectTeam/BestClient/blob/main/PRIVACY.md");
		if(DoButton_Menu(&s_Back, BcLocalize("Back"), 0, &Back))
		{
			m_Popup = g_Config.m_BcPrivacyVersion ? POPUP_NONE : POPUP_PRIVACY;
			Ui()->SetActiveItem(nullptr);
			return;
		}
	}
	else
	{
		const char *apLines[] = {BcLocalize("BestClient processes technical and game data"), BcLocalize("to provide server features."), BcLocalize("Your current settings will be preserved."), BcLocalize("You can change them now or later.")};
		for(const char *pLine : apLines)
		{
			Content.HSplitTop(17.0f, &Row, &Content);
			Ui()->DoLabel(&Row, pLine, 14.0f, TEXTALIGN_MC, {.m_MaxWidth = Row.w});
		}
		Content.HSplitTop(6.0f, nullptr, &Content);
		Content.HSplitTop(22.0f, &Row, &Content);
		Row.VMargin(std::min(95.0f, Row.w * 0.20f), &Row);
		if(DoButton_Menu(&s_Policy, BcLocalize("Privacy Policy"), 0, &Row))
			Client()->ViewLink("https://github.com/BestProjectTeam/BestClient/blob/main/PRIVACY.md");
		if(DoButton_Menu(&s_Back, BcLocalize("Configure"), 0, &Back, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.26f, 0.48f, 0.75f, 0.85f)))
		{
			m_Popup = POPUP_PRIVACY_SETTINGS;
			Ui()->SetActiveItem(nullptr);
			return;
		}
	}
	if(DoButton_Menu(&s_Continue, Configure ? BcLocalize("Save and continue") : BcLocalize("Accept"), 0, &Continue, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.22f, 0.65f, 0.37f, 0.85f)))
	{
		g_Config.m_BcClientIndicatorEnabled = m_aPrivacyOptions[0];
		if(g_Config.m_BcClientIndicatorEnabled && !g_Config.m_BcClientIndicatorServerAddress[0])
			str_copy(g_Config.m_BcClientIndicatorServerAddress, DefaultConfig::BcClientIndicatorServerAddress);
		if(!BestClientPlatform::MOBILE)
			g_Config.m_BcVoiceChatEnable = m_aPrivacyOptions[1];
		g_Config.m_BcTitles = m_aPrivacyOptions[2];
		g_Config.m_BcSharedGunpacks = m_aPrivacyOptions[3];
		g_Config.m_BcMultiMappingEnabled = m_aPrivacyOptions[4];
		g_Config.m_BcMastersrv = m_aPrivacyOptions[5];
		g_Config.m_BcPrivacyVersion = 1;
		m_Popup = POPUP_NONE;
		Ui()->SetActiveItem(nullptr);
	}
	Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
	Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
}

void CMenus::RenderPopupStylePicker(CUIRect Box)
{
	CUIRect Buttons, Left, Right, Label, Row, Content, Tabs;
	Box.HSplitBottom(8.0f, &Box, nullptr);
	Box.HSplitBottom(28.0f, &Box, &Buttons);
	Box.HSplitBottom(8.0f, &Box, nullptr);
	Box.VMargin(16.0f, &Box);
	Buttons.VMargin(40.0f, &Buttons);

	Box.VSplitMid(&Left, &Right, 16.0f);

	const int SavedStyle = g_Config.m_BcMenuUiStyle;
	const int SavedCheckbox = g_Config.m_BcMenuUiNewCheckbox;
	const int SavedScrollbar = g_Config.m_BcMenuUiNewScrollbar;
	const int SavedColorPicker = g_Config.m_BcMenuUiNewColorPicker;
	const int SavedTabOption = g_Config.m_BcMenuUiNewTabOption;
	const int SavedTabSide = g_Config.m_BcMenuUiTabSide;
	const int SavedBetterFont = g_Config.m_BcMenuUiBetterFont;

	static int s_LegacyCheck = 1;
	static int s_NewCheck = 1;
	static float s_LegacyScroll = 0.35f;
	static float s_NewScroll = 0.65f;
	static unsigned s_LegacyColor = 0xE4A046AFU;
	static unsigned s_NewColor = 0xE4A046AFU;
	static CButtonContainer s_LegacyColorReset;
	static CButtonContainer s_NewColorReset;
	static CButtonContainer s_LegacyTabGeneral;
	static CButtonContainer s_LegacyTabAssets;
	static CButtonContainer s_LegacyTabTee;
	static CButtonContainer s_LegacyTabBestClient;
	static CButtonContainer s_NewTabDdnet;
	static CButtonContainer s_NewTabTclient;
	static CButtonContainer s_NewTabBestClient;
	static int s_LegacyTab = 0;
	static int s_NewTab = 2;

	const auto ApplyPreviewStyle = [&](bool BetterSide) {
		g_Config.m_BcMenuUiStyle = BetterSide ? 1 : 0;
		g_Config.m_BcMenuUiNewCheckbox = 1;
		g_Config.m_BcMenuUiNewScrollbar = 1;
		g_Config.m_BcMenuUiNewColorPicker = BetterSide ? 1 : 0;
		g_Config.m_BcMenuUiNewTabOption = BetterSide ? 1 : 0;
		g_Config.m_BcMenuUiTabSide = 1;
		g_Config.m_BcMenuUiBetterFont = BetterSide ? 1 : 0;
		if(BetterSide)
			TextRender()->SetCustomFace(BESTCLIENT_BETTER_FONT_FACE);
		else
			TextRender()->SetCustomFace("DejaVu Sans");
	};

	const auto DrawSide = [&](CUIRect Panel, bool BetterSide, int *pCheck, float *pScroll, unsigned *pColor, CButtonContainer *pColorReset, const char *pTitle) {
		Panel.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.35f), IGraphics::CORNER_ALL, 10.0f);
		Panel.Margin(10.0f, &Panel);

		ApplyPreviewStyle(BetterSide);

		Panel.HSplitTop(20.0f, &Label, &Panel);
		Ui()->DoLabel(&Label, pTitle, 18.0f, TEXTALIGN_MC);
		Panel.HSplitTop(8.0f, nullptr, &Panel);

		Panel.VSplitRight(100.0f, &Content, &Tabs);
		Content.VSplitRight(8.0f, &Content, nullptr);

		if(BetterSide)
		{
			Tabs.HSplitTop(26.0f, &Row, &Tabs);
			if(DoButton_MenuTab(&s_NewTabDdnet, BcLocalize("DDNet"), s_NewTab == 0, &Row, IGraphics::CORNER_R, nullptr, nullptr, nullptr, nullptr, 10.0f))
				s_NewTab = 0;
			Tabs.HSplitTop(8.0f, nullptr, &Tabs);
			Tabs.HSplitTop(26.0f, &Row, &Tabs);
			if(DoButton_MenuTab(&s_NewTabTclient, "TClient", s_NewTab == 1, &Row, IGraphics::CORNER_R, nullptr, nullptr, nullptr, nullptr, 10.0f))
				s_NewTab = 1;
			Tabs.HSplitTop(8.0f, nullptr, &Tabs);
			Tabs.HSplitTop(26.0f, &Row, &Tabs);
			if(DoButton_MenuTab(&s_NewTabBestClient, BcLocalize("BestClient"), s_NewTab == 2, &Row, IGraphics::CORNER_R, nullptr, nullptr, nullptr, nullptr, 10.0f))
				s_NewTab = 2;
		}
		else
		{
			Tabs.HSplitTop(22.0f, &Row, &Tabs);
			if(DoButton_MenuTab(&s_LegacyTabGeneral, BcLocalize("General"), s_LegacyTab == 0, &Row, IGraphics::CORNER_R, nullptr, nullptr, nullptr, nullptr, 4.0f))
				s_LegacyTab = 0;
			Tabs.HSplitTop(4.0f, nullptr, &Tabs);
			Tabs.HSplitTop(22.0f, &Row, &Tabs);
			if(DoButton_MenuTab(&s_LegacyTabAssets, BcLocalize("Assets"), s_LegacyTab == 1, &Row, IGraphics::CORNER_R, nullptr, nullptr, nullptr, nullptr, 4.0f))
				s_LegacyTab = 1;
			Tabs.HSplitTop(4.0f, nullptr, &Tabs);
			Tabs.HSplitTop(22.0f, &Row, &Tabs);
			if(DoButton_MenuTab(&s_LegacyTabTee, BcLocalize("Tee"), s_LegacyTab == 2, &Row, IGraphics::CORNER_R, nullptr, nullptr, nullptr, nullptr, 4.0f))
				s_LegacyTab = 2;
			Tabs.HSplitTop(4.0f, nullptr, &Tabs);
			Tabs.HSplitTop(22.0f, &Row, &Tabs);
			if(DoButton_MenuTab(&s_LegacyTabBestClient, BcLocalize("BestClient"), s_LegacyTab == 3, &Row, IGraphics::CORNER_R, nullptr, nullptr, nullptr, nullptr, 4.0f))
				s_LegacyTab = 3;
		}

		Content.HSplitTop(22.0f, &Row, &Content);
		if(DoButton_CheckBox(pCheck, BcLocalize("Checkbox"), *pCheck, &Row))
			*pCheck ^= 1;

		Content.HSplitTop(6.0f, nullptr, &Content);
		Content.HSplitTop(18.0f, &Row, &Content);
		Ui()->DoLabel(&Row, BcLocalize("Sample text Aa"), 16.0f, TEXTALIGN_ML);

		Content.HSplitTop(6.0f, nullptr, &Content);
		Content.HSplitTop(16.0f, &Row, &Content);
		*pScroll = Ui()->DoScrollbarH(pScroll, &Row, *pScroll);

		Content.HSplitTop(6.0f, nullptr, &Content);
		DoLine_ColorPicker(pColorReset, 25.0f, 13.0f, 0.0f, &Content, BcLocalize("Color"), pColor, color_cast<ColorRGBA>(ColorHSLA(0xE4A046AFU, true)), false, nullptr, true);
	};

	DrawSide(Left, false, &s_LegacyCheck, &s_LegacyScroll, &s_LegacyColor, &s_LegacyColorReset, BcLocalize("Legacy"));
	DrawSide(Right, true, &s_NewCheck, &s_NewScroll, &s_NewColor, &s_NewColorReset, BcLocalize("Better UI"));

	g_Config.m_BcMenuUiStyle = SavedStyle;
	g_Config.m_BcMenuUiNewCheckbox = SavedCheckbox;
	g_Config.m_BcMenuUiNewScrollbar = SavedScrollbar;
	g_Config.m_BcMenuUiNewColorPicker = SavedColorPicker;
	g_Config.m_BcMenuUiNewTabOption = SavedTabOption;
	g_Config.m_BcMenuUiTabSide = SavedTabSide;
	g_Config.m_BcMenuUiBetterFont = SavedBetterFont;
	BestClientApplyMenuFont(TextRender());

	if(Ui()->IsPopupOpen(&m_ColorPickerPopupContext))
	{
		if(m_ColorPickerPopupContext.m_pHslaColor == &s_LegacyColor)
		{
			g_Config.m_BcMenuUiStyle = 0;
			g_Config.m_BcMenuUiNewColorPicker = 0;
		}
		else if(m_ColorPickerPopupContext.m_pHslaColor == &s_NewColor)
		{
			g_Config.m_BcMenuUiStyle = 1;
			g_Config.m_BcMenuUiNewColorPicker = 1;
		}
	}

	CUIRect LegacyBtn, NewBtn;
	Buttons.VSplitMid(&LegacyBtn, &NewBtn, 20.0f);
	static CButtonContainer s_LegacyButton;
	static CButtonContainer s_NewButton;
	if(DoButton_Menu(&s_LegacyButton, BcLocalize("Choose Legacy"), 0, &LegacyBtn))
	{
		g_Config.m_BcMenuUiStyle = 0;
		g_Config.m_BcMenuUiBetterFont = 0;
		g_Config.m_BcShowStylePicker = 0;
		Ui()->ClosePopupMenus();
		BestClientRefreshMenuFont(GameClient());
		m_Popup = POPUP_NONE;
	}
	if(DoButton_Menu(&s_NewButton, BcLocalize("Choose Better UI"), 0, &NewBtn))
	{
		g_Config.m_BcMenuUiStyle = 1;
		g_Config.m_BcMenuUiNewCheckbox = 1;
		g_Config.m_BcMenuUiNewScrollbar = 1;
		g_Config.m_BcMenuUiNewColorPicker = 1;
		g_Config.m_BcMenuUiNewTabOption = DefaultConfig::BcMenuUiNewTabOption;
		g_Config.m_BcMenuUiTabSide = 1;
		g_Config.m_BcMenuUiBetterFont = 1;
		g_Config.m_BcShowStylePicker = 0;
		Ui()->ClosePopupMenus();
		BestClientRefreshMenuFont(GameClient());
		m_Popup = POPUP_NONE;
	}
}

static unsigned BcUiThemeParseHex(const char *pValue)
{
	if(pValue[0] == '$')
		++pValue;
	return (unsigned)str_toulong_base(pValue, 16);
}

static bool BcUiThemeParseKvInt(const char *pToken, const char *pKey, int *pOut)
{
	const int KeyLen = str_length(pKey);
	if(str_comp_nocase_num(pToken, pKey, KeyLen) != 0 || pToken[KeyLen] != '=')
		return false;
	*pOut = str_toint(pToken + KeyLen + 1);
	return true;
}

static bool BcUiThemeParseKvColor(const char *pToken, const char *pKey, unsigned *pOut)
{
	const int KeyLen = str_length(pKey);
	if(str_comp_nocase_num(pToken, pKey, KeyLen) != 0 || pToken[KeyLen] != '=')
		return false;
	*pOut = BcUiThemeParseHex(pToken + KeyLen + 1);
	return true;
}

struct SBcUiThemeElem
{
	const char *m_pName;
	int *m_pEnable;
	unsigned *m_pColor;
	int *m_pGradient;
	unsigned *m_pGradientColor;
	int *m_pAccent;
	unsigned *m_pAccentColor;
	int *m_pAnimate;
	int *m_pOpacity;
	int m_DefEnable;
	unsigned m_DefColor;
	int m_DefGradient;
	unsigned m_DefGradientColor;
	int m_DefAccent;
	unsigned m_DefAccentColor;
	int m_DefAnimate;
	int m_DefOpacity;
};

static SBcUiThemeElem *BcUiThemeElems(int &Count)
{
	static SBcUiThemeElem s_aElems[] = {
		{"text", &g_Config.m_BcCustomUiText, &g_Config.m_BcCustomUiTextColor, &g_Config.m_BcCustomUiTextGradient, &g_Config.m_BcCustomUiTextGradientColor, &g_Config.m_BcCustomUiTextUseAccent, &g_Config.m_BcCustomUiTextAccentColor, &g_Config.m_BcCustomUiTextAnimateSpeed, nullptr, DefaultConfig::BcCustomUiText, DefaultConfig::BcCustomUiTextColor, DefaultConfig::BcCustomUiTextGradient, DefaultConfig::BcCustomUiTextGradientColor, DefaultConfig::BcCustomUiTextUseAccent, DefaultConfig::BcCustomUiTextAccentColor, DefaultConfig::BcCustomUiTextAnimateSpeed, -1},
		{"checkbox", &g_Config.m_BcCustomUiCheckbox, &g_Config.m_BcCustomUiCheckboxColor, &g_Config.m_BcCustomUiCheckboxGradient, &g_Config.m_BcCustomUiCheckboxGradientColor, &g_Config.m_BcCustomUiCheckboxUseAccent, &g_Config.m_BcCustomUiCheckboxAccentColor, &g_Config.m_BcCustomUiCheckboxAnimateSpeed, nullptr, DefaultConfig::BcCustomUiCheckbox, DefaultConfig::BcCustomUiCheckboxColor, DefaultConfig::BcCustomUiCheckboxGradient, DefaultConfig::BcCustomUiCheckboxGradientColor, DefaultConfig::BcCustomUiCheckboxUseAccent, DefaultConfig::BcCustomUiCheckboxAccentColor, DefaultConfig::BcCustomUiCheckboxAnimateSpeed, -1},
		{"scrollbar", &g_Config.m_BcCustomUiScrollbar, &g_Config.m_BcCustomUiScrollbarColor, &g_Config.m_BcCustomUiScrollbarGradient, &g_Config.m_BcCustomUiScrollbarGradientColor, &g_Config.m_BcCustomUiScrollbarUseAccent, &g_Config.m_BcCustomUiScrollbarAccentColor, &g_Config.m_BcCustomUiScrollbarAnimateSpeed, nullptr, DefaultConfig::BcCustomUiScrollbar, DefaultConfig::BcCustomUiScrollbarColor, DefaultConfig::BcCustomUiScrollbarGradient, DefaultConfig::BcCustomUiScrollbarGradientColor, DefaultConfig::BcCustomUiScrollbarUseAccent, DefaultConfig::BcCustomUiScrollbarAccentColor, DefaultConfig::BcCustomUiScrollbarAnimateSpeed, -1},
		{"button", &g_Config.m_BcCustomUiButton, &g_Config.m_BcCustomUiButtonColor, &g_Config.m_BcCustomUiButtonGradient, &g_Config.m_BcCustomUiButtonGradientColor, &g_Config.m_BcCustomUiButtonUseAccent, &g_Config.m_BcCustomUiButtonAccentColor, &g_Config.m_BcCustomUiButtonAnimateSpeed, nullptr, DefaultConfig::BcCustomUiButton, DefaultConfig::BcCustomUiButtonColor, DefaultConfig::BcCustomUiButtonGradient, DefaultConfig::BcCustomUiButtonGradientColor, DefaultConfig::BcCustomUiButtonUseAccent, DefaultConfig::BcCustomUiButtonAccentColor, DefaultConfig::BcCustomUiButtonAnimateSpeed, -1},
		{"droplist", &g_Config.m_BcCustomUiDropdown, &g_Config.m_BcCustomUiDropdownColor, &g_Config.m_BcCustomUiDropdownGradient, &g_Config.m_BcCustomUiDropdownGradientColor, &g_Config.m_BcCustomUiDropdownUseAccent, &g_Config.m_BcCustomUiDropdownAccentColor, &g_Config.m_BcCustomUiDropdownAnimateSpeed, nullptr, DefaultConfig::BcCustomUiDropdown, DefaultConfig::BcCustomUiDropdownColor, DefaultConfig::BcCustomUiDropdownGradient, DefaultConfig::BcCustomUiDropdownGradientColor, DefaultConfig::BcCustomUiDropdownUseAccent, DefaultConfig::BcCustomUiDropdownAccentColor, DefaultConfig::BcCustomUiDropdownAnimateSpeed, -1},
		{"input", &g_Config.m_BcCustomUiEditBox, &g_Config.m_BcCustomUiEditBoxColor, &g_Config.m_BcCustomUiEditBoxGradient, &g_Config.m_BcCustomUiEditBoxGradientColor, &g_Config.m_BcCustomUiEditBoxUseAccent, &g_Config.m_BcCustomUiEditBoxAccentColor, &g_Config.m_BcCustomUiEditBoxAnimateSpeed, nullptr, DefaultConfig::BcCustomUiEditBox, DefaultConfig::BcCustomUiEditBoxColor, DefaultConfig::BcCustomUiEditBoxGradient, DefaultConfig::BcCustomUiEditBoxGradientColor, DefaultConfig::BcCustomUiEditBoxUseAccent, DefaultConfig::BcCustomUiEditBoxAccentColor, DefaultConfig::BcCustomUiEditBoxAnimateSpeed, -1},
		{"block", &g_Config.m_BcCustomUiBlock, &g_Config.m_BcCustomUiBlockColor, &g_Config.m_BcCustomUiBlockGradient, &g_Config.m_BcCustomUiBlockGradientColor, &g_Config.m_BcCustomUiBlockUseAccent, &g_Config.m_BcCustomUiBlockAccentColor, &g_Config.m_BcCustomUiBlockAnimateSpeed, &g_Config.m_BcCustomUiBlockOpacity, DefaultConfig::BcCustomUiBlock, DefaultConfig::BcCustomUiBlockColor, DefaultConfig::BcCustomUiBlockGradient, DefaultConfig::BcCustomUiBlockGradientColor, DefaultConfig::BcCustomUiBlockUseAccent, DefaultConfig::BcCustomUiBlockAccentColor, DefaultConfig::BcCustomUiBlockAnimateSpeed, DefaultConfig::BcCustomUiBlockOpacity},
		{"panel", &g_Config.m_BcCustomUiMainPanel, &g_Config.m_BcCustomUiMainPanelColor, &g_Config.m_BcCustomUiMainPanelGradient, &g_Config.m_BcCustomUiMainPanelGradientColor, &g_Config.m_BcCustomUiMainPanelUseAccent, &g_Config.m_BcCustomUiMainPanelAccentColor, &g_Config.m_BcCustomUiMainPanelAnimateSpeed, &g_Config.m_BcCustomUiMainPanelOpacity, DefaultConfig::BcCustomUiMainPanel, DefaultConfig::BcCustomUiMainPanelColor, DefaultConfig::BcCustomUiMainPanelGradient, DefaultConfig::BcCustomUiMainPanelGradientColor, DefaultConfig::BcCustomUiMainPanelUseAccent, DefaultConfig::BcCustomUiMainPanelAccentColor, DefaultConfig::BcCustomUiMainPanelAnimateSpeed, DefaultConfig::BcCustomUiMainPanelOpacity},
		{"nav", &g_Config.m_BcCustomUiNavTab, &g_Config.m_BcCustomUiNavTabColor, &g_Config.m_BcCustomUiNavTabGradient, &g_Config.m_BcCustomUiNavTabGradientColor, &g_Config.m_BcCustomUiNavTabUseAccent, &g_Config.m_BcCustomUiNavTabAccentColor, &g_Config.m_BcCustomUiNavTabAnimateSpeed, &g_Config.m_BcCustomUiNavTabOpacity, DefaultConfig::BcCustomUiNavTab, DefaultConfig::BcCustomUiNavTabColor, DefaultConfig::BcCustomUiNavTabGradient, DefaultConfig::BcCustomUiNavTabGradientColor, DefaultConfig::BcCustomUiNavTabUseAccent, DefaultConfig::BcCustomUiNavTabAccentColor, DefaultConfig::BcCustomUiNavTabAnimateSpeed, DefaultConfig::BcCustomUiNavTabOpacity},
		{"badge", &g_Config.m_BcCustomUiBadge, &g_Config.m_BcCustomUiBadgeColor, &g_Config.m_BcCustomUiBadgeGradient, &g_Config.m_BcCustomUiBadgeGradientColor, &g_Config.m_BcCustomUiBadgeUseAccent, &g_Config.m_BcCustomUiBadgeAccentColor, &g_Config.m_BcCustomUiBadgeAnimateSpeed, nullptr, DefaultConfig::BcCustomUiBadge, DefaultConfig::BcCustomUiBadgeColor, DefaultConfig::BcCustomUiBadgeGradient, DefaultConfig::BcCustomUiBadgeGradientColor, DefaultConfig::BcCustomUiBadgeUseAccent, DefaultConfig::BcCustomUiBadgeAccentColor, DefaultConfig::BcCustomUiBadgeAnimateSpeed, -1},
		{"binds", &g_Config.m_BcCustomUiBind, &g_Config.m_BcCustomUiBindColor, &g_Config.m_BcCustomUiBindGradient, &g_Config.m_BcCustomUiBindGradientColor, &g_Config.m_BcCustomUiBindUseAccent, &g_Config.m_BcCustomUiBindAccentColor, &g_Config.m_BcCustomUiBindAnimateSpeed, nullptr, DefaultConfig::BcCustomUiBind, DefaultConfig::BcCustomUiBindColor, DefaultConfig::BcCustomUiBindGradient, DefaultConfig::BcCustomUiBindGradientColor, DefaultConfig::BcCustomUiBindUseAccent, DefaultConfig::BcCustomUiBindAccentColor, DefaultConfig::BcCustomUiBindAnimateSpeed, -1},
	};
	Count = (int)std::size(s_aElems);
	return s_aElems;
}

static void BcUiThemeSetAllAnimateSpeeds(int Speed)
{
	Speed = std::clamp(Speed, 0, 100);
	g_Config.m_BcCustomUiGradientAnimateSpeed = Speed;
	int Count = 0;
	SBcUiThemeElem *pElems = BcUiThemeElems(Count);
	for(int i = 0; i < Count; ++i)
		*pElems[i].m_pAnimate = Speed;
}

static void BcUiThemeApplyDefaults()
{
	g_Config.m_BcCustomUiBackground = DefaultConfig::BcCustomUiBackground;
	int Count = 0;
	SBcUiThemeElem *pElems = BcUiThemeElems(Count);
	for(int i = 0; i < Count; ++i)
	{
		const SBcUiThemeElem &Elem = pElems[i];
		*Elem.m_pEnable = Elem.m_DefEnable;
		*Elem.m_pColor = Elem.m_DefColor;
		*Elem.m_pGradient = Elem.m_DefGradient;
		*Elem.m_pGradientColor = Elem.m_DefGradientColor;
		*Elem.m_pAccent = Elem.m_DefAccent;
		*Elem.m_pAccentColor = Elem.m_DefAccentColor;
		*Elem.m_pAnimate = Elem.m_DefAnimate;
		if(Elem.m_pOpacity)
			*Elem.m_pOpacity = Elem.m_DefOpacity;
	}
	g_Config.m_BcCustomUiGradientAnimateSpeed = DefaultConfig::BcCustomUiGradientAnimateSpeed;
}

static bool BcUiThemeParseElemLine(const char *pLine, int *pEnable, unsigned *pColor, int *pGradient, unsigned *pGradientColor, int *pAccent, unsigned *pAccentColor, int *pAnimate, int *pOpacity)
{
	char aTok[128];
	const char *pCursor = pLine;
	bool First = true;
	while((pCursor = str_next_token(pCursor, " \t", aTok, sizeof(aTok))))
	{
		if(First)
		{
			First = false;
			continue;
		}
		BcUiThemeParseKvInt(aTok, "enable", pEnable) ||
			BcUiThemeParseKvColor(aTok, "color", pColor) ||
			BcUiThemeParseKvInt(aTok, "gradient", pGradient) ||
			BcUiThemeParseKvColor(aTok, "gradient_color", pGradientColor) ||
			BcUiThemeParseKvInt(aTok, "accent", pAccent) ||
			BcUiThemeParseKvColor(aTok, "accent_color", pAccentColor) ||
			(pAnimate && BcUiThemeParseKvInt(aTok, "animate", pAnimate)) ||
			(pOpacity && BcUiThemeParseKvInt(aTok, "opacity", pOpacity));
	}
	return true;
}

static bool BcUiThemeImportFromText(const char *pText)
{
	if(!pText || !str_startswith(pText, "BC_UI_THEME_EXPORT"))
		return false;

	const char *p = pText;
	while(*p)
	{
		char aLine[512] = {};
		int i = 0;
		while(*p && *p != '\n' && *p != '\r' && i < (int)sizeof(aLine) - 1)
			aLine[i++] = *p++;
		aLine[i] = '\0';
		while(*p == '\n' || *p == '\r')
			++p;
		if(aLine[0] == '\0' || str_startswith(aLine, "BC_UI_THEME_EXPORT"))
			continue;

		if(str_startswith(aLine, "animate_speed="))
		{
			BcUiThemeSetAllAnimateSpeeds(str_toint(aLine + 14));
			continue;
		}
		if(str_startswith(aLine, "background="))
		{
			g_Config.m_BcCustomUiBackground = str_toint(aLine + 11) != 0 ? 1 : 0;
			continue;
		}
		if(str_startswith(aLine, "ui_color="))
		{
			g_Config.m_UiColor = BcUiThemeParseHex(aLine + 9);
			continue;
		}

		int Count = 0;
		SBcUiThemeElem *pElems = BcUiThemeElems(Count);
		for(int Elem = 0; Elem < Count; ++Elem)
		{
			const int NameLen = str_length(pElems[Elem].m_pName);
			if(str_startswith(aLine, pElems[Elem].m_pName) && (aLine[NameLen] == ' ' || aLine[NameLen] == '\t'))
				BcUiThemeParseElemLine(aLine, pElems[Elem].m_pEnable, pElems[Elem].m_pColor, pElems[Elem].m_pGradient, pElems[Elem].m_pGradientColor, pElems[Elem].m_pAccent, pElems[Elem].m_pAccentColor, pElems[Elem].m_pAnimate, pElems[Elem].m_pOpacity);
		}
	}
	int Count = 0;
	SBcUiThemeElem *pElems = BcUiThemeElems(Count);
	for(int Elem = 0; Elem < Count; ++Elem)
	{
		*pElems[Elem].m_pAnimate = std::clamp(*pElems[Elem].m_pAnimate, 0, 100);
		if(pElems[Elem].m_pOpacity)
			*pElems[Elem].m_pOpacity = std::clamp(*pElems[Elem].m_pOpacity, 0, 100);
	}
	return true;
}

namespace BestClientUiTheme
{

	void AppendExport(char *pBuf, int Size, bool SkipDefaults)
	{
		pBuf[0] = '\0';
		auto AppendLine = [&](const char *pLine) {
			str_append(pBuf, pLine, Size);
			str_append(pBuf, "\n", Size);
		};
		AppendLine("BC_UI_THEME_EXPORT v1");
		const int HeaderLen = str_length(pBuf);

		if(!SkipDefaults || g_Config.m_BcCustomUiBackground != DefaultConfig::BcCustomUiBackground)
		{
			char aLine[128];
			str_format(aLine, sizeof(aLine), "background=%d", g_Config.m_BcCustomUiBackground);
			AppendLine(aLine);
		}
		if(!SkipDefaults || g_Config.m_UiColor != DefaultConfig::UiColor)
		{
			char aLine[128];
			str_format(aLine, sizeof(aLine), "ui_color=$%08X", g_Config.m_UiColor);
			AppendLine(aLine);
		}

		int Count = 0;
		const SBcUiThemeElem *pElems = BcUiThemeElems(Count);
		for(int Elem = 0; Elem < Count; ++Elem)
		{
			const SBcUiThemeElem &Field = pElems[Elem];
			const int Opacity = Field.m_pOpacity ? *Field.m_pOpacity : -1;
			const int DefOpacity = Field.m_pOpacity ? Field.m_DefOpacity : -1;
			if(SkipDefaults && *Field.m_pEnable == Field.m_DefEnable && *Field.m_pColor == Field.m_DefColor && *Field.m_pGradient == Field.m_DefGradient && *Field.m_pGradientColor == Field.m_DefGradientColor && *Field.m_pAccent == Field.m_DefAccent && *Field.m_pAccentColor == Field.m_DefAccentColor && *Field.m_pAnimate == Field.m_DefAnimate && Opacity == DefOpacity)
				continue;
			char aLine[320];
			if(Opacity >= 0)
				str_format(aLine, sizeof(aLine), "%s enable=%d color=$%08X gradient=%d gradient_color=$%08X accent=%d accent_color=$%08X opacity=%d animate=%d", Field.m_pName, *Field.m_pEnable, *Field.m_pColor, *Field.m_pGradient, *Field.m_pGradientColor, *Field.m_pAccent, *Field.m_pAccentColor, Opacity, *Field.m_pAnimate);
			else
				str_format(aLine, sizeof(aLine), "%s enable=%d color=$%08X gradient=%d gradient_color=$%08X accent=%d accent_color=$%08X animate=%d", Field.m_pName, *Field.m_pEnable, *Field.m_pColor, *Field.m_pGradient, *Field.m_pGradientColor, *Field.m_pAccent, *Field.m_pAccentColor, *Field.m_pAnimate);
			AppendLine(aLine);
		}

		if(SkipDefaults && str_length(pBuf) == HeaderLen)
			pBuf[0] = '\0';
	}

	void SaveFile(IStorage *pStorage)
	{
		if(!pStorage)
			return;
		char aBuf[8192];
		AppendExport(aBuf, sizeof(aBuf), true);
		IOHANDLE File = pStorage->OpenFile(FILE_NAME, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return;
		if(aBuf[0] != '\0')
			io_write(File, aBuf, str_length(aBuf));
		io_close(File);
	}

	void LoadFile(IStorage *pStorage)
	{
		if(!pStorage)
			return;
		if(!pStorage->FileExists(FILE_NAME, IStorage::TYPE_SAVE))
		{
			if(g_Config.m_BcCustomUiGradientAnimateSpeed != DefaultConfig::BcCustomUiGradientAnimateSpeed)
				BcUiThemeSetAllAnimateSpeeds(g_Config.m_BcCustomUiGradientAnimateSpeed);
			return;
		}
		IOHANDLE File = pStorage->OpenFile(FILE_NAME, IOFLAG_READ, IStorage::TYPE_SAVE);
		if(!File)
			return;
		char *pData = io_read_all_str(File);
		io_close(File);
		if(!pData)
			return;
		BcUiThemeApplyDefaults();
		BcUiThemeImportFromText(pData);
		free(pData);
	}

} // namespace BestClientUiTheme

static void SetBestClientTabFlag(int32_t &Flags, int Tab, bool Hidden)
{
	if(Hidden)
		Flags |= (1 << Tab);
	else
		Flags &= ~(1 << Tab);
}

static bool IsBestClientTabFlagSet(int32_t Flags, int Tab)
{
	return (Flags & (1 << Tab)) != 0;
}
// bestclient

void CMenus::RenderSettingsBestClientConfigPresets(CUIRect MainView)
{
	const float FontSize = 14.0f;
	const float EditBoxFontSize = 12.0f;
	const float LineSize = 20.0f;
	const float MarginSmall = 5.0f;

	CBcConfigPresets &Presets = GameClient()->m_BcConfigPresets;
	static int s_Selected = -1;
	static CLineInputBuffered<CBcConfigPresets::MAX_NAME_LENGTH> s_NameInput;
	if(s_Selected >= (int)Presets.m_vPresets.size())
		s_Selected = (int)Presets.m_vPresets.size() - 1;

	CUIRect Label, Button;
	const bool HasSelection = s_Selected >= 0 && s_Selected < (int)Presets.m_vPresets.size();
	{
		CUIRect Top, NameColumn, Actions;
		MainView.HSplitTop(30.0f + MarginSmall + 30.0f, &Top, &MainView);
		Top.VSplitLeft(300.0f, &NameColumn, &Actions);
		CUIRect NameCard;
		NameColumn.HSplitTop(60.0f, &NameCard, &NameColumn);
		NameCard.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f), IGraphics::CORNER_ALL, 5.0f);
		NameCard.Margin(5.0f, &NameCard);
		{
			CUIRect Icon, Text, NameRow;
			NameCard.VSplitLeft(50.0f, &Icon, &Text);
			RenderFontIcon(Icon, FontIcon::FILE, 28.0f, TEXTALIGN_MC);
			Text.VSplitLeft(5.0f, nullptr, &Text);
			const float RowHeight = Text.h / 2.0f;
			Text.HSplitTop(RowHeight, &NameRow, &Text);
			NameRow.VMargin(2.0f, &NameRow);
			Ui()->DoEditBox(&s_NameInput, &NameRow, EditBoxFontSize);
			s_NameInput.SetEmptyText(BcLocalize("Name"));
			char aTime[64];
			str_timestamp_ex(time_timestamp(), aTime, sizeof(aTime), "%d.%m.%Y %H:%M");
			Ui()->DoLabel(&Text, aTime, RowHeight * 0.55f, TEXTALIGN_ML);
		}

		Actions.VSplitLeft(20.0f, nullptr, &Actions);
		CUIRect Row, LeftButton, RightButton;
		Actions.HSplitTop(30.0f, &Row, &Actions);
		Row.VSplitMid(&LeftButton, &RightButton, MarginSmall);
		static CButtonContainer s_LoadButton;
		if(DoButton_Menu(&s_LoadButton, BcLocalize("Load"), 0, &LeftButton) && HasSelection)
			Presets.Load(Presets.m_vPresets[s_Selected].m_aName);
		static CButtonContainer s_SaveButton;
		if(DoButton_Menu(&s_SaveButton, BcLocalize("Save"), 0, &RightButton))
		{
			const char *pName = s_NameInput.GetString();
			if(Presets.SaveNew(pName))
			{
				for(int i = 0; i < (int)Presets.m_vPresets.size(); ++i)
				{
					if(str_comp(Presets.m_vPresets[i].m_aName, pName) == 0)
						s_Selected = i;
				}
				s_NameInput.Clear();
			}
		}
		Actions.HSplitTop(MarginSmall, nullptr, &Actions);
		Actions.HSplitTop(30.0f, &Row, &Actions);
		Row.VSplitMid(&LeftButton, &RightButton, MarginSmall);
		static CButtonContainer s_DeleteButton;
		if(DoButton_Menu(&s_DeleteButton, BcLocalize("Delete"), 0, &LeftButton) && HasSelection)
		{
			Presets.Delete(Presets.m_vPresets[s_Selected].m_aName);
			if(s_Selected >= (int)Presets.m_vPresets.size())
				s_Selected = (int)Presets.m_vPresets.size() - 1;
		}
		static CButtonContainer s_OverrideButton;
		if(DoButton_Menu(&s_OverrideButton, BcLocalize("Override"), 0, &RightButton) && HasSelection)
			Presets.Override(Presets.m_vPresets[s_Selected].m_aName);
	}

	{
		CUIRect Bottom, Saved;
		MainView.HSplitBottom(LineSize + MarginSmall, &MainView, &Bottom);
		Bottom.HSplitTop(MarginSmall, nullptr, &Bottom);
		Bottom.VSplitLeft(170.0f, &Button, &Bottom);
		static CButtonContainer s_FolderButton;
		if(DoButton_Menu(&s_FolderButton, BcLocalize("Configs Folder"), 0, &Button))
			Presets.OpenFolder();
		Bottom.VSplitRight(120.0f, nullptr, &Saved);
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), BcLocalize("Saved: %d"), (int)Presets.m_vPresets.size());
		Ui()->DoLabel(&Saved, aBuf, FontSize, TEXTALIGN_MR);
	}

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	static CListBox s_ListBox;
	s_ListBox.DoStart(64.0f, Presets.m_vPresets.size(), MainView.w / 220.0f, 3, s_Selected, &MainView, true, IGraphics::CORNER_ALL, true);
	static std::vector<int> s_Ids;
	if(s_Ids.size() < Presets.m_vPresets.size())
		s_Ids.resize(Presets.m_vPresets.size());
	for(int i = 0; i < (int)Presets.m_vPresets.size(); ++i)
	{
		const CListboxItem Item = s_ListBox.DoNextItem(&s_Ids[i], s_Selected == i);
		if(!Item.m_Visible)
			continue;

		CUIRect Icon, Text;
		Item.m_Rect.VSplitLeft(50.0f, &Icon, &Text);
		Text.VSplitLeft(5.0f, nullptr, &Text);
		RenderFontIcon(Icon, FontIcon::FILE, 28.0f, TEXTALIGN_MC);

		char aTime[64];
		str_timestamp_ex(Presets.m_vPresets[i].m_Time, aTime, sizeof(aTime), "%d.%m.%Y %H:%M");
		char aChanges[64];
		str_format(aChanges, sizeof(aChanges), BcLocalize("Changes: %d"), Presets.m_vPresets[i].m_Changes);
		const float RowHeight = Text.h / 3.0f;
		Text.HSplitTop(RowHeight, &Label, &Text);
		Ui()->DoLabel(&Label, Presets.m_vPresets[i].m_aName, RowHeight * 0.8f, TEXTALIGN_ML);
		Text.HSplitTop(RowHeight, &Label, &Text);
		Ui()->DoLabel(&Label, aTime, RowHeight * 0.7f, TEXTALIGN_ML);
		Ui()->DoLabel(&Text, aChanges, RowHeight * 0.7f, TEXTALIGN_ML);
	}
	s_Selected = s_ListBox.DoEnd();
}

void CMenus::RenderSettingsBestClient(CUIRect MainView)
{
	// bestclient
	const float TopExtend = BestClientUiTheme::IsNewTabOption() ? 8.0f : 20.0f;
	MainView.y -= TopExtend;
	MainView.h += TopExtend;
	// bestclient

	static CButtonContainer s_aPageTabs[NUM_BESTCLIENT_TABS] = {};

	MainView.HSplitTop(BestClientUiTheme::IsNewTabOption() ? 6.0f : 8.0f, nullptr, &MainView);

	auto IsTabHidden = [&](int Tab) {
		return Tab != BESTCLIENT_TAB_INFO && IsBestClientTabFlagSet(g_Config.m_BcBestClientSettingsTabs, Tab);
	};

	const char *apTabNames[NUM_BESTCLIENT_TABS] = {
		BcLocalize("Visuals"),
		BcLocalize("Gameplay"),
		BcLocalize("Others"),
		BcLocalize("Configs"),
		BcLocalize("Info"),
	};
	const int aTabOrder[NUM_BESTCLIENT_TABS] = {
		BESTCLIENT_TAB_VISUALS,
		BESTCLIENT_TAB_GAMEPLAY,
		BESTCLIENT_TAB_OTHERS,
		BESTCLIENT_TAB_CONFIGS,
		BESTCLIENT_TAB_INFO,
	};

	CButtonContainer *apVisibleButtons[NUM_BESTCLIENT_TABS];
	const char *apVisibleNames[NUM_BESTCLIENT_TABS];
	int aVisibleValues[NUM_BESTCLIENT_TABS];
	int VisibleCount = 0;
	int FirstVisibleTab = -1;
	for(const int Tab : aTabOrder)
	{
		if(IsTabHidden(Tab))
			continue;
		if(FirstVisibleTab == -1)
			FirstVisibleTab = Tab;
		apVisibleButtons[VisibleCount] = &s_aPageTabs[Tab];
		apVisibleNames[VisibleCount] = apTabNames[Tab];
		aVisibleValues[VisibleCount] = Tab;
		++VisibleCount;
	}

	if(FirstVisibleTab == -1)
	{
		s_CurBestClientTab = BESTCLIENT_TAB_INFO;
		FirstVisibleTab = BESTCLIENT_TAB_INFO;
		VisibleCount = 1;
		apVisibleButtons[0] = &s_aPageTabs[BESTCLIENT_TAB_INFO];
		apVisibleNames[0] = apTabNames[BESTCLIENT_TAB_INFO];
		aVisibleValues[0] = BESTCLIENT_TAB_INFO;
	}

	if(s_CurBestClientTab < BESTCLIENT_TAB_VISUALS || s_CurBestClientTab >= NUM_BESTCLIENT_TABS || IsTabHidden(s_CurBestClientTab))
		s_CurBestClientTab = FirstVisibleTab;

	int SelectedVisibleIndex = 0;
	// bestclient
	if(!BestClientUiTheme::IsNewTabOption())
	{
		CUIRect TabBar, TabButton;
		MainView.HSplitTop(24.0f, &TabBar, &MainView);
		const float TabWidth = TabBar.w / (float)VisibleCount;
		for(int i = 0; i < VisibleCount; ++i)
		{
			TabBar.VSplitLeft(TabWidth, &TabButton, &TabBar);
			const int Corners = i == 0 ? IGraphics::CORNER_L : (i == VisibleCount - 1 ? IGraphics::CORNER_R : IGraphics::CORNER_NONE);
			if(DoButton_MenuTab(apVisibleButtons[i], apVisibleNames[i], s_CurBestClientTab == aVisibleValues[i], &TabButton, Corners, nullptr, nullptr, nullptr, nullptr, 4.0f))
			{
				s_CurBestClientTab = aVisibleValues[i];
				s_ShowBestClientFun = false;
			}
			if(aVisibleValues[i] == s_CurBestClientTab)
				SelectedVisibleIndex = i;
		}
		MainView.HSplitTop(10.0f, nullptr, &MainView);
	}
	else
	{
		for(int i = 0; i < VisibleCount; ++i)
		{
			if(aVisibleValues[i] == s_CurBestClientTab)
				SelectedVisibleIndex = i;
		}
	}
	// bestclient

	if(s_ShowBestClientFun)
	{
		RenderSettingsBestClientFun(MainView);
		return;
	}

	auto RenderTabContent = [&](int Tab, CUIRect Content) {
		if(Tab == BESTCLIENT_TAB_VISUALS)
			RenderSettingsBestClientVisuals(Content);
		else if(Tab == BESTCLIENT_TAB_GAMEPLAY)
			RenderSettingsBestClientGameplay(Content);
		else if(Tab == BESTCLIENT_TAB_OTHERS)
			RenderSettingsBestClientOthers(Content);
		else if(Tab == BESTCLIENT_TAB_CONFIGS)
			RenderSettingsBestClientConfigPresets(Content);
		else if(Tab == BESTCLIENT_TAB_INFO)
			RenderSettingsBestClientInfo(Content);
	};

	// bestclient
	if(BestClientUiTheme::IsNewTabOption())
	{
		RenderTabContent(s_CurBestClientTab, MainView);
		return;
	}
	// bestclient

	const BCUiAnimations::STabSwitch TabSwitch = BCUiAnimations::AnimateTabSwitch(SelectedVisibleIndex, VisibleCount, Client()->RenderFrameTime(), 0);
	const int FromTab = aVisibleValues[TabSwitch.m_FromIndex];
	const int ToTab = aVisibleValues[TabSwitch.m_ToIndex];
	if(TabSwitch.m_Progress >= 1.0f || FromTab == ToTab)
	{
		RenderTabContent(ToTab, MainView);
		return;
	}

	float FromOffset = 0.0f;
	float ToOffset = 0.0f;
	BCUiAnimations::TabSwitchContentOffsets(TabSwitch.m_Progress, TabSwitch.m_FromIndex, TabSwitch.m_ToIndex, MainView.w, FromOffset, ToOffset);

	CUIRect FromView = MainView;
	CUIRect ToView = MainView;
	FromView.x += FromOffset;
	ToView.x += ToOffset;

	Ui()->ClipEnable(&MainView);
	RenderTabContent(FromTab, FromView);
	RenderTabContent(ToTab, ToView);
	Ui()->ClipDisable();
}

namespace
{
	constexpr float ANIMATED_SKIN_SETTINGS_HEIGHT = 24.0f + 5.0f + 110.0f + 22.0f + 5.0f * 20.0f;

	struct SQolSettingsPopup
	{
		using FRender = void (*)(CMenus *pMenus, CUIRect View);

		SPopupMenuId m_Id;
		CButtonContainer m_Gear;
		CMenus *m_pMenus = nullptr;
		CUi *m_pUi = nullptr;
		FRender m_pfnRender = nullptr;
		vec2 m_Anchor;
		bool m_AnchorVisible = false;

		static CUi::EPopupMenuFunctionResult Render(void *pContext, CUIRect View, bool Active)
		{
			auto *pPopup = static_cast<SQolSettingsPopup *>(pContext);
			if(!std::exchange(pPopup->m_AnchorVisible, false) || (Active && pPopup->m_pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE)))
				return CUi::POPUP_CLOSE_CURRENT_AND_DESCENDANTS;

			pPopup->m_pfnRender(pPopup->m_pMenus, View);
			return CUi::POPUP_KEEP_OPEN;
		}

		void DoGear(CMenus *pMenus, CUi *pUi, CUIRect &Row, bool Enabled, const void *pSettingId, float ControlHeight, FRender pfnRender)
		{
			if(!Enabled)
				return;

			CUIRect Gear;
			Row.VSplitRight(Row.h + 8.0f, &Row, &Gear);
			Row.VSplitRight(5.0f, &Row, nullptr);
			const bool Open = pUi->IsPopupOpen(&m_Id);
			if(pUi->DoButton_FontIcon(&m_Gear, FontIcon::GEAR, Open, &Gear, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)) && !Open)
			{
				constexpr float PopupMargin = 5.0f;
				const float PopupHeight = 2.0f * PopupMargin + ControlHeight;
				const CUIRect *pScreen = pUi->Screen();
				const float PopupWidth = std::min({320.0f, Gear.x + Gear.w - Row.x, pScreen->w - 2.0f * PopupMargin});
				const float PopupX = std::clamp(Gear.x + Gear.w - PopupWidth, PopupMargin, std::max(PopupMargin, pScreen->w - PopupWidth - PopupMargin));
				const float PopupBelow = Gear.y + Gear.h + 2.0f;
				const float PopupY = PopupBelow + PopupHeight <= pScreen->h - PopupMargin ? PopupBelow : std::max(PopupMargin, Gear.y - PopupHeight - 2.0f);
				m_Anchor = Gear.TopLeft();
				m_AnchorVisible = true;
				m_pMenus = pMenus;
				m_pUi = pUi;
				m_pfnRender = pfnRender;
				pUi->DoPopupMenu(&m_Id, PopupX, PopupY, PopupWidth, PopupHeight, this, Render);
			}
			else if(Open && distance(m_Anchor, Gear.TopLeft()) < 0.5f && (!pUi->IsClipped() || pUi->ClipArea()->Inside(Gear.Center())))
			{
				m_AnchorVisible = true;
			}
			BestClientSettingsSearch::DrawItemHighlight(pSettingId, &Gear);
		}
	};
}

void CMenus::RenderAnimatedSkinSettings(CUIRect View)
{
	auto &Media = GameClient()->m_BestClient.AnimatedSkin();
	CUIRect Row, Preview, Refresh, Folder;
	View.HSplitTop(24.0f, &Row, &View);
	Row.VSplitRight(24.0f, &Row, &Folder);
	Row.VSplitRight(4.0f, &Row, nullptr);
	Row.VSplitRight(24.0f, &Row, &Refresh);
	Row.VSplitRight(4.0f, &Row, nullptr);
	static CButtonContainer s_Folder, s_Refresh;
	static bool s_FolderError = false;
	if(Ui()->DoButton_FontIcon(&s_Folder, FontIcon::FOLDER, 0, &Folder, BUTTONFLAG_LEFT))
		s_FolderError = !Media.OpenFolder(*Client());
	Ui()->DoToolTip(&s_Folder, &Folder, BcLocalize("Open media folder"));
	if(Ui()->DoButton_FontIcon(&s_Refresh, FontIcon::ARROW_ROTATE_RIGHT, 0, &Refresh, BUTTONFLAG_LEFT))
	{
		s_FolderError = false;
		Media.RefreshFiles();
	}
	Ui()->DoToolTip(&s_Refresh, &Refresh, BcLocalize("Refresh media list"));

	const auto &vFiles = Media.Files();
	std::vector<const char *> vpFiles;
	vpFiles.reserve(vFiles.size() + 1);
	vpFiles.push_back(BcLocalize("Select a media file"));
	int Selected = g_Config.m_BcAnimatedSkinFile[0] ? -1 : 0;
	for(const auto &Filename : vFiles)
	{
#if !defined(CONF_VIDEORECORDER)
		if(!CAnimatedSkin::Available(Filename))
			continue;
#endif
		if(Filename == g_Config.m_BcAnimatedSkinFile)
			Selected = static_cast<int>(vpFiles.size());
		vpFiles.push_back(Filename.c_str());
	}
	static CUi::SDropDownState s_MediaList;
	static CScrollRegion s_MediaScroll;
	s_MediaList.m_SelectionPopupContext.m_pScrollRegion = &s_MediaScroll;
	BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcAnimatedSkinFile, &Row);
	const int Choice = Ui()->DoDropDown(&Row, Selected, vpFiles.data(), vpFiles.size(), s_MediaList);
	if(Choice != Selected && Choice >= 0 && Choice < static_cast<int>(vpFiles.size()))
		str_copy(g_Config.m_BcAnimatedSkinFile, Choice == 0 ? "" : vpFiles[Choice]);
	View.HSplitTop(5.0f, nullptr, &View);
	View.HSplitTop(110.0f, &Preview, &View);
	Preview.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.30f), IGraphics::CORNER_ALL, 5.0f);

	CTeeRenderInfo Tee;
	const int MainId = GameClient()->m_aLocalIds[0];
	if(Client()->State() == IClient::STATE_ONLINE && in_range(MainId, MAX_CLIENTS - 1) && GameClient()->m_aClients[MainId].m_Active)
		Tee = GameClient()->m_BestClient.TeeRenderInfoForClient(MainId);
	else
	{
		Tee.Apply(GameClient()->m_Skins.Find(g_Config.m_ClPlayerSkin));
		Tee.ApplyColors(g_Config.m_ClPlayerUseCustomColor, g_Config.m_ClPlayerColorBody, g_Config.m_ClPlayerColorFeet);
		GameClient()->m_BestClient.ApplyClientSideSkinForSlot(Tee, 0);
	}
	Tee.m_Size = 86.0f;
	static char s_DragId;
	static vec2 s_DragStart;
	static CAnimatedSkin::SPlacement s_StartPlacement;
	const auto *pIdle = CAnimState::GetIdle();
	auto Placement = Media.Placement();
	if(Choice != Selected && Ui()->CheckActiveItem(&s_DragId))
		Ui()->SetActiveItem(nullptr);
	const bool HasMedia = CAnimatedSkin::Available(g_Config.m_BcAnimatedSkinFile);
	if(HasMedia && !Ui()->IsPopupOpen(&s_MediaList.m_SelectionPopupContext))
	{
		const bool WasDragging = Ui()->ActiveItem() == &s_DragId;
		const bool Released = Ui()->DoButtonLogic(&s_DragId, 0, &Preview, BUTTONFLAG_LEFT) != 0;
		const bool Dragging = Ui()->ActiveItem() == &s_DragId;
		if(Dragging && !WasDragging)
		{
			s_DragStart = Ui()->MousePos();
			s_StartPlacement = Placement;
		}
		if(Dragging || (WasDragging && Released))
		{
			const bool Sixup = Tee.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY).IsValid();
			const float BodySide = Tee.m_Size * (g_Config.m_TcTinyTees ? 0.7f * g_Config.m_TcTinyTeeSize / 100.0f : 1.0f) * (!Sixup && g_Config.m_ClFatSkins ? 1.3f : 1.0f);
			const auto Delta = (Ui()->MousePos() - s_DragStart) * (100.0f / BodySide);
			Placement.m_X = std::clamp(s_StartPlacement.m_X + round_to_int(Delta.x), -100, 100);
			Placement.m_Y = std::clamp(s_StartPlacement.m_Y + round_to_int(Delta.y), -100, 100);
		}
	}

	View.HSplitTop(22.0f, &Row, &View);
#if !defined(CONF_VIDEORECORDER)
	Ui()->DoLabel(&Row, s_FolderError ? BcLocalize("Cannot open media folder.") : HasMedia ? BcLocalize(Media.Status()) :
												 BcLocalize("Only PNG files are supported on this build."),
		10.0f, TEXTALIGN_MC);
#else
	Ui()->DoLabel(&Row, BcLocalize(s_FolderError ? "Cannot open media folder." : Media.Status()), 10.0f, TEXTALIGN_MC);
#endif
	View.HSplitTop(20.0f, &Row, &View);
	BestClientSettingsSearch::DrawItemHighlight(&BestClientSettingsSearch::ANIMATED_SKIN_X, &Row);
	Ui()->DoScrollbarOption(&BestClientSettingsSearch::ANIMATED_SKIN_X, &Placement.m_X, &Row, BcLocalize("Horizontal offset"), -100, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
	View.HSplitTop(20.0f, &Row, &View);
	BestClientSettingsSearch::DrawItemHighlight(&BestClientSettingsSearch::ANIMATED_SKIN_Y, &Row);
	Ui()->DoScrollbarOption(&BestClientSettingsSearch::ANIMATED_SKIN_Y, &Placement.m_Y, &Row, BcLocalize("Vertical offset"), -100, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
	View.HSplitTop(20.0f, &Row, &View);
	BestClientSettingsSearch::DrawItemHighlight(&BestClientSettingsSearch::ANIMATED_SKIN_SCALE, &Row);
	Ui()->DoScrollbarOption(&BestClientSettingsSearch::ANIMATED_SKIN_SCALE, &Placement.m_Scale, &Row, BcLocalize("Media scale"), 10, 300, &CUi::ms_LinearScrollbarScale, 0, "%");
	View.HSplitTop(20.0f, &Row, &View);
	BestClientSettingsSearch::DrawItemHighlight(&BestClientSettingsSearch::ANIMATED_SKIN_OUTLINE, &Row);
	Ui()->DoScrollbarOption(&BestClientSettingsSearch::ANIMATED_SKIN_OUTLINE, &Placement.m_OutlineWidth, &Row, BcLocalize("Outline width"), 0, CAnimatedSkin::MAX_OUTLINE_WIDTH, &CUi::ms_LinearScrollbarScale, 0, "%");
	View.HSplitTop(20.0f, &Row, &View);
	DoButton_CheckBoxAutoVMarginAndSet(&BestClientSettingsSearch::ANIMATED_SKIN_EYES, BcLocalize("Show eyes"), &Placement.m_Eyes, &Row, 20.0f);
	Media.SetPlacement(Placement);
	if(Ui()->IsClipped())
	{
		const CUIRect *pClip = Ui()->ClipArea();
		if(Preview.y + Preview.h <= pClip->y || Preview.y >= pClip->y + pClip->h)
			return;
	}
	Media.Attach(Tee, true);
	vec2 Offset;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(pIdle, &Tee, Offset);
	RenderTools()->RenderTee(pIdle, &Tee, EMOTE_NORMAL, vec2(1.0f, 0.0f), Preview.Center() + Offset, 1.0f, true);
}

void CMenus::RenderSettingsBestClientVisuals(CUIRect MainView)
{
	const float LineSize = 20.0f;
	const float MarginSmall = 5.0f;
	const float HeadlineFontSize = 20.0f;
	const float MarginBetweenViews = 30.0f;
	const float BlockPadding = MarginBetweenViews * 0.6666f;
	[[maybe_unused]] const auto DoHighFpsIntakeTooltip = [&](const void *pId, const CUIRect &Row) {
		Ui()->DoToolTip(pId, &Row, BcLocalize("high fps intake"));
		Ui()->SetTooltipFadeTime(pId, 0.0f);
		Ui()->SetTooltipTextColor(pId, ColorRGBA(1.0f, 0.55f, 0.16f, 1.0f));
	};

	{
		CUIRect HudButtonRow;
		MainView.HSplitTop(24.0f, &HudButtonRow, &MainView);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		static CButtonContainer s_HudEditorButton;
		const bool CanOpen = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
		if(DoButton_MenuTab(&s_HudEditorButton, BcLocalize("HUD editor"), 0, &HudButtonRow, IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f) && CanOpen)
		{
			SetActive(false);
			GameClient()->m_HudEditor.Activate();
		}
		Ui()->DoToolTip(&s_HudEditorButton, &HudButtonRow, CanOpen ? BcLocalize("Open in HUD editor") : BcLocalize("Join a game first"));
		Ui()->SetTooltipFadeTime(&s_HudEditorButton, 0.0f);
	}

	static CScrollRegion s_VisualsScrollRegion;
	CScrollRegionParams VisualsScrollParams;
	VisualsScrollParams.m_ScrollUnit = 60.0f;
	VisualsScrollParams.m_ScrollbarMargin = 5.0f;
	s_VisualsScrollRegion.Begin(&MainView, &VisualsScrollParams);
	MainView.VSplitRight(5.0f, &MainView, nullptr);
	MainView.VSplitLeft(5.0f, nullptr, &MainView);
	const float VisualsScrollContentX = MainView.x;
	const float VisualsScrollContentW = MainView.w;

	CUIRect Content, Label, Button, LeftView, RightView, Column;

	MainView.VSplitMid(&LeftView, &RightView, MarginBetweenViews);
	LeftView.VSplitLeft(MarginSmall, nullptr, &LeftView);
	RightView.VSplitRight(MarginSmall, &RightView, nullptr);

	Column = LeftView;
	Column.HSplitTop(10.0f, nullptr, &Column);

	const float VisualsQoLBlockHeight = LineSize + MarginSmall + (BestClientPlatform::MOBILE ? 18.0f : 19.0f) * LineSize;
	CUIRect VisualsQoLBlock;
	Column.HSplitTop(VisualsQoLBlockHeight, &VisualsQoLBlock, &Column);

	CUIRect VisualsQoLBlockBg = VisualsQoLBlock;
	VisualsQoLBlockBg.w += BlockPadding;
	VisualsQoLBlockBg.h += BlockPadding;
	VisualsQoLBlockBg.x -= BlockPadding * 0.5f;
	VisualsQoLBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&VisualsQoLBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcServerMapPreview, &VisualsQoLBlockBg);

	VisualsQoLBlock.HSplitTop(LineSize, &Label, &VisualsQoLBlock);
	Ui()->DoLabel(&Label, BcLocalize("Visuals QoL"), HeadlineFontSize, TEXTALIGN_ML);
	VisualsQoLBlock.HSplitTop(MarginSmall, nullptr, &VisualsQoLBlock);

	{
		CUIRect Row, Name;
		VisualsQoLBlock.HSplitTop(LineSize, &Row, &VisualsQoLBlock);
		Row.VSplitLeft(Row.h + 5.0f, nullptr, &Name);
		const char *pName = BcLocalize("Shared Gunpacks");
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSharedGunpacks, pName, &g_Config.m_BcSharedGunpacks, &Row, LineSize);
		Name.w = std::min(Name.w, TextRender()->TextWidth((LineSize - 4.0f) * CUi::ms_FontmodHeight, pName));
		if(Ui()->MouseHovered(&Name))
		{
			Ui()->SetHotItem(&g_Config.m_BcSharedGunpacks);
			Ui()->DoToolTip(&g_Config.m_BcSharedGunpacks, &Name, BcLocalize("Shows weapons and hooks from other players' gunpacks, plus their aim cursors when spectating. Sends your nickname, game server address and selected gunpack to the sharing service."), 360.0f);
		}
	}
	{
		CUIRect Row;
		VisualsQoLBlock.HSplitTop(LineSize, &Row, &VisualsQoLBlock);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Row, MarginSmall);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSkinFolders, BcLocalize("Skin folders"), &g_Config.m_BcSkinFolders, &Row, LineSize);
	}
#if !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_IOS)
	{
		CUIRect Row;
		VisualsQoLBlock.HSplitTop(LineSize, &Row, &VisualsQoLBlock);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Row, MarginSmall);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcAutoScroll, BcLocalize("Auto Scroll"), &g_Config.m_BcAutoScroll, &Row, LineSize);
		Ui()->DoToolTip(&g_Config.m_BcAutoScroll, &Row, BcLocalize("Middle-click and move the mouse to scroll. Click again or press Esc to stop."));
	}
#endif
	{
		CUIRect Row;
		VisualsQoLBlock.HSplitTop(LineSize, &Row, &VisualsQoLBlock);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Row, MarginSmall);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDisableColoredFreezeForSelf, BcLocalize("Disable colored freeze for self"), &g_Config.m_BcDisableColoredFreezeForSelf, &Row, LineSize);
	}
	{
		CUIRect Row;
		VisualsQoLBlock.HSplitTop(LineSize, &Row, &VisualsQoLBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSkipMotd, BcLocalize("Skip MotD"), &g_Config.m_BcSkipMotd, &Row, LineSize);
		Ui()->DoToolTip(&g_Config.m_BcSkipMotd, &Row, BcLocalize("Hides the server welcome popup when joining. You can still read it in the Info tab."));
	}
	{
		CUIRect MapPreviewRow;
		VisualsQoLBlock.HSplitTop(LineSize, &MapPreviewRow, &VisualsQoLBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcServerMapPreview, BcLocalize("Map preview in server list"), &g_Config.m_BcServerMapPreview, &MapPreviewRow, LineSize);
	}
	{
		CUIRect TeeCoordsRow;
		VisualsQoLBlock.HSplitTop(LineSize, &TeeCoordsRow, &VisualsQoLBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowTeeCoords, BcLocalize("Show coordinates above tees"), &g_Config.m_BcShowTeeCoords, &TeeCoordsRow, LineSize);
	}
	{
		CUIRect Row;
		VisualsQoLBlock.HSplitTop(LineSize, &Row, &VisualsQoLBlock);
		const char *pLabel = BcLocalize("Show real hitbox");
		static SQolSettingsPopup s_RealHitboxPopup;
		s_RealHitboxPopup.DoGear(this, Ui(), Row, g_Config.m_BcShowRealHitbox, &g_Config.m_BcShowRealHitboxColor, 25.0f, [](CMenus *pMenus, CUIRect View) {
			static CButtonContainer s_RealHitboxDotColorButton;
			pMenus->DoLine_ColorPicker(&s_RealHitboxDotColorButton, View.h, 13.0f, 0.0f, &View, BcLocalize("Real hitbox dot color"), &g_Config.m_BcShowRealHitboxColor, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcShowRealHitboxColor, true)), false, nullptr, true);
		});
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowRealHitbox, pLabel, &g_Config.m_BcShowRealHitbox, &Row, LineSize);
	}
	{
		CUIRect Row;
		VisualsQoLBlock.HSplitTop(LineSize, &Row, &VisualsQoLBlock);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Row, MarginSmall);
		static SQolSettingsPopup s_ShatterPopup;
		s_ShatterPopup.DoGear(this, Ui(), Row, g_Config.m_BcDeathShatter, &g_Config.m_BcDeathShatterDuration, LineSize, [](CMenus *pMenus, CUIRect View) {
			int &Duration = g_Config.m_BcDeathShatterDuration;
			char aValue[16];
			str_format(aValue, sizeof(aValue), BcLocalize("%.1fs"), Duration / 10.0f);
			CUIRect DurationLabel, Slider;
			View.VSplitMid(&DurationLabel, &Slider, 8.0f);
			pMenus->Ui()->DoLabel(&DurationLabel, BcLocalize("Shatter duration"), 13.0f, TEXTALIGN_ML);
			const bool NewScrollbar = BestClientUiTheme::IsNewScrollbar();
			if(!NewScrollbar)
			{
				CUIRect Value;
				Slider.VSplitRight(35.0f, &Slider, &Value);
				pMenus->Ui()->DoLabel(&Value, aValue, 13.0f, TEXTALIGN_MR);
			}
			const auto &Scale = CUi::ms_LinearScrollbarScale;
			Duration = Scale.ToAbsolute(pMenus->Ui()->DoScrollbarH(&Duration, &Slider, Scale.ToRelative(Duration, 1, 20), nullptr, NewScrollbar ? aValue : nullptr), 1, 20);
		});
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDeathShatter, BcLocalize("Shatter tees on death"), &g_Config.m_BcDeathShatter, &Row, LineSize);
	}
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowhudDummyCoordIndicator, BcLocalize("Show player below indicator"), &g_Config.m_BcShowhudDummyCoordIndicator, &VisualsQoLBlock, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowCorrectCheckpoint, BcLocalize("Show current checkpoint in hud"), &g_Config.m_BcShowCorrectCheckpoint, &VisualsQoLBlock, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowPointsInTab, BcLocalize("Show points in tab"), &g_Config.m_BcShowPointsInTab, &VisualsQoLBlock, LineSize);
	{
		CUIRect FriendMarkRow;
		VisualsQoLBlock.HSplitTop(LineSize, &FriendMarkRow, &VisualsQoLBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcScoreboardFriendMark, BcLocalize("Show friend icon in scoreboard"), &g_Config.m_BcScoreboardFriendMark, &FriendMarkRow, LineSize);
	}
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowSpectatorNames, BcLocalize("Show spectator nicknames"), &g_Config.m_BcShowSpectatorNames, &VisualsQoLBlock, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowVotePercentage, BcLocalize("Show vote percentage"), &g_Config.m_BcShowVotePercentage, &VisualsQoLBlock, LineSize);
	{
		CUIRect MaxFpsRow;
		VisualsQoLBlock.HSplitTop(LineSize, &MaxFpsRow, &VisualsQoLBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDisplayMaxFps, BcLocalize("Display max FPS"), &g_Config.m_BcDisplayMaxFps, &MaxFpsRow, LineSize);
	}
	VisualsQoLBlock.HSplitTop(LineSize, &Button, &VisualsQoLBlock);
	Ui()->DoScrollbarOption(&g_Config.m_BcWheelScale, &g_Config.m_BcWheelScale, &Button, BcLocalize("Bind/Emote wheel scale"), 50, 100, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_DELAYUPDATE, "%");
	VisualsQoLBlock.HSplitTop(LineSize, &Button, &VisualsQoLBlock);
	Ui()->DoScrollbarOption(&g_Config.m_BcScoreboardScale, &g_Config.m_BcScoreboardScale, &Button, BcLocalize("Scoreboard scale"), 50, 100, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_DELAYUPDATE, "%");
	VisualsQoLBlock.HSplitTop(LineSize, &Button, &VisualsQoLBlock);
	Ui()->DoScrollbarOption(&g_Config.m_UiScale, &g_Config.m_UiScale, &Button, BcLocalize("UI scale"), 50, 110, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_DELAYUPDATE, "%");

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const float WatermarkExpandedHeight = BC_MODULE_REVEAL(g_Config.m_BcWatermark != 0, MarginSmall + 4.0f * LineSize, Client()->RenderFrameTime());
	CUIRect WatermarkBlock;
	Column.HSplitTop(LineSize + MarginSmall + LineSize + WatermarkExpandedHeight, &WatermarkBlock, &Column);
	CUIRect WatermarkBlockBg{WatermarkBlock.x - BlockPadding * 0.5f, WatermarkBlock.y - BlockPadding * 0.5f, WatermarkBlock.w + BlockPadding, WatermarkBlock.h + BlockPadding};
	BestClientUiTheme::DrawUiBlock(&WatermarkBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcWatermark, &WatermarkBlockBg);

	WatermarkBlock.HSplitTop(LineSize, &Label, &WatermarkBlock);
	Ui()->DoLabel(&Label, BcLocalize("Watermark"), HeadlineFontSize, TEXTALIGN_ML);
	WatermarkBlock.HSplitTop(MarginSmall, nullptr, &WatermarkBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcWatermark, BcLocalize("Enable"), &g_Config.m_BcWatermark, &WatermarkBlock, LineSize);
	if(WatermarkExpandedHeight > 0.5f)
	{
		Ui()->ClipEnable(&WatermarkBlock);
		WatermarkBlock.HSplitTop(MarginSmall, nullptr, &WatermarkBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcWatermarkShowName, BcLocalize("Show nickname"), &g_Config.m_BcWatermarkShowName, &WatermarkBlock, LineSize);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcWatermarkShowPing, BcLocalize("Show ping"), &g_Config.m_BcWatermarkShowPing, &WatermarkBlock, LineSize);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcWatermarkShowFps, BcLocalize("Show FPS"), &g_Config.m_BcWatermarkShowFps, &WatermarkBlock, LineSize);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcWatermarkShowTime, BcLocalize("Show local time"), &g_Config.m_BcWatermarkShowTime, &WatermarkBlock, LineSize);
		Ui()->ClipDisable();
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const bool JellyExpanded = g_Config.m_BcJellyTee != 0;
	const float JellyHeaderHeight = LineSize + MarginSmall + LineSize;
	const float JellyExpandedTargetHeight = MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize;
	const float JellyExpandedHeight = BC_MODULE_REVEAL(JellyExpanded, JellyExpandedTargetHeight, Client()->RenderFrameTime());
	const float JellyBlockHeight = JellyHeaderHeight + JellyExpandedHeight;

	CUIRect JellyBlock;
	Column.HSplitTop(JellyBlockHeight, &JellyBlock, &Column);

	CUIRect JellyBlockBg = JellyBlock;
	JellyBlockBg.w += BlockPadding;
	JellyBlockBg.h += BlockPadding;
	JellyBlockBg.x -= BlockPadding * 0.5f;
	JellyBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&JellyBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcJellyTee, &JellyBlockBg);

	MainView = JellyBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect JellyTitleLabel, JellyResetButton;
	Label.VSplitRight(LineSize + 8.0f, &JellyTitleLabel, &JellyResetButton);
	static CButtonContainer s_JellyTeeResetButton;
	const bool JellyTeeResetClicked = Ui()->DoButton_FontIcon(&s_JellyTeeResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &JellyResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_JellyTeeResetButton, &JellyResetButton, BcLocalize("Reset to defaults"));
	if(JellyTeeResetClicked)
	{
		g_Config.m_BcJellyTeeOthers = DefaultConfig::BcJellyTeeOthers;
		g_Config.m_BcJellyTeeStrength = DefaultConfig::BcJellyTeeStrength;
		g_Config.m_BcJellyTeeDuration = DefaultConfig::BcJellyTeeDuration;
	}
	Ui()->DoLabel(&JellyTitleLabel, BcLocalize("Jelly Tee"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcJellyTee, BcLocalize("Enable"), &g_Config.m_BcJellyTee, &Content, LineSize);

	if(JellyExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = JellyExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcJellyTeeOthers, BcLocalize("Jelly Others"), &g_Config.m_BcJellyTeeOthers, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcJellyTeeStrength, &g_Config.m_BcJellyTeeStrength, &Button, BcLocalize("Jelly strength"), 1, 500);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcJellyTeeDuration, &g_Config.m_BcJellyTeeDuration, &Button, BcLocalize("Jelly duration"), 1, 80);

		Ui()->ClipDisable();
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	RenderSettingsBestClientWeaponGlow(Column);

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const bool CornerIndicatorEnabled = g_Config.m_BcCornerIndicator != 0;
	const bool CornerIndicatorBlocked = GameClient()->m_AspectRatio.IsBlockedByFng();
	const bool CornerIndicatorShowSizes = CornerIndicatorEnabled && g_Config.m_BcCornerIndicatorProximity == 0;
	const bool CornerIndicatorShowCustomColors = CornerIndicatorEnabled && g_Config.m_BcCornerIndicatorCustomColors != 0;
	const float CornerIndicatorColorPickerLineSize = 25.0f;
	const float CornerIndicatorColorPickerSpacing = 5.0f;
	const float CornerIndicatorExpandedTargetHeight =
		7.0f * (MarginSmall + LineSize) +
		(CornerIndicatorShowSizes ? 3.0f * (MarginSmall + LineSize) : 0.0f) +
		(CornerIndicatorShowCustomColors ? 3.0f * (CornerIndicatorColorPickerSpacing + CornerIndicatorColorPickerLineSize) : 0.0f);
	const float CornerIndicatorExpandedHeight = BC_MODULE_REVEAL(CornerIndicatorEnabled, CornerIndicatorExpandedTargetHeight, Client()->RenderFrameTime());
	const float CornerIndicatorBlockedHintHeight = CornerIndicatorBlocked ? (MarginSmall + LineSize) : 0.0f;
	const float CornerIndicatorBlockHeight = LineSize + MarginSmall + LineSize + CornerIndicatorExpandedHeight + CornerIndicatorBlockedHintHeight;
	CUIRect CornerIndicatorBlock;
	Column.HSplitTop(CornerIndicatorBlockHeight, &CornerIndicatorBlock, &Column);

	CUIRect CornerIndicatorBlockBg = CornerIndicatorBlock;
	CornerIndicatorBlockBg.w += BlockPadding;
	CornerIndicatorBlockBg.h += BlockPadding;
	CornerIndicatorBlockBg.x -= BlockPadding * 0.5f;
	CornerIndicatorBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&CornerIndicatorBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcCornerIndicator, &CornerIndicatorBlockBg);

	CUIRect CornerIndicatorView = CornerIndicatorBlock;
	CornerIndicatorView.HSplitTop(LineSize, &Label, &CornerIndicatorView);
	CUIRect CornerIndicatorTitleLabel, CornerIndicatorResetButton;
	Label.VSplitRight(LineSize + 8.0f, &CornerIndicatorTitleLabel, &CornerIndicatorResetButton);
	static CButtonContainer s_CornerIndicatorResetButton;
	const bool CornerIndicatorResetClicked = Ui()->DoButton_FontIcon(&s_CornerIndicatorResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &CornerIndicatorResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_CornerIndicatorResetButton, &CornerIndicatorResetButton, BcLocalize("Reset to defaults"));
	if(CornerIndicatorResetClicked)
	{
		g_Config.m_BcCornerIndicatorOnlyInTeam = DefaultConfig::BcCornerIndicatorOnlyInTeam;
		g_Config.m_BcCornerIndicatorShowAlive = DefaultConfig::BcCornerIndicatorShowAlive;
		g_Config.m_BcCornerIndicatorShowFrozen = DefaultConfig::BcCornerIndicatorShowFrozen;
		g_Config.m_BcCornerIndicatorIndicateLastTeammate = DefaultConfig::BcCornerIndicatorIndicateLastTeammate;
		g_Config.m_BcCornerIndicatorProximity = DefaultConfig::BcCornerIndicatorProximity;
		g_Config.m_BcCornerIndicatorProximityRange = DefaultConfig::BcCornerIndicatorProximityRange;
		g_Config.m_BcCornerIndicatorProximityMinSize = DefaultConfig::BcCornerIndicatorProximityMinSize;
		g_Config.m_BcCornerIndicatorNinjaFrozen = DefaultConfig::BcCornerIndicatorNinjaFrozen;
		g_Config.m_BcCornerIndicatorSizeAlive = DefaultConfig::BcCornerIndicatorSizeAlive;
		g_Config.m_BcCornerIndicatorSizeFrozen = DefaultConfig::BcCornerIndicatorSizeFrozen;
		g_Config.m_BcCornerIndicatorLastTeammateSize = DefaultConfig::BcCornerIndicatorLastTeammateSize;
		g_Config.m_BcCornerIndicatorCustomColors = DefaultConfig::BcCornerIndicatorCustomColors;
		g_Config.m_BcCornerIndicatorColorAlive = DefaultConfig::BcCornerIndicatorColorAlive;
		g_Config.m_BcCornerIndicatorColorFrozen = DefaultConfig::BcCornerIndicatorColorFrozen;
		g_Config.m_BcCornerIndicatorLastTeammateColor = DefaultConfig::BcCornerIndicatorLastTeammateColor;
	}
	Ui()->DoLabel(&CornerIndicatorTitleLabel, BcLocalize("Corner indicator"), HeadlineFontSize, TEXTALIGN_ML);
	CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);

	CornerIndicatorView.HSplitTop(LineSize, &Content, &CornerIndicatorView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCornerIndicator, BcLocalize("Enable"), &g_Config.m_BcCornerIndicator, &Content, LineSize);

	if(CornerIndicatorExpandedHeight > 0.5f)
	{
		CUIRect Visible = CornerIndicatorView;
		Visible.h = CornerIndicatorExpandedHeight;
		Ui()->ClipEnable(&Visible);

		CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
		CornerIndicatorView.HSplitTop(LineSize, &Content, &CornerIndicatorView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCornerIndicatorOnlyInTeam, BcLocalize("Only in team"), &g_Config.m_BcCornerIndicatorOnlyInTeam, &Content, LineSize);

		CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
		CornerIndicatorView.HSplitTop(LineSize, &Content, &CornerIndicatorView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCornerIndicatorShowAlive, BcLocalize("Show alive teammates"), &g_Config.m_BcCornerIndicatorShowAlive, &Content, LineSize);

		CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
		CornerIndicatorView.HSplitTop(LineSize, &Content, &CornerIndicatorView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCornerIndicatorShowFrozen, BcLocalize("Show frozen teammates"), &g_Config.m_BcCornerIndicatorShowFrozen, &Content, LineSize);

		CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
		CornerIndicatorView.HSplitTop(LineSize, &Content, &CornerIndicatorView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCornerIndicatorIndicateLastTeammate, BcLocalize("Indicate last teammate"), &g_Config.m_BcCornerIndicatorIndicateLastTeammate, &Content, LineSize);

		CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
		CornerIndicatorView.HSplitTop(LineSize, &Content, &CornerIndicatorView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCornerIndicatorProximity, BcLocalize("Scale by distance"), &g_Config.m_BcCornerIndicatorProximity, &Content, LineSize);

		CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
		CornerIndicatorView.HSplitTop(LineSize, &Content, &CornerIndicatorView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCornerIndicatorNinjaFrozen, BcLocalize("Ninja skin when frozen"), &g_Config.m_BcCornerIndicatorNinjaFrozen, &Content, LineSize);

		if(CornerIndicatorShowSizes)
		{
			CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
			CornerIndicatorView.HSplitTop(LineSize, &Button, &CornerIndicatorView);
			Ui()->DoScrollbarOption(&g_Config.m_BcCornerIndicatorSizeAlive, &g_Config.m_BcCornerIndicatorSizeAlive, &Button, BcLocalize("Alive size"), 12, 128);

			CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
			CornerIndicatorView.HSplitTop(LineSize, &Button, &CornerIndicatorView);
			Ui()->DoScrollbarOption(&g_Config.m_BcCornerIndicatorSizeFrozen, &g_Config.m_BcCornerIndicatorSizeFrozen, &Button, BcLocalize("Frozen size"), 12, 128);

			CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
			CornerIndicatorView.HSplitTop(LineSize, &Button, &CornerIndicatorView);
			Ui()->DoScrollbarOption(&g_Config.m_BcCornerIndicatorLastTeammateSize, &g_Config.m_BcCornerIndicatorLastTeammateSize, &Button, BcLocalize("Last teammate size"), 12, 128);
		}

		CornerIndicatorView.HSplitTop(MarginSmall, nullptr, &CornerIndicatorView);
		CornerIndicatorView.HSplitTop(LineSize, &Content, &CornerIndicatorView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCornerIndicatorCustomColors, BcLocalize("Use custom colors"), &g_Config.m_BcCornerIndicatorCustomColors, &Content, LineSize);

		if(CornerIndicatorShowCustomColors)
		{
			static CButtonContainer s_CornerIndicatorColorAliveButton;
			static CButtonContainer s_CornerIndicatorColorFrozenButton;
			static CButtonContainer s_CornerIndicatorLastTeammateColorButton;
			DoLine_ColorPicker(&s_CornerIndicatorColorAliveButton, CornerIndicatorColorPickerLineSize, 13.0f, CornerIndicatorColorPickerSpacing, &CornerIndicatorView, BcLocalize("Alive color"), &g_Config.m_BcCornerIndicatorColorAlive, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcCornerIndicatorColorAlive, true)), false, nullptr, true);
			DoLine_ColorPicker(&s_CornerIndicatorColorFrozenButton, CornerIndicatorColorPickerLineSize, 13.0f, CornerIndicatorColorPickerSpacing, &CornerIndicatorView, BcLocalize("Frozen color"), &g_Config.m_BcCornerIndicatorColorFrozen, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcCornerIndicatorColorFrozen, true)), false, nullptr, true);
			DoLine_ColorPicker(&s_CornerIndicatorLastTeammateColorButton, CornerIndicatorColorPickerLineSize, 13.0f, CornerIndicatorColorPickerSpacing, &CornerIndicatorView, BcLocalize("Last teammate color"), &g_Config.m_BcCornerIndicatorLastTeammateColor, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcCornerIndicatorLastTeammateColor, true)), false, nullptr, true);
		}

		Ui()->ClipDisable();
	}

	if(CornerIndicatorBlocked)
	{
		CUIRect HintArea, HintRow;
		CUIRect BlockForHint = CornerIndicatorBlock;
		BlockForHint.HSplitBottom(CornerIndicatorBlockedHintHeight, nullptr, &HintArea);
		HintArea.HSplitTop(MarginSmall, nullptr, &HintRow);
		HintRow.h = LineSize;
		TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
		Ui()->DoLabel(&HintRow, BcLocalize("Looks like you're on a server where this feature is forbidden"), 14.0f, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const bool ChatBubblesExpanded = g_Config.m_BcChatBubbles != 0;
	const bool ChatBubblesShowCustomColors = ChatBubblesExpanded && g_Config.m_BcChatBubbleCustomColors != 0;
	const float ChatBubbleColorPickerLineSize = 25.0f;
	const float ChatBubbleColorPickerSpacing = 5.0f;
	const float ChatBubblesExpandedTargetHeight =
		9.0f * (MarginSmall + LineSize) +
		(ChatBubblesShowCustomColors ? 3.0f * (ChatBubbleColorPickerSpacing + ChatBubbleColorPickerLineSize) : 0.0f);
	const float ChatBubblesExpandedHeight = BC_MODULE_REVEAL(ChatBubblesExpanded, ChatBubblesExpandedTargetHeight, Client()->RenderFrameTime());
	const float ChatBubblesBlockHeight = LineSize + MarginSmall + LineSize + ChatBubblesExpandedHeight;

	CUIRect ChatBubblesBlock;
	Column.HSplitTop(ChatBubblesBlockHeight, &ChatBubblesBlock, &Column);

	CUIRect ChatBubblesBlockBg = ChatBubblesBlock;
	ChatBubblesBlockBg.w += BlockPadding;
	ChatBubblesBlockBg.h += BlockPadding;
	ChatBubblesBlockBg.x -= BlockPadding * 0.5f;
	ChatBubblesBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&ChatBubblesBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcChatBubbles, &ChatBubblesBlockBg);

	MainView = ChatBubblesBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect ChatBubblesTitleLabel, ChatBubblesResetButton;
	Label.VSplitRight(LineSize + 8.0f, &ChatBubblesTitleLabel, &ChatBubblesResetButton);
	static CButtonContainer s_ChatBubblesResetButton;
	const bool ChatBubblesResetClicked = Ui()->DoButton_FontIcon(&s_ChatBubblesResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &ChatBubblesResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_ChatBubblesResetButton, &ChatBubblesResetButton, BcLocalize("Reset to defaults"));
	if(ChatBubblesResetClicked)
	{
		g_Config.m_BcChatBubblesSelf = DefaultConfig::BcChatBubblesSelf;
		g_Config.m_BcChatBubblesDemo = DefaultConfig::BcChatBubblesDemo;
		g_Config.m_BcChatBubbleSize = DefaultConfig::BcChatBubbleSize;
		g_Config.m_BcChatBubbleShowTime = DefaultConfig::BcChatBubbleShowTime;
		g_Config.m_BcChatBubbleFadeOut = DefaultConfig::BcChatBubbleFadeOut;
		g_Config.m_BcChatBubbleFadeIn = DefaultConfig::BcChatBubbleFadeIn;
		g_Config.m_BcChatBubbleAnimation = DefaultConfig::BcChatBubbleAnimation;
		g_Config.m_BcChatBubbleCustomColors = DefaultConfig::BcChatBubbleCustomColors;
		g_Config.m_BcChatBubbleBgColor = DefaultConfig::BcChatBubbleBgColor;
		g_Config.m_BcChatBubbleTextColor = DefaultConfig::BcChatBubbleTextColor;
		g_Config.m_BcChatBubbleOutlineColor = DefaultConfig::BcChatBubbleOutlineColor;
		g_Config.m_BcChatBubbleRounding = DefaultConfig::BcChatBubbleRounding;
	}
	ChatBubblesTitleLabel.VSplitRight(MarginSmall, &ChatBubblesTitleLabel, nullptr);
	BcMenuBadges::DrawEClient(Graphics(), Ui(), TextRender(), &ChatBubblesTitleLabel, MarginSmall);
	Ui()->DoLabel(&ChatBubblesTitleLabel, BcLocalize("Chat Bubbles"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatBubbles, BcLocalize("Enable"), &g_Config.m_BcChatBubbles, &Content, LineSize);

	if(ChatBubblesExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = ChatBubblesExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatBubblesSelf, BcLocalize("Show chat bubbles above you"), &g_Config.m_BcChatBubblesSelf, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatBubblesDemo, BcLocalize("Show chat bubbles in demo"), &g_Config.m_BcChatBubblesDemo, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcChatBubbleSize, &g_Config.m_BcChatBubbleSize, &Button, BcLocalize("Chat bubble size"), 20, 30);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcChatBubbleShowTime, &g_Config.m_BcChatBubbleShowTime, &Button, BcLocalize("Show for"), 100, 1000);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcChatBubbleFadeIn, &g_Config.m_BcChatBubbleFadeIn, &Button, BcLocalize("Fade in"), 15, 100);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcChatBubbleFadeOut, &g_Config.m_BcChatBubbleFadeOut, &Button, BcLocalize("Fade out"), 15, 100);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatBubbleAnimation, BcLocalize("Stack animation"), &g_Config.m_BcChatBubbleAnimation, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcChatBubbleRounding, &g_Config.m_BcChatBubbleRounding, &Button, BcLocalize("Corner rounding"), 0, 30);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatBubbleCustomColors, BcLocalize("Custom colors"), &g_Config.m_BcChatBubbleCustomColors, &Content, LineSize);

		if(ChatBubblesShowCustomColors)
		{
			static CButtonContainer s_ChatBubbleBgColorButton;
			DoLine_ColorPicker(&s_ChatBubbleBgColorButton, ChatBubbleColorPickerLineSize, 13.0f, ChatBubbleColorPickerSpacing, &MainView, BcLocalize("Background"), &g_Config.m_BcChatBubbleBgColor, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcChatBubbleBgColor, true)), false, nullptr, true);

			static CButtonContainer s_ChatBubbleTextColorButton;
			DoLine_ColorPicker(&s_ChatBubbleTextColorButton, ChatBubbleColorPickerLineSize, 13.0f, ChatBubbleColorPickerSpacing, &MainView, BcLocalize("Text"), &g_Config.m_BcChatBubbleTextColor, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcChatBubbleTextColor, true)), false, nullptr, true);

			static CButtonContainer s_ChatBubbleOutlineColorButton;
			DoLine_ColorPicker(&s_ChatBubbleOutlineColorButton, ChatBubbleColorPickerLineSize, 13.0f, ChatBubbleColorPickerSpacing, &MainView, BcLocalize("Outline"), &g_Config.m_BcChatBubbleOutlineColor, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcChatBubbleOutlineColor, true)), false, nullptr, true);
		}

		Ui()->ClipDisable();
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const bool GradientNicknames = g_Config.m_BcNameplateGradient != 0;
	const bool GradientClans = g_Config.m_BcNameplateGradientClan != 0;
	const bool GradientSkin = g_Config.m_BcNameplateGradientSkin != 0;
	const bool GradientEverything = g_Config.m_BcNameplateGradientEverything != 0;
	const bool GradientExpanded = GradientNicknames || GradientClans || GradientSkin || GradientEverything;
	const bool GradientShowCustomColors = GradientExpanded && g_Config.m_BcNameplateGradientMode == BC_GRADIENT_MODE_CUSTOM;
	const float GradientColorPickerLineSize = 25.0f;
	const float GradientColorPickerSpacing = 5.0f;
	const int GradientCustomColorCount = std::clamp(g_Config.m_BcNameplateGradientColorCount, 2, 4);
	const float GradientHeaderHeight = LineSize + MarginSmall + 4.0f * LineSize;
	const float GradientTargetRadioHeight = 2.0f + LineSize;
	const float GradientExpandedTargetHeight = MarginSmall + LineSize + MarginSmall + LineSize + LineSize + MarginSmall + GradientTargetRadioHeight + (GradientShowCustomColors ? MarginSmall + LineSize + LineSize + MarginSmall + GradientCustomColorCount * (GradientColorPickerLineSize + GradientColorPickerSpacing) : 0.0f);
	const float GradientExpandedHeight = BC_MODULE_REVEAL(GradientExpanded, GradientExpandedTargetHeight, Client()->RenderFrameTime());
	const float GradientBlockHeight = GradientHeaderHeight + GradientExpandedHeight;

	CUIRect GradientBlock;
	Column.HSplitTop(GradientBlockHeight, &GradientBlock, &Column);

	CUIRect GradientBlockBg = GradientBlock;
	GradientBlockBg.w += BlockPadding;
	GradientBlockBg.h += BlockPadding;
	GradientBlockBg.x -= BlockPadding * 0.5f;
	GradientBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&GradientBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcNameplateGradient, &GradientBlockBg);

	MainView = GradientBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect GradientTitleLabel, GradientResetButton;
	Label.VSplitRight(LineSize + 8.0f, &GradientTitleLabel, &GradientResetButton);
	static CButtonContainer s_GradientResetButton;
	const bool GradientResetClicked = Ui()->DoButton_FontIcon(&s_GradientResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &GradientResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_GradientResetButton, &GradientResetButton, BcLocalize("Reset to defaults"));
	if(GradientResetClicked)
	{
		g_Config.m_BcNameplateGradient = DefaultConfig::BcNameplateGradient;
		g_Config.m_BcNameplateGradientClan = DefaultConfig::BcNameplateGradientClan;
		g_Config.m_BcNameplateGradientMode = DefaultConfig::BcNameplateGradientMode;
		g_Config.m_BcNameplateGradientColorCount = DefaultConfig::BcNameplateGradientColorCount;
		g_Config.m_BcNameplateGradientColor1 = DefaultConfig::BcNameplateGradientColor1;
		g_Config.m_BcNameplateGradientColor2 = DefaultConfig::BcNameplateGradientColor2;
		g_Config.m_BcNameplateGradientColor3 = DefaultConfig::BcNameplateGradientColor3;
		g_Config.m_BcNameplateGradientColor4 = DefaultConfig::BcNameplateGradientColor4;
		g_Config.m_BcNameplateGradientSkin = DefaultConfig::BcNameplateGradientSkin;
		g_Config.m_BcNameplateGradientEverything = DefaultConfig::BcNameplateGradientEverything;
		g_Config.m_BcNameplateGradientAnimateSpeed = DefaultConfig::BcNameplateGradientAnimateSpeed;
		g_Config.m_BcNameplateGradientTarget = DefaultConfig::BcNameplateGradientTarget;
	}
	GradientTitleLabel.VSplitRight(MarginSmall, &GradientTitleLabel, nullptr);
	Ui()->DoLabel(&GradientTitleLabel, BcLocalize("Gradient"), HeadlineFontSize, TEXTALIGN_ML);

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcNameplateGradient, BcLocalize("Gradient nicknames"), &g_Config.m_BcNameplateGradient, &Content, LineSize);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcNameplateGradientClan, BcLocalize("Gradient clans"), &g_Config.m_BcNameplateGradientClan, &Content, LineSize);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcNameplateGradientSkin, BcLocalize("Gradient skin"), &g_Config.m_BcNameplateGradientSkin, &Content, LineSize);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcNameplateGradientEverything, BcLocalize("Gradient everything"), &g_Config.m_BcNameplateGradientEverything, &Content, LineSize);

	if(GradientExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = GradientExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcNameplateGradientAnimateSpeed, &g_Config.m_BcNameplateGradientAnimateSpeed, &Button, BcLocalize("Animate speed"), 1, 100, &CUi::ms_LinearScrollbarScale, 0, "%");

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		CUIRect GradientModeLabel, GradientModeRow;
		MainView.HSplitTop(LineSize, &GradientModeLabel, &MainView);
		Ui()->DoLabel(&GradientModeLabel, BcLocalize("Mode"), 14.0f, TEXTALIGN_ML);

		MainView.HSplitTop(LineSize, &GradientModeRow, &MainView);
		{
			static CButtonContainer s_GradientModeSkin, s_GradientModeCustom, s_GradientModeRainbow;
			CUIRect SkinButton, CustomButton, RainbowButton;
			GradientModeRow.VSplitLeft(GradientModeRow.w / 3.0f, &SkinButton, &GradientModeRow);
			GradientModeRow.VSplitLeft(GradientModeRow.w / 2.0f, &CustomButton, &RainbowButton);
			g_Config.m_BcNameplateGradientMode = std::clamp(g_Config.m_BcNameplateGradientMode, 0, 2);
			if(DoButton_Menu(&s_GradientModeSkin, BcLocalize("Skin"), g_Config.m_BcNameplateGradientMode == BC_GRADIENT_MODE_SKIN, &SkinButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
				g_Config.m_BcNameplateGradientMode = BC_GRADIENT_MODE_SKIN;
			if(DoButton_Menu(&s_GradientModeCustom, BcLocalize("Custom"), g_Config.m_BcNameplateGradientMode == BC_GRADIENT_MODE_CUSTOM, &CustomButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_NONE))
				g_Config.m_BcNameplateGradientMode = BC_GRADIENT_MODE_CUSTOM;
			if(DoButton_Menu(&s_GradientModeRainbow, BcLocalize("Rainbow"), g_Config.m_BcNameplateGradientMode == BC_GRADIENT_MODE_RAINBOW, &RainbowButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
				g_Config.m_BcNameplateGradientMode = BC_GRADIENT_MODE_RAINBOW;
		}

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		static std::vector<CButtonContainer> s_vGradientTargetButtons = {{}, {}, {}};
		DoLine_RadioMenu(MainView, Localize("Apply to", "Gradient"),
			s_vGradientTargetButtons,
			{Localize("Own", "Gradient"), Localize("Others", "Gradient"), Localize("All", "Gradient")},
			{BC_GRADIENT_TARGET_OWN, BC_GRADIENT_TARGET_OTHERS, BC_GRADIENT_TARGET_ALL},
			g_Config.m_BcNameplateGradientTarget);

		if(GradientShowCustomColors)
		{
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			CUIRect GradientColorCountLabel, GradientColorCountRow;
			MainView.HSplitTop(LineSize, &GradientColorCountLabel, &MainView);
			Ui()->DoLabel(&GradientColorCountLabel, BcLocalize("Color count"), 14.0f, TEXTALIGN_ML);

			MainView.HSplitTop(LineSize, &GradientColorCountRow, &MainView);
			{
				static CButtonContainer s_GradientColorCount2, s_GradientColorCount3, s_GradientColorCount4;
				CUIRect Count2Button, Count3Button, Count4Button;
				GradientColorCountRow.VSplitLeft(GradientColorCountRow.w / 3.0f, &Count2Button, &GradientColorCountRow);
				GradientColorCountRow.VSplitLeft(GradientColorCountRow.w / 2.0f, &Count3Button, &Count4Button);
				g_Config.m_BcNameplateGradientColorCount = std::clamp(g_Config.m_BcNameplateGradientColorCount, 2, 4);
				if(DoButton_Menu(&s_GradientColorCount2, "2", g_Config.m_BcNameplateGradientColorCount == 2, &Count2Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
					g_Config.m_BcNameplateGradientColorCount = 2;
				if(DoButton_Menu(&s_GradientColorCount3, "3", g_Config.m_BcNameplateGradientColorCount == 3, &Count3Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_NONE))
					g_Config.m_BcNameplateGradientColorCount = 3;
				if(DoButton_Menu(&s_GradientColorCount4, "4", g_Config.m_BcNameplateGradientColorCount == 4, &Count4Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
					g_Config.m_BcNameplateGradientColorCount = 4;
			}

			static CButtonContainer s_GradientColor1Button;
			static CButtonContainer s_GradientColor2Button;
			static CButtonContainer s_GradientColor3Button;
			static CButtonContainer s_GradientColor4Button;
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			DoLine_ColorPicker(&s_GradientColor1Button, GradientColorPickerLineSize, 13.0f, GradientColorPickerSpacing, &MainView, BcLocalize("Color 1"), &g_Config.m_BcNameplateGradientColor1, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcNameplateGradientColor1, true)), false);
			DoLine_ColorPicker(&s_GradientColor2Button, GradientColorPickerLineSize, 13.0f, GradientColorPickerSpacing, &MainView, BcLocalize("Color 2"), &g_Config.m_BcNameplateGradientColor2, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcNameplateGradientColor2, true)), false);
			if(GradientCustomColorCount >= 3)
				DoLine_ColorPicker(&s_GradientColor3Button, GradientColorPickerLineSize, 13.0f, GradientColorPickerSpacing, &MainView, BcLocalize("Color 3"), &g_Config.m_BcNameplateGradientColor3, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcNameplateGradientColor3, true)), false);
			if(GradientCustomColorCount >= 4)
				DoLine_ColorPicker(&s_GradientColor4Button, GradientColorPickerLineSize, 13.0f, GradientColorPickerSpacing, &MainView, BcLocalize("Color 4"), &g_Config.m_BcNameplateGradientColor4, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcNameplateGradientColor4, true)), false);
		}

		Ui()->ClipDisable();
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const bool FlyingNamePlatesExpanded = g_Config.m_BcFlyingNamePlates != 0;
	const float FlyingNamePlatesHeaderHeight = LineSize + MarginSmall + LineSize;
	const float FlyingNamePlatesExpandedTargetHeight = MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize;
	const float FlyingNamePlatesExpandedHeight = BC_MODULE_REVEAL(FlyingNamePlatesExpanded, FlyingNamePlatesExpandedTargetHeight, Client()->RenderFrameTime());
	const float FlyingNamePlatesBlockHeight = FlyingNamePlatesHeaderHeight + FlyingNamePlatesExpandedHeight;

	CUIRect FlyingNamePlatesBlock;
	Column.HSplitTop(FlyingNamePlatesBlockHeight, &FlyingNamePlatesBlock, &Column);

	CUIRect FlyingNamePlatesBlockBg = FlyingNamePlatesBlock;
	FlyingNamePlatesBlockBg.w += BlockPadding;
	FlyingNamePlatesBlockBg.h += BlockPadding;
	FlyingNamePlatesBlockBg.x -= BlockPadding * 0.5f;
	FlyingNamePlatesBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&FlyingNamePlatesBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcFlyingNamePlates, &FlyingNamePlatesBlockBg);

	MainView = FlyingNamePlatesBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect FlyingNamePlatesTitleLabel, FlyingNamePlatesResetButton;
	Label.VSplitRight(LineSize + 8.0f, &FlyingNamePlatesTitleLabel, &FlyingNamePlatesResetButton);
	static CButtonContainer s_FlyingNamePlatesResetButton;
	const bool FlyingNamePlatesResetClicked = Ui()->DoButton_FontIcon(&s_FlyingNamePlatesResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &FlyingNamePlatesResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_FlyingNamePlatesResetButton, &FlyingNamePlatesResetButton, BcLocalize("Reset to defaults"));
	if(FlyingNamePlatesResetClicked)
	{
		g_Config.m_BcFlyingNamePlatesHideLine = DefaultConfig::BcFlyingNamePlatesHideLine;
		g_Config.m_BcFlyingNamePlatesLift = DefaultConfig::BcFlyingNamePlatesLift;
		g_Config.m_BcFlyingNamePlatesDrag = DefaultConfig::BcFlyingNamePlatesDrag;
		g_Config.m_BcFlyingNamePlatesFollow = DefaultConfig::BcFlyingNamePlatesFollow;
	}
	FlyingNamePlatesTitleLabel.VSplitRight(MarginSmall, &FlyingNamePlatesTitleLabel, nullptr);
	Ui()->DoLabel(&FlyingNamePlatesTitleLabel, BcLocalize("Flying Name Plates"), HeadlineFontSize, TEXTALIGN_ML);

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFlyingNamePlates, BcLocalize("Enable"), &g_Config.m_BcFlyingNamePlates, &Content, LineSize);

	if(FlyingNamePlatesExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = FlyingNamePlatesExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFlyingNamePlatesHideLine, BcLocalize("Hide line"), &g_Config.m_BcFlyingNamePlatesHideLine, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcFlyingNamePlatesLift, &g_Config.m_BcFlyingNamePlatesLift, &Button, BcLocalize("Lift above player"), 0, 120);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcFlyingNamePlatesDrag, &g_Config.m_BcFlyingNamePlatesDrag, &Button, BcLocalize("Movement drag"), 0, 200);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcFlyingNamePlatesFollow, &g_Config.m_BcFlyingNamePlatesFollow, &Button, BcLocalize("Follow speed"), 1, 100);

		Ui()->ClipDisable();
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const float Particles3DColorPickerLineSize = 25.0f;
	const float Particles3DColorPickerLabelSize = 13.0f;
	const float Particles3DColorPickerSpacing = 5.0f;
	const bool Particles3DEnabled = g_Config.m_Bc3dParticles != 0;
	const bool Particles3DShowCustomColor = Particles3DEnabled && g_Config.m_Bc3dParticlesColorMode == 1;
	const float Particles3DExpandedTargetHeight =
		(MarginSmall + LineSize) * 5.0f + (Particles3DShowCustomColor ? MarginSmall + Particles3DColorPickerLineSize + Particles3DColorPickerSpacing : 0.0f);
	const float Particles3DExpandedHeight = BC_MODULE_REVEAL(Particles3DEnabled, Particles3DExpandedTargetHeight, Client()->RenderFrameTime());
	const float Particles3DContentHeight = LineSize + MarginSmall + LineSize + Particles3DExpandedHeight;

	CUIRect Particles3DBlock;
	Column.HSplitTop(Particles3DContentHeight, &Particles3DBlock, &Column);

	CUIRect Particles3DBlockBg = Particles3DBlock;
	Particles3DBlockBg.w += BlockPadding;
	Particles3DBlockBg.h += BlockPadding;
	Particles3DBlockBg.x -= BlockPadding * 0.5f;
	Particles3DBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&Particles3DBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_Bc3dParticles, &Particles3DBlockBg);

	MainView = Particles3DBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect Particles3DTitleLabel, Particles3DResetButton;
	Label.VSplitRight(LineSize + 8.0f, &Particles3DTitleLabel, &Particles3DResetButton);
	static CButtonContainer s_3DParticlesResetButton;
	if(Ui()->DoButton_FontIcon(&s_3DParticlesResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &Particles3DResetButton, BUTTONFLAG_LEFT))
	{
		g_Config.m_Bc3dParticlesType = DefaultConfig::Bc3dParticlesType;
		g_Config.m_Bc3dParticlesDensity = DefaultConfig::Bc3dParticlesDensity;
		g_Config.m_Bc3dParticlesSizeMax = DefaultConfig::Bc3dParticlesSizeMax;
		g_Config.m_Bc3dParticlesSpeed = DefaultConfig::Bc3dParticlesSpeed;
		g_Config.m_Bc3dParticlesDepth = DefaultConfig::Bc3dParticlesDepth;
		g_Config.m_Bc3dParticlesAlpha = DefaultConfig::Bc3dParticlesAlpha;
		g_Config.m_Bc3dParticlesPushRadius = DefaultConfig::Bc3dParticlesPushRadius;
		g_Config.m_Bc3dParticlesPushStrength = DefaultConfig::Bc3dParticlesPushStrength;
		g_Config.m_Bc3dParticlesCollide = DefaultConfig::Bc3dParticlesCollide;
		g_Config.m_Bc3dParticlesViewMargin = DefaultConfig::Bc3dParticlesViewMargin;
		g_Config.m_Bc3dParticlesColorMode = DefaultConfig::Bc3dParticlesColorMode;
		g_Config.m_Bc3dParticlesColor = DefaultConfig::Bc3dParticlesColor;
		g_Config.m_Bc3dParticlesGlow = DefaultConfig::Bc3dParticlesGlow;
	}
	Ui()->DoToolTip(&s_3DParticlesResetButton, &Particles3DResetButton, BcLocalize("Reset to defaults"));
	Ui()->DoLabel(&Particles3DTitleLabel, BcLocalize("3D Particles"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_Bc3dParticles, BcLocalize("Enable"), &g_Config.m_Bc3dParticles, &Content, LineSize);

	if(Particles3DExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = Particles3DExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_Bc3dParticlesDensity, &g_Config.m_Bc3dParticlesDensity, &Button, BcLocalize("Density"), 1, 600);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		CUIRect Particles3DTypeLabel, Particles3DTypeSelect;
		Button.VSplitLeft(150.0f, &Particles3DTypeLabel, &Particles3DTypeSelect);
		Ui()->DoLabel(&Particles3DTypeLabel, BcLocalize("Particle type"), 14.0f, TEXTALIGN_ML);

		static CUi::SDropDownState s_3DParticlesTypeState;
		static CScrollRegion s_3DParticlesTypeScrollRegion;
		s_3DParticlesTypeState.m_SelectionPopupContext.m_pScrollRegion = &s_3DParticlesTypeScrollRegion;
		const char *Ap3DParticleTypes[3] = {
			BcLocalize("Cube"),
			BcLocalize("Heart"),
			BcLocalize("Mixed"),
		};
		g_Config.m_Bc3dParticlesType = Ui()->DoDropDown(&Particles3DTypeSelect, g_Config.m_Bc3dParticlesType - 1, Ap3DParticleTypes, (int)std::size(Ap3DParticleTypes), s_3DParticlesTypeState) + 1;

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_Bc3dParticlesSizeMax, &g_Config.m_Bc3dParticlesSizeMax, &Button, BcLocalize("Size"), 2, 200);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		CUIRect Particles3DColorModeLabel, Particles3DColorModeSelect;
		Button.VSplitLeft(150.0f, &Particles3DColorModeLabel, &Particles3DColorModeSelect);
		Ui()->DoLabel(&Particles3DColorModeLabel, BcLocalize("Color mode"), 14.0f, TEXTALIGN_ML);

		static CUi::SDropDownState s_3DParticlesColorModeState;
		static CScrollRegion s_3DParticlesColorModeScrollRegion;
		s_3DParticlesColorModeState.m_SelectionPopupContext.m_pScrollRegion = &s_3DParticlesColorModeScrollRegion;
		const char *Ap3DParticleColorModes[2] = {
			BcLocalize("Custom"),
			BcLocalize("Random"),
		};
		g_Config.m_Bc3dParticlesColorMode = Ui()->DoDropDown(&Particles3DColorModeSelect, g_Config.m_Bc3dParticlesColorMode - 1, Ap3DParticleColorModes, (int)std::size(Ap3DParticleColorModes), s_3DParticlesColorModeState) + 1;

		if(Particles3DShowCustomColor)
		{
			static CButtonContainer s_3DParticlesColorButton;
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			DoLine_ColorPicker(&s_3DParticlesColorButton, Particles3DColorPickerLineSize, Particles3DColorPickerLabelSize, Particles3DColorPickerSpacing, &MainView, BcLocalize("Color"), &g_Config.m_Bc3dParticlesColor, ColorRGBA(1.0f, 1.0f, 1.0f), false);
		}

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_Bc3dParticlesGlow, BcLocalize("Glow"), &g_Config.m_Bc3dParticlesGlow, &Content, LineSize);

		Ui()->ClipDisable();
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

#if defined(CONF_VIDEORECORDER)
	const float MediaFormatHintHeight = 0.0f;
#else
	const float MediaFormatHintHeight = MarginSmall + LineSize;
#endif
	const float MediaBackgroundBlockHeight = LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MediaFormatHintHeight;

	CUIRect MediaBackgroundBlock;
	Column.HSplitTop(MediaBackgroundBlockHeight, &MediaBackgroundBlock, &Column);

	CUIRect MediaBackgroundBlockBg = MediaBackgroundBlock;
	MediaBackgroundBlockBg.w += BlockPadding;
	MediaBackgroundBlockBg.h += BlockPadding;
	MediaBackgroundBlockBg.x -= BlockPadding * 0.5f;
	MediaBackgroundBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&MediaBackgroundBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcMenuMediaBackground, &MediaBackgroundBlockBg);

	MainView = MediaBackgroundBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	Ui()->DoLabel(&Label, BcLocalize("Media Background"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	const bool MenuMediaChanged = DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMenuMediaBackground, BcLocalize("Enable to main menu"), &g_Config.m_BcMenuMediaBackground, &Content, LineSize);

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	const bool GameMediaChanged = DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcGameMediaBackground, BcLocalize("Enable to game background"), &g_Config.m_BcGameMediaBackground, &Content, LineSize);

	auto ReloadMenuMediaFromConfig = [&]() {
		CMenuMediaBackground &MediaBackground = GameClient()->m_BestClient.MenuMediaBackground();
		const bool MediaStatusInGame = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
		if(MediaStatusInGame)
			MediaBackground.ReloadFromConfig(g_Config.m_BcGameMediaBackground, g_Config.m_BcMenuMediaBackgroundPath);
		else
			MediaBackground.ReloadFromConfig(g_Config.m_BcMenuMediaBackground, g_Config.m_BcMenuMediaBackgroundPath);
	};

	if(MenuMediaChanged || GameMediaChanged)
		ReloadMenuMediaFromConfig();

	struct SMenuMediaFileListContext
	{
		std::vector<std::string> *m_pLabels;
		std::vector<std::string> *m_pPaths;
	};

	auto MenuMediaFileListScan = [](const char *pName, int IsDir, int StorageType, void *pUser) {
		(void)StorageType;
		if(IsDir)
			return 0;

		auto *pContext = static_cast<SMenuMediaFileListContext *>(pUser);
		const std::string Ext = MediaDecoder::ExtractExtensionLower(pName);
#if !defined(CONF_VIDEORECORDER)
		if(Ext != "png")
			return 0;
#else
		const bool SupportedImage = Ext == "png" || Ext == "jpg" || Ext == "jpeg" || Ext == "webp" || Ext == "bmp" || Ext == "avif" || Ext == "gif";
		const bool SupportedVideo = Ext == "mp4" || Ext == "webm" || Ext == "mov" || Ext == "m4v" || Ext == "mkv" || Ext == "avi";
		if(!SupportedImage && !SupportedVideo)
			return 0;
#endif

		pContext->m_pLabels->emplace_back(pName);
		pContext->m_pPaths->emplace_back(std::string("BestClient/backgrounds/") + pName);
		return 0;
	};

	Storage()->CreateFolder("BestClient", IStorage::TYPE_SAVE);
	Storage()->CreateFolder("BestClient/backgrounds", IStorage::TYPE_SAVE);

	static std::vector<std::string> s_vMenuMediaFileLabels;
	static std::vector<std::string> s_vMenuMediaFilePaths;
	s_vMenuMediaFileLabels.clear();
	s_vMenuMediaFilePaths.clear();
	SMenuMediaFileListContext MenuMediaContext{&s_vMenuMediaFileLabels, &s_vMenuMediaFilePaths};
	Storage()->ListDirectory(IStorage::TYPE_SAVE, "BestClient/backgrounds", MenuMediaFileListScan, &MenuMediaContext);

	std::vector<int> vSortedIndices(s_vMenuMediaFileLabels.size());
	for(size_t i = 0; i < vSortedIndices.size(); ++i)
		vSortedIndices[i] = (int)i;
	std::sort(vSortedIndices.begin(), vSortedIndices.end(), [&](int Left, int Right) {
		return str_comp_nocase(s_vMenuMediaFileLabels[Left].c_str(), s_vMenuMediaFileLabels[Right].c_str()) < 0;
	});

	static std::vector<std::string> s_vMenuMediaDropDownLabels;
	static std::vector<const char *> s_vMenuMediaDropDownLabelPtrs;
	s_vMenuMediaDropDownLabels.clear();
	s_vMenuMediaDropDownLabelPtrs.clear();
	for(int SortedIndex : vSortedIndices)
		s_vMenuMediaDropDownLabels.push_back(s_vMenuMediaFileLabels[SortedIndex]);
	for(const std::string &LabelString : s_vMenuMediaDropDownLabels)
		s_vMenuMediaDropDownLabelPtrs.push_back(LabelString.c_str());

	int SelectedMediaFile = -1;
	for(size_t i = 0; i < vSortedIndices.size(); ++i)
	{
		const int SortedIndex = vSortedIndices[i];
		if(str_comp(g_Config.m_BcMenuMediaBackgroundPath, s_vMenuMediaFilePaths[SortedIndex].c_str()) == 0)
		{
			SelectedMediaFile = (int)i;
			break;
		}
	}

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	CUIRect MediaPathRow, MediaFileDropDown, MediaReloadButton, MediaFolderButton;
	MainView.HSplitTop(LineSize, &MediaPathRow, &MainView);
	MediaPathRow.VSplitRight(20.0f, &MediaPathRow, &MediaFolderButton);
	MediaPathRow.VSplitRight(MarginSmall, &MediaPathRow, nullptr);
	MediaPathRow.VSplitRight(20.0f, &MediaPathRow, &MediaReloadButton);
	MediaPathRow.VSplitRight(MarginSmall, &MediaPathRow, nullptr);
	MediaFileDropDown = MediaPathRow;

	if(s_vMenuMediaDropDownLabelPtrs.empty())
	{
		static CButtonContainer s_MenuMediaEmptyButton;
#if !defined(CONF_VIDEORECORDER)
		DoButton_Menu(&s_MenuMediaEmptyButton, BcLocalize("Only PNG files are supported on this build."), -1, &MediaFileDropDown);
#else
		DoButton_Menu(&s_MenuMediaEmptyButton, BcLocalize("No media files in backgrounds folder"), -1, &MediaFileDropDown);
#endif
	}
	else
	{
		static CUi::SDropDownState s_MenuMediaFileDropDownState;
		static CScrollRegion s_MenuMediaFileDropDownScrollRegion;
		s_MenuMediaFileDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_MenuMediaFileDropDownScrollRegion;
		const int NewSelectedMediaFile = Ui()->DoDropDown(&MediaFileDropDown, SelectedMediaFile, s_vMenuMediaDropDownLabelPtrs.data(), s_vMenuMediaDropDownLabelPtrs.size(), s_MenuMediaFileDropDownState);
		if(NewSelectedMediaFile != SelectedMediaFile && NewSelectedMediaFile >= 0 && NewSelectedMediaFile < (int)vSortedIndices.size())
		{
			const int SortedIndex = vSortedIndices[NewSelectedMediaFile];
			str_copy(g_Config.m_BcMenuMediaBackgroundPath, s_vMenuMediaFilePaths[SortedIndex].c_str(), sizeof(g_Config.m_BcMenuMediaBackgroundPath));
			ReloadMenuMediaFromConfig();
		}
	}

	static CButtonContainer s_MenuMediaReloadButton;
	if(Ui()->DoButton_FontIcon(&s_MenuMediaReloadButton, FontIcon::ARROW_ROTATE_RIGHT, 0, &MediaReloadButton, BUTTONFLAG_LEFT))
		ReloadMenuMediaFromConfig();

	static CButtonContainer s_MenuMediaFolderButton;
	if(Ui()->DoButton_FontIcon(&s_MenuMediaFolderButton, FontIcon::FOLDER, 0, &MediaFolderButton, BUTTONFLAG_LEFT))
	{
		Storage()->CreateFolder("BestClient", IStorage::TYPE_SAVE);
		Storage()->CreateFolder("BestClient/backgrounds", IStorage::TYPE_SAVE);
		char aBuf[IO_MAX_PATH_LENGTH];
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, "BestClient/backgrounds", aBuf, sizeof(aBuf));
		Client()->ViewFile(aBuf);
	}

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Button, &MainView);
	Ui()->DoScrollbarOption(&g_Config.m_BcGameMediaBackgroundOffset, &g_Config.m_BcGameMediaBackgroundOffset, &Button, BcLocalize("Map offset"), 0, 100, &CUi::ms_LinearScrollbarScale, 0u, "%");
	Ui()->DoToolTip(&g_Config.m_BcGameMediaBackgroundOffset, &Button, BcLocalize("0 keeps the image fixed to the screen. Higher values add camera parallax. Move the camera to see the effect."));

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Button, &MainView);
	const bool MediaStatusInGame = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const CMenuMediaBackground &MediaStatusSource = GameClient()->m_BestClient.MenuMediaBackground();
	const char *pMediaStatusText = MediaStatusSource.StatusText();
	char aMediaStatusBuf[256];
	if(MediaStatusInGame && MediaStatusSource.IsLoaded() && g_Config.m_BcGameMediaBackground && g_Config.m_ClOverlayEntities == 0)
	{
		str_format(aMediaStatusBuf, sizeof(aMediaStatusBuf), "%s %s", pMediaStatusText, BcLocalize("Hidden: overlay entities is 0."));
		pMediaStatusText = aMediaStatusBuf;
		TextRender()->TextColor(ColorRGBA(1.0f, 0.85f, 0.45f, 1.0f));
	}
	else if(MediaStatusSource.HasError())
		TextRender()->TextColor(ColorRGBA(1.0f, 0.45f, 0.45f, 1.0f));
	else if(MediaStatusSource.IsLoaded())
		TextRender()->TextColor(ColorRGBA(0.55f, 1.0f, 0.55f, 1.0f));
	Ui()->DoLabel(&Button, pMediaStatusText, 11.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
#if !defined(CONF_VIDEORECORDER)
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Button, &MainView);
	Ui()->DoLabel(&Button, BcLocalize("Only PNG files are supported on this build."), 11.0f, TEXTALIGN_ML, {.m_MaxWidth = Button.w});
#endif

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const bool CursorTrailExpanded = g_Config.m_BcCursorTrail != 0;
	const bool CursorTrailCustom = CursorTrailExpanded && g_Config.m_BcCursorTrailMode == 1;
	const float CursorTrailTargetHeight = 6.0f * (MarginSmall + LineSize) + (CursorTrailCustom ? MarginSmall + LineSize : 0.0f);
	const float CursorTrailExpandedHeight = BC_MODULE_REVEAL(CursorTrailExpanded, CursorTrailTargetHeight, Client()->RenderFrameTime());
	const float CursorTrailBlockHeight = 2.0f * LineSize + MarginSmall + CursorTrailExpandedHeight;
	CUIRect CursorTrailBlock;
	Column.HSplitTop(CursorTrailBlockHeight, &CursorTrailBlock, &Column);
	CUIRect CursorTrailBlockBg = CursorTrailBlock;
	CursorTrailBlockBg.w += BlockPadding;
	CursorTrailBlockBg.h += BlockPadding;
	CursorTrailBlockBg.x -= BlockPadding * 0.5f;
	CursorTrailBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&CursorTrailBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcCursorTrail, &CursorTrailBlockBg);
	MainView = CursorTrailBlock;
	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect CursorTrailTitleLabel, CursorTrailResetButton;
	Label.VSplitRight(LineSize + 8.0f, &CursorTrailTitleLabel, &CursorTrailResetButton);
	static CButtonContainer s_CursorTrailResetButton;
	if(Ui()->DoButton_FontIcon(&s_CursorTrailResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &CursorTrailResetButton, BUTTONFLAG_LEFT))
	{
		g_Config.m_BcCursorTrailMode = DefaultConfig::BcCursorTrailMode;
		g_Config.m_BcCursorTrailTrailImage[0] = '\0';
		g_Config.m_BcCursorTrailTrailSize = DefaultConfig::BcCursorTrailTrailSize;
		g_Config.m_BcCursorTrailNumberOfFrames = DefaultConfig::BcCursorTrailNumberOfFrames;
		g_Config.m_BcCursorTrailOpacity = DefaultConfig::BcCursorTrailOpacity;
		g_Config.m_BcCursorTrailSamplingFps = DefaultConfig::BcCursorTrailSamplingFps;
		g_Config.m_BcCursorTrailDisableMovement = DefaultConfig::BcCursorTrailDisableMovement;
		GameClient()->m_CursorTrail.Reload();
	}
	Ui()->DoLabel(&CursorTrailTitleLabel, BcLocalize("Cursor Trail"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCursorTrail, BcLocalize("Enable"), &g_Config.m_BcCursorTrail, &Content, LineSize);

	if(CursorTrailExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = CursorTrailExpandedHeight;
		Ui()->ClipEnable(&Visible);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		static CUi::SDropDownState s_CursorTrailModeState;
		static CScrollRegion s_CursorTrailModeScrollRegion;
		s_CursorTrailModeState.m_SelectionPopupContext.m_pScrollRegion = &s_CursorTrailModeScrollRegion;
		const char *apCursorTrailModes[] = {BcLocalize("Cursor"), BcLocalize("Custom")};
		CUIRect ModeLabel, ModeRow;
		Content.VSplitLeft(110.0f, &ModeLabel, &ModeRow);
		Ui()->DoLabel(&ModeLabel, BcLocalize("Mode"), 12.0f, TEXTALIGN_ML);
		g_Config.m_BcCursorTrailMode = Ui()->DoDropDown(&ModeRow, g_Config.m_BcCursorTrailMode, apCursorTrailModes, std::size(apCursorTrailModes), s_CursorTrailModeState);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcCursorTrailTrailSize, &g_Config.m_BcCursorTrailTrailSize, &Button, BcLocalize("Trail size"), 10, 100, &CUi::ms_LinearScrollbarScale, 0u, "%");
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcCursorTrailNumberOfFrames, &g_Config.m_BcCursorTrailNumberOfFrames, &Button, BcLocalize("Number of frames"), 1, 10);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcCursorTrailOpacity, &g_Config.m_BcCursorTrailOpacity, &Button, BcLocalize("Opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0u, "%");
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcCursorTrailSamplingFps, &g_Config.m_BcCursorTrailSamplingFps, &Button, BcLocalize("Sampling FPS"), 24, 120);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCursorTrailDisableMovement, BcLocalize("Disable movement"), &g_Config.m_BcCursorTrailDisableMovement, &Content, LineSize);
		if(CursorTrailCustom)
		{
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			struct SCursorTrailFileListContext
			{
				std::vector<std::string> *m_pLabels;
				std::vector<std::string> *m_pPaths;
			};
			auto CursorTrailFileListScan = [](const char *pName, int IsDir, int StorageType, void *pUser) {
				(void)StorageType;
				if(IsDir)
					return 0;
				const std::string Ext = MediaDecoder::ExtractExtensionLower(pName);
				if(Ext != "png" && Ext != "jpg" && Ext != "jpeg" && Ext != "webp" && Ext != "bmp" && Ext != "avif")
					return 0;
				auto *pContext = static_cast<SCursorTrailFileListContext *>(pUser);
				pContext->m_pLabels->emplace_back(pName);
				pContext->m_pPaths->emplace_back(std::string("BestClient/CTrails/") + pName);
				return 0;
			};
			Storage()->CreateFolder("BestClient", IStorage::TYPE_SAVE);
			Storage()->CreateFolder("BestClient/CTrails", IStorage::TYPE_SAVE);
			static std::vector<std::string> s_vCursorTrailFileLabels, s_vCursorTrailFilePaths;
			s_vCursorTrailFileLabels.clear();
			s_vCursorTrailFilePaths.clear();
			SCursorTrailFileListContext CursorTrailFileContext{&s_vCursorTrailFileLabels, &s_vCursorTrailFilePaths};
			Storage()->ListDirectory(IStorage::TYPE_SAVE, "BestClient/CTrails", CursorTrailFileListScan, &CursorTrailFileContext);
			std::vector<int> vSortedCursorTrailIndices(s_vCursorTrailFileLabels.size());
			for(size_t i = 0; i < vSortedCursorTrailIndices.size(); ++i)
				vSortedCursorTrailIndices[i] = (int)i;
			std::sort(vSortedCursorTrailIndices.begin(), vSortedCursorTrailIndices.end(), [&](int Left, int Right) {
				return str_comp_nocase(s_vCursorTrailFileLabels[Left].c_str(), s_vCursorTrailFileLabels[Right].c_str()) < 0;
			});
			static std::vector<std::string> s_vCursorTrailDropDownLabels;
			static std::vector<const char *> s_vCursorTrailDropDownLabelPtrs;
			s_vCursorTrailDropDownLabels.clear();
			s_vCursorTrailDropDownLabelPtrs.clear();
			for(int Index : vSortedCursorTrailIndices)
				s_vCursorTrailDropDownLabels.push_back(s_vCursorTrailFileLabels[Index]);
			for(const std::string &LabelString : s_vCursorTrailDropDownLabels)
				s_vCursorTrailDropDownLabelPtrs.push_back(LabelString.c_str());
			int SelectedCursorTrailFile = -1;
			for(size_t i = 0; i < vSortedCursorTrailIndices.size(); ++i)
				if(str_comp(g_Config.m_BcCursorTrailTrailImage, s_vCursorTrailFilePaths[vSortedCursorTrailIndices[i]].c_str()) == 0)
					SelectedCursorTrailFile = (int)i;
			CUIRect CursorTrailPathRow, CursorTrailFolderButton, CursorTrailReloadButton;
			MainView.HSplitTop(LineSize, &CursorTrailPathRow, &MainView);
			CursorTrailPathRow.VSplitRight(20.0f, &CursorTrailPathRow, &CursorTrailFolderButton);
			CursorTrailPathRow.VSplitRight(MarginSmall, &CursorTrailPathRow, nullptr);
			CursorTrailPathRow.VSplitRight(20.0f, &CursorTrailPathRow, &CursorTrailReloadButton);
			CursorTrailPathRow.VSplitRight(MarginSmall, &CursorTrailPathRow, nullptr);
			if(s_vCursorTrailDropDownLabelPtrs.empty())
			{
				static CButtonContainer s_CursorTrailEmptyButton;
				CUIRect CursorTrailPathLabel, CursorTrailEmptyRow;
				CursorTrailPathRow.VSplitLeft(110.0f, &CursorTrailPathLabel, &CursorTrailEmptyRow);
				Ui()->DoLabel(&CursorTrailPathLabel, BcLocalize("Trail image"), 12.0f, TEXTALIGN_ML);
				DoButton_Menu(&s_CursorTrailEmptyButton, BcLocalize("No images in CTrails folder"), -1, &CursorTrailEmptyRow);
			}
			else
			{
				static CUi::SDropDownState s_CursorTrailFileDropDownState;
				static CScrollRegion s_CursorTrailFileDropDownScrollRegion;
				s_CursorTrailFileDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_CursorTrailFileDropDownScrollRegion;
				CUIRect CursorTrailPathLabel, CursorTrailDropDown;
				CursorTrailPathRow.VSplitLeft(110.0f, &CursorTrailPathLabel, &CursorTrailDropDown);
				Ui()->DoLabel(&CursorTrailPathLabel, BcLocalize("Trail image"), 12.0f, TEXTALIGN_ML);
				const int NewSelectedCursorTrailFile = Ui()->DoDropDown(&CursorTrailDropDown, SelectedCursorTrailFile, s_vCursorTrailDropDownLabelPtrs.data(), s_vCursorTrailDropDownLabelPtrs.size(), s_CursorTrailFileDropDownState);
				if(NewSelectedCursorTrailFile != SelectedCursorTrailFile && NewSelectedCursorTrailFile >= 0 && NewSelectedCursorTrailFile < (int)vSortedCursorTrailIndices.size())
				{
					const int SortedIndex = vSortedCursorTrailIndices[NewSelectedCursorTrailFile];
					str_copy(g_Config.m_BcCursorTrailTrailImage, s_vCursorTrailFilePaths[SortedIndex].c_str(), sizeof(g_Config.m_BcCursorTrailTrailImage));
					GameClient()->m_CursorTrail.Reload();
				}
			}
			static CButtonContainer s_CursorTrailFolderButton, s_CursorTrailReloadButton;
			if(Ui()->DoButton_FontIcon(&s_CursorTrailReloadButton, FontIcon::ARROW_ROTATE_RIGHT, 0, &CursorTrailReloadButton, BUTTONFLAG_LEFT))
				GameClient()->m_CursorTrail.Reload();
			if(Ui()->DoButton_FontIcon(&s_CursorTrailFolderButton, FontIcon::FOLDER, 0, &CursorTrailFolderButton, BUTTONFLAG_LEFT))
			{
				Storage()->CreateFolder("BestClient", IStorage::TYPE_SAVE);
				Storage()->CreateFolder("BestClient/CTrails", IStorage::TYPE_SAVE);
				char aBuf[IO_MAX_PATH_LENGTH];
				Storage()->GetCompletePath(IStorage::TYPE_SAVE, "BestClient/CTrails", aBuf, sizeof(aBuf));
				Client()->ViewFile(aBuf);
			}
		}
		Ui()->ClipDisable();
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);
	RenderSettingsBestClientFx(Column, false);
	const float LeftColumnEndY = Column.y;

	CUIRect RightColumn = RightView;
	RightColumn.HSplitTop(10.0f, nullptr, &RightColumn);

	{
		auto &Titles = GameClient()->m_BestClient.Titles();
		const int Mode = g_Config.m_BcTitleAnimation;
		const int Count = Mode == 2 ? 0 : Mode < 2 ? 1 :
							     std::clamp(g_Config.m_BcTitleColorCount, 2, 4);
		const float Target = 3.0f * MarginSmall + (5 + (Mode != 0) + (Mode >= 3)) * LineSize + Count * 25.0f;
		const float Height = BC_MODULE_REVEAL(g_Config.m_BcTitles != 0, Target, Client()->RenderFrameTime());
		CUIRect Block, Row;
		RightColumn.HSplitTop(2 * LineSize + MarginSmall + Height, &Block, &RightColumn);
		CUIRect Background{Block.x - BlockPadding * 0.5f, Block.y - BlockPadding * 0.5f, Block.w + BlockPadding, Block.h + BlockPadding};
		BestClientUiTheme::DrawUiBlock(&Background, IGraphics::CORNER_ALL, 10.0f);
		BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcTitles, &Background);
		Block.HSplitTop(LineSize, &Label, &Block);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Label, MarginSmall);
		if(Titles.IsDeveloper())
		{
			CUIRect Crown;
			Label.VSplitLeft(LineSize, &Crown, &Label);
			Label.VSplitLeft(MarginSmall, nullptr, &Label);
			BestClientRenderIndicatorIcon(Graphics(), Crown, true);
		}
		Ui()->DoLabel(&Label, BcLocalize("Animated Titles"), HeadlineFontSize, TEXTALIGN_ML);
		Block.HSplitTop(MarginSmall, nullptr, &Block);
		Block.HSplitTop(LineSize, &Row, &Block);
		if(DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcTitles, BcLocalize("Enable"), &g_Config.m_BcTitles, &Row, LineSize))
			Ui()->ClosePopupMenus();
		Ui()->DoToolTip(&g_Config.m_BcTitles, &Row, BcLocalize("Shares the game server address to show titles. A non-empty title also shares your nickname, slot and title style."), 360.0f);
		if(Height > 0.5f)
		{
			Ui()->ClipEnable(&Block);
			Block.h = Target;
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			Block.HSplitTop(LineSize, &Row, &Block);
			Row.VSplitLeft(Row.w * 0.35f, &Label, &Row);
			Ui()->DoLabel(&Label, BcLocalize("Title"), 13.0f, TEXTALIGN_ML);
			static CLineInput s_TitleInput;
			const size_t MaxChars = Titles.IsDeveloper() ? 128 : 16;
			if(s_TitleInput.GetMaxChars() != MaxChars)
				s_TitleInput.SetBuffer(nullptr, 0, 0);
			s_TitleInput.SetBuffer(g_Config.m_BcTitleText, sizeof(g_Config.m_BcTitleText), MaxChars);
			BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcTitleText, &Row);
			Ui()->DoEditBox(&s_TitleInput, &Row, 13.0f);
			Block.HSplitTop(LineSize, &Row, &Block);
			const char *pStatus = Titles.StatusText();
			static const char *s_pPreviousStatus = nullptr;
			static float s_StatusAlpha = 0.0f;
			if(pStatus != s_pPreviousStatus)
			{
				s_pPreviousStatus = pStatus;
				s_StatusAlpha = 0.0f;
			}
			s_StatusAlpha = std::min(1.0f, s_StatusAlpha + Client()->RenderFrameTime() * 6.0f);
			TextRender()->TextColor(Titles.HasError() ? ColorRGBA(1.0f, 0.48f, 0.45f, s_StatusAlpha) : ColorRGBA(0.75f, 0.9f, 1.0f, s_StatusAlpha));
			Ui()->DoLabel(&Row, pStatus, 12.0f, TEXTALIGN_ML);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			Block.HSplitTop(LineSize, &Row, &Block);
			Row.VSplitLeft(Row.w * 0.35f, &Label, &Row);
			Ui()->DoLabel(&Label, BcLocalize("Animation"), 13.0f, TEXTALIGN_ML);
			static CUi::SDropDownState s_Mode;
			static CScrollRegion s_ModeScroll;
			s_Mode.m_SelectionPopupContext.m_pScrollRegion = &s_ModeScroll;
			const char *apModes[] = {BcLocalize("Static"), BcLocalize("Pulse"), BcLocalize("RGB"), BcLocalize("Gradient"), BcLocalize("Wave")};
			BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcTitleAnimation, &Row);
			const int Choice = Ui()->DoDropDown(&Row, Mode, apModes, 5, s_Mode);
			if(Choice >= 0 && Choice < 5)
				g_Config.m_BcTitleAnimation = Choice;
			if(Mode != 0)
			{
				Block.HSplitTop(LineSize, &Row, &Block);
				Ui()->DoScrollbarOption(&g_Config.m_BcTitleSpeed, &g_Config.m_BcTitleSpeed, &Row, BcLocalize("Speed"), 1, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
			}
			if(Mode >= 3)
			{
				Block.HSplitTop(LineSize, &Row, &Block);
				Ui()->DoScrollbarOption(&g_Config.m_BcTitleColorCount, &g_Config.m_BcTitleColorCount, &Row, BcLocalize("Color count"), 2, 4);
			}
			static CButtonContainer s_aColors[4];
			unsigned *apColors[] = {&g_Config.m_BcTitleColor1, &g_Config.m_BcTitleColor2, &g_Config.m_BcTitleColor3, &g_Config.m_BcTitleColor4};
			const unsigned aDefaults[] = {DefaultConfig::BcTitleColor1, DefaultConfig::BcTitleColor2, DefaultConfig::BcTitleColor3, DefaultConfig::BcTitleColor4};
			const char *apLabels[] = {BcLocalize("Color 1"), BcLocalize("Color 2"), BcLocalize("Color 3"), BcLocalize("Color 4")};
			for(int i = 0; i < Count; ++i)
				DoLine_ColorPicker(&s_aColors[i], 25.0f, 13.0f, 0.0f, &Block, apLabels[i], apColors[i], color_cast<ColorRGBA>(ColorHSLA(aDefaults[i])), false);
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			Block.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.18f), IGraphics::CORNER_ALL, 6.0f);
			Block.HSplitTop(LineSize, &Row, &Block);
			const int Id = GameClient()->m_Snap.m_LocalClientId;
			const char *pName = Id >= 0 && Id < MAX_CLIENTS ? GameClient()->m_aClients[Id].m_aName : g_Config.m_PlayerName;
			Ui()->DoLabel(&Row, pName[0] ? pName : "BestClient", 15.0f, TEXTALIGN_MC);
			Titles.Preview(*GameClient(), Block);
			Ui()->ClipDisable();
		}
	}
	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	{
		CUIRect Block, Row;
		const bool Enabled = g_Config.m_BcAnimatedSkin != 0;
		const float ExpandedTargetHeight = MarginSmall + ANIMATED_SKIN_SETTINGS_HEIGHT;
		const float ExpandedHeight = BC_MODULE_REVEAL(Enabled, ExpandedTargetHeight, Client()->RenderFrameTime());
		RightColumn.HSplitTop(2.0f * LineSize + MarginSmall + ExpandedHeight, &Block, &RightColumn);
		CUIRect Background{Block.x - BlockPadding * 0.5f, Block.y - BlockPadding * 0.5f, Block.w + BlockPadding, Block.h + BlockPadding};
		BestClientUiTheme::DrawUiBlock(&Background, IGraphics::CORNER_ALL, 10.0f);
		BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcAnimatedSkin, &Background);

		auto &Media = GameClient()->m_BestClient.AnimatedSkin();
		Block.HSplitTop(LineSize, &Label, &Block);
		CUIRect Reset;
		Label.VSplitRight(LineSize + 8.0f, &Label, &Reset);
		Label.VSplitRight(2.0f, &Label, nullptr);
		static CButtonContainer s_ResetPlacement;
		if(Ui()->DoButton_FontIcon(&s_ResetPlacement, FontIcon::ARROW_ROTATE_LEFT, 0, &Reset, BUTTONFLAG_LEFT))
		{
			CAnimatedSkin::SPlacement Placement;
			Placement.m_Eyes = Media.Placement().m_Eyes;
			Media.SetPlacement(Placement);
		}
		Ui()->DoToolTip(&s_ResetPlacement, &Reset, BcLocalize("Reset placement"));
		Ui()->DoLabel(&Label, BcLocalize("Animated Skin"), HeadlineFontSize, TEXTALIGN_ML);
		Block.HSplitTop(MarginSmall, nullptr, &Block);
		Block.HSplitTop(LineSize, &Row, &Block);
		if(DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcAnimatedSkin, BcLocalize("Enable"), &g_Config.m_BcAnimatedSkin, &Row, LineSize))
			Ui()->ClosePopupMenus();

		static bool s_FilesListed = false;
		if(!g_Config.m_BcAnimatedSkin)
			s_FilesListed = false;
		else if(!s_FilesListed)
		{
			Media.RefreshFiles(false);
			s_FilesListed = true;
		}
		if(ExpandedHeight > 0.5f)
		{
			Ui()->ClipEnable(&Block);
			Block.h = ExpandedTargetHeight;
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			RenderAnimatedSkinSettings(Block);
			Ui()->ClipDisable();
		}
	}
	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	{
		static int s_Profile = 0;
		static float s_aRevealPhase[2] = {};
		const bool EnchantmentEnabled = g_Config.m_BcEnchantment != 0;
		static float s_GlobalRevealPhase = 0.0f;
		const int Profile = s_Profile;
		const bool Weapon = Profile == 1;
		int &Enabled = Weapon ? g_Config.m_BcEnchantmentWeapon : g_Config.m_BcEnchantmentSkin;
		const float ChoiceHeight = LineSize + 2.0f;
		const float PickerHeight = 25.0f;
		const float SettingsHeight = 2 * ChoiceHeight + 5 * LineSize + 4 * MarginSmall + PickerHeight;
		const float VisibleHeight = BCUiAnimations::ModuleReveal(s_aRevealPhase[Profile], Enabled, SettingsHeight, Client()->RenderFrameTime());
		const float ProfileHeight = MarginSmall + ChoiceHeight + LineSize + VisibleHeight;
		const float VisibleProfileHeight = BCUiAnimations::ModuleReveal(s_GlobalRevealPhase, EnchantmentEnabled, ProfileHeight, Client()->RenderFrameTime());
		const float Height = 2 * LineSize + MarginSmall + VisibleProfileHeight;
		CUIRect Block;
		RightColumn.HSplitTop(Height, &Block, &RightColumn);
		RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);
		CUIRect Background;
		Block.Margin(-BlockPadding * 0.5f, &Background);
		BestClientUiTheme::DrawUiBlock(&Background, IGraphics::CORNER_ALL, 10.0f);
		BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcEnchantment, &Background);
		Block.HSplitTop(LineSize, &Label, &Block);
		CUIRect Reset;
		Label.VSplitRight(LineSize + 8.0f, &Label, &Reset);
		Label.VSplitRight(2.0f, &Label, nullptr);
		Ui()->DoLabel(&Label, BcLocalize("Enchantment"), HeadlineFontSize, TEXTALIGN_ML);

		int &Players = Weapon ? g_Config.m_BcEnchantmentWeaponPlayers : g_Config.m_BcEnchantmentPlayers;
		int &Pattern = Weapon ? g_Config.m_BcEnchantmentWeaponPattern : g_Config.m_BcEnchantmentPattern;
		unsigned &Color = Weapon ? g_Config.m_BcEnchantmentWeaponColor : g_Config.m_BcEnchantmentColor;
		int &Density = Weapon ? g_Config.m_BcEnchantmentWeaponDensity : g_Config.m_BcEnchantmentDensity;
		int &Angle = Weapon ? g_Config.m_BcEnchantmentWeaponAngle : g_Config.m_BcEnchantmentAngle;
		int &Size = Weapon ? g_Config.m_BcEnchantmentWeaponSize : g_Config.m_BcEnchantmentSize;
		int &Speed = Weapon ? g_Config.m_BcEnchantmentWeaponSpeed : g_Config.m_BcEnchantmentSpeed;
		int &Blur = Weapon ? g_Config.m_BcEnchantmentWeaponBlur : g_Config.m_BcEnchantmentBlur;
		static CButtonContainer s_ResetAppearance;
		const bool ResetClicked = Ui()->DoButton_FontIcon(&s_ResetAppearance, FontIcon::ARROW_ROTATE_LEFT, 0, &Reset, BUTTONFLAG_LEFT);
		Ui()->DoToolTip(&s_ResetAppearance, &Reset, BcLocalize("Reset to defaults"));

		Block.HSplitTop(MarginSmall, nullptr, &Block);
		if(DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcEnchantment, BcLocalize("Enable"), &g_Config.m_BcEnchantment, &Block, LineSize))
			Ui()->ClosePopupMenus();
		if(VisibleProfileHeight > 0.5f)
		{
			Ui()->ClipEnable(&Block);
			Block.h = ProfileHeight;
			const auto DrawChoices = [&](CUIRect Row, CButtonContainer *pButtons, const char *const *ppNames, int Count, int &Selected) {
				const float Spacing = 2.0f;
				const float Width = (Row.w - (Count - 1) * Spacing) / Count;
				for(int i = 0; i < Count; ++i)
				{
					CUIRect Choice = Row;
					Choice.x += i * (Width + Spacing);
					Choice.w = Width;
					Choice.HMargin(1.0f, &Choice);
					const int Corners = i == 0 ? IGraphics::CORNER_L : i == Count - 1 ? IGraphics::CORNER_R :
													    IGraphics::CORNER_NONE;
					if(DoButton_Menu(&pButtons[i], ppNames[i], Selected == i, &Choice, BUTTONFLAG_LEFT, nullptr, Corners, 5.0f, 0.0f))
						Selected = i;
				}
			};

			static CButtonContainer s_aProfiles[2];
			const char *apProfiles[] = {BcLocalize("Skins"), BcLocalize("Weapons")};
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			CUIRect ProfileRow;
			Block.HSplitTop(ChoiceHeight, &ProfileRow, &Block);
			DrawChoices(ProfileRow, s_aProfiles, apProfiles, std::size(apProfiles), s_Profile);
			if(DoButton_CheckBoxAutoVMarginAndSet(&Enabled, Weapon ? BcLocalize("Enchant weapon") : BcLocalize("Enchant skin"), &Enabled, &Block, LineSize))
				Ui()->ClosePopupMenus();

			if(VisibleHeight > 0.5f)
			{
				Ui()->ClipEnable(&Block);
				Block.h = SettingsHeight;
				Block.HSplitTop(MarginSmall, nullptr, &Block);
				const auto DrawChoiceRow = [&](CButtonContainer *pButtons, const char *const *ppNames, int Count, int &Selected) {
					CUIRect Row;
					Block.HSplitTop(ChoiceHeight, &Row, &Block);
					DrawChoices(Row, pButtons, ppNames, Count, Selected);
				};

				static CButtonContainer s_aaTargets[2][3];
				const char *apTargets[] = {Localize("Me", "Enchantment"), Localize("Others", "Enchantment"), Localize("All", "Enchantment")};
				Block.HSplitTop(MarginSmall, nullptr, &Block);
				DrawChoiceRow(s_aaTargets[Profile], apTargets, std::size(apTargets), Players);
				static CButtonContainer s_aaPatterns[2][4];
				const char *apPatterns[] = {BcLocalize("Classic"), BcLocalize("Stripes"), BcLocalize("Waves"), BcLocalize("Sparks")};
				Block.HSplitTop(MarginSmall, nullptr, &Block);
				DrawChoiceRow(s_aaPatterns[Profile], apPatterns, std::size(apPatterns), Pattern);

				static CButtonContainer s_aGlintColor[2];
				Block.HSplitTop(MarginSmall, nullptr, &Block);
				DoLine_ColorPicker(&s_aGlintColor[Profile], 25.0f, 13.0f, 0.0f, &Block, BcLocalize("Glint color"), &Color, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::BcEnchantmentColor, true)), false, nullptr, true);
				Block.HSplitTop(LineSize, &Button, &Block);
				Ui()->DoScrollbarOption(&Density, &Density, &Button, BcLocalize("Pattern density"), 1, 4);
				Block.HSplitTop(LineSize, &Button, &Block);
				Ui()->DoScrollbarOption(&Angle, &Angle, &Button, BcLocalize("Pattern angle"), 0, 180, &CUi::ms_LinearScrollbarScale, 0, "°");
				Block.HSplitTop(LineSize, &Button, &Block);
				Ui()->DoScrollbarOption(&Size, &Size, &Button, BcLocalize("Pattern size"), 50, 180, &CUi::ms_LinearScrollbarScale, 0, "%");
				Block.HSplitTop(LineSize, &Button, &Block);
				Ui()->DoScrollbarOption(&Speed, &Speed, &Button, BcLocalize("Glint speed"), 0, 200, &CUi::ms_LinearScrollbarScale, 0, "%");
				Block.HSplitTop(LineSize, &Button, &Block);
				Ui()->DoScrollbarOption(&Blur, &Blur, &Button, BcLocalize("Glint blur"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
				Ui()->ClipDisable();
			}
			Ui()->ClipDisable();
		}
		if(ResetClicked)
		{
			constexpr int aEnabledDefaults[] = {DefaultConfig::BcEnchantmentSkin, DefaultConfig::BcEnchantmentWeapon};
			Enabled = aEnabledDefaults[Weapon];
			Players = DefaultConfig::BcEnchantmentPlayers;
			Color = DefaultConfig::BcEnchantmentColor;
			Pattern = DefaultConfig::BcEnchantmentPattern;
			Density = DefaultConfig::BcEnchantmentDensity;
			Angle = DefaultConfig::BcEnchantmentAngle;
			Size = DefaultConfig::BcEnchantmentSize;
			Speed = DefaultConfig::BcEnchantmentSpeed;
			Blur = DefaultConfig::BcEnchantmentBlur;
			Ui()->ClosePopupMenus();
		}
	}

	const bool NewUiExpanded = g_Config.m_BcMenuUiStyle != 0;
	const bool TabOptionExpanded = NewUiExpanded && g_Config.m_BcMenuUiNewTabOption != 0;
	const float ColorPickerLineSize = 25.0f;
	const float ColorPickerSpacing = 5.0f;
	const float NewUiHeaderHeight = LineSize + MarginSmall + LineSize;
	const float NewUiExpandedTargetHeight = 5.0f * (MarginSmall + LineSize) + (TabOptionExpanded ? (MarginSmall + LineSize) : 0.0f);
	const float NewUiExpandedHeight = BC_MODULE_REVEAL(NewUiExpanded, NewUiExpandedTargetHeight, Client()->RenderFrameTime());
	const float NewUiBlockHeight = NewUiHeaderHeight + NewUiExpandedHeight;
	CUIRect NewUiBlock;
	RightColumn.HSplitTop(NewUiBlockHeight, &NewUiBlock, &RightColumn);

	CUIRect NewUiBlockBg = NewUiBlock;
	NewUiBlockBg.w += BlockPadding;
	NewUiBlockBg.h += BlockPadding;
	NewUiBlockBg.x -= BlockPadding * 0.5f;
	NewUiBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&NewUiBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcMenuUiStyle, &NewUiBlockBg);

	MainView = NewUiBlock;
	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect NewUiTitleLabel, NewUiResetButton;
	Label.VSplitRight(LineSize + 8.0f, &NewUiTitleLabel, &NewUiResetButton);
	static CButtonContainer s_NewUiResetButton;
	const bool NewUiResetClicked = Ui()->DoButton_FontIcon(&s_NewUiResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &NewUiResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_NewUiResetButton, &NewUiResetButton, BcLocalize("Reset to defaults"));
	if(NewUiResetClicked)
	{
		g_Config.m_BcMenuUiStyle = 0;
		g_Config.m_BcMenuUiNewCheckbox = 1;
		g_Config.m_BcMenuUiNewScrollbar = 1;
		g_Config.m_BcMenuUiNewTabOption = DefaultConfig::BcMenuUiNewTabOption;
		g_Config.m_BcMenuUiTabSide = 1;
		g_Config.m_BcMenuUiNewColorPicker = 1;
		g_Config.m_BcMenuUiBetterFont = 0;
		BestClientRefreshMenuFont(GameClient());
	}
	NewUiTitleLabel.VSplitRight(MarginSmall, &NewUiTitleLabel, nullptr);
	Ui()->DoLabel(&NewUiTitleLabel, BcLocalize("Better UI"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	const int BetterUiOld = g_Config.m_BcMenuUiStyle;
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMenuUiStyle, BcLocalize("Enable"), &g_Config.m_BcMenuUiStyle, &Content, LineSize);
	if(BetterUiOld != g_Config.m_BcMenuUiStyle)
	{
		g_Config.m_BcMenuUiBetterFont = g_Config.m_BcMenuUiStyle != 0 ? 1 : 0;
		BestClientRefreshMenuFont(GameClient());
	}

	if(NewUiExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = NewUiExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMenuUiNewCheckbox, BcLocalize("Better checkbox"), &g_Config.m_BcMenuUiNewCheckbox, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMenuUiNewScrollbar, BcLocalize("Better scrollbar"), &g_Config.m_BcMenuUiNewScrollbar, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMenuUiNewTabOption, BcLocalize("Better tab option"), &g_Config.m_BcMenuUiNewTabOption, &Content, LineSize);

		if(TabOptionExpanded)
		{
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			MainView.HSplitTop(LineSize, &Button, &MainView);
			static CButtonContainer s_TabSideLeft;
			static CButtonContainer s_TabSideRight;
			CUIRect LeftSideButton, RightSideButton;
			Button.VSplitMid(&LeftSideButton, &RightSideButton, 2.0f);
			LeftSideButton.HMargin(2.0f, &LeftSideButton);
			RightSideButton.HMargin(2.0f, &RightSideButton);
			if(DoButton_Menu(&s_TabSideLeft, BcLocalize("Left"), g_Config.m_BcMenuUiTabSide == 0, &LeftSideButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
				g_Config.m_BcMenuUiTabSide = 0;
			if(DoButton_Menu(&s_TabSideRight, BcLocalize("Right"), g_Config.m_BcMenuUiTabSide == 1, &RightSideButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
				g_Config.m_BcMenuUiTabSide = 1;
		}

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMenuUiNewColorPicker, BcLocalize("Better color picker"), &g_Config.m_BcMenuUiNewColorPicker, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		const int BetterFontOld = g_Config.m_BcMenuUiBetterFont;
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMenuUiBetterFont, BcLocalize("Better font"), &g_Config.m_BcMenuUiBetterFont, &Content, LineSize);
		if(BetterFontOld != g_Config.m_BcMenuUiBetterFont)
			BestClientRefreshMenuFont(GameClient());

		Ui()->ClipDisable();
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const bool UiThemesExpanded = g_Config.m_BcUiThemes != 0;
	const float UiThemesHeaderHeight = LineSize + 2.0f * (MarginSmall + LineSize);
	const float UiThemesBackgroundHeight = MarginSmall + LineSize + (g_Config.m_BcCustomUiBackground ? (ColorPickerSpacing + ColorPickerLineSize) : 0.0f);
	const float UiThemesExportImportHeight = MarginSmall + LineSize;
	float UiThemesCustomHeight = 0.0f;
	if(UiThemesExpanded)
	{
		g_Config.m_BcUiThemeElement = std::clamp(g_Config.m_BcUiThemeElement, 0, BestClientUiTheme::UI_THEME_ELEM_NUM - 1);
		const int Elem = g_Config.m_BcUiThemeElement;
		const int aEnabled[] = {
			g_Config.m_BcCustomUiText, g_Config.m_BcCustomUiCheckbox, g_Config.m_BcCustomUiScrollbar, g_Config.m_BcCustomUiButton,
			g_Config.m_BcCustomUiDropdown, g_Config.m_BcCustomUiEditBox, g_Config.m_BcCustomUiBlock, g_Config.m_BcCustomUiMainPanel,
			g_Config.m_BcCustomUiNavTab, g_Config.m_BcCustomUiBadge, g_Config.m_BcCustomUiBind};
		const int aGradient[] = {
			g_Config.m_BcCustomUiTextGradient, g_Config.m_BcCustomUiCheckboxGradient, g_Config.m_BcCustomUiScrollbarGradient, g_Config.m_BcCustomUiButtonGradient,
			g_Config.m_BcCustomUiDropdownGradient, g_Config.m_BcCustomUiEditBoxGradient, g_Config.m_BcCustomUiBlockGradient, g_Config.m_BcCustomUiMainPanelGradient,
			g_Config.m_BcCustomUiNavTabGradient, g_Config.m_BcCustomUiBadgeGradient, g_Config.m_BcCustomUiBindGradient};
		const int aUseAccent[] = {
			g_Config.m_BcCustomUiTextUseAccent, g_Config.m_BcCustomUiCheckboxUseAccent, g_Config.m_BcCustomUiScrollbarUseAccent, g_Config.m_BcCustomUiButtonUseAccent,
			g_Config.m_BcCustomUiDropdownUseAccent, g_Config.m_BcCustomUiEditBoxUseAccent, g_Config.m_BcCustomUiBlockUseAccent, g_Config.m_BcCustomUiMainPanelUseAccent,
			g_Config.m_BcCustomUiNavTabUseAccent, g_Config.m_BcCustomUiBadgeUseAccent, g_Config.m_BcCustomUiBindUseAccent};
		UiThemesCustomHeight = MarginSmall + LineSize;
		UiThemesCustomHeight += MarginSmall + (aEnabled[Elem] ? ColorPickerLineSize : LineSize);
		if(aEnabled[Elem])
		{
			UiThemesCustomHeight += MarginSmall + (aGradient[Elem] ? ColorPickerLineSize : LineSize);
			if(aGradient[Elem])
				UiThemesCustomHeight += MarginSmall + LineSize;
			UiThemesCustomHeight += MarginSmall + (aUseAccent[Elem] ? ColorPickerLineSize : LineSize);
			if(Elem == BestClientUiTheme::UI_THEME_ELEM_BLOCK || Elem == BestClientUiTheme::UI_THEME_ELEM_PANEL || Elem == BestClientUiTheme::UI_THEME_ELEM_NAV)
				UiThemesCustomHeight += MarginSmall + LineSize;
		}
	}
	const float UiThemesExpandedTargetHeight = UiThemesCustomHeight + UiThemesBackgroundHeight + UiThemesExportImportHeight;
	const float UiThemesExpandedHeight = BC_MODULE_REVEAL(UiThemesExpanded, UiThemesExpandedTargetHeight, Client()->RenderFrameTime());
	const float UiThemesBlockHeight = UiThemesHeaderHeight + UiThemesExpandedHeight;
	CUIRect UiThemesBlock;
	RightColumn.HSplitTop(UiThemesBlockHeight, &UiThemesBlock, &RightColumn);

	CUIRect UiThemesBlockBg = UiThemesBlock;
	UiThemesBlockBg.w += BlockPadding;
	UiThemesBlockBg.h += BlockPadding;
	UiThemesBlockBg.x -= BlockPadding * 0.5f;
	UiThemesBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&UiThemesBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcUiThemes, &UiThemesBlockBg);

	MainView = UiThemesBlock;
	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect UiThemesTitleLabel, UiThemesResetButton;
	Label.VSplitRight(LineSize + 8.0f, &UiThemesTitleLabel, &UiThemesResetButton);
	static CButtonContainer s_UiThemesResetButton;
	const bool UiThemesResetClicked = Ui()->DoButton_FontIcon(&s_UiThemesResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &UiThemesResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_UiThemesResetButton, &UiThemesResetButton, BcLocalize("Reset to defaults"));
	if(UiThemesResetClicked)
	{
		g_Config.m_BcUiThemeElement = DefaultConfig::BcUiThemeElement;
		BcUiThemeApplyDefaults();
		g_Config.m_UiColor = DefaultConfig::UiColor;
	}
	UiThemesTitleLabel.VSplitRight(MarginSmall, &UiThemesTitleLabel, nullptr);
	Ui()->DoLabel(&UiThemesTitleLabel, BcLocalize("UI Themes"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcUiThemes, BcLocalize("Enable"), &g_Config.m_BcUiThemes, &Content, LineSize);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSeasonalDecorations, BcLocalize("Seasonal decorations"), &g_Config.m_BcSeasonalDecorations, &Content, LineSize);

	if(UiThemesExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = UiThemesExpandedHeight;
		Ui()->ClipEnable(&Visible);

		int *apEnable[] = {
			&g_Config.m_BcCustomUiText, &g_Config.m_BcCustomUiCheckbox, &g_Config.m_BcCustomUiScrollbar, &g_Config.m_BcCustomUiButton,
			&g_Config.m_BcCustomUiDropdown, &g_Config.m_BcCustomUiEditBox, &g_Config.m_BcCustomUiBlock, &g_Config.m_BcCustomUiMainPanel,
			&g_Config.m_BcCustomUiNavTab, &g_Config.m_BcCustomUiBadge, &g_Config.m_BcCustomUiBind};
		unsigned *apColor[] = {
			&g_Config.m_BcCustomUiTextColor, &g_Config.m_BcCustomUiCheckboxColor, &g_Config.m_BcCustomUiScrollbarColor, &g_Config.m_BcCustomUiButtonColor,
			&g_Config.m_BcCustomUiDropdownColor, &g_Config.m_BcCustomUiEditBoxColor, &g_Config.m_BcCustomUiBlockColor, &g_Config.m_BcCustomUiMainPanelColor,
			&g_Config.m_BcCustomUiNavTabColor, &g_Config.m_BcCustomUiBadgeColor, &g_Config.m_BcCustomUiBindColor};
		int *apGradient[] = {
			&g_Config.m_BcCustomUiTextGradient, &g_Config.m_BcCustomUiCheckboxGradient, &g_Config.m_BcCustomUiScrollbarGradient, &g_Config.m_BcCustomUiButtonGradient,
			&g_Config.m_BcCustomUiDropdownGradient, &g_Config.m_BcCustomUiEditBoxGradient, &g_Config.m_BcCustomUiBlockGradient, &g_Config.m_BcCustomUiMainPanelGradient,
			&g_Config.m_BcCustomUiNavTabGradient, &g_Config.m_BcCustomUiBadgeGradient, &g_Config.m_BcCustomUiBindGradient};
		unsigned *apGradientColor[] = {
			&g_Config.m_BcCustomUiTextGradientColor, &g_Config.m_BcCustomUiCheckboxGradientColor, &g_Config.m_BcCustomUiScrollbarGradientColor, &g_Config.m_BcCustomUiButtonGradientColor,
			&g_Config.m_BcCustomUiDropdownGradientColor, &g_Config.m_BcCustomUiEditBoxGradientColor, &g_Config.m_BcCustomUiBlockGradientColor, &g_Config.m_BcCustomUiMainPanelGradientColor,
			&g_Config.m_BcCustomUiNavTabGradientColor, &g_Config.m_BcCustomUiBadgeGradientColor, &g_Config.m_BcCustomUiBindGradientColor};
		int *apAnimate[] = {
			&g_Config.m_BcCustomUiTextAnimateSpeed, &g_Config.m_BcCustomUiCheckboxAnimateSpeed, &g_Config.m_BcCustomUiScrollbarAnimateSpeed, &g_Config.m_BcCustomUiButtonAnimateSpeed,
			&g_Config.m_BcCustomUiDropdownAnimateSpeed, &g_Config.m_BcCustomUiEditBoxAnimateSpeed, &g_Config.m_BcCustomUiBlockAnimateSpeed, &g_Config.m_BcCustomUiMainPanelAnimateSpeed,
			&g_Config.m_BcCustomUiNavTabAnimateSpeed, &g_Config.m_BcCustomUiBadgeAnimateSpeed, &g_Config.m_BcCustomUiBindAnimateSpeed};
		int *apUseAccent[] = {
			&g_Config.m_BcCustomUiTextUseAccent, &g_Config.m_BcCustomUiCheckboxUseAccent, &g_Config.m_BcCustomUiScrollbarUseAccent, &g_Config.m_BcCustomUiButtonUseAccent,
			&g_Config.m_BcCustomUiDropdownUseAccent, &g_Config.m_BcCustomUiEditBoxUseAccent, &g_Config.m_BcCustomUiBlockUseAccent, &g_Config.m_BcCustomUiMainPanelUseAccent,
			&g_Config.m_BcCustomUiNavTabUseAccent, &g_Config.m_BcCustomUiBadgeUseAccent, &g_Config.m_BcCustomUiBindUseAccent};
		unsigned *apAccentColor[] = {
			&g_Config.m_BcCustomUiTextAccentColor, &g_Config.m_BcCustomUiCheckboxAccentColor, &g_Config.m_BcCustomUiScrollbarAccentColor, &g_Config.m_BcCustomUiButtonAccentColor,
			&g_Config.m_BcCustomUiDropdownAccentColor, &g_Config.m_BcCustomUiEditBoxAccentColor, &g_Config.m_BcCustomUiBlockAccentColor, &g_Config.m_BcCustomUiMainPanelAccentColor,
			&g_Config.m_BcCustomUiNavTabAccentColor, &g_Config.m_BcCustomUiBadgeAccentColor, &g_Config.m_BcCustomUiBindAccentColor};
		const ColorRGBA aDefaults[] = {
			ColorRGBA(1, 1, 1, 1), ColorRGBA(1, 1, 1, 1), ColorRGBA(1, 1, 1, 1), ColorRGBA(1, 1, 1, 1),
			ColorRGBA(1, 1, 1, 1), ColorRGBA(1, 1, 1, 1), ColorRGBA(0, 0, 0, 1), ColorRGBA(0, 0, 0, 1),
			ColorRGBA(0, 0, 0, 1), ColorRGBA(1, 1, 1, 1), ColorRGBA(1, 1, 1, 1)};

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		const char *apUiThemeElements[] = {
			BcLocalize("Text"), BcLocalize("Checkbox"), BcLocalize("Scrollbar"), BcLocalize("Button"), BcLocalize("Droplist"),
			BcLocalize("Input field"), BcLocalize("Function block"), BcLocalize("UI background"), BcLocalize("Settings tabs"),
			BcLocalize("Badge"), BcLocalize("Binds")};
		static CUi::SDropDownState s_UiThemeElementDropDownState;
		static CScrollRegion s_UiThemeElementDropDownScrollRegion;
		s_UiThemeElementDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_UiThemeElementDropDownScrollRegion;
		g_Config.m_BcUiThemeElement = Ui()->DoDropDown(&Content, g_Config.m_BcUiThemeElement, apUiThemeElements, (int)std::size(apUiThemeElements), s_UiThemeElementDropDownState);
		g_Config.m_BcUiThemeElement = std::clamp(g_Config.m_BcUiThemeElement, 0, BestClientUiTheme::UI_THEME_ELEM_NUM - 1);
		const int Elem = g_Config.m_BcUiThemeElement;

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		{
			const float EnableRowH = *apEnable[Elem] ? ColorPickerLineSize : LineSize;
			MainView.HSplitTop(EnableRowH, &Content, &MainView);
			CUIRect CheckArea, ColorPicker;
			Content.VSplitRight(*apEnable[Elem] ? ColorPickerLineSize : 0.0f, &CheckArea, &ColorPicker);
			CUIRect CheckLine = CheckArea;
			CheckLine.HMargin((CheckArea.h - LineSize) * 0.5f, &CheckLine);
			DoButton_CheckBoxAutoVMarginAndSet(apEnable[Elem], BcLocalize("Enable for selected element"), apEnable[Elem], &CheckLine, LineSize);
			if(*apEnable[Elem])
			{
				DoButton_ColorPicker(&ColorPicker, apColor[Elem], true, aDefaults[Elem], true);
				BestClientSettingsSearch::DrawItemHighlight(apColor[Elem], &ColorPicker);
			}
		}

		if(*apEnable[Elem])
		{
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			{
				const float GradientRowH = *apGradient[Elem] ? ColorPickerLineSize : LineSize;
				MainView.HSplitTop(GradientRowH, &Content, &MainView);
				CUIRect CheckArea, GradientPicker;
				Content.VSplitRight(*apGradient[Elem] ? ColorPickerLineSize : 0.0f, &CheckArea, &GradientPicker);
				CUIRect CheckLine = CheckArea;
				CheckLine.HMargin((CheckArea.h - LineSize) * 0.5f, &CheckLine);
				const int PrevGradient = *apGradient[Elem];
				DoButton_CheckBoxAutoVMarginAndSet(apGradient[Elem], BcLocalize("Gradient"), apGradient[Elem], &CheckLine, LineSize);
				if(PrevGradient == 0 && *apGradient[Elem] != 0)
					*apGradientColor[Elem] = BestClientUiTheme::DarkenConfigColor(*apColor[Elem]);
				if(*apGradient[Elem])
				{
					DoButton_ColorPicker(&GradientPicker, apGradientColor[Elem], true, aDefaults[Elem], true);
					BestClientSettingsSearch::DrawItemHighlight(apGradientColor[Elem], &GradientPicker);
				}
			}

			if(*apGradient[Elem])
			{
				MainView.HSplitTop(MarginSmall, nullptr, &MainView);
				MainView.HSplitTop(LineSize, &Button, &MainView);
				Ui()->DoScrollbarOption(apAnimate[Elem], apAnimate[Elem], &Button, BcLocalize("Animate speed"), 0, 100, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_DELAYUPDATE, "%");
			}

			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			{
				const float AccentRowH = *apUseAccent[Elem] ? ColorPickerLineSize : LineSize;
				MainView.HSplitTop(AccentRowH, &Content, &MainView);
				CUIRect CheckArea, AccentPicker;
				Content.VSplitRight(*apUseAccent[Elem] ? ColorPickerLineSize : 0.0f, &CheckArea, &AccentPicker);
				CUIRect CheckLine = CheckArea;
				CheckLine.HMargin((CheckArea.h - LineSize) * 0.5f, &CheckLine);
				DoButton_CheckBoxAutoVMarginAndSet(apUseAccent[Elem], BcLocalize("Accent"), apUseAccent[Elem], &CheckLine, LineSize);
				if(*apUseAccent[Elem])
				{
					DoButton_ColorPicker(&AccentPicker, apAccentColor[Elem], true, aDefaults[Elem], true);
					BestClientSettingsSearch::DrawItemHighlight(apAccentColor[Elem], &AccentPicker);
				}
			}

			if(Elem == BestClientUiTheme::UI_THEME_ELEM_BLOCK)
			{
				MainView.HSplitTop(MarginSmall, nullptr, &MainView);
				MainView.HSplitTop(LineSize, &Button, &MainView);
				Ui()->DoScrollbarOption(&g_Config.m_BcCustomUiBlockOpacity, &g_Config.m_BcCustomUiBlockOpacity, &Button, BcLocalize("Opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_DELAYUPDATE, "%");
			}
			else if(Elem == BestClientUiTheme::UI_THEME_ELEM_PANEL)
			{
				MainView.HSplitTop(MarginSmall, nullptr, &MainView);
				MainView.HSplitTop(LineSize, &Button, &MainView);
				Ui()->DoScrollbarOption(&g_Config.m_BcCustomUiMainPanelOpacity, &g_Config.m_BcCustomUiMainPanelOpacity, &Button, BcLocalize("Opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_DELAYUPDATE, "%");
			}
			else if(Elem == BestClientUiTheme::UI_THEME_ELEM_NAV)
			{
				MainView.HSplitTop(MarginSmall, nullptr, &MainView);
				MainView.HSplitTop(LineSize, &Button, &MainView);
				Ui()->DoScrollbarOption(&g_Config.m_BcCustomUiNavTabOpacity, &g_Config.m_BcCustomUiNavTabOpacity, &Button, BcLocalize("Opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_DELAYUPDATE, "%");
			}
		}

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		static char s_aSavedMenuMap[sizeof(g_Config.m_ClMenuMap)] = "";
		static bool s_HasSavedMenuMap = false;
		const int PrevBackground = g_Config.m_BcCustomUiBackground;
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCustomUiBackground, BcLocalize("Enable colorable background"), &g_Config.m_BcCustomUiBackground, &Content, LineSize);
		if(PrevBackground == 0 && g_Config.m_BcCustomUiBackground != 0)
		{
			str_copy(s_aSavedMenuMap, g_Config.m_ClMenuMap);
			s_HasSavedMenuMap = true;
			str_copy(g_Config.m_ClMenuMap, "");
			GameClient()->m_MenuBackground.LoadMenuBackground(false, false);
		}
		if(PrevBackground != 0 && g_Config.m_BcCustomUiBackground == 0)
		{
			if(s_HasSavedMenuMap)
			{
				str_copy(g_Config.m_ClMenuMap, s_aSavedMenuMap);
				s_HasSavedMenuMap = false;
			}
			GameClient()->m_MenuBackground.LoadMenuBackground();
		}
		if(g_Config.m_BcCustomUiBackground)
		{
			MainView.HSplitTop(ColorPickerSpacing, nullptr, &MainView);
			static CButtonContainer s_BackgroundColorResetId;
			DoLine_ColorPicker(&s_BackgroundColorResetId, ColorPickerLineSize, 13.0f, 0.0f, &MainView, BcLocalize("Background color"), &g_Config.m_UiColor, color_cast<ColorRGBA>(ColorHSLA(0xE4A046AFU, true)), false, nullptr, true);
		}

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		CUIRect ExportButton, ImportButton;
		Button.VSplitMid(&ExportButton, &ImportButton, MarginSmall);
		static CButtonContainer s_UiThemeExportButton;
		static CButtonContainer s_UiThemeImportButton;
		static int64_t s_UiThemeExportFeedbackTime = 0;
		static int64_t s_UiThemeImportFeedbackTime = 0;
		const int64_t Now = time_get();
		const int64_t FeedbackDuration = time_freq();
		const char *pExportLabel = (s_UiThemeExportFeedbackTime != 0 && Now - s_UiThemeExportFeedbackTime < FeedbackDuration) ? BcLocalize("Exported!") : BcLocalize("Export");
		const char *pImportLabel = (s_UiThemeImportFeedbackTime != 0 && Now - s_UiThemeImportFeedbackTime < FeedbackDuration) ? BcLocalize("Imported!") : BcLocalize("Import");
		if(DoButton_Menu(&s_UiThemeExportButton, pExportLabel, 0, &ExportButton, BUTTONFLAG_LEFT))
		{
			char aBuf[8192];
			BestClientUiTheme::AppendExport(aBuf, sizeof(aBuf), false);
			Input()->SetClipboardText(aBuf);
			s_UiThemeExportFeedbackTime = Now;
		}
		Ui()->DoToolTip(&s_UiThemeExportButton, &ExportButton, BcLocalize("Copy theme to clipboard"));
		if(DoButton_Menu(&s_UiThemeImportButton, pImportLabel, 0, &ImportButton, BUTTONFLAG_LEFT))
		{
			const std::string Clipboard = Input()->GetClipboardText();
			if(BcUiThemeImportFromText(Clipboard.c_str()))
			{
				if(g_Config.m_BcCustomUiBackground)
				{
					str_copy(g_Config.m_ClMenuMap, "");
					GameClient()->m_MenuBackground.LoadMenuBackground(false, false);
				}
				s_UiThemeImportFeedbackTime = Now;
			}
		}
		Ui()->DoToolTip(&s_UiThemeImportButton, &ImportButton, BcLocalize("Paste theme from clipboard"));

		Ui()->ClipDisable();
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	RenderSettingsBestClientFx(RightColumn, true);

	const bool MotionBlurExpanded = g_Config.m_BcMotionBlur != 0;
	const float MotionBlurExpandedTargetHeight = MarginSmall + LineSize;
	const float MotionBlurExpandedHeight = BC_MODULE_REVEAL(MotionBlurExpanded, MotionBlurExpandedTargetHeight, Client()->RenderFrameTime());
	const float MotionBlurBlockHeight = LineSize + MarginSmall + LineSize + MotionBlurExpandedHeight;

	CUIRect MotionBlurBlock;
	RightColumn.HSplitTop(MotionBlurBlockHeight, &MotionBlurBlock, &RightColumn);

	CUIRect MotionBlurBlockBg = MotionBlurBlock;
	MotionBlurBlockBg.w += BlockPadding;
	MotionBlurBlockBg.h += BlockPadding;
	MotionBlurBlockBg.x -= BlockPadding * 0.5f;
	MotionBlurBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&MotionBlurBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcMotionBlur, &MotionBlurBlockBg);

	MainView = MotionBlurBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect MotionBlurTitleLabel, MotionBlurResetButton;
	Label.VSplitRight(LineSize + 8.0f, &MotionBlurTitleLabel, &MotionBlurResetButton);
	static CButtonContainer s_MotionBlurResetButton;
	const bool MotionBlurResetClicked = Ui()->DoButton_FontIcon(&s_MotionBlurResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &MotionBlurResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_MotionBlurResetButton, &MotionBlurResetButton, BcLocalize("Reset to defaults"));
	if(MotionBlurResetClicked)
		g_Config.m_BcMotionBlurStrength = DefaultConfig::BcMotionBlurStrength;
	Ui()->DoLabel(&MotionBlurTitleLabel, BcLocalize("Motion Blur"), HeadlineFontSize, TEXTALIGN_ML);

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMotionBlur, BcLocalize("Enable"), &g_Config.m_BcMotionBlur, &Content, LineSize);

	if(MotionBlurExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = MotionBlurExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		DoSliderWithScaledValue(&g_Config.m_BcMotionBlurStrength, &g_Config.m_BcMotionBlurStrength, &Button, BcLocalize("Blend strength"), 0, 95, 1, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_NOCLAMPVALUE, "%");

		Ui()->ClipDisable();
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const bool AnimationsExpanded = g_Config.m_BcAnimations != 0;
	const bool ShowStartupAnimation = BestClientStartup::Supported();
	const float AnimationsExpandedTargetHeight = (ShowStartupAnimation ? 14.0f : 13.0f) * (MarginSmall + LineSize);
	const float AnimationsExpandedHeight = BC_MODULE_REVEAL(AnimationsExpanded, AnimationsExpandedTargetHeight, Client()->RenderFrameTime());
	const float AnimationsBlockHeight = LineSize + MarginSmall + LineSize + AnimationsExpandedHeight;

	CUIRect AnimationsBlock;
	RightColumn.HSplitTop(AnimationsBlockHeight, &AnimationsBlock, &RightColumn);

	CUIRect AnimationsBlockBg = AnimationsBlock;
	AnimationsBlockBg.w += BlockPadding;
	AnimationsBlockBg.h += BlockPadding;
	AnimationsBlockBg.x -= BlockPadding * 0.5f;
	AnimationsBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&AnimationsBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcAnimations, &AnimationsBlockBg);

	MainView = AnimationsBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect AnimationsTitleLabel, AnimationsResetButton;
	Label.VSplitRight(LineSize + 8.0f, &AnimationsTitleLabel, &AnimationsResetButton);
	static CButtonContainer s_AnimationsResetButton;
	const bool AnimationsResetClicked = Ui()->DoButton_FontIcon(&s_AnimationsResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &AnimationsResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_AnimationsResetButton, &AnimationsResetButton, BcLocalize("Reset to defaults"));
	if(AnimationsResetClicked)
	{
		g_Config.m_BcAnimations = DefaultConfig::BcAnimations;
		g_Config.m_BcServerLoading = DefaultConfig::BcServerLoading;
#if defined(CONF_FAMILY_WINDOWS) || defined(CONF_PLATFORM_LINUX)
		g_Config.m_BcStartupAnimation = DefaultConfig::BcStartupAnimation;
#endif
		g_Config.m_BcModuleUiRevealAnimation = DefaultConfig::BcModuleUiRevealAnimation;
		g_Config.m_BcModuleUiRevealAnimationMs = DefaultConfig::BcModuleUiRevealAnimationMs;
		g_Config.m_BcChatAnimation = DefaultConfig::BcChatAnimation;
		g_Config.m_BcChatAnimationMs = DefaultConfig::BcChatAnimationMs;
		g_Config.m_BcChatOpenAnimation = DefaultConfig::BcChatOpenAnimation;
		g_Config.m_BcChatOpenAnimationMs = DefaultConfig::BcChatOpenAnimationMs;
		g_Config.m_BcChatTypingAnimation = DefaultConfig::BcChatTypingAnimation;
		g_Config.m_BcChatTypingAnimationMs = DefaultConfig::BcChatTypingAnimationMs;
		g_Config.m_BcKillfeedAnimation = DefaultConfig::BcKillfeedAnimation;
		g_Config.m_BcKillfeedAnimationMs = DefaultConfig::BcKillfeedAnimationMs;
		g_Config.m_BcChatAnimationType = DefaultConfig::BcChatAnimationType;
		g_Config.m_BcMainMenuAnimation = DefaultConfig::BcMainMenuAnimation;
		g_Config.m_BcMainMenuAnimationSpeed = DefaultConfig::BcMainMenuAnimationSpeed;
	}
	Ui()->DoLabel(&AnimationsTitleLabel, BcLocalize("Animations"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcAnimations, BcLocalize("Enable"), &g_Config.m_BcAnimations, &Content, LineSize);

	if(AnimationsExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = AnimationsExpandedHeight;
		Ui()->ClipEnable(&Visible);

#if defined(CONF_FAMILY_WINDOWS) || defined(CONF_PLATFORM_LINUX)
		if(ShowStartupAnimation)
		{
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			MainView.HSplitTop(LineSize, &Content, &MainView);
			BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Content, MarginSmall);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcStartupAnimation, BcLocalize("Startup animation"), &g_Config.m_BcStartupAnimation, &Content, LineSize);
		}
#endif

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Content, MarginSmall);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcServerLoading, BcLocalize("Server connection animation"), &g_Config.m_BcServerLoading, &Content, LineSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcModuleUiRevealAnimation, BcLocalize("Settings animation"), &g_Config.m_BcModuleUiRevealAnimation, &Content, LineSize);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcModuleUiRevealAnimationMs, &g_Config.m_BcModuleUiRevealAnimationMs, &Button, BcLocalize("Settings (ms)"), 1, 500);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatAnimation, BcLocalize("Chat message animations"), &g_Config.m_BcChatAnimation, &Content, LineSize);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcChatAnimationMs, &g_Config.m_BcChatAnimationMs, &Button, BcLocalize("Chat message (ms)"), 1, 500);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatOpenAnimation, BcLocalize("Chat open animation"), &g_Config.m_BcChatOpenAnimation, &Content, LineSize);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcChatOpenAnimationMs, &g_Config.m_BcChatOpenAnimationMs, &Button, BcLocalize("Chat open (ms)"), 1, 500);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatTypingAnimation, BcLocalize("Chat typing animation"), &g_Config.m_BcChatTypingAnimation, &Content, LineSize);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcChatTypingAnimationMs, &g_Config.m_BcChatTypingAnimationMs, &Button, BcLocalize("Chat typing (ms)"), 1, 500);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcKillfeedAnimation, BcLocalize("Killfeed animation"), &g_Config.m_BcKillfeedAnimation, &Content, LineSize);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcKillfeedAnimationMs, &g_Config.m_BcKillfeedAnimationMs, &Button, BcLocalize("Killfeed (ms)"), 1, 500);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMainMenuAnimation, BcLocalize("Main menu animation"), &g_Config.m_BcMainMenuAnimation, &Content, LineSize);
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcMainMenuAnimationSpeed, &g_Config.m_BcMainMenuAnimationSpeed, &Button, BcLocalize("Main menu speed"), 1, 50);

		Ui()->ClipDisable();
	}

#if !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_IOS)
	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const bool Modern = g_Config.m_BcMusicPlayerMode != 0;
	auto ResetModernPlayer = [&]() {
		g_Config.m_BcMusicPlayerModernMeter = DefaultConfig::BcMusicPlayerModernMeter;
		g_Config.m_BcMusicPlayerModernMeterMotion = DefaultConfig::BcMusicPlayerModernMeterMotion;
		g_Config.m_BcMusicPlayerModernMeterSize = DefaultConfig::BcMusicPlayerModernMeterSize;
		g_Config.m_BcMusicPlayerModernTailRight = DefaultConfig::BcMusicPlayerModernTailRight;
		g_Config.m_BcMusicPlayerModernShape = DefaultConfig::BcMusicPlayerModernShape;
		g_Config.m_BcMusicPlayerModernOrbitAngle = DefaultConfig::BcMusicPlayerModernOrbitAngle;
		g_Config.m_BcMusicPlayerModernOrbitAuto = DefaultConfig::BcMusicPlayerModernOrbitAuto;
		g_Config.m_BcMusicPlayerModernOrbitSpeed = DefaultConfig::BcMusicPlayerModernOrbitSpeed;
		g_Config.m_BcMusicPlayerModernOrbitDirection = DefaultConfig::BcMusicPlayerModernOrbitDirection;
		g_Config.m_BcMusicPlayerModernSatAngle = DefaultConfig::BcMusicPlayerModernSatAngle;
		g_Config.m_BcMusicPlayerModernSatAuto = DefaultConfig::BcMusicPlayerModernSatAuto;
		g_Config.m_BcMusicPlayerModernSatSpeed = DefaultConfig::BcMusicPlayerModernSatSpeed;
		g_Config.m_BcMusicPlayerModernSatDirection = DefaultConfig::BcMusicPlayerModernSatDirection;
		g_Config.m_BcMusicPlayerModernRing = DefaultConfig::BcMusicPlayerModernRing;
		g_Config.m_BcMusicPlayerModernPicture = DefaultConfig::BcMusicPlayerModernPicture;
		g_Config.m_BcMusicPlayerModernSpin = DefaultConfig::BcMusicPlayerModernSpin;
		g_Config.m_BcMusicPlayerModernPrimary = DefaultConfig::BcMusicPlayerModernPrimary;
		g_Config.m_BcMusicPlayerModernSecondary = DefaultConfig::BcMusicPlayerModernSecondary;
		g_Config.m_BcMusicPlayerModernLyrics = DefaultConfig::BcMusicPlayerModernLyrics;
		g_Config.m_BcMusicPlayerModernMotion = DefaultConfig::BcMusicPlayerModernMotion;
		g_Config.m_BcMusicPlayerModernColor = DefaultConfig::BcMusicPlayerModernColor;
		g_Config.m_BcMusicPlayerModernSize = DefaultConfig::BcMusicPlayerModernSize;
		g_Config.m_BcMusicPlayerModernScale = DefaultConfig::BcMusicPlayerModernScale;
		g_Config.m_BcMusicPlayerModernAnchorX = DefaultConfig::BcMusicPlayerModernAnchorX;
		g_Config.m_BcMusicPlayerModernAnchorY = DefaultConfig::BcMusicPlayerModernAnchorY;
		g_Config.m_BcMusicPlayerModernFixed = DefaultConfig::BcMusicPlayerModernFixed;
		g_Config.m_BcMusicPlayer = 1;
		HudLayout::SetEnabled(HudLayout::MODULE_MUSIC_PLAYER, true);
		g_Config.m_BcMusicPlayerModernOrbitFlip = DefaultConfig::BcMusicPlayerModernOrbitFlip;
		g_Config.m_BcMusicPlayerModernLines = DefaultConfig::BcMusicPlayerModernLines;
		GameClient()->m_MusicPlayer.ResetModern();
	};
	const int Shape = g_Config.m_BcMusicPlayerModernShape;
	const bool Spectrum = Shape == MusicModern::SPECTRUM;
	const bool Orbit = Shape == MusicModern::ORBIT;
	const bool Satellites = Shape == MusicModern::SATELLITES;
	const bool aSections[] = {Spectrum, Spectrum && g_Config.m_BcMusicPlayerModernMeter, Shape == MusicModern::COMET,
		Orbit, Orbit && g_Config.m_BcMusicPlayerModernOrbitAuto, Satellites, Satellites && g_Config.m_BcMusicPlayerModernSatAuto};
	static float s_aPhase[std::size(aSections)]{};
	for(size_t i = 0; i < std::size(aSections); i++)
		BCUiAnimations::UpdateModuleRevealPhase(s_aPhase[i], Modern && aSections[i], Client()->RenderFrameTime());
	auto ModernRows = [&](bool Draw) {
		float Height = 0;
		const float Caption = RightColumn.w * .33f;
		auto Row = [&](float H) {
			CUIRect Area{};
			Height += H + MarginSmall;
			if(Draw)
			{
				MainView.HSplitTop(MarginSmall, nullptr, &MainView);
				MainView.HSplitTop(H, &Area, &MainView);
			}
			return Area;
		};
		auto Toggle = [&](int &Value, const char *pTitle) {
			CUIRect Area = Row(LineSize);
			if(Draw)
				DoButton_CheckBoxAutoVMarginAndSet(&Value, pTitle, &Value, &Area, LineSize);
		};
		auto Slider = [&](int &Value, const char *pTitle, int Min, int Max, const char *pSuffix) {
			CUIRect Area = Row(LineSize);
			if(Draw)
				Ui()->DoScrollbarOption(&Value, &Value, &Area, pTitle, Min, Max, &CUi::ms_LinearScrollbarScale, 0, pSuffix);
		};
		auto Choices = [&](int Index, int &Value, const char *pTitle, std::initializer_list<const char *> Names, const char *pHint = nullptr, std::initializer_list<const char *> Hints = {}) {
			static CButtonContainer s_Buttons[9][6];
			const int Count = (int)Names.size();
			float MaxWidth = 0;
			for(const char *pName : Names)
				MaxWidth = std::max(MaxWidth, TextRender()->TextWidth(LineSize * .65f, pName) + 10);
			const bool Accent = &Value == &g_Config.m_BcMusicPlayerModernColor;
			const int Columns = (Accent || (RightColumn.w - Caption) >= Count * MaxWidth) ? Count : Count == 6 ? 3 :
															     (Count + 1) / 2;
			const int Rows = (Count + Columns - 1) / Columns;
			CUIRect Area = Row(LineSize * Rows + (Rows - 1) * 2.0f);
			if(!Draw)
				return;
			CUIRect Title, Options;
			Area.VSplitLeft(Accent ? std::min(Caption, TextRender()->TextWidth(13.0f, pTitle) + 6) : Caption, &Title, &Options);
			Ui()->DoLabel(&Title, pTitle, 13.0f, TEXTALIGN_ML);
			if(pHint)
				Ui()->DoToolTip(&Value, &Title, pHint);
			int i = 0;
			for(const char *pName : Names)
			{
				const int Col = i % Columns, Line = i / Columns;
				const int InLine = std::min(Columns, Count - Line * Columns);
				const float W = (Options.w + 2.0f) / InLine;
				CUIRect Choice = {Options.x + W * Col, Options.y + (LineSize + 2) * Line, W - 2, LineSize};
				const int Corners = (Col == 0 ? IGraphics::CORNER_L : 0) | (Col + 1 == InLine ? IGraphics::CORNER_R : 0);
				const float FontFactor = Accent ? std::clamp(1.0f - Choice.w / MaxWidth, 0.0f, 0.35f) : 0.0f;
				if(DoButton_Menu(&s_Buttons[Index][i], pName, Value == i, &Choice, BUTTONFLAG_LEFT, nullptr, Corners, 5.0f, FontFactor))
					Value = i;
				const char *pChoiceHint = i < (int)Hints.size() ? Hints.begin()[i] : pHint;
				if(pChoiceHint)
					Ui()->DoToolTip(&s_Buttons[Index][i], &Choice, pChoiceHint);
				++i;
			}
		};
		const char *pMap = BcLocalize("Current map completion percentage");
		const bool Custom = g_Config.m_BcMusicPlayerModernColor == 0;
		CUIRect Preview = Row(std::clamp(RightColumn.w * .49f, 104.0f, 152.0f));
		if(Draw && (!Ui()->IsClipped() || (Preview.y < Ui()->ClipArea()->y + Ui()->ClipArea()->h && Preview.y + Preview.h > Ui()->ClipArea()->y)))
		{
			Preview.Draw(ColorRGBA(0, 0, 0, .32f), IGraphics::CORNER_ALL, 6.0f);
			GameClient()->m_MusicPlayer.RenderModernPreview(Preview);
		}
		auto Card = [&](int Group, int Index, int &Value, CUIRect Rect, const char *pLabel) {
			static CButtonContainer s_aCards[3][6];
			static float s_aHot[3][6], s_aActive[3][6];
			auto *pButton = &s_aCards[Group][Index];
			if(Ui()->DoButtonLogic(pButton, Value == Index, &Rect, BUTTONFLAG_LEFT))
				Value = Index;
			auto &Hot = s_aHot[Group][Index];
			auto &Active = s_aActive[Group][Index];
			const float Step = 1.0f - std::exp(-std::max(0.0f, Client()->RenderFrameTime()) * 18.0f);
			Hot += ((Ui()->MouseHovered(&Rect) ? 1.0f : 0.0f) - Hot) * Step;
			Active += ((Value == Index ? 1.0f : 0.0f) - Active) * Step;
			const float Shade = .10f + .75f * Active;
			Rect.Draw(ColorRGBA(Shade, Shade, Shade, .40f + .16f * Hot - .09f * Active), IGraphics::CORNER_ALL, 4.0f);
			const ColorRGBA Tint(1, 1, 1, 1);
			auto Icon = [&](int Id, float X, float Y, float Size, ColorRGBA Color) {
				GameClient()->m_MusicPlayer.RenderModernIcon(Id, {X - Size * .5f, Y - Size * .5f, Size, Size}, Color);
			};
			const float X = Rect.x + Rect.w * .5f, Y = Rect.y + Rect.h * .5f;
			if(Group == 0)
			{
				const float Size = std::min(Rect.w * .28f, 23.0f);
				const float TextW = TextRender()->TextWidth(12.0f, pLabel);
				const float Font = 12.0f * std::min(1.0f, (Rect.w - Size - 7.0f) / std::max(1.0f, TextW));
				const float Start = X - (Size + 2.0f + TextW * Font / 12.0f) * .5f;
				Icon(Index, Start + Size * .5f, Y, Size, Tint);
				Rect.VSplitLeft(Start - Rect.x + Size + 2.0f, nullptr, &Rect);
				Ui()->DoLabel(&Rect, pLabel, Font, TEXTALIGN_ML);
				if(Index == MusicModern::ORBIT || Index == MusicModern::SATELLITES)
					Ui()->DoToolTip(pButton, &Rect, BcLocalize("Drag the outer elements in the HUD editor to rotate"));
			}
			else
			{
				const float Size = std::min(19.0f, Rect.w * .63f);
				Icon(5 + Index, X, Y - 6, Size, Tint);
				if(Index == MusicModern::MAP)
					Ui()->DoToolTip(pButton, &Rect, pMap);
				const float Font = 10.5f * std::min(1.0f, (Rect.w - 3.0f) / std::max(1.0f, TextRender()->TextWidth(10.5f, pLabel)));
				Rect.HSplitBottom(14.0f, nullptr, &Rect);
				Ui()->DoLabel(&Rect, pLabel, Font, TEXTALIGN_MC);
			}
		};
		constexpr int aOrder[] = {MusicModern::SPECTRUM, MusicModern::WINGS, MusicModern::COMET, MusicModern::ORBIT, MusicModern::SATELLITES};
		const char *apShapes[] = {BcLocalize("Orbit"), BcLocalize("Wings"), BcLocalize("Spectrum"), BcLocalize("Stellaris"), BcLocalize("Comet")};
		const char *apFields[] = {BcLocalize("None"), BcLocalize("Timer"), BcLocalize("Map"), BcLocalize("Clock"), BcLocalize("FPS"), BcLocalize("Ping")};
		for(int Line = 0; Line < 2; Line++)
		{
			const int Count = Line ? 2 : 3;
			CUIRect Area = Row(24.0f);
			if(Draw)
			{
				const float Step = (Area.w + 3) / Count;
				for(int Col = 0; Col < Count; Col++)
				{
					const int Id = aOrder[Line * 3 + Col];
					Card(0, Id, g_Config.m_BcMusicPlayerModernShape, {Area.x + Col * Step, Area.y, Step - 3, Area.h}, apShapes[Id]);
				}
			}
		}
		for(int Line = 0; Line < 2; Line++)
		{
			CUIRect Area = Row(38.0f);
			if(!Draw)
				continue;
			CUIRect FieldLabel;
			Area.VSplitLeft(std::min(48.0f, Area.w * .17f), &FieldLabel, &Area);
			const char *pLabel = Line ? BcLocalize("Right") : BcLocalize("Left");
			const float Font = 12.0f * std::min(1.0f, (FieldLabel.w - 2) / std::max(1.0f, TextRender()->TextWidth(12.0f, pLabel)));
			Ui()->DoLabel(&FieldLabel, pLabel, Font, TEXTALIGN_ML);
			const float Step = (Area.w + 2) / 6;
			int &Value = Line ? g_Config.m_BcMusicPlayerModernSecondary : g_Config.m_BcMusicPlayerModernPrimary;
			for(int Col = 0; Col < 6; Col++)
				Card(Line + 1, Col, Value, {Area.x + Col * Step, Area.y, Step - 2, Area.h}, apFields[Col]);
		}
		auto Section = [&](int Index, auto Controls) {
			const float Amount = BCUiAnimations::EaseInOutQuad(s_aPhase[Index]);
			if(Amount <= 0)
				return;
			if(Amount >= 1)
			{
				Controls();
				return;
			}
			const float Before = Height;
			const bool Render = Draw;
			Draw = false;
			Controls();
			Draw = Render;
			const float Full = Height - Before;
			const float Visible = Full * Amount;
			if(Render && Visible > 0.5f)
			{
				CUIRect Clip, Rest;
				MainView.HSplitTop(Visible, &Clip, &Rest);
				MainView.y -= (Full - Visible) * .35f;
				const auto Color = TextRender()->GetTextColor();
				const auto Outline = TextRender()->GetTextOutlineColor();
				const bool Enabled = Ui()->Enabled();
				Ui()->ClipEnable(&Clip);
				Ui()->SetEnabled(Enabled && aSections[Index]);
				TextRender()->TextColor(Color.WithMultipliedAlpha(Amount));
				TextRender()->TextOutlineColor(Outline.WithMultipliedAlpha(Amount));
				Controls();
				TextRender()->TextColor(Color);
				TextRender()->TextOutlineColor(Outline);
				Ui()->SetEnabled(Enabled);
				Ui()->ClipDisable();
				MainView = Rest;
			}
			Height = Before + Visible;
		};
		Section(0, [&]() {
			Toggle(g_Config.m_BcMusicPlayerModernMeter, BcLocalize("Visualizer"));
		});
		Section(1, [&]() {
			Toggle(g_Config.m_BcMusicPlayerModernMeterMotion, BcLocalize("Animate bars"));
			Slider(g_Config.m_BcMusicPlayerModernMeterSize, BcLocalize("Bar height"), 40, 140, "%");
		});
		Section(2, [&]() {
			Choices(0, g_Config.m_BcMusicPlayerModernTailRight, BcLocalize("Tail side"), {BcLocalize("Left"), BcLocalize("Right")});
		});
		for(int i = 0; i < 2; i++)
		{
			const bool IsOrbit = i == 0;
			Section(3 + 2 * i, [&]() {
				Slider(IsOrbit ? g_Config.m_BcMusicPlayerModernOrbitAngle : g_Config.m_BcMusicPlayerModernSatAngle, IsOrbit ? BcLocalize("Orbit angle") : BcLocalize("Stellaris angle"), 0, 360, "°");
				Toggle(IsOrbit ? g_Config.m_BcMusicPlayerModernOrbitAuto : g_Config.m_BcMusicPlayerModernSatAuto, BcLocalize("Auto-rotate"));
				if(IsOrbit)
					Toggle(g_Config.m_BcMusicPlayerModernOrbitFlip, BcLocalize("Animate orbit flip"));
			});
			Section(4 + 2 * i, [&]() {
				Slider(IsOrbit ? g_Config.m_BcMusicPlayerModernOrbitSpeed : g_Config.m_BcMusicPlayerModernSatSpeed, BcLocalize("Rotation speed"), 1, 90, BcLocalize("°/s"));
				Choices(IsOrbit ? 1 : 2, IsOrbit ? g_Config.m_BcMusicPlayerModernOrbitDirection : g_Config.m_BcMusicPlayerModernSatDirection, BcLocalize("Direction"), {BcLocalize("Clockwise"), BcLocalize("Counterclockwise")});
			});
		}
		Choices(3, g_Config.m_BcMusicPlayerModernRing, BcLocalize("Ring"), {BcLocalize("Track"), BcLocalize("Map"), BcLocalize("Both")},
			BcLocalize("Choose which progress the ring shows"),
			{BcLocalize("Track playback progress"), pMap, BcLocalize("Track playback and map completion progress")});
		Choices(4, g_Config.m_BcMusicPlayerModernPicture, BcLocalize("In the circle"), {BcLocalize("Logo"), BcLocalize("Cover")});
		Toggle(g_Config.m_BcMusicPlayerModernSpin, BcLocalize("Rotate image"));
		Toggle(g_Config.m_BcMusicPlayerModernLyrics, BcLocalize("Lyrics"));
		Choices(7, g_Config.m_BcMusicPlayerModernMotion, BcLocalize("Animation"), {BcLocalize("Smooth"), BcLocalize("Spring")});
		Choices(8, g_Config.m_BcMusicPlayerModernColor, BcLocalize("Accent color"), {BcLocalize("Custom color"), BcLocalize("From cover")}, BcLocalize("Applies to rings, marks, labels and the play button"));
		if(Custom)
		{
			CUIRect Area = Row(25.0f);
			static CButtonContainer s_Color;
			if(Draw)
				DoLine_ColorPicker(&s_Color, 25.0f, 13.0f, 0.0f, &Area, BcLocalize("Choose color"), &g_Config.m_BcMusicPlayerModernFixed, ColorRGBA(1.0f, 137 / 255.0f, 147 / 255.0f, 1.0f), false);
		}
		Toggle(g_Config.m_BcMusicPlayerModernLines, BcLocalize("Accent lines"));
		Slider(g_Config.m_BcMusicPlayerModernSize, BcLocalize("Size"), 70, 150, "%");
		Slider(g_Config.m_BcMusicPlayerModernScale, BcLocalize("Scale"), 25, 300, "%");
		return Height;
	};
	const float MusicPlayerColorPickerLineSize = 25.0f;
	const float MusicPlayerColorPickerLabelSize = 13.0f;
	const float MusicPlayerColorPickerSpacing = 5.0f;
	const bool MusicPlayerEnabled = g_Config.m_BcMusicPlayer != 0;
	const bool MusicPlayerShowStaticColor = MusicPlayerEnabled && g_Config.m_BcMusicPlayerColorMode == 0;
	const bool MusicPlayerShowLyrics = MusicPlayerEnabled && g_Config.m_BcMusicPlayerShowLyrics != 0;
	const float MusicPlayerBaseRows = 6.0f;
	const float MusicPlayerLyricsTargetHeight = MarginSmall + LineSize;
	const float MusicPlayerLyricsExpandedHeight = BC_MODULE_REVEAL(MusicPlayerShowLyrics, MusicPlayerLyricsTargetHeight, Client()->RenderFrameTime());
	const float MusicPlayerExpandedTargetHeight = Modern ? ModernRows(false) :
							       (MarginSmall + LineSize) * MusicPlayerBaseRows +
								       (MusicPlayerShowStaticColor ? MusicPlayerColorPickerSpacing + MusicPlayerColorPickerLineSize : 0.0f) +
								       MusicPlayerLyricsExpandedHeight;
	const float MusicPlayerExpandedHeight = BC_MODULE_REVEAL(MusicPlayerEnabled, MusicPlayerExpandedTargetHeight, Client()->RenderFrameTime());
	const float MusicPlayerContentHeight = LineSize + 2 * (MarginSmall + LineSize) + MusicPlayerExpandedHeight;

	CUIRect MusicPlayerBlock;
	RightColumn.HSplitTop(MusicPlayerContentHeight, &MusicPlayerBlock, &RightColumn);

	CUIRect MusicPlayerBlockBg = MusicPlayerBlock;
	MusicPlayerBlockBg.w += BlockPadding;
	MusicPlayerBlockBg.h += BlockPadding;
	MusicPlayerBlockBg.x -= BlockPadding * 0.5f;
	MusicPlayerBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&MusicPlayerBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcMusicPlayer, &MusicPlayerBlockBg);

	MainView = MusicPlayerBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect MusicPlayerTitleLabel, MusicPlayerHudEditorButton, MusicPlayerResetButton;
	Label.VSplitRight(LineSize + 8.0f, &Label, &MusicPlayerResetButton);
	Label.VSplitRight(MarginSmall, &Label, nullptr);
	Label.VSplitRight(LineSize + 8.0f, &MusicPlayerTitleLabel, &MusicPlayerHudEditorButton);
	static CButtonContainer s_MusicPlayerResetButton;
	if(Ui()->DoButton_FontIcon(&s_MusicPlayerResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &MusicPlayerResetButton, BUTTONFLAG_LEFT))
	{
		if(Modern)
			ResetModernPlayer();
		else
		{
			g_Config.m_BcMusicPlayerColorMode = DefaultConfig::BcMusicPlayerColorMode;
			g_Config.m_BcMusicPlayerStaticColor = DefaultConfig::BcMusicPlayerStaticColor;
			g_Config.m_BcMusicPlayerTextScale = DefaultConfig::BcMusicPlayerTextScale;
			g_Config.m_BcMusicPlayerVisualizerMode = DefaultConfig::BcMusicPlayerVisualizerMode;
			g_Config.m_BcMusicPlayerVisualizerRounding = DefaultConfig::BcMusicPlayerVisualizerRounding;
			g_Config.m_BcMusicPlayerVisualizerColumns = DefaultConfig::BcMusicPlayerVisualizerColumns;
			g_Config.m_BcMusicPlayerShowLyrics = DefaultConfig::BcMusicPlayerShowLyrics;
			g_Config.m_BcMusicPlayerShowCurrentTime = DefaultConfig::BcMusicPlayerShowCurrentTime;
		}
	}
	Ui()->DoToolTip(&s_MusicPlayerResetButton, &MusicPlayerResetButton, BcLocalize("Reset to defaults"));
	static CButtonContainer s_MusicPlayerHudEditorButton;
	const bool MusicPlayerCanOpenHudEditor = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool MusicPlayerHudEditorClicked = Ui()->DoButton_FontIcon(&s_MusicPlayerHudEditorButton, FontIcon::UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER, MusicPlayerCanOpenHudEditor ? 0 : -1, &MusicPlayerHudEditorButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_MusicPlayerHudEditorButton, &MusicPlayerHudEditorButton, MusicPlayerCanOpenHudEditor ? BcLocalize("Open in HUD editor") : BcLocalize("Join a game first"));
	Ui()->SetTooltipFadeTime(&s_MusicPlayerHudEditorButton, 0.0f);
	if(MusicPlayerHudEditorClicked && MusicPlayerCanOpenHudEditor)
	{
		SetActive(false);
		GameClient()->m_HudEditor.Activate();
	}
	Ui()->DoLabel(&MusicPlayerTitleLabel, BcLocalize("Music Player"), HeadlineFontSize, TEXTALIGN_ML);

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	CUIRect LegacyButton, ModernButton;
	Content.VSplitMid(&LegacyButton, &ModernButton, 2.0f);
	static CButtonContainer s_LegacyPlayer, s_ModernPlayer;
	if(DoButton_Menu(&s_LegacyPlayer, "Legacy", !Modern, &LegacyButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
		g_Config.m_BcMusicPlayerMode = 0;
	if(DoButton_Menu(&s_ModernPlayer, "Modern", Modern, &ModernButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
		g_Config.m_BcMusicPlayerMode = 1;

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Content, &MainView);
	const CUIRect MusicPlayerEnableRow = Content;
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMusicPlayer, BcLocalize("Enable"), &g_Config.m_BcMusicPlayer, &Content, LineSize);
	DoHighFpsIntakeTooltip(&g_Config.m_BcMusicPlayer, MusicPlayerEnableRow);

	if(MusicPlayerExpandedHeight > 0.5f && Modern)
	{
		CUIRect Visible = MainView;
		Visible.h = MusicPlayerExpandedHeight;
		Ui()->ClipEnable(&Visible);
		ModernRows(true);
		Ui()->ClipDisable();
	}
	else if(MusicPlayerExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = MusicPlayerExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);

		MainView.HSplitTop(LineSize, &Button, &MainView);
		CUIRect MusicPlayerColorModeLabel, MusicPlayerColorModeSelect;
		Button.VSplitLeft(150.0f, &MusicPlayerColorModeLabel, &MusicPlayerColorModeSelect);
		Ui()->DoLabel(&MusicPlayerColorModeLabel, BcLocalize("Color mode"), 14.0f, TEXTALIGN_ML);
		static CUi::SDropDownState s_MusicPlayerColorModeState;
		static CScrollRegion s_MusicPlayerColorModeScrollRegion;
		s_MusicPlayerColorModeState.m_SelectionPopupContext.m_pScrollRegion = &s_MusicPlayerColorModeScrollRegion;
		const char *apMusicPlayerColorModes[2] = {
			BcLocalize("Static"),
			BcLocalize("Cover"),
		};
		g_Config.m_BcMusicPlayerColorMode = std::clamp(g_Config.m_BcMusicPlayerColorMode, 0, 1);
		g_Config.m_BcMusicPlayerColorMode = Ui()->DoDropDown(&MusicPlayerColorModeSelect, g_Config.m_BcMusicPlayerColorMode, apMusicPlayerColorModes, (int)std::size(apMusicPlayerColorModes), s_MusicPlayerColorModeState);

		if(MusicPlayerShowStaticColor)
		{
			static CButtonContainer s_MusicPlayerStaticColorButton;
			MainView.HSplitTop(MusicPlayerColorPickerSpacing, nullptr, &MainView);
			DoLine_ColorPicker(&s_MusicPlayerStaticColorButton, MusicPlayerColorPickerLineSize, MusicPlayerColorPickerLabelSize, MusicPlayerColorPickerSpacing, &MainView, BcLocalize("Static color"), &g_Config.m_BcMusicPlayerStaticColor, ColorRGBA(0.34f, 0.53f, 0.79f, 1.0f), false);
		}

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		CUIRect MusicPlayerVisualizerModeLabel, MusicPlayerVisualizerModeSelect;
		Button.VSplitLeft(150.0f, &MusicPlayerVisualizerModeLabel, &MusicPlayerVisualizerModeSelect);
		Ui()->DoLabel(&MusicPlayerVisualizerModeLabel, BcLocalize("Visualizer mode"), 14.0f, TEXTALIGN_ML);
		static CUi::SDropDownState s_MusicPlayerVisualizerModeState;
		static CScrollRegion s_MusicPlayerVisualizerModeScrollRegion;
		s_MusicPlayerVisualizerModeState.m_SelectionPopupContext.m_pScrollRegion = &s_MusicPlayerVisualizerModeScrollRegion;
		const char *apMusicPlayerVisualizerModes[3] = {
			BcLocalize("Bottom"),
			BcLocalize("Center"),
			BcLocalize("Up"),
		};
		g_Config.m_BcMusicPlayerVisualizerMode = std::clamp(g_Config.m_BcMusicPlayerVisualizerMode, 0, 2);
		g_Config.m_BcMusicPlayerVisualizerMode = Ui()->DoDropDown(&MusicPlayerVisualizerModeSelect, g_Config.m_BcMusicPlayerVisualizerMode, apMusicPlayerVisualizerModes, (int)std::size(apMusicPlayerVisualizerModes), s_MusicPlayerVisualizerModeState);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcMusicPlayerTextScale, &g_Config.m_BcMusicPlayerTextScale, &Button, BcLocalize("Text scale"), 70, 150, &CUi::ms_LinearScrollbarScale, 0u, "%");

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcMusicPlayerVisualizerColumns, &g_Config.m_BcMusicPlayerVisualizerColumns, &Button, BcLocalize("Columns"), 5, 10);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		CUIRect MusicPlayerRoundingLabel, MusicPlayerRoundingButtons;
		Button.VSplitLeft(150.0f, &MusicPlayerRoundingLabel, &MusicPlayerRoundingButtons);
		Ui()->DoLabel(&MusicPlayerRoundingLabel, BcLocalize("Rounding"), 14.0f, TEXTALIGN_ML);
		static CButtonContainer s_MusicPlayerVisualizerRoundingCube;
		static CButtonContainer s_MusicPlayerVisualizerRoundingSoft;
		if(g_Config.m_BcMusicPlayerVisualizerRounding > 200)
			g_Config.m_BcMusicPlayerVisualizerRounding = 200;
		const int MusicPlayerRoundingPreset = g_Config.m_BcMusicPlayerVisualizerRounding < 100 ? 0 : 1;
		CUIRect MusicPlayerCubeButton, MusicPlayerSoftButton;
		const float MusicPlayerRoundingSpacing = 2.0f;
		const float MusicPlayerRoundingButtonWidth = (MusicPlayerRoundingButtons.w - MusicPlayerRoundingSpacing) / 2.0f;
		MusicPlayerRoundingButtons.VSplitLeft(MusicPlayerRoundingButtonWidth, &MusicPlayerCubeButton, &MusicPlayerSoftButton);
		MusicPlayerSoftButton.VSplitLeft(MusicPlayerRoundingSpacing, nullptr, &MusicPlayerSoftButton);
		if(DoButton_Menu(&s_MusicPlayerVisualizerRoundingCube, Localize("Cube", "Visualizer rounding"), MusicPlayerRoundingPreset == 0, &MusicPlayerCubeButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
			g_Config.m_BcMusicPlayerVisualizerRounding = 0;
		if(DoButton_Menu(&s_MusicPlayerVisualizerRoundingSoft, BcLocalize("Soft"), MusicPlayerRoundingPreset == 1, &MusicPlayerSoftButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
			g_Config.m_BcMusicPlayerVisualizerRounding = 200;

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMusicPlayerShowLyrics, BcLocalize("Show song lyrics"), &g_Config.m_BcMusicPlayerShowLyrics, &Content, LineSize);

		if(MusicPlayerLyricsExpandedHeight > 0.5f)
		{
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			MainView.HSplitTop(LineSize, &Content, &MainView);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMusicPlayerShowCurrentTime, BcLocalize("Show current time"), &g_Config.m_BcMusicPlayerShowCurrentTime, &Content, LineSize);
		}

		Ui()->ClipDisable();
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const bool KeystrokesIsMinecraft = g_Config.m_BcKeystrokesStyle == 1;
	const bool KeystrokesKeyboardExpanded = g_Config.m_BcKeystrokesKeyboard != 0;
	const bool KeystrokesMouseExpanded = !KeystrokesIsMinecraft && g_Config.m_BcKeystrokesMouse != 0;
	const float KeystrokesMcOptionsRows = 2.0f + (g_Config.m_BcKeystrokesMcLayout == 1 ? 3.0f : 0.0f);
	const float KeystrokesClassicPresetHeight = BC_MODULE_REVEAL(!KeystrokesIsMinecraft && KeystrokesKeyboardExpanded, MarginSmall + LineSize, Client()->RenderFrameTime());
	const float KeystrokesMouseExpandedHeight = BC_MODULE_REVEAL(KeystrokesMouseExpanded, MarginSmall + LineSize, Client()->RenderFrameTime());
	const float KeystrokesMinecraftExpandedHeight = BC_MODULE_REVEAL(KeystrokesIsMinecraft && KeystrokesKeyboardExpanded, (MarginSmall + LineSize) * KeystrokesMcOptionsRows, Client()->RenderFrameTime());
	const float KeystrokesClassicBodyHeight = LineSize + KeystrokesClassicPresetHeight + MarginSmall + LineSize + KeystrokesMouseExpandedHeight;
	const float KeystrokesMinecraftBodyHeight = LineSize + KeystrokesMinecraftExpandedHeight;
	const float KeystrokesBodyHeight = KeystrokesIsMinecraft ? KeystrokesMinecraftBodyHeight : KeystrokesClassicBodyHeight;
	const float KeystrokesBlockHeight = LineSize + MarginSmall + LineSize + MarginSmall + KeystrokesBodyHeight;

	CUIRect KeystrokesBlock;
	RightColumn.HSplitTop(KeystrokesBlockHeight, &KeystrokesBlock, &RightColumn);

	CUIRect KeystrokesBlockBg = KeystrokesBlock;
	KeystrokesBlockBg.w += BlockPadding;
	KeystrokesBlockBg.h += BlockPadding;
	KeystrokesBlockBg.x -= BlockPadding * 0.5f;
	KeystrokesBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&KeystrokesBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcKeystrokesKeyboard, &KeystrokesBlockBg);

	MainView = KeystrokesBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect KeystrokesTitleLabel, KeystrokesHudEditorButton, KeystrokesResetButton;
	Label.VSplitRight(LineSize + 8.0f, &Label, &KeystrokesResetButton);
	Label.VSplitRight(MarginSmall, &Label, nullptr);
	Label.VSplitRight(LineSize + 8.0f, &KeystrokesTitleLabel, &KeystrokesHudEditorButton);
	static CButtonContainer s_KeystrokesResetButton;
	if(Ui()->DoButton_FontIcon(&s_KeystrokesResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &KeystrokesResetButton, BUTTONFLAG_LEFT))
	{
		g_Config.m_BcKeystrokesStyle = DefaultConfig::BcKeystrokesStyle;
		g_Config.m_BcKeystrokesKeyboardPreset = DefaultConfig::BcKeystrokesKeyboardPreset;
		g_Config.m_BcKeystrokesMousePreset = DefaultConfig::BcKeystrokesMousePreset;
		g_Config.m_BcKeystrokesMcLayout = DefaultConfig::BcKeystrokesMcLayout;
		g_Config.m_BcKeystrokesMcShowLmb = DefaultConfig::BcKeystrokesMcShowLmb;
		g_Config.m_BcKeystrokesMcShowRmb = DefaultConfig::BcKeystrokesMcShowRmb;
		g_Config.m_BcKeystrokesMcShowSpace = DefaultConfig::BcKeystrokesMcShowSpace;
		g_Config.m_BcKeystrokesMcPressedOpacity = DefaultConfig::BcKeystrokesMcPressedOpacity;
	}
	Ui()->DoToolTip(&s_KeystrokesResetButton, &KeystrokesResetButton, BcLocalize("Reset to defaults"));
	static CButtonContainer s_KeystrokesHudEditorButton;
	const bool KeystrokesCanOpenHudEditor = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool KeystrokesHudEditorClicked = Ui()->DoButton_FontIcon(&s_KeystrokesHudEditorButton, FontIcon::UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER, KeystrokesCanOpenHudEditor ? 0 : -1, &KeystrokesHudEditorButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_KeystrokesHudEditorButton, &KeystrokesHudEditorButton, KeystrokesCanOpenHudEditor ? BcLocalize("Open in HUD editor") : BcLocalize("Join a game first"));
	Ui()->SetTooltipFadeTime(&s_KeystrokesHudEditorButton, 0.0f);
	if(KeystrokesHudEditorClicked && KeystrokesCanOpenHudEditor)
	{
		SetActive(false);
		GameClient()->m_HudEditor.Activate();
	}
	Ui()->DoLabel(&KeystrokesTitleLabel, BcLocalize("Keystrokes"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Button, &MainView);
	static CButtonContainer s_KeystrokesStyleClassic;
	static CButtonContainer s_KeystrokesStyleMinecraft;
	CUIRect ClassicStyleButton, MinecraftStyleButton;
	Button.VSplitMid(&ClassicStyleButton, &MinecraftStyleButton, 2.0f);
	ClassicStyleButton.HMargin(2.0f, &ClassicStyleButton);
	MinecraftStyleButton.HMargin(2.0f, &MinecraftStyleButton);
	if(DoButton_Menu(&s_KeystrokesStyleClassic, BcLocalize("Classic"), g_Config.m_BcKeystrokesStyle == 0, &ClassicStyleButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
		g_Config.m_BcKeystrokesStyle = 0;
	if(DoButton_Menu(&s_KeystrokesStyleMinecraft, BcLocalize("Minecraft"), g_Config.m_BcKeystrokesStyle == 1, &MinecraftStyleButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
		g_Config.m_BcKeystrokesStyle = 1;
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	const CUIRect KeystrokesKeyboardEnableRow = Content;
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcKeystrokesKeyboard, BcLocalize("Enable keyboard"), &g_Config.m_BcKeystrokesKeyboard, &Content, LineSize);
	DoHighFpsIntakeTooltip(&g_Config.m_BcKeystrokesKeyboard, KeystrokesKeyboardEnableRow);
	if(g_Config.m_BcKeystrokesKeyboard && !HudLayout::IsEnabled(HudLayout::MODULE_KEYSTROKES_KEYBOARD))
		HudLayout::SetEnabled(HudLayout::MODULE_KEYSTROKES_KEYBOARD, true);

	if(!KeystrokesIsMinecraft && KeystrokesClassicPresetHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = KeystrokesClassicPresetHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);

		static CButtonContainer s_KeyboardPresetFull;
		static CButtonContainer s_KeyboardPresetMinimal;
		static CButtonContainer s_KeyboardPresetMicro;
		CUIRect FullButton, Rest, MinimalButton, MicroButton;
		const float KeyboardPresetSpacing = 2.0f;
		const float KeyboardPresetButtonWidth = (Button.w - KeyboardPresetSpacing * 2.0f) / 3.0f;
		Button.VSplitLeft(KeyboardPresetButtonWidth, &FullButton, &Rest);
		Rest.VSplitLeft(KeyboardPresetSpacing, nullptr, &Rest);
		Rest.VSplitLeft(KeyboardPresetButtonWidth, &MinimalButton, &Rest);
		Rest.VSplitLeft(KeyboardPresetSpacing, nullptr, &Rest);
		MicroButton = Rest;
		FullButton.HMargin(2.0f, &FullButton);
		MinimalButton.HMargin(2.0f, &MinimalButton);
		MicroButton.HMargin(2.0f, &MicroButton);
		if(DoButton_Menu(&s_KeyboardPresetFull, BcLocalize("Full"), g_Config.m_BcKeystrokesKeyboardPreset == 1, &FullButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
		{
			g_Config.m_BcKeystrokesKeyboardPreset = 1;
			HudLayout::ResetPosition(HudLayout::MODULE_KEYSTROKES_MOUSE);
		}
		if(DoButton_Menu(&s_KeyboardPresetMinimal, BcLocalize("Minimal"), g_Config.m_BcKeystrokesKeyboardPreset == 0, &MinimalButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_NONE))
		{
			g_Config.m_BcKeystrokesKeyboardPreset = 0;
			HudLayout::ResetPosition(HudLayout::MODULE_KEYSTROKES_MOUSE);
		}
		if(DoButton_Menu(&s_KeyboardPresetMicro, BcLocalize("Micro"), g_Config.m_BcKeystrokesKeyboardPreset == 2, &MicroButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
		{
			g_Config.m_BcKeystrokesKeyboardPreset = 2;
			HudLayout::ResetPosition(HudLayout::MODULE_KEYSTROKES_MOUSE);
		}

		Ui()->ClipDisable();
	}

	if(KeystrokesIsMinecraft && KeystrokesMinecraftExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = KeystrokesMinecraftExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		static CButtonContainer s_McLayoutFull;
		static CButtonContainer s_McLayoutOnlyAd;
		CUIRect McFullButton, McOnlyAdButton;
		Button.VSplitMid(&McFullButton, &McOnlyAdButton, 2.0f);
		McFullButton.HMargin(2.0f, &McFullButton);
		McOnlyAdButton.HMargin(2.0f, &McOnlyAdButton);
		if(DoButton_Menu(&s_McLayoutFull, BcLocalize("Full"), g_Config.m_BcKeystrokesMcLayout == 0, &McFullButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
			g_Config.m_BcKeystrokesMcLayout = 0;
		if(DoButton_Menu(&s_McLayoutOnlyAd, BcLocalize("Only A/D"), g_Config.m_BcKeystrokesMcLayout == 1, &McOnlyAdButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
			g_Config.m_BcKeystrokesMcLayout = 1;

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Ui()->DoScrollbarOption(&g_Config.m_BcKeystrokesMcPressedOpacity, &g_Config.m_BcKeystrokesMcPressedOpacity, &Button, BcLocalize("Pressed opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0u, "%");

		if(g_Config.m_BcKeystrokesMcLayout == 1)
		{
			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			MainView.HSplitTop(LineSize, &Content, &MainView);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcKeystrokesMcShowLmb, BcLocalize("Enable LMB"), &g_Config.m_BcKeystrokesMcShowLmb, &Content, LineSize);

			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			MainView.HSplitTop(LineSize, &Content, &MainView);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcKeystrokesMcShowRmb, BcLocalize("Enable RMB"), &g_Config.m_BcKeystrokesMcShowRmb, &Content, LineSize);

			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			MainView.HSplitTop(LineSize, &Content, &MainView);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcKeystrokesMcShowSpace, BcLocalize("Enable Space"), &g_Config.m_BcKeystrokesMcShowSpace, &Content, LineSize);
		}

		Ui()->ClipDisable();
	}

	if(!KeystrokesIsMinecraft)
	{
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Content, &MainView);
		const CUIRect KeystrokesMouseEnableRow = Content;
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcKeystrokesMouse, BcLocalize("Enable mouse"), &g_Config.m_BcKeystrokesMouse, &Content, LineSize);
		DoHighFpsIntakeTooltip(&g_Config.m_BcKeystrokesMouse, KeystrokesMouseEnableRow);
		if(g_Config.m_BcKeystrokesMouse && !HudLayout::IsEnabled(HudLayout::MODULE_KEYSTROKES_MOUSE))
			HudLayout::SetEnabled(HudLayout::MODULE_KEYSTROKES_MOUSE, true);

		if(KeystrokesMouseExpandedHeight > 0.5f)
		{
			CUIRect Visible = MainView;
			Visible.h = KeystrokesMouseExpandedHeight;
			Ui()->ClipEnable(&Visible);

			MainView.HSplitTop(MarginSmall, nullptr, &MainView);
			MainView.HSplitTop(LineSize, &Button, &MainView);

			static CButtonContainer s_MousePresetArrow;
			static CButtonContainer s_MousePresetDotDot;
			static CButtonContainer s_MousePresetNothing;
			CUIRect ArrowButton, Rest, DotDotButton, NothingButton;
			const float MousePresetSpacing = 2.0f;
			const float MousePresetButtonWidth = (Button.w - MousePresetSpacing * 2.0f) / 3.0f;
			Button.VSplitLeft(MousePresetButtonWidth, &ArrowButton, &Rest);
			Rest.VSplitLeft(MousePresetSpacing, nullptr, &Rest);
			Rest.VSplitLeft(MousePresetButtonWidth, &DotDotButton, &Rest);
			Rest.VSplitLeft(MousePresetSpacing, nullptr, &Rest);
			NothingButton = Rest;
			ArrowButton.HMargin(2.0f, &ArrowButton);
			DotDotButton.HMargin(2.0f, &DotDotButton);
			NothingButton.HMargin(2.0f, &NothingButton);
			if(DoButton_Menu(&s_MousePresetArrow, BcLocalize("Arrow"), g_Config.m_BcKeystrokesMousePreset == 1, &ArrowButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
				g_Config.m_BcKeystrokesMousePreset = 1;
			if(DoButton_Menu(&s_MousePresetDotDot, BcLocalize("Dot Dot"), g_Config.m_BcKeystrokesMousePreset == 2, &DotDotButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_NONE))
				g_Config.m_BcKeystrokesMousePreset = 2;
			if(DoButton_Menu(&s_MousePresetNothing, BcLocalize("Nothing"), g_Config.m_BcKeystrokesMousePreset == 3, &NothingButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
				g_Config.m_BcKeystrokesMousePreset = 3;

			Ui()->ClipDisable();
		}
	}

#endif
	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const bool AspectBlocked = GameClient()->m_AspectRatio.IsAspectBlocked();
	const int AspectMode = g_Config.m_BcCustomAspectRatioMode >= 0 ? g_Config.m_BcCustomAspectRatioMode : (g_Config.m_BcCustomAspectRatio > 0 ? 1 : 0);
	const bool AspectCustomMode = AspectMode == 2;
	const float AspectHeaderHeight = LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize;
	const float AspectExpandedHeight = AspectCustomMode ? (MarginSmall + LineSize + MarginSmall + LineSize) : 0.0f;
	const float AspectBlockedHintHeight = AspectBlocked ? (MarginSmall + LineSize) : 0.0f;
	const float AspectBlockHeight = AspectHeaderHeight + AspectExpandedHeight + AspectBlockedHintHeight;

	CUIRect AspectBlock;
	RightColumn.HSplitTop(AspectBlockHeight, &AspectBlock, &RightColumn);

	CUIRect AspectBlockBg = AspectBlock;
	AspectBlockBg.w += BlockPadding;
	AspectBlockBg.h += BlockPadding;
	AspectBlockBg.x -= BlockPadding * 0.5f;
	AspectBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&AspectBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcCustomAspectRatioMode, &AspectBlockBg);

	MainView = AspectBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	Ui()->DoLabel(&Label, BcLocalize("Aspect Ratio"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	const auto SplitRowLabelControl = [&](CUIRect &InRow, CUIRect &OutLabel, CUIRect &OutControl) {
		const float LabelWidth = std::clamp(InRow.w * 0.40f, 90.0f, 170.0f);
		InRow.VSplitLeft(LabelWidth, &OutLabel, &OutControl);
	};

	const char *apAspectPresetNames[] = {
		BcLocalize("Off (default)"),
		"5:4",
		"4:3",
		"3:2",
		BcLocalize("Custom"),
	};
	static const int s_aAspectPresetValues[] = {0, 125, 133, 150};
	static CUi::SDropDownState s_AspectPresetState;
	static CScrollRegion s_AspectPresetScrollRegion;
	s_AspectPresetState.m_SelectionPopupContext.m_pScrollRegion = &s_AspectPresetScrollRegion;

	auto GetAspectPresetIndex = [&]() -> int {
		const int CustomPresetIndex = (int)std::size(apAspectPresetNames) - 1;
		if(AspectMode <= 0 || g_Config.m_BcCustomAspectRatio == 0)
			return 0;
		if(AspectMode == 2)
			return CustomPresetIndex;

		int BestIndex = 1;
		int BestDiff = absolute(g_Config.m_BcCustomAspectRatio - s_aAspectPresetValues[BestIndex]);
		for(size_t i = 1; i < std::size(s_aAspectPresetValues); ++i)
		{
			const int CurDiff = absolute(g_Config.m_BcCustomAspectRatio - s_aAspectPresetValues[i]);
			if(CurDiff < BestDiff)
			{
				BestDiff = CurDiff;
				BestIndex = (int)i;
			}
		}
		return BestIndex;
	};

	const int CurrentPreset = GetAspectPresetIndex();
	CUIRect PresetLabel, PresetDropDown;
	MainView.HSplitTop(LineSize, &Button, &MainView);
	SplitRowLabelControl(Button, PresetLabel, PresetDropDown);
	Ui()->DoLabel(&PresetLabel, BcLocalize("Preset"), 14.0f, TEXTALIGN_ML);
	const int NewPreset = Ui()->DoDropDown(&PresetDropDown, CurrentPreset, apAspectPresetNames, (int)std::size(apAspectPresetNames), s_AspectPresetState);
	const int CustomPresetIndex = (int)std::size(apAspectPresetNames) - 1;
	if(NewPreset != CurrentPreset)
	{
		if(NewPreset == 0)
		{
			g_Config.m_BcCustomAspectRatioMode = 0;
			g_Config.m_BcCustomAspectRatio = 0;
		}
		else if(NewPreset == CustomPresetIndex)
		{
			g_Config.m_BcCustomAspectRatioMode = 2;
			if(g_Config.m_BcCustomAspectRatio < 100)
				g_Config.m_BcCustomAspectRatio = 178;
			if(g_Config.m_BcCustomAspectRatioNum <= 0 || g_Config.m_BcCustomAspectRatioDen <= 0)
			{
				g_Config.m_BcCustomAspectRatioNum = 16;
				g_Config.m_BcCustomAspectRatioDen = 9;
				g_Config.m_BcCustomAspectRatio = 178;
			}
		}
		else
		{
			g_Config.m_BcCustomAspectRatioMode = 1;
			g_Config.m_BcCustomAspectRatio = s_aAspectPresetValues[NewPreset];
		}
		GameClient()->m_TClient.SetForcedAspect();
	}

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	CUIRect ApplyLabel, ApplyDropDown;
	MainView.HSplitTop(LineSize, &Button, &MainView);
	SplitRowLabelControl(Button, ApplyLabel, ApplyDropDown);
	Ui()->DoLabel(&ApplyLabel, BcLocalize("Apply"), 14.0f, TEXTALIGN_ML);
	const char *apAspectApplyNames[3] = {
		BcLocalize("Game only"),
		Localize("Full", "Aspect ratio"),
		BcLocalize("Game no HUD"),
	};
	static CUi::SDropDownState s_AspectApplyState;
	static CScrollRegion s_AspectApplyScrollRegion;
	s_AspectApplyState.m_SelectionPopupContext.m_pScrollRegion = &s_AspectApplyScrollRegion;
	const int CurrentApplyMode = g_Config.m_BcCustomAspectRatioApplyMode;
	const int NewApplyMode = Ui()->DoDropDown(&ApplyDropDown, CurrentApplyMode, apAspectApplyNames, (int)std::size(apAspectApplyNames), s_AspectApplyState);
	if(NewApplyMode != CurrentApplyMode)
	{
		g_Config.m_BcCustomAspectRatioApplyMode = NewApplyMode;
		GameClient()->m_TClient.SetForcedAspect();
	}

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Button, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCustomAspectRatioCursorNative, BcLocalize("Cursor as without stretch"), &g_Config.m_BcCustomAspectRatioCursorNative, &Button, LineSize);

	const int EffectiveAspectMode = g_Config.m_BcCustomAspectRatioMode >= 0 ? g_Config.m_BcCustomAspectRatioMode : (g_Config.m_BcCustomAspectRatio > 0 ? 1 : 0);
	static CLineInputNumber s_CustomAspectNumeratorInput;
	static CLineInputNumber s_CustomAspectDenominatorInput;
	static bool s_CustomAspectInitialized = false;
	static int s_LastSyncedNum = -1;
	static int s_LastSyncedDen = -1;
	if(EffectiveAspectMode == 2)
	{
		const int CfgNum = g_Config.m_BcCustomAspectRatioNum > 0 ? g_Config.m_BcCustomAspectRatioNum : 16;
		const int CfgDen = g_Config.m_BcCustomAspectRatioDen > 0 ? g_Config.m_BcCustomAspectRatioDen : 9;
		if(!s_CustomAspectNumeratorInput.IsActive() && !s_CustomAspectDenominatorInput.IsActive() &&
			(!s_CustomAspectInitialized || s_LastSyncedNum != CfgNum || s_LastSyncedDen != CfgDen))
		{
			s_CustomAspectNumeratorInput.SetInteger(CfgNum);
			s_CustomAspectDenominatorInput.SetInteger(CfgDen);
			s_LastSyncedNum = CfgNum;
			s_LastSyncedDen = CfgDen;
			s_CustomAspectInitialized = true;
		}

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		CUIRect RatioLabel, RatioControls;
		MainView.HSplitTop(LineSize, &Button, &MainView);
		SplitRowLabelControl(Button, RatioLabel, RatioControls);
		Ui()->DoLabel(&RatioLabel, BcLocalize("Custom size"), 14.0f, TEXTALIGN_ML);

		CUIRect NumeratorRect, SeparatorRect, DenominatorRect;
		const float Gap = std::min(6.0f, RatioControls.w * 0.08f);
		const float SeparatorWidth = std::min(12.0f, RatioControls.w * 0.18f);
		const float FieldWidth = std::max(1.0f, (RatioControls.w - SeparatorWidth - 2.0f * Gap) / 2.0f);
		RatioControls.VSplitLeft(FieldWidth, &NumeratorRect, &RatioControls);
		RatioControls.VSplitLeft(Gap, nullptr, &RatioControls);
		RatioControls.VSplitLeft(SeparatorWidth, &SeparatorRect, &RatioControls);
		RatioControls.VSplitLeft(Gap, nullptr, &RatioControls);
		RatioControls.VSplitLeft(FieldWidth, &DenominatorRect, nullptr);

		Ui()->DoEditBox(&s_CustomAspectNumeratorInput, &NumeratorRect, 14.0f);
		Ui()->DoLabel(&SeparatorRect, ":", 14.0f, TEXTALIGN_MC);
		Ui()->DoEditBox(&s_CustomAspectDenominatorInput, &DenominatorRect, 14.0f);

		const int InputNum = std::max(1, s_CustomAspectNumeratorInput.GetInteger());
		const int InputDen = std::max(1, s_CustomAspectDenominatorInput.GetInteger());
		const bool HasPendingCustomChange = InputNum != g_Config.m_BcCustomAspectRatioNum || InputDen != g_Config.m_BcCustomAspectRatioDen;

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		CUIRect ButtonSpace, ApplyButton;
		MainView.HSplitTop(LineSize, &Button, &MainView);
		SplitRowLabelControl(Button, ButtonSpace, ApplyButton);
		(void)ButtonSpace;
		static CButtonContainer s_AspectApplyButton;
		if(DoButton_Menu(&s_AspectApplyButton, BcLocalize("Apply"), HasPendingCustomChange ? 0 : -1, &ApplyButton) && HasPendingCustomChange)
		{
			g_Config.m_BcCustomAspectRatioNum = InputNum;
			g_Config.m_BcCustomAspectRatioDen = InputDen;
			g_Config.m_BcCustomAspectRatio = std::clamp((int)std::lround((double)InputNum * 100.0 / (double)InputDen), 100, 1000);
			s_LastSyncedNum = InputNum;
			s_LastSyncedDen = InputDen;
			GameClient()->m_TClient.SetForcedAspect();
		}
	}
	else
	{
		s_CustomAspectInitialized = false;
		s_LastSyncedNum = -1;
		s_LastSyncedDen = -1;
	}

	if(AspectBlocked)
	{
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Label, &MainView);
		TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
		Ui()->DoLabel(&Label, BcLocalize("Unavailable while camera zoom is disabled"), 14.0f, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const float PhysicBallsBlockHeight = LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + 25.0f;
	CUIRect PhysicBallsBlock;
	RightColumn.HSplitTop(PhysicBallsBlockHeight, &PhysicBallsBlock, &RightColumn);

	CUIRect PhysicBallsBlockBg = PhysicBallsBlock;
	PhysicBallsBlockBg.w += BlockPadding;
	PhysicBallsBlockBg.h += BlockPadding;
	PhysicBallsBlockBg.x -= BlockPadding * 0.5f;
	PhysicBallsBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&PhysicBallsBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcPhysicBallsSpawnCount, &PhysicBallsBlockBg);

	MainView = PhysicBallsBlock;
	MainView.HSplitTop(LineSize, &Label, &MainView);
	CUIRect PhysicBallsTitleLabel = Label;
	PhysicBallsTitleLabel.VSplitRight(MarginSmall, &PhysicBallsTitleLabel, nullptr);
	BcMenuBadges::DrawEClient(Graphics(), Ui(), TextRender(), &PhysicBallsTitleLabel, MarginSmall);
	Ui()->DoLabel(&PhysicBallsTitleLabel, BcLocalize("Physic Balls"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Button, &MainView);
	char aBallAmount[64];
	str_format(aBallAmount, sizeof(aBallAmount), BcLocalize("Ball amount: %d"), (int)GameClient()->m_PhysicBalls.GetBallCount());
	CUIRect BallAmountLabel, ClearBallsButton;
	Button.VSplitRight(LineSize + 8.0f, &BallAmountLabel, &ClearBallsButton);
	Ui()->DoLabel(&BallAmountLabel, aBallAmount, 14.0f, TEXTALIGN_ML);
	static CButtonContainer s_ClearPhysicBallsButton;
	if(Ui()->DoButton_FontIcon(&s_ClearPhysicBallsButton, FontIcon::TRASH, 0, &ClearBallsButton, BUTTONFLAG_LEFT))
		GameClient()->m_PhysicBalls.OnReset();
	Ui()->DoToolTip(&s_ClearPhysicBallsButton, &ClearBallsButton, BcLocalize("Clear all balls"));

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Button, &MainView);
	{
		static CLineInput s_PhysicBallsSkinInput;
		s_PhysicBallsSkinInput.SetBuffer(g_Config.m_BcPhysicBallsSkin, sizeof(g_Config.m_BcPhysicBallsSkin));
		s_PhysicBallsSkinInput.SetEmptyText("volleyball");
		CUIRect SkinLabel, SkinField;
		Button.VSplitLeft(70.0f, &SkinLabel, &Button);
		Button.VSplitLeft(MarginSmall, nullptr, &Button);
		Button.VSplitLeft(140.0f, &SkinField, nullptr);
		Ui()->DoLabel(&SkinLabel, BcLocalize("Ball skin"), 14.0f, TEXTALIGN_ML);
		Ui()->DoEditBox(&s_PhysicBallsSkinInput, &SkinField, 14.0f);
	}

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(LineSize, &Button, &MainView);
	Ui()->DoScrollbarOption(&g_Config.m_BcPhysicBallsSpawnCount, &g_Config.m_BcPhysicBallsSpawnCount, &Button, BcLocalize("Spawn count"), 1, 50);

	MainView.HSplitTop(MarginSmall, nullptr, &MainView);
	MainView.HSplitTop(25.0f, &Button, &MainView);
	CUIRect SpawnBallButton, SpawnCursorButton;
	Button.VSplitLeft(110.0f, &SpawnBallButton, &Button);
	Button.VSplitLeft(MarginSmall, nullptr, &Button);
	Button.VSplitLeft(130.0f, &SpawnCursorButton, nullptr);
	static CButtonContainer s_SpawnPhysicBallButton;
	static CButtonContainer s_SpawnPhysicBallCursorButton;
	const ColorRGBA PhysicBallButtonColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f);
	const int PhysicBallsSpawnCount = std::clamp(g_Config.m_BcPhysicBallsSpawnCount, 1, 50);
	if(DoButton_Menu(&s_SpawnPhysicBallButton, BcLocalize("New Ball"), 0, &SpawnBallButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, PhysicBallButtonColor))
	{
		for(int i = 0; i < PhysicBallsSpawnCount; i++)
			GameClient()->m_PhysicBalls.NewBallPlayer(60.0f);
	}
	if(DoButton_Menu(&s_SpawnPhysicBallCursorButton, BcLocalize("New Ball Cursor"), 0, &SpawnCursorButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, PhysicBallButtonColor))
	{
		for(int i = 0; i < PhysicBallsSpawnCount; i++)
			GameClient()->m_PhysicBalls.NewBallCursor(60.0f);
	}

	const float RightColumnEndY = RightColumn.y;
	CUIRect VisualsScrollContentRect;
	VisualsScrollContentRect.x = VisualsScrollContentX;
	VisualsScrollContentRect.y = std::max(LeftColumnEndY, RightColumnEndY) + MarginSmall * 2.0f;
	VisualsScrollContentRect.w = VisualsScrollContentW;
	VisualsScrollContentRect.h = 0.0f;
	s_VisualsScrollRegion.AddRect(VisualsScrollContentRect);
	s_VisualsScrollRegion.End();
}

void CMenus::DoTickAmountSlider(int *pValue, const CUIRect *pRect, const char *pLabel, int Min, int Max, int Scale)
{
	CUIRect Button = *pRect;
	int Value = std::clamp(*pValue, Min, Max);

	const int Increment = std::max(1, (Max - Min) / 35);
	if(Input()->ModifierIsPressed() && Input()->KeyPress(KEY_MOUSE_WHEEL_UP) && Ui()->MouseInside(&Button))
		Value = std::clamp(Value + Increment, Min, Max);
	if(Input()->ModifierIsPressed() && Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN) && Ui()->MouseInside(&Button))
		Value = std::clamp(Value - Increment, Min, Max);

	char aBuf[256];
	char aValueBuf[64];
	// bestclient
	if(BestClientUiTheme::IsNewScrollbar())
	{
		str_format(aValueBuf, sizeof(aValueBuf), "%.2f %s", Value / (float)Scale, BcLocalize("ticks"));
		str_copy(aBuf, pLabel);
	}
	else
		str_format(aBuf, sizeof(aBuf), "%s: %.2f %s", pLabel, Value / (float)Scale, BcLocalize("ticks"));
	// bestclient

	CUIRect Label, ScrollBar;
	Button.VSplitMid(&Label, &ScrollBar, std::min(10.0f, Button.w * 0.05f));
	Ui()->DoLabel(&Label, aBuf, Label.h * CUi::ms_FontmodHeight * 0.8f, TEXTALIGN_ML);

	const float Rel = (Value - Min) / (float)(Max - Min);
	// bestclient
	const float NewRel = Ui()->DoScrollbarH(pValue, &ScrollBar, Rel, nullptr, BestClientUiTheme::IsNewScrollbar() ? aValueBuf : nullptr);
	// bestclient
	Value = (int)(Min + NewRel * (Max - Min) + 0.5f);
	*pValue = std::clamp(Value, Min, Max);
}

void CMenus::RenderAutoVoteThreshold(CUIRect &Column, float LineSize)
{
	static CButtonContainer s_Time, s_Progress;
	CUIRect Row, TimeButton, ProgressButton;
	Column.HSplitTop(LineSize, &Row, &Column);
	Row.HMargin(2.0f, &Row);
	Row.VSplitMid(&TimeButton, &ProgressButton, 2.0f);
	if(DoButton_Menu(&s_Time, BcLocalize("Time"), !g_Config.m_BcAutoVoteUseProgress, &TimeButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
		g_Config.m_BcAutoVoteUseProgress = 0;
	if(DoButton_Menu(&s_Progress, BcLocalize("Map progress"), g_Config.m_BcAutoVoteUseProgress, &ProgressButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
		g_Config.m_BcAutoVoteUseProgress = 1;

	Column.HSplitTop(LineSize, &Row, &Column);
	if(!g_Config.m_BcAutoVoteUseProgress)
	{
		Ui()->DoScrollbarOption(&g_Config.m_TcAutoVoteWhenFarTime, &g_Config.m_TcAutoVoteWhenFarTime, &Row, TCLocalize("Minimum Time"), 1, 20, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_NOCLAMPVALUE, " minutes");
		return;
	}

	Ui()->DoScrollbarOption(&g_Config.m_BcAutoVoteMinProgress, &g_Config.m_BcAutoVoteMinProgress, &Row, BcLocalize("Minimum progress"), 1, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
	if(!GameClient()->m_FinishPrediction.IsPercentageEnabled())
	{
		Column.HSplitTop(LineSize, &Row, &Column);
		const auto PreviousColor = TextRender()->GetTextColor();
		TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
		Ui()->DoLabel(&Row, BcLocalize("Enable Finish Prediction and Show percentage"), 12.0f, TEXTALIGN_ML);
		TextRender()->TextColor(PreviousColor);
	}
}

void CMenus::RenderSettingsBestClientGameplay(CUIRect MainView)
{
	const float LineSize = 20.0f;
	const float MarginSmall = 5.0f;
	const float HeadlineFontSize = 20.0f;
	const float FontSize = 14.0f;
	const float EditBoxFontSize = 12.0f;
	const float MarginBetweenViews = 30.0f;
	const float BlockPadding = MarginBetweenViews * 0.6666f;
	const float WheelPreviewHeight = 96.0f;

	static CScrollRegion s_GameplayScrollRegion;
	CScrollRegionParams GameplayScrollParams;
	GameplayScrollParams.m_ScrollUnit = 60.0f;
	GameplayScrollParams.m_ScrollbarMargin = 5.0f;
	s_GameplayScrollRegion.Begin(&MainView, &GameplayScrollParams);
	const auto DoGameplayNameTooltip = [&](CUIRect Name, const void *pId, const char *pName, float NameFontSize, const char *pTip) {
		if(!Ui()->MouseHovered(&Name) || Ui()->IsPopupOpen() || Ui()->ActiveItem() || Ui()->MouseButton(0) || Ui()->MouseButton(1) || Ui()->MouseButton(2))
			return;

		Name.w = std::min(Name.w, TextRender()->TextWidth(NameFontSize, pName));
		if(Ui()->MouseHovered(&Name))
		{
			Ui()->SetHotItem(pId);
			Ui()->DoToolTip(pId, &Name, pTip, 360.0f);
		}
	};
	const auto DoGameplayHeader = [&](const CUIRect &Row, const void *pId, const char *pName, const char *pTip) {
		Ui()->DoLabel(&Row, pName, HeadlineFontSize, TEXTALIGN_ML);
		DoGameplayNameTooltip(Row, pId, pName, HeadlineFontSize, pTip);
	};
	const auto DoGameplayTooltipCheckbox = [&](CUIRect Row, int &Value, const char *pName, const char *pTip) {
		CUIRect Name;
		Row.VSplitLeft(Row.h + 5.0f, nullptr, &Name);
		const float NameFontSize = (Row.h - 4.0f) * CUi::ms_FontmodHeight;
		DoButton_CheckBoxAutoVMarginAndSet(&Value, pName, &Value, &Row, LineSize);
		DoGameplayNameTooltip(Name, &Value, pName, NameFontSize, pTip);
	};
	MainView.VSplitRight(5.0f, &MainView, nullptr);
	MainView.VSplitLeft(5.0f, nullptr, &MainView);
	const float GameplayScrollContentX = MainView.x;
	const float GameplayScrollContentW = MainView.w;

	CUIRect Content, Label, Button, LeftView, RightView;

	MainView.VSplitMid(&LeftView, &RightView, MarginBetweenViews);
	LeftView.VSplitLeft(MarginSmall, nullptr, &LeftView);
	RightView.VSplitRight(MarginSmall, &RightView, nullptr);

	CUIRect LeftColumn = LeftView;
	LeftColumn.HSplitTop(10.0f, nullptr, &LeftColumn);

	const int InputsMode = g_Config.m_BcInputs;
	const bool InputsEnabled = InputsMode != BC_INPUTS_OFF;
	const bool InputsBestMode = InputsMode == BC_INPUTS_BEST;
	const bool InputsSnowMode = InputsMode == BC_INPUTS_SNOW;
	const bool InputsNovaMode = InputsMode == BC_INPUTS_NOVA;
	const bool SnowHookAmountEnabled = InputsSnowMode && g_Config.m_BcSnowInputHookAmountEnabled;
	const int InputsModeRows = InputsBestMode ? 6 : 2 + InputsSnowMode + SnowHookAmountEnabled + InputsNovaMode;
	const float InputsExpandedTargetHeight = (2 + InputsModeRows) * (MarginSmall + LineSize);
	const float InputsExpandedHeight = BC_MODULE_REVEAL(InputsEnabled, InputsExpandedTargetHeight, Client()->RenderFrameTime());
	const float InputsHeaderHeight = LineSize + MarginSmall + LineSize;
	const bool InputDebounceBlocked = GameClient()->m_Controls.IsInputDebounceBlocked();
	const float InputsFooterLines = (g_Config.m_ClSubTickAiming ? 3.0f : 4.0f) + (InputDebounceBlocked ? 1.0f : 0.0f);
	const float InputsBlockHeight = InputsHeaderHeight + InputsExpandedHeight + InputsFooterLines * (MarginSmall + LineSize);

	CUIRect InputsBlock;
	LeftColumn.HSplitTop(InputsBlockHeight, &InputsBlock, &LeftColumn);

	CUIRect InputsBlockBg = InputsBlock;
	InputsBlockBg.w += BlockPadding;
	InputsBlockBg.h += BlockPadding;
	InputsBlockBg.x -= BlockPadding * 0.5f;
	InputsBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&InputsBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcInputs, &InputsBlockBg);

	InputsBlock.HSplitTop(LineSize, &Label, &InputsBlock);
	static char s_InputsTooltip;
	DoGameplayHeader(Label, &s_InputsTooltip, BcLocalize("Inputs"), BcLocalize("Changes how the client predicts your movement so controls feel more responsive and there is no visual delay."));
	InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);

	InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
	{
		static CButtonContainer s_InputsEnabledButton;
		static int s_LastNonOffMode = BC_INPUTS_FAST;
		if(InputsEnabled)
			s_LastNonOffMode = InputsMode;
		if(DoButton_CheckBox(&s_InputsEnabledButton, BcLocalize("Enable"), InputsEnabled, &Content))
			g_Config.m_BcInputs = InputsEnabled ? BC_INPUTS_OFF : s_LastNonOffMode;
	}

	if(InputsExpandedHeight > 0.5f)
	{
		constexpr int aModes[] = {BC_INPUTS_MEOW, BC_INPUTS_SNOW, BC_INPUTS_NEXT, BC_INPUTS_NOVA};
		constexpr int NumModes = std::size(aModes);
		int *const apAmounts[] = {&g_Config.m_BcMeowInputAmount, &g_Config.m_BcSnowInputAmount, &g_Config.m_BcNextInputAmount, &g_Config.m_BcNovaInputAmount};
		int *const apOthers[] = {&g_Config.m_BcMeowInputOthers, &g_Config.m_BcSnowInputOthers, &g_Config.m_BcNextInputOthers, &g_Config.m_BcNovaInputOthers};

		CUIRect Visible = InputsBlock;
		Visible.h = InputsExpandedHeight;
		Ui()->ClipEnable(&Visible);

		InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
		InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
		{
			static CButtonContainer s_InputsFast, s_InputsBest, s_InputsSaiko, s_InputsDelta, s_InputsF, s_InputsCloud;
			CUIRect ButtonsRect = Button;
			const float Spacing = 2.0f;
			const float InputButtonWidth = (ButtonsRect.w - Spacing * 5.0f) / 6.0f;

			CUIRect FastButton, BestButton, SaikoButton, DeltaButton, FButton, CloudButton;
			ButtonsRect.VSplitLeft(InputButtonWidth, &FastButton, &ButtonsRect);
			ButtonsRect.VSplitLeft(Spacing, nullptr, &ButtonsRect);
			ButtonsRect.VSplitLeft(InputButtonWidth, &BestButton, &ButtonsRect);
			ButtonsRect.VSplitLeft(Spacing, nullptr, &ButtonsRect);
			ButtonsRect.VSplitLeft(InputButtonWidth, &SaikoButton, &ButtonsRect);
			ButtonsRect.VSplitLeft(Spacing, nullptr, &ButtonsRect);
			ButtonsRect.VSplitLeft(InputButtonWidth, &DeltaButton, &ButtonsRect);
			ButtonsRect.VSplitLeft(Spacing, nullptr, &ButtonsRect);
			ButtonsRect.VSplitLeft(InputButtonWidth, &FButton, &ButtonsRect);
			ButtonsRect.VSplitLeft(Spacing, nullptr, &ButtonsRect);
			CloudButton = ButtonsRect;

			FastButton.HMargin(2.0f, &FastButton);
			BestButton.HMargin(2.0f, &BestButton);
			SaikoButton.HMargin(2.0f, &SaikoButton);
			DeltaButton.HMargin(2.0f, &DeltaButton);
			FButton.HMargin(2.0f, &FButton);
			CloudButton.HMargin(2.0f, &CloudButton);

			if(DoButton_Menu(&s_InputsFast, BcLocalize("Fast"), InputsMode == BC_INPUTS_FAST, &FastButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
				g_Config.m_BcInputs = BC_INPUTS_FAST;
			if(DoButton_Menu(&s_InputsBest, BcLocalize("Best"), InputsMode == BC_INPUTS_BEST, &BestButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_NONE))
				g_Config.m_BcInputs = BC_INPUTS_BEST;
			if(DoButton_Menu(&s_InputsSaiko, BcLocalize("Saiko"), InputsMode == BC_INPUTS_SAIKO, &SaikoButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_NONE))
				g_Config.m_BcInputs = BC_INPUTS_SAIKO;
			if(DoButton_Menu(&s_InputsDelta, BcLocalize("Delta"), InputsMode == BC_INPUTS_DELTA, &DeltaButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_NONE))
				g_Config.m_BcInputs = BC_INPUTS_DELTA;
			if(DoButton_Menu(&s_InputsF, BcLocalize("F"), InputsMode == BC_INPUTS_F, &FButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_NONE))
				g_Config.m_BcInputs = BC_INPUTS_F;
			if(DoButton_Menu(&s_InputsCloud, BcLocalize("Cloud"), InputsMode == BC_INPUTS_CLOUD, &CloudButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
				g_Config.m_BcInputs = BC_INPUTS_CLOUD;
		}

		InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
		InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
		{
			static CButtonContainer s_aModeButtons[NumModes];
			const char *apLabels[] = {BcLocalize("Meow"), Localize("Snow", "Inputs"), Localize("Next", "Inputs"), Localize("Nova", "Inputs")};
			CUIRect ButtonsRect = Button;
			const float Spacing = 2.0f;
			const float Width = (ButtonsRect.w - (NumModes - 1) * Spacing) / NumModes;
			for(int i = 0; i < NumModes; i++)
			{
				CUIRect ModeButton;
				ButtonsRect.VSplitLeft(Width, &ModeButton, &ButtonsRect);
				if(i < NumModes - 1)
					ButtonsRect.VSplitLeft(Spacing, nullptr, &ButtonsRect);
				ModeButton.HMargin(2.0f, &ModeButton);
				const int Corners = i == 0 ? IGraphics::CORNER_L : i == NumModes - 1 ? IGraphics::CORNER_R :
												       IGraphics::CORNER_NONE;
				if(InputsMode != aModes[i])
				{
					BestClientSettingsSearch::DrawItemHighlight(apAmounts[i], &ModeButton);
					BestClientSettingsSearch::DrawItemHighlight(apOthers[i], &ModeButton);
					if(aModes[i] == BC_INPUTS_NOVA)
						BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcNovaInputPredictionSystem, &ModeButton);
					if(aModes[i] == BC_INPUTS_SNOW)
					{
						BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcSnowInputHookAmountEnabled, &ModeButton);
						BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcSnowInputHookAmount, &ModeButton);
					}
				}
				if(DoButton_Menu(&s_aModeButtons[i], apLabels[i], InputsMode == aModes[i], &ModeButton, BUTTONFLAG_LEFT, nullptr, Corners))
				{
					g_Config.m_BcInputs = aModes[i];
					if(InputsMode == aModes[i])
						continue;
					if(aModes[i] == BC_INPUTS_SNOW && g_Config.m_BcSnowInputAmount == 0)
						g_Config.m_BcSnowInputAmount = std::clamp(g_Config.m_TcFastInputAmount * 5, 0, 500);
					if(aModes[i] == BC_INPUTS_NEXT && g_Config.m_BcNextInputAmount == 0)
					{
						int Amount = 0;
						switch(InputsMode)
						{
						case BC_INPUTS_FAST: Amount = g_Config.m_TcFastInputAmount * 5; break;
						case BC_INPUTS_MEOW: Amount = round_to_int(g_Config.m_BcMeowInputAmount / 10000.0f); break;
						case BC_INPUTS_SNOW: Amount = g_Config.m_BcSnowInputAmount; break;
						case BC_INPUTS_SAIKO: Amount = g_Config.m_BcSaikoInputAmount; break;
						}
						g_Config.m_BcNextInputAmount = std::clamp(Amount, 0, 500);
					}
				}
			}
		}

		if(InputsMode == BC_INPUTS_FAST)
		{
			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			DoSliderWithScaledValue(&g_Config.m_TcFastInputAmount, &g_Config.m_TcFastInputAmount, &Button, BcLocalize("Prediction offset"), 1, 40, 1, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_NOCLAMPVALUE, BcLocalize(" ms"));

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_TcFastInputOthers, BcLocalize("Fast Input others"), &g_Config.m_TcFastInputOthers, &Content, LineSize);
		}
		else if(InputsMode == BC_INPUTS_BEST)
		{
			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			DoTickAmountSlider(&g_Config.m_BcBestInputAmount, &Button, BcLocalize("Prediction offset"), 0, 1000);

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			Ui()->DoScrollbarOption(&g_Config.m_BcBestInputSmoothing, &g_Config.m_BcBestInputSmoothing, &Button, BcLocalize("Smoothing"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			Ui()->DoScrollbarOption(&g_Config.m_BcBestInputLatencyComp, &g_Config.m_BcBestInputLatencyComp, &Button, BcLocalize("Latency compensation"), 0, 50, &CUi::ms_LinearScrollbarScale, 0, "%");

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Label, &InputsBlock);
			Ui()->DoLabel(&Label, BcLocalize("Interpolation"), Label.h * CUi::ms_FontmodHeight * 0.8f, TEXTALIGN_ML);

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			{
				static CButtonContainer s_aInterpolationButtons[3];
				static const char *s_apInterpolationNames[] = {"Linear", "Cubic", "Smooth"};
				static const int s_aInterpolationValues[] = {1, 2, 3};

				CUIRect ButtonsRect = Button;
				const float Spacing = 2.0f;
				const float InterpolationButtonWidth = (ButtonsRect.w - Spacing * 2.0f) / 3.0f;
				for(int i = 0; i < 3; ++i)
				{
					CUIRect InterpolationButton;
					if(i < 2)
					{
						ButtonsRect.VSplitLeft(InterpolationButtonWidth, &InterpolationButton, &ButtonsRect);
						ButtonsRect.VSplitLeft(Spacing, nullptr, &ButtonsRect);
					}
					else
						InterpolationButton = ButtonsRect;
					InterpolationButton.HMargin(2.0f, &InterpolationButton);

					int Corners = IGraphics::CORNER_NONE;
					if(i == 0)
						Corners = IGraphics::CORNER_L;
					else if(i == 2)
						Corners = IGraphics::CORNER_R;

					if(DoButton_Menu(&s_aInterpolationButtons[i], BcLocalize(s_apInterpolationNames[i]), g_Config.m_BcBestInputInterpolation == s_aInterpolationValues[i], &InterpolationButton, BUTTONFLAG_LEFT, nullptr, Corners))
						g_Config.m_BcBestInputInterpolation = s_aInterpolationValues[i];
				}
			}

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcBestInputOthers, BcLocalize("Best input others"), &g_Config.m_BcBestInputOthers, &Content, LineSize);
		}
		else if(InputsMode == BC_INPUTS_SAIKO)
		{
			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			DoTickAmountSlider(&g_Config.m_BcSaikoInputAmount, &Button, BcLocalize("Prediction offset"), 0, 500);

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSaikoInputOthers, BcLocalize("Saiko input others"), &g_Config.m_BcSaikoInputOthers, &Content, LineSize);
		}
		else if(InputsMode == BC_INPUTS_DELTA)
		{
			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			DoTickAmountSlider(&g_Config.m_BcDeltaInputAmount, &Button, BcLocalize("Prediction offset"), 0, 500);

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDeltaInputOthers, BcLocalize("Delta input others"), &g_Config.m_BcDeltaInputOthers, &Content, LineSize);
		}
		else if(InputsMode == BC_INPUTS_F)
		{
			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			DoTickAmountSlider(&g_Config.m_BcFInputAmount, &Button, BcLocalize("Prediction offset"), 0, 5000, 1000);

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFInputOthers, BcLocalize("F input others"), &g_Config.m_BcFInputOthers, &Content, LineSize);
		}
		else if(InputsMode == BC_INPUTS_CLOUD)
		{
			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			DoTickAmountSlider(&g_Config.m_BcCloudInputAmount, &Button, BcLocalize("Prediction offset"), 0, 500);

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCloudInputOthers, BcLocalize("Cloud input others"), &g_Config.m_BcCloudInputOthers, &Content, LineSize);
		}
		else if(InputsMode >= BC_INPUTS_MEOW && InputsMode <= BC_INPUTS_NOVA)
		{
			const int ModeIndex = InputsMode - BC_INPUTS_MEOW;
			const bool MeowMode = InputsMode == BC_INPUTS_MEOW;
			int *pAmount = apAmounts[ModeIndex];
			int *pOthers = apOthers[ModeIndex];

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
			BestClientSettingsSearch::DrawItemHighlight(pAmount, &Button);
			DoTickAmountSlider(pAmount, &Button, BcLocalize("Prediction offset"), 0, MeowMode ? 5000000 : 500, MeowMode ? 1000000 : 100);

			if(InputsSnowMode)
			{
				InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
				InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
				if(!SnowHookAmountEnabled)
					BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcSnowInputHookAmount, &Content);
				DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSnowInputHookAmountEnabled, BcLocalize("Separate hook amount"), &g_Config.m_BcSnowInputHookAmountEnabled, &Content, LineSize);
				if(!SnowHookAmountEnabled && g_Config.m_BcSnowInputHookAmountEnabled)
					g_Config.m_BcSnowInputHookAmount = std::clamp((g_Config.m_BcSnowInputAmount + 2) / 5, 1, 100);
				if(SnowHookAmountEnabled)
				{
					InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
					InputsBlock.HSplitTop(LineSize, &Button, &InputsBlock);
					BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcSnowInputHookAmount, &Button);
					DoSliderWithScaledValue(&g_Config.m_BcSnowInputHookAmount, &g_Config.m_BcSnowInputHookAmount, &Button, BcLocalize("Hook amount"), 1, 100, 1, &CUi::ms_LinearScrollbarScale, 0, BcLocalize(" ms"));
				}
			}

			InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
			InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
			DoButton_CheckBoxAutoVMarginAndSet(pOthers, BcLocalize("Apply to other tees"), pOthers, &Content, LineSize);

			if(InputsNovaMode)
			{
				InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
				InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
				DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcNovaInputPredictionSystem, BcLocalize("NovaClient predictions system"), &g_Config.m_BcNovaInputPredictionSystem, &Content, LineSize);
			}
		}

		Ui()->ClipDisable();
	}

	InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
	InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
	DoGameplayTooltipCheckbox(Content, g_Config.m_ClSubTickAiming, BcLocalize("Sub-Tick aiming"), BcLocalize("Remembers where you were aiming when you pressed hook or fire, even if you move the mouse right afterward."));

	if(!g_Config.m_ClSubTickAiming)
	{
		InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
		InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_TcFastInputRepredictHook, BcLocalize("Repredict on mid-tick hook direction change (may lag)"), &g_Config.m_TcFastInputRepredictHook, &Content, LineSize);
	}

	InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
	InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
	DoGameplayTooltipCheckbox(Content, g_Config.m_BcAutoMargin, BcLocalize("Auto margin"), BcLocalize("Adjusts movement prediction based on your ping to reduce jerky movement when your connection is unstable."));

	InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
	InputsBlock.HSplitTop(LineSize, &Content, &InputsBlock);
	DoGameplayTooltipCheckbox(Content, g_Config.m_BcInputDebounce, BcLocalize("Input Debounce"), BcLocalize("Keeps short movement, jump, or hook presses from being missed, even if you release the key right away."));

	if(InputDebounceBlocked)
	{
		InputsBlock.HSplitTop(MarginSmall, nullptr, &InputsBlock);
		InputsBlock.HSplitTop(LineSize, &Label, &InputsBlock);
		TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
		Ui()->DoLabel(&Label, BcLocalize("Looks like you're on a server where this feature is forbidden"), FontSize, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	LeftColumn.HSplitTop(MarginBetweenViews, nullptr, &LeftColumn);

	const bool SnapTapBlocked = GameClient()->m_SnapTap.IsBlockedByCommunity();
	const bool SnapTapExpanded = g_Config.m_BcSnapTap != 0;
	const float SnapTapHeaderHeight = LineSize + MarginSmall + LineSize;
	const float SnapTapExpandedTargetHeight = MarginSmall + LineSize;
	const float SnapTapExpandedHeight = BC_MODULE_REVEAL(SnapTapExpanded, SnapTapExpandedTargetHeight, Client()->RenderFrameTime());
	const float SnapTapBlockedHintHeight = SnapTapBlocked ? (MarginSmall + LineSize) : 0.0f;
	const float SnapTapBlockHeight = SnapTapHeaderHeight + SnapTapExpandedHeight + SnapTapBlockedHintHeight;

	CUIRect SnapTapBlock;
	LeftColumn.HSplitTop(SnapTapBlockHeight, &SnapTapBlock, &LeftColumn);

	CUIRect SnapTapBlockBg = SnapTapBlock;
	SnapTapBlockBg.w += BlockPadding;
	SnapTapBlockBg.h += BlockPadding;
	SnapTapBlockBg.x -= BlockPadding * 0.5f;
	SnapTapBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&SnapTapBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcSnapTap, &SnapTapBlockBg);

	SnapTapBlock.HSplitTop(LineSize, &Label, &SnapTapBlock);
	static char s_SnapTapTooltip;
	DoGameplayHeader(Label, &s_SnapTapTooltip, BcLocalize("Snap Tap"), BcLocalize("Change direction without releasing the first key. Hold left, then press right to start moving right."));
	SnapTapBlock.HSplitTop(MarginSmall, nullptr, &SnapTapBlock);

	SnapTapBlock.HSplitTop(LineSize, &Content, &SnapTapBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSnapTap, BcLocalize("Enable"), &g_Config.m_BcSnapTap, &Content, LineSize);

	if(SnapTapExpandedHeight > 0.5f)
	{
		CUIRect Visible = SnapTapBlock;
		Visible.h = SnapTapExpandedHeight;
		Ui()->ClipEnable(&Visible);

		SnapTapBlock.HSplitTop(MarginSmall, nullptr, &SnapTapBlock);
		SnapTapBlock.HSplitTop(LineSize, &Button, &SnapTapBlock);

		const int Min = 0;
		const int Max = 200;
		int Value = std::clamp(g_Config.m_BcSnapTapDelay, Min, Max);
		const int Increment = std::max(1, (Max - Min) / 35);
		if(Input()->ModifierIsPressed() && Input()->KeyPress(KEY_MOUSE_WHEEL_UP) && Ui()->MouseInside(&Button))
			Value = std::clamp(Value + Increment, Min, Max);
		if(Input()->ModifierIsPressed() && Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN) && Ui()->MouseInside(&Button))
			Value = std::clamp(Value - Increment, Min, Max);

		char aBuf[256];
		char aValueBuf[64];
		// bestclient
		if(BestClientUiTheme::IsNewScrollbar())
		{
			if(Value == 0)
				str_copy(aValueBuf, BcLocalize("Off"));
			else
				str_format(aValueBuf, sizeof(aValueBuf), BcLocalize("%dms"), Value);
			str_copy(aBuf, BcLocalize("Delay"));
		}
		else if(Value == 0)
			str_format(aBuf, sizeof(aBuf), "%s: %s", BcLocalize("Delay"), BcLocalize("Off"));
		else
			str_format(aBuf, sizeof(aBuf), BcLocalize("%s: %dms"), BcLocalize("Delay"), Value);
		// bestclient

		CUIRect DelayLabel, ScrollBar;
		Button.VSplitMid(&DelayLabel, &ScrollBar, std::min(10.0f, Button.w * 0.05f));
		Ui()->DoLabel(&DelayLabel, aBuf, DelayLabel.h * CUi::ms_FontmodHeight * 0.8f, TEXTALIGN_ML);

		const float Rel = (Value - Min) / (float)(Max - Min);
		// bestclient
		const float NewRel = Ui()->DoScrollbarH(&g_Config.m_BcSnapTapDelay, &ScrollBar, Rel, nullptr, BestClientUiTheme::IsNewScrollbar() ? aValueBuf : nullptr);
		// bestclient
		Value = (int)(Min + NewRel * (Max - Min) + 0.5f);
		g_Config.m_BcSnapTapDelay = std::clamp(Value, Min, Max);

		Ui()->ClipDisable();
	}

	if(SnapTapBlocked)
	{
		SnapTapBlock.HSplitTop(MarginSmall, nullptr, &SnapTapBlock);
		SnapTapBlock.HSplitTop(LineSize, &Label, &SnapTapBlock);
		TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
		Ui()->DoLabel(&Label, BcLocalize("Looks like you're on a server where this feature is forbidden"), FontSize, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	LeftColumn.HSplitTop(MarginBetweenViews, nullptr, &LeftColumn);

	const bool GoresModeExpanded = g_Config.m_BcGoresMode != 0;
	const float GoresModeHeaderHeight = LineSize + MarginSmall + LineSize;
	const float GoresModeExpandedTargetHeight = MarginSmall + LineSize;
	const float GoresModeExpandedHeight = BC_MODULE_REVEAL(GoresModeExpanded, GoresModeExpandedTargetHeight, Client()->RenderFrameTime());
	const float GoresModeBlockHeight = GoresModeHeaderHeight + GoresModeExpandedHeight;

	CUIRect GoresModeBlock;
	LeftColumn.HSplitTop(GoresModeBlockHeight, &GoresModeBlock, &LeftColumn);

	CUIRect GoresModeBlockBg = GoresModeBlock;
	GoresModeBlockBg.w += BlockPadding;
	GoresModeBlockBg.h += BlockPadding;
	GoresModeBlockBg.x -= BlockPadding * 0.5f;
	GoresModeBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&GoresModeBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcGoresMode, &GoresModeBlockBg);

	CUIRect GoresModeView = GoresModeBlock;
	GoresModeView.HSplitTop(LineSize, &Label, &GoresModeView);
	static char s_GoresModeTooltip;
	DoGameplayHeader(Label, &s_GoresModeTooltip, BcLocalize("Gores mode"), BcLocalize("The fire button cycles weapons. If the hammer is selected, the client switches to the pistol."));
	GoresModeView.HSplitTop(MarginSmall, nullptr, &GoresModeView);

	GoresModeView.HSplitTop(LineSize, &Content, &GoresModeView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcGoresMode, BcLocalize("Enable"), &g_Config.m_BcGoresMode, &Content, LineSize);

	if(GoresModeExpandedHeight > 0.5f)
	{
		CUIRect Visible = GoresModeView;
		Visible.h = GoresModeExpandedHeight;
		Ui()->ClipEnable(&Visible);

		GoresModeView.HSplitTop(MarginSmall, nullptr, &GoresModeView);
		GoresModeView.HSplitTop(LineSize, &Content, &GoresModeView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcGoresModeDisableIfWeapons, BcLocalize("Disable if you have shotgun, grenade or laser"), &g_Config.m_BcGoresModeDisableIfWeapons, &Content, LineSize);

		Ui()->ClipDisable();
	}

	LeftColumn.HSplitTop(MarginBetweenViews, nullptr, &LeftColumn);

	const bool OptimizerExpanded = g_Config.m_BcOptimizer != 0;
	const bool OptimizerFpsFogExpanded = OptimizerExpanded && g_Config.m_BcOptimizerFpsFog != 0;
	const float OptimizerHeaderHeight = LineSize + MarginSmall + LineSize;
	const float OptimizerFpsFogTargetHeight = 4.0f * (MarginSmall + LineSize);
	const float OptimizerFpsFogExpandedHeight = BC_MODULE_REVEAL_DUR(OptimizerFpsFogExpanded, OptimizerFpsFogTargetHeight, Client()->RenderFrameTime(), 0.16f);
	const float OptimizerExpandedTargetHeight = 4.0f * (MarginSmall + LineSize);
	const float OptimizerExpandedHeight = BC_MODULE_REVEAL(OptimizerExpanded, OptimizerExpandedTargetHeight, Client()->RenderFrameTime()) + OptimizerFpsFogExpandedHeight;
	const float OptimizerBlockHeight = OptimizerHeaderHeight + OptimizerExpandedHeight;

	CUIRect OptimizerBlock;
	LeftColumn.HSplitTop(OptimizerBlockHeight, &OptimizerBlock, &LeftColumn);

	CUIRect OptimizerBlockBg = OptimizerBlock;
	OptimizerBlockBg.w += BlockPadding;
	OptimizerBlockBg.h += BlockPadding;
	OptimizerBlockBg.x -= BlockPadding * 0.5f;
	OptimizerBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&OptimizerBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcOptimizer, &OptimizerBlockBg);

	CUIRect MainLeft = OptimizerBlock;
	MainLeft.HSplitTop(LineSize, &Label, &MainLeft);
	Ui()->DoLabel(&Label, BcLocalize("Optimizer"), HeadlineFontSize, TEXTALIGN_ML);
	MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);

	MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcOptimizer, BcLocalize("Enable"), &g_Config.m_BcOptimizer, &Content, LineSize);

	if(OptimizerExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainLeft;
		Visible.h = OptimizerExpandedHeight;
		Ui()->ClipEnable(&Visible);

		MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
		MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcOptimizerDisableParticles, BcLocalize("Disable all particles render"), &g_Config.m_BcOptimizerDisableParticles, &Content, LineSize);

		MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
		MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcOptimizerDisableQuads, BcLocalize("Disable map quads render"), &g_Config.m_BcOptimizerDisableQuads, &Content, LineSize);

		MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
		MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
		if(DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcOptimizerDisableHighDetail, BcLocalize("Disable high detail"), &g_Config.m_BcOptimizerDisableHighDetail, &Content, LineSize))
			GameClient()->m_Optimizer.OnOptimizerDisableHighDetailToggled();

		MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
		MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcOptimizerFpsFog, BcLocalize("FPS fog (cull outside limit)"), &g_Config.m_BcOptimizerFpsFog, &Content, LineSize);

		if(OptimizerFpsFogExpandedHeight > 0.5f)
		{
			CUIRect FogVisible = MainLeft;
			FogVisible.h = OptimizerFpsFogExpandedHeight;
			Ui()->ClipEnable(&FogVisible);

			MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
			MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcOptimizerFpsFogRenderRect, BcLocalize("Render FPS fog rectangle"), &g_Config.m_BcOptimizerFpsFogRenderRect, &Content, LineSize);

			MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
			MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcOptimizerFpsFogCullMapTiles, BcLocalize("Cull map tiles outside FPS fog"), &g_Config.m_BcOptimizerFpsFogCullMapTiles, &Content, LineSize);

			MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
			MainLeft.HSplitTop(LineSize, &Button, &MainLeft);
			static CButtonContainer s_OptimizerFogModeRadius;
			static CButtonContainer s_OptimizerFogModeZoom;
			CUIRect RadiusButton, ZoomButton;
			Button.VSplitMid(&RadiusButton, &ZoomButton, 2.0f);
			RadiusButton.HMargin(2.0f, &RadiusButton);
			ZoomButton.HMargin(2.0f, &ZoomButton);
			if(DoButton_Menu(&s_OptimizerFogModeRadius, BcLocalize("Radius"), g_Config.m_BcOptimizerFpsFogMode == 0, &RadiusButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
				g_Config.m_BcOptimizerFpsFogMode = 0;
			if(DoButton_Menu(&s_OptimizerFogModeZoom, BcLocalize("Zoom %"), g_Config.m_BcOptimizerFpsFogMode == 1, &ZoomButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
				g_Config.m_BcOptimizerFpsFogMode = 1;

			MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
			MainLeft.HSplitTop(LineSize, &Button, &MainLeft);
			if(g_Config.m_BcOptimizerFpsFogMode == 0)
				Ui()->DoScrollbarOption(&g_Config.m_BcOptimizerFpsFogRadiusTiles, &g_Config.m_BcOptimizerFpsFogRadiusTiles, &Button, BcLocalize("Radius (tiles)"), 5, 300);
			else
				Ui()->DoScrollbarOption(&g_Config.m_BcOptimizerFpsFogZoomPercent, &g_Config.m_BcOptimizerFpsFogZoomPercent, &Button, BcLocalize("Visible area (%)"), 10, 120, &CUi::ms_LinearScrollbarScale, 0u, "%");

			Ui()->ClipDisable();
		}

		Ui()->ClipDisable();
	}

#if defined(CONF_FAMILY_WINDOWS)
	LeftColumn.HSplitTop(MarginBetweenViews, nullptr, &LeftColumn);

	const float PerformanceBlockHeight = LineSize + MarginSmall + LineSize + MarginSmall + LineSize;
	CUIRect PerformanceBlock;
	LeftColumn.HSplitTop(PerformanceBlockHeight, &PerformanceBlock, &LeftColumn);

	CUIRect PerformanceBlockBg = PerformanceBlock;
	PerformanceBlockBg.w += BlockPadding;
	PerformanceBlockBg.h += BlockPadding;
	PerformanceBlockBg.x -= BlockPadding * 0.5f;
	PerformanceBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&PerformanceBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcHighProcessPriority, &PerformanceBlockBg);

	MainLeft = PerformanceBlock;
	MainLeft.HSplitTop(LineSize, &Label, &MainLeft);
	Ui()->DoLabel(&Label, BcLocalize("Performance"), HeadlineFontSize, TEXTALIGN_ML);
	MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);

	MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
	if(DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcHighProcessPriority, BcLocalize("High DDNet Process Priority"), &g_Config.m_BcHighProcessPriority, &Content, LineSize))
		GameClient()->m_ProcessPriority.SetDDNetProcessPriority(g_Config.m_BcHighProcessPriority);

	MainLeft.HSplitTop(MarginSmall, nullptr, &MainLeft);
	MainLeft.HSplitTop(LineSize, &Content, &MainLeft);
	if(DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDiscordNormalProcessPriority, BcLocalize("Lower Discords Process Priority"), &g_Config.m_BcDiscordNormalProcessPriority, &Content, LineSize))
	{
		if(g_Config.m_BcDiscordNormalProcessPriority)
			GameClient()->m_ProcessPriority.StartDiscordPriorityThread();
	}
#endif

	CUIRect RightColumn = RightView;
	RightColumn.HSplitTop(10.0f, nullptr, &RightColumn);

#if defined(CONF_AUTOUPDATE) && (defined(CONF_FAMILY_WINDOWS) || defined(CONF_PLATFORM_LINUX))
	const float AutoUpdateHeight = LineSize;
#else
	const float AutoUpdateHeight = 0.0f;
#endif
	const float GameplayQoLBlockHeight = LineSize + MarginSmall + (BestClientPlatform::MOBILE ? 8.0f : 9.0f) * LineSize + AutoUpdateHeight;
	CUIRect GameplayQoLBlock;
	RightColumn.HSplitTop(GameplayQoLBlockHeight, &GameplayQoLBlock, &RightColumn);

	CUIRect GameplayQoLBlockBg = GameplayQoLBlock;
	GameplayQoLBlockBg.w += BlockPadding;
	GameplayQoLBlockBg.h += BlockPadding;
	GameplayQoLBlockBg.x -= BlockPadding * 0.5f;
	GameplayQoLBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&GameplayQoLBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcAutoUpdate, &GameplayQoLBlockBg);

	GameplayQoLBlock.HSplitTop(LineSize, &Label, &GameplayQoLBlock);
	Ui()->DoLabel(&Label, BcLocalize("Gameplay QoL"), HeadlineFontSize, TEXTALIGN_ML);
	GameplayQoLBlock.HSplitTop(MarginSmall, nullptr, &GameplayQoLBlock);

#if defined(CONF_AUTOUPDATE) && (defined(CONF_FAMILY_WINDOWS) || defined(CONF_PLATFORM_LINUX))
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcAutoUpdate, BcLocalize("Automatic update"), &g_Config.m_BcAutoUpdate, &GameplayQoLBlock, LineSize);
#endif
	{
		CUIRect Row;
		GameplayQoLBlock.HSplitTop(LineSize, &Row, &GameplayQoLBlock);
		const char *pLabel = BcLocalize("Cinematic camera");
		static SQolSettingsPopup s_CinematicCameraPopup;
		s_CinematicCameraPopup.DoGear(this, Ui(), Row, g_Config.m_BcCinematicCamera, &g_Config.m_BcCinematicCameraStrength, LineSize, [](CMenus *pMenus, CUIRect View) {
			pMenus->Ui()->DoScrollbarOption(&g_Config.m_BcCinematicCameraStrength, &g_Config.m_BcCinematicCameraStrength, &View, BcLocalize("Strength"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
		});
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcCinematicCamera, pLabel, &g_Config.m_BcCinematicCamera, &Row, LineSize);
	}
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcExtendZoom, BcLocalize("Extend zoom (0.5 steps)"), &g_Config.m_BcExtendZoom, &GameplayQoLBlock, LineSize);
	{
		CUIRect BetterSpectateRow;
		GameplayQoLBlock.HSplitTop(LineSize, &BetterSpectateRow, &GameplayQoLBlock);
		BcMenuBadges::DrawEClient(Graphics(), Ui(), TextRender(), &BetterSpectateRow, MarginSmall);
		const char *pLabel = BcLocalize("Better spectate");
		static SQolSettingsPopup s_BetterSpectatePopup;
		s_BetterSpectatePopup.DoGear(this, Ui(), BetterSpectateRow, g_Config.m_BcBetterSpectate, &g_Config.m_BcSpecPauseShowDelay, LineSize, [](CMenus *pMenus, CUIRect View) {
			pMenus->Ui()->DoScrollbarOption(&g_Config.m_BcSpecPauseShowDelay, &g_Config.m_BcSpecPauseShowDelay, &View, BcLocalize("Show delay"), 0, 1000, &CUi::ms_LinearScrollbarScale, 0, BcLocalize(" ms"));
		});
		if(DoButton_CheckBox(&g_Config.m_BcBetterSpectate, pLabel, g_Config.m_BcBetterSpectate, &BetterSpectateRow))
		{
			g_Config.m_BcBetterSpectate ^= 1;
			GameClient()->m_SpecPauseRadio.SyncSpectateBinds(g_Config.m_BcBetterSpectate != 0);
		}
		Ui()->DoToolTip(&g_Config.m_BcBetterSpectate, &BetterSpectateRow, BcLocalize("Replace your say /pause bind (default: Q) with +specpause (pause/spec radio)"));
	}
	{
		CUIRect Row;
		GameplayQoLBlock.HSplitTop(LineSize, &Row, &GameplayQoLBlock);
		const char *pLabel = BcLocalize("Notify when moved in spec");
		static SQolSettingsPopup s_SpecMovedNotifyPopup;
		s_SpecMovedNotifyPopup.DoGear(this, Ui(), Row, g_Config.m_BcSpecMovedNotify, &g_Config.m_BcSpecMovedNotifyText, LineSize, [](CMenus *pMenus, CUIRect View) {
			static CLineInput s_SpecMovedNotifyTextInput;
			s_SpecMovedNotifyTextInput.SetBuffer(g_Config.m_BcSpecMovedNotifyText, sizeof(g_Config.m_BcSpecMovedNotifyText));
			s_SpecMovedNotifyTextInput.SetEmptyText(BcLocalize("you moved in game"));
			CUIRect TextLabel, TextField;
			View.VSplitMid(&TextLabel, &TextField, std::min(10.0f, View.w * 0.05f));
			pMenus->Ui()->DoLabel(&TextLabel, BcLocalize("Notification text"), 14.0f, TEXTALIGN_ML);
			pMenus->Ui()->DoEditBox(&s_SpecMovedNotifyTextInput, &TextField, 14.0f);
		});
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSpecMovedNotify, pLabel, &g_Config.m_BcSpecMovedNotify, &Row, LineSize);
	}
	{
		CUIRect Row;
		GameplayQoLBlock.HSplitTop(LineSize, &Row, &GameplayQoLBlock);
		const char *pLabel = BcLocalize("Lock team automatically after joining");
		static SQolSettingsPopup s_AutoTeamLockPopup;
		s_AutoTeamLockPopup.DoGear(this, Ui(), Row, g_Config.m_BcAutoTeamLock, &g_Config.m_BcAutoTeamLockDelay, LineSize, [](CMenus *pMenus, CUIRect View) {
			pMenus->Ui()->DoScrollbarOption(&g_Config.m_BcAutoTeamLockDelay, &g_Config.m_BcAutoTeamLockDelay, &View, BcLocalize("Auto lock delay"), 0, 30, &CUi::ms_LinearScrollbarScale, 0, BcLocalize(" s"));
		});
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcAutoTeamLock, pLabel, &g_Config.m_BcAutoTeamLock, &Row, LineSize);
	}
#if !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_IOS)
	{
		CUIRect Row;
		GameplayQoLBlock.HSplitTop(LineSize, &Row, &GameplayQoLBlock);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Row, MarginSmall);
		static SQolSettingsPopup s_HoldKillPopup;
		s_HoldKillPopup.DoGear(this, Ui(), Row, g_Config.m_BcHoldKill, &g_Config.m_BcHoldKillDelay, LineSize, [](CMenus *pMenus, CUIRect View) {
			pMenus->Ui()->DoScrollbarOption(&g_Config.m_BcHoldKillDelay, &g_Config.m_BcHoldKillDelay, &View, BcLocalize("Hold duration"), 1, 10, &CUi::ms_LinearScrollbarScale, 0, BcLocalize(" s"));
		});
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcHoldKill, BcLocalize("Hold kill bind for /kill"), &g_Config.m_BcHoldKill, &Row, LineSize);
	}
#endif
	{
		CUIRect Row;
		GameplayQoLBlock.HSplitTop(LineSize, &Row, &GameplayQoLBlock);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Row, MarginSmall);
		static SQolSettingsPopup s_LocalKillProtectionPopup;
		s_LocalKillProtectionPopup.DoGear(this, Ui(), Row, g_Config.m_BcLocalKillProtection, &g_Config.m_BcLocalKillProtectionMinutes, LineSize, [](CMenus *pMenus, CUIRect View) {
			pMenus->Ui()->DoScrollbarOption(&g_Config.m_BcLocalKillProtectionMinutes, &g_Config.m_BcLocalKillProtectionMinutes, &View, BcLocalize("Protect after"), 1, 20, &CUi::ms_LinearScrollbarScale, 0, BcLocalize(" min"));
		});
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcLocalKillProtection, BcLocalize("Local Kill Protection"), &g_Config.m_BcLocalKillProtection, &Row, LineSize);
	}
	{
		CUIRect ConfirmQuitRow;
		GameplayQoLBlock.HSplitTop(LineSize, &ConfirmQuitRow, &GameplayQoLBlock);
		if(DoButton_CheckBox(&g_Config.m_BcConfirmQuit, BcLocalize("Confirm before quitting"), g_Config.m_BcConfirmQuit, &ConfirmQuitRow))
			g_Config.m_BcConfirmQuit ^= 1;
	}
	{
		CUIRect EgoTilesAntiLagRow;
		GameplayQoLBlock.HSplitTop(LineSize, &EgoTilesAntiLagRow, &GameplayQoLBlock);
		if(DoButton_CheckBox(&g_Config.m_TcEgoTilesAntiLag, BcLocalize("Moving/ego tiles prediction"), g_Config.m_TcEgoTilesAntiLag, &EgoTilesAntiLagRow))
			g_Config.m_TcEgoTilesAntiLag ^= 1;
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const float DynamicCameraSettingsHeight = BC_MODULE_REVEAL(g_Config.m_BcDynamicCamera != 0, 2.0f * (MarginSmall + LineSize), Client()->RenderFrameTime());
	CUIRect DynamicCameraBlock;
	RightColumn.HSplitTop(2.0f * LineSize + MarginSmall + DynamicCameraSettingsHeight, &DynamicCameraBlock, &RightColumn);
	CUIRect DynamicCameraBlockBg = DynamicCameraBlock;
	DynamicCameraBlockBg.Margin(-BlockPadding * 0.5f, &DynamicCameraBlockBg);
	BestClientUiTheme::DrawUiBlock(&DynamicCameraBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcDynamicCamera, &DynamicCameraBlockBg);

	DynamicCameraBlock.HSplitTop(LineSize, &Label, &DynamicCameraBlock);
	Ui()->DoLabel(&Label, BcLocalize("Dynamic Camera"), HeadlineFontSize, TEXTALIGN_ML);
	DynamicCameraBlock.HSplitTop(MarginSmall, nullptr, &DynamicCameraBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDynamicCamera, BcLocalize("Enable"), &g_Config.m_BcDynamicCamera, &DynamicCameraBlock, LineSize);
	if(DynamicCameraSettingsHeight > 0.5f)
	{
		Ui()->ClipEnable(&DynamicCameraBlock);
		DynamicCameraBlock.HSplitTop(MarginSmall, nullptr, &DynamicCameraBlock);
		DynamicCameraBlock.HSplitTop(LineSize, &Button, &DynamicCameraBlock);
		BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcDynamicCameraStrength, &Button);
		Ui()->DoScrollbarOption(&g_Config.m_BcDynamicCameraStrength, &g_Config.m_BcDynamicCameraStrength, &Button, BcLocalize("Tilt strength"), 1, 30, &CUi::ms_LinearScrollbarScale, 0, "°");
		DynamicCameraBlock.HSplitTop(MarginSmall, nullptr, &DynamicCameraBlock);
		DynamicCameraBlock.HSplitTop(LineSize, &Button, &DynamicCameraBlock);
		BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcDynamicCameraSpeed, &Button);
		Ui()->DoScrollbarOption(&g_Config.m_BcDynamicCameraSpeed, &g_Config.m_BcDynamicCameraSpeed, &Button, BcLocalize("Tilt speed"), 1, 10);
		Ui()->ClipDisable();
	}
	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const bool FastActionsExpanded = g_Config.m_BcFastActions != 0;
	const float FastActionsHeaderHeight = LineSize + MarginSmall + LineSize;
	const float FastActionsExpandedTargetHeight = MarginSmall + WheelPreviewHeight + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize + MarginSmall + LineSize * 0.8f + MarginSmall + LineSize;
	const float FastActionsExpandedHeight = BC_MODULE_REVEAL(FastActionsExpanded, FastActionsExpandedTargetHeight, Client()->RenderFrameTime());
	const float FastActionsBlockHeight = FastActionsHeaderHeight + FastActionsExpandedHeight;

	CUIRect FastActionsBlock;
	RightColumn.HSplitTop(FastActionsBlockHeight, &FastActionsBlock, &RightColumn);

	CUIRect FastActionsBlockBg = FastActionsBlock;
	FastActionsBlockBg.w += BlockPadding;
	FastActionsBlockBg.h += BlockPadding;
	FastActionsBlockBg.x -= BlockPadding * 0.5f;
	FastActionsBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&FastActionsBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcFastActions, &FastActionsBlockBg);

	MainView = FastActionsBlock;

	MainView.HSplitTop(LineSize, &Label, &MainView);
	Ui()->DoLabel(&Label, BcLocalize("Fast Actions"), HeadlineFontSize, TEXTALIGN_ML);
	MainView.HSplitTop(MarginSmall, nullptr, &MainView);

	MainView.HSplitTop(LineSize, &Content, &MainView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFastActions, BcLocalize("Enable"), &g_Config.m_BcFastActions, &Content, LineSize);

	if(FastActionsExpandedHeight > 0.5f)
	{
		CUIRect Visible = MainView;
		Visible.h = FastActionsExpandedHeight;
		Ui()->ClipEnable(&Visible);

		static char s_aBindName[FAST_ACTIONS_MAX_NAME] = "";
		static char s_aBindCommand[FAST_ACTIONS_MAX_CMD] = "";
		static int s_SelectedBindIndex = 0;
		static int s_LastSelectedBindIndex = -1;

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		CUIRect WheelPreview;
		MainView.HSplitTop(WheelPreviewHeight, &WheelPreview, &MainView);
		const vec2 Center = WheelPreview.Center();
		const float LineInset = 18.0f;
		const float LineHalfWidth = std::max(40.0f, WheelPreview.w / 2.0f - LineInset);
		const float LineHeight = std::min(WheelPreview.h * 0.78f, 44.0f);
		const float SelectBandHalfHeight = LineHeight * 1.2f;
		const float LabelW = 52.0f;
		const float LabelH = 52.0f;
		const float TextHalfRange = std::max(0.0f, LineHalfWidth - LabelW / 2.0f - 2.0f);

		Graphics()->DrawRect(Center.x - LineHalfWidth, Center.y - LineHeight / 2.0f, LineHalfWidth * 2.0f, LineHeight, ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f), IGraphics::CORNER_ALL, 8.0f);

		int HoveringIndex = -1;
		const vec2 MouseDelta = Ui()->MousePos() - Center;
		const int SegmentCount = static_cast<int>(GameClient()->m_FastActions.m_vBinds.size());
		const auto IsLegacySlotName = [](const char *pName, int SlotIndex) {
			if(pName[0] == '\0')
				return false;
			char aSlotName[16];
			str_format(aSlotName, sizeof(aSlotName), "%d", SlotIndex + 1);
			return str_comp(pName, aSlotName) == 0;
		};
		const bool HoverInsideLine = absolute(MouseDelta.x) <= LineHalfWidth && absolute(MouseDelta.y) <= SelectBandHalfHeight;
		if(HoverInsideLine && SegmentCount > 0)
		{
			const float HoverPos01 = TextHalfRange > 0.0f ? (MouseDelta.x + TextHalfRange) / (2.0f * TextHalfRange) : 0.5f;
			HoveringIndex = std::clamp((int)std::round(HoverPos01 * (SegmentCount - 1)), 0, SegmentCount - 1);

			if(Ui()->MouseButtonClicked(0) || Ui()->MouseButtonClicked(2))
			{
				Ui()->m_AutoScroll.CancelRequest();
				s_SelectedBindIndex = HoveringIndex;
				const CFastActions::CBind &Bind = GameClient()->m_FastActions.m_vBinds[HoveringIndex];
				if(IsLegacySlotName(Bind.m_aName, HoveringIndex))
					s_aBindName[0] = '\0';
				else
					str_copy(s_aBindName, Bind.m_aName);
				str_copy(s_aBindCommand, GameClient()->m_FastActions.m_vBinds[HoveringIndex].m_aCommand);
			}
		}

		s_SelectedBindIndex = std::clamp(s_SelectedBindIndex, 0, std::max(0, SegmentCount - 1));
		if(s_SelectedBindIndex != s_LastSelectedBindIndex &&
			s_SelectedBindIndex < static_cast<int>(GameClient()->m_FastActions.m_vBinds.size()))
		{
			const CFastActions::CBind &Bind = GameClient()->m_FastActions.m_vBinds[s_SelectedBindIndex];
			if(IsLegacySlotName(Bind.m_aName, s_SelectedBindIndex))
				s_aBindName[0] = '\0';
			else
				str_copy(s_aBindName, Bind.m_aName);
			str_copy(s_aBindCommand, GameClient()->m_FastActions.m_vBinds[s_SelectedBindIndex].m_aCommand);
			s_LastSelectedBindIndex = s_SelectedBindIndex;
		}

		for(int i = 0; i < static_cast<int>(GameClient()->m_FastActions.m_vBinds.size()); i++)
		{
			TextRender()->TextColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
			float SegmentFontSize = FontSize * 1.1f;
			if(i == s_SelectedBindIndex)
			{
				SegmentFontSize = FontSize * 1.7f;
				TextRender()->TextColor(ColorRGBA(0.5f, 1.0f, 0.75f, 1.0f));
			}
			else if(i == HoveringIndex)
			{
				SegmentFontSize = FontSize * 1.35f;
			}

			const float Pos01 = GameClient()->m_FastActions.m_vBinds.size() <= 1 ? 0.5f : (float)i / (float)(GameClient()->m_FastActions.m_vBinds.size() - 1);
			const vec2 Pos = vec2(Center.x - TextHalfRange + Pos01 * (TextHalfRange * 2.0f), Center.y);
			const CUIRect Rect = CUIRect{Pos.x - LabelW / 2.0f, Pos.y - LabelH / 2.0f, LabelW, LabelH};
			char aBindPreviewText[16];
			str_format(aBindPreviewText, sizeof(aBindPreviewText), "%d", i + 1);
			Ui()->DoLabel(&Rect, aBindPreviewText, SegmentFontSize, TEXTALIGN_MC);
		}
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		char aSlotLabel[64];
		str_format(aSlotLabel, sizeof(aSlotLabel), "%s %d", BcLocalize("Selected slot"), s_SelectedBindIndex + 1);
		Ui()->DoLabel(&Button, aSlotLabel, FontSize, TEXTALIGN_ML);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Button.VSplitLeft(150.0f, &Label, &Button);
		Ui()->DoLabel(&Label, BcLocalize("Name:"), FontSize, TEXTALIGN_ML);
		static CLineInput s_BindNameInput;
		s_BindNameInput.SetBuffer(s_aBindName, sizeof(s_aBindName));
		s_BindNameInput.SetEmptyText(BcLocalize("Name (optional)"));
		Ui()->DoEditBox(&s_BindNameInput, &Button, EditBoxFontSize);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		Button.VSplitLeft(150.0f, &Label, &Button);
		Ui()->DoLabel(&Label, BcLocalize("Command:"), FontSize, TEXTALIGN_ML);
		static CLineInput s_BindCommandInput;
		s_BindCommandInput.SetBuffer(s_aBindCommand, sizeof(s_aBindCommand));
		s_BindCommandInput.SetEmptyText(BcLocalize("Command"));
		Ui()->DoEditBox(&s_BindCommandInput, &Button, EditBoxFontSize);

		if(s_SelectedBindIndex < static_cast<int>(GameClient()->m_FastActions.m_vBinds.size()))
		{
			str_copy(GameClient()->m_FastActions.m_vBinds[s_SelectedBindIndex].m_aName, s_aBindName);
			str_copy(GameClient()->m_FastActions.m_vBinds[s_SelectedBindIndex].m_aCommand, s_aBindCommand);
		}

		static CButtonContainer s_FastActionsClearButton;
		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Button, &MainView);
		if(DoButton_Menu(&s_FastActionsClearButton, BcLocalize("Clear command"), 0, &Button) &&
			s_SelectedBindIndex < static_cast<int>(GameClient()->m_FastActions.m_vBinds.size()))
		{
			GameClient()->m_FastActions.m_vBinds[s_SelectedBindIndex].m_aCommand[0] = '\0';
			s_aBindCommand[0] = '\0';
		}

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize * 0.8f, &Label, &MainView);
		Ui()->DoLabel(&Label, BcLocalize("In game: hold bind key, press 1..6, release key to execute"), FontSize * 0.8f, TEXTALIGN_ML);

		MainView.HSplitTop(MarginSmall, nullptr, &MainView);
		MainView.HSplitTop(LineSize, &Label, &MainView);
		static CButtonContainer s_FastActionsReaderButton;
		static CButtonContainer s_FastActionsClearKeyButton;
		DoLine_KeyReader(Label, s_FastActionsReaderButton, s_FastActionsClearKeyButton, BcLocalize("Fast Actions key"), "+fa");

		Ui()->ClipDisable();
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const bool FinishPredictionEnabled = g_Config.m_BcFinishPrediction != 0;
	const bool FinishPredictionShowTimeOptions = FinishPredictionEnabled && g_Config.m_BcFinishPredictionShowTime != 0;
	const float FinishPredictionTimeExpandedHeight = BC_MODULE_REVEAL(FinishPredictionShowTimeOptions, (MarginSmall + LineSize) * 2.0f, Client()->RenderFrameTime());
	const float FinishPredictionExpandedTargetHeight = (MarginSmall + LineSize) + FinishPredictionTimeExpandedHeight + (MarginSmall + LineSize) * 3.0f;
	const float FinishPredictionExpandedHeight = BC_MODULE_REVEAL(FinishPredictionEnabled, FinishPredictionExpandedTargetHeight, Client()->RenderFrameTime());
	const float FinishPredictionBlockHeight = LineSize + MarginSmall + LineSize + FinishPredictionExpandedHeight;
	CUIRect FinishPredictionBlock;
	RightColumn.HSplitTop(FinishPredictionBlockHeight, &FinishPredictionBlock, &RightColumn);

	CUIRect FinishPredictionBlockBg = FinishPredictionBlock;
	FinishPredictionBlockBg.w += BlockPadding;
	FinishPredictionBlockBg.h += BlockPadding;
	FinishPredictionBlockBg.x -= BlockPadding * 0.5f;
	FinishPredictionBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&FinishPredictionBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcFinishPrediction, &FinishPredictionBlockBg);

	CUIRect FinishPredictionView = FinishPredictionBlock;
	FinishPredictionView.HSplitTop(LineSize, &Label, &FinishPredictionView);
	CUIRect FinishPredictionTitleLabel, FinishPredictionHudEditorButton;
	Label.VSplitRight(LineSize + 8.0f, &FinishPredictionTitleLabel, &FinishPredictionHudEditorButton);
	static CButtonContainer s_FinishPredictionHudEditorButton;
	const bool FinishPredictionCanOpenHudEditor = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool FinishPredictionHudEditorClicked = Ui()->DoButton_FontIcon(&s_FinishPredictionHudEditorButton, FontIcon::UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER, FinishPredictionCanOpenHudEditor ? 0 : -1, &FinishPredictionHudEditorButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_FinishPredictionHudEditorButton, &FinishPredictionHudEditorButton, FinishPredictionCanOpenHudEditor ? BcLocalize("Open in HUD editor") : BcLocalize("Join a game first"));
	Ui()->SetTooltipFadeTime(&s_FinishPredictionHudEditorButton, 0.0f);
	if(FinishPredictionHudEditorClicked && FinishPredictionCanOpenHudEditor)
	{
		SetActive(false);
		GameClient()->m_HudEditor.Activate();
	}
	Ui()->DoLabel(&FinishPredictionTitleLabel, BcLocalize("Finish Prediction"), HeadlineFontSize, TEXTALIGN_ML);
	FinishPredictionView.HSplitTop(MarginSmall, nullptr, &FinishPredictionView);

	FinishPredictionView.HSplitTop(LineSize, &Content, &FinishPredictionView);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFinishPrediction, BcLocalize("Enable"), &g_Config.m_BcFinishPrediction, &Content, LineSize);
	HudLayout::SetEnabled(HudLayout::MODULE_FINISH_PREDICTION, g_Config.m_BcFinishPrediction != 0);

	if(FinishPredictionExpandedHeight > 0.5f)
	{
		CUIRect Visible = FinishPredictionView;
		Visible.h = FinishPredictionExpandedHeight;
		Ui()->ClipEnable(&Visible);

		FinishPredictionView.HSplitTop(MarginSmall, nullptr, &FinishPredictionView);
		FinishPredictionView.HSplitTop(LineSize, &Content, &FinishPredictionView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFinishPredictionShowTime, BcLocalize("Show time"), &g_Config.m_BcFinishPredictionShowTime, &Content, LineSize);

		if(FinishPredictionTimeExpandedHeight > 0.5f)
		{
			CUIRect TimeVisible = FinishPredictionView;
			TimeVisible.h = FinishPredictionTimeExpandedHeight;
			Ui()->ClipEnable(&TimeVisible);

			FinishPredictionView.HSplitTop(MarginSmall, nullptr, &FinishPredictionView);
			FinishPredictionView.HSplitTop(LineSize, &Button, &FinishPredictionView);
			static CButtonContainer s_FinishPredictionRemainingButton;
			static CButtonContainer s_FinishPredictionFinishTimeButton;
			CUIRect Left, Right;
			Button.VSplitMid(&Left, &Right);
			if(DoButton_Menu(&s_FinishPredictionRemainingButton, BcLocalize("Time left"), g_Config.m_BcFinishPredictionTimeMode == 0, &Left, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_L))
				g_Config.m_BcFinishPredictionTimeMode = 0;
			if(DoButton_Menu(&s_FinishPredictionFinishTimeButton, BcLocalize("Finish time"), g_Config.m_BcFinishPredictionTimeMode == 1, &Right, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_R))
				g_Config.m_BcFinishPredictionTimeMode = 1;

			FinishPredictionView.HSplitTop(MarginSmall, nullptr, &FinishPredictionView);
			FinishPredictionView.HSplitTop(LineSize, &Content, &FinishPredictionView);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFinishPredictionShowMillis, BcLocalize("Show milliseconds"), &g_Config.m_BcFinishPredictionShowMillis, &Content, LineSize);

			Ui()->ClipDisable();
		}

		FinishPredictionView.HSplitTop(MarginSmall, nullptr, &FinishPredictionView);
		FinishPredictionView.HSplitTop(LineSize, &Content, &FinishPredictionView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFinishPredictionShowPercentage, BcLocalize("Show percentage"), &g_Config.m_BcFinishPredictionShowPercentage, &Content, LineSize);

		FinishPredictionView.HSplitTop(MarginSmall, nullptr, &FinishPredictionView);
		FinishPredictionView.HSplitTop(LineSize, &Content, &FinishPredictionView);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFinishPredictionShowAlways, BcLocalize("Show always"), &g_Config.m_BcFinishPredictionShowAlways, &Content, LineSize);

		FinishPredictionView.HSplitTop(MarginSmall, nullptr, &FinishPredictionView);
		FinishPredictionView.HSplitTop(LineSize, &Content, &FinishPredictionView);
		const int PrevConsiderFreezeWalls = g_Config.m_BcFinishPredictionConsiderFreezeWalls;
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcFinishPredictionConsiderFreezeWalls, BcLocalize("Consider freeze walls"), &g_Config.m_BcFinishPredictionConsiderFreezeWalls, &Content, LineSize);
		if(PrevConsiderFreezeWalls != g_Config.m_BcFinishPredictionConsiderFreezeWalls)
			GameClient()->m_FinishPrediction.RequestPathRebuild();

		Ui()->ClipDisable();
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const float EdgeInfoColorPickerLineSize = 25.0f;
	const float EdgeInfoBlockHeight = LineSize + MarginSmall + LineSize + MarginSmall + 2.0f * (LineSize + MarginSmall) + 3.0f * (EdgeInfoColorPickerLineSize + MarginSmall);
	CUIRect EdgeInfoBlock;
	RightColumn.HSplitTop(EdgeInfoBlockHeight, &EdgeInfoBlock, &RightColumn);

	CUIRect EdgeInfoBlockBg = EdgeInfoBlock;
	EdgeInfoBlockBg.w += BlockPadding;
	EdgeInfoBlockBg.h += BlockPadding;
	EdgeInfoBlockBg.x -= BlockPadding * 0.5f;
	EdgeInfoBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&EdgeInfoBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_RiEdgeInfoCords, &EdgeInfoBlockBg);

	EdgeInfoBlock.HSplitTop(LineSize, &Label, &EdgeInfoBlock);
	CUIRect EdgeInfoTitleLabel, EdgeInfoHudEditorButton;
	Label.VSplitRight(LineSize + 8.0f, &EdgeInfoTitleLabel, &EdgeInfoHudEditorButton);
	static CButtonContainer s_EdgeInfoHudEditorButton;
	const bool EdgeInfoCanOpenHudEditor = Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool EdgeInfoHudEditorClicked = Ui()->DoButton_FontIcon(&s_EdgeInfoHudEditorButton, FontIcon::UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER, EdgeInfoCanOpenHudEditor ? 0 : -1, &EdgeInfoHudEditorButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_EdgeInfoHudEditorButton, &EdgeInfoHudEditorButton, EdgeInfoCanOpenHudEditor ? BcLocalize("Open in HUD editor") : BcLocalize("Join a game first"));
	Ui()->SetTooltipFadeTime(&s_EdgeInfoHudEditorButton, 0.0f);
	if(EdgeInfoHudEditorClicked && EdgeInfoCanOpenHudEditor)
	{
		SetActive(false);
		GameClient()->m_HudEditor.Activate();
	}
	EdgeInfoTitleLabel.VSplitRight(MarginSmall, &EdgeInfoTitleLabel, nullptr);
	BcMenuBadges::DrawRClient(Graphics(), Ui(), TextRender(), &EdgeInfoTitleLabel, MarginSmall);
	Ui()->DoLabel(&EdgeInfoTitleLabel, BcLocalize("Edge Info"), HeadlineFontSize, TEXTALIGN_ML);
	EdgeInfoBlock.HSplitTop(MarginSmall, nullptr, &EdgeInfoBlock);

	EdgeInfoBlock.HSplitTop(LineSize, &Label, &EdgeInfoBlock);
	static CButtonContainer s_EdgeInfoBindReader;
	static CButtonContainer s_EdgeInfoBindClear;
	DoLine_KeyReader(Label, s_EdgeInfoBindReader, s_EdgeInfoBindClear, BcLocalize("Show edge info"), "ri_toggle_edgeinfo");

	EdgeInfoBlock.HSplitTop(MarginSmall, nullptr, &EdgeInfoBlock);
	EdgeInfoBlock.HSplitTop(LineSize, &Content, &EdgeInfoBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_RiEdgeInfoCords, BcLocalize("Show edge info about freeze"), &g_Config.m_RiEdgeInfoCords, &Content, LineSize);

	EdgeInfoBlock.HSplitTop(MarginSmall, nullptr, &EdgeInfoBlock);
	EdgeInfoBlock.HSplitTop(LineSize, &Content, &EdgeInfoBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_RiEdgeInfoJump, BcLocalize("Show edge info about jumps"), &g_Config.m_RiEdgeInfoJump, &Content, LineSize);

	static CButtonContainer s_EdgeInfoFreezeColorButton;
	static CButtonContainer s_EdgeInfoKillColorButton;
	static CButtonContainer s_EdgeInfoSafeColorButton;
	EdgeInfoBlock.HSplitTop(MarginSmall, nullptr, &EdgeInfoBlock);
	DoLine_ColorPicker(&s_EdgeInfoFreezeColorButton, EdgeInfoColorPickerLineSize, 13.0f, MarginSmall, &EdgeInfoBlock, BcLocalize("Color when over freeze"), &g_Config.m_RiEdgeInfoColorFreeze, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::RiEdgeInfoColorFreeze)), false);
	DoLine_ColorPicker(&s_EdgeInfoKillColorButton, EdgeInfoColorPickerLineSize, 13.0f, MarginSmall, &EdgeInfoBlock, BcLocalize("Color when over kill"), &g_Config.m_RiEdgeInfoColorKill, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::RiEdgeInfoColorKill)), false);
	DoLine_ColorPicker(&s_EdgeInfoSafeColorButton, EdgeInfoColorPickerLineSize, 13.0f, MarginSmall, &EdgeInfoBlock, BcLocalize("Color when falling safely"), &g_Config.m_RiEdgeInfoColorSafe, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::RiEdgeInfoColorSafe)), false);

	const float LeftColumnEndY = LeftColumn.y;
	const float RightColumnEndY = RightColumn.y;
	CUIRect GameplayScrollContentRect;
	GameplayScrollContentRect.x = GameplayScrollContentX;
	GameplayScrollContentRect.y = std::max(LeftColumnEndY, RightColumnEndY) + MarginSmall * 2.0f;
	GameplayScrollContentRect.w = GameplayScrollContentW;
	GameplayScrollContentRect.h = 0.0f;
	s_GameplayScrollRegion.AddRect(GameplayScrollContentRect);
	s_GameplayScrollRegion.End();
}

void CMenus::RenderSettingsBestClientOthers(CUIRect MainView)
{
	const float LineSize = 20.0f;
	const float MarginSmall = 5.0f;
	const float HeadlineFontSize = 20.0f;
	const float EditBoxFontSize = 12.0f;
	const float MarginBetweenViews = 30.0f;
	const float BlockPadding = MarginBetweenViews * 0.6666f;

	static CScrollRegion s_OthersScrollRegion;
	CScrollRegionParams OthersScrollParams;
	OthersScrollParams.m_ScrollUnit = 60.0f;
	OthersScrollParams.m_ScrollbarMargin = 5.0f;
	s_OthersScrollRegion.Begin(&MainView, &OthersScrollParams);
	MainView.VSplitRight(5.0f, &MainView, nullptr);
	MainView.VSplitLeft(5.0f, nullptr, &MainView);
	const float OthersScrollContentX = MainView.x;
	const float OthersScrollContentW = MainView.w;

	CUIRect Content, Label, Button, LeftView, RightView, Column;

	MainView.VSplitMid(&LeftView, &RightView, MarginBetweenViews);
	LeftView.VSplitLeft(MarginSmall, nullptr, &LeftView);
	RightView.VSplitRight(MarginSmall, &RightView, nullptr);

	Column = LeftView;
	CUIRect RightColumn = RightView;
	Column.HSplitTop(10.0f, nullptr, &Column);
	RightColumn.HSplitTop(10.0f, nullptr, &RightColumn);

	const float ChatQoLBlockHeight = LineSize + MarginSmall + 5.0f * LineSize;
	CUIRect ChatQoLBlock;
	Column.HSplitTop(ChatQoLBlockHeight, &ChatQoLBlock, &Column);

	CUIRect ChatQoLBlockBg = ChatQoLBlock;
	ChatQoLBlockBg.w += BlockPadding;
	ChatQoLBlockBg.h += BlockPadding;
	ChatQoLBlockBg.x -= BlockPadding * 0.5f;
	ChatQoLBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&ChatQoLBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_ClChatReset, &ChatQoLBlockBg);

	ChatQoLBlock.HSplitTop(LineSize, &Label, &ChatQoLBlock);
	Ui()->DoLabel(&Label, BcLocalize("Chat QoL"), HeadlineFontSize, TEXTALIGN_ML);
	ChatQoLBlock.HSplitTop(MarginSmall, nullptr, &ChatQoLBlock);

	{
		CUIRect SaveDraftRow;
		ChatQoLBlock.HSplitTop(LineSize, &SaveDraftRow, &ChatQoLBlock);
		if(DoButton_CheckBox(&g_Config.m_ClChatReset, BcLocalize("Save unsent messages"), g_Config.m_ClChatReset == 0, &SaveDraftRow))
			g_Config.m_ClChatReset ^= 1;
	}
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcSilentTyping, BcLocalize("Silent typing"), &g_Config.m_BcSilentTyping, &ChatQoLBlock, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatAltCommandLayout, BcLocalize("Commands in other layout"), &g_Config.m_BcChatAltCommandLayout, &ChatQoLBlock, LineSize);
	{
		CUIRect MessageActionsRow;
		ChatQoLBlock.HSplitTop(LineSize, &MessageActionsRow, &ChatQoLBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcChatMessageActions, BcLocalize("Reply/copy message menu"), &g_Config.m_BcChatMessageActions, &MessageActionsRow, LineSize);
	}
	{
		CUIRect NotifySavesRow;
		ChatQoLBlock.HSplitTop(LineSize, &NotifySavesRow, &ChatQoLBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcNotifySavesOnMap, BcLocalize("Notify about saves on map"), &g_Config.m_BcNotifySavesOnMap, &NotifySavesRow, LineSize);
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const float TwitchLogLineSize = 14.0f;
	const float TwitchChatBlockHeight = LineSize + MarginSmall + LineSize + MarginSmall + LineSize;

	CUIRect TwitchChatBlock;
	Column.HSplitTop(TwitchChatBlockHeight, &TwitchChatBlock, &Column);

	CUIRect TwitchChatBlockBg = TwitchChatBlock;
	TwitchChatBlockBg.w += BlockPadding;
	TwitchChatBlockBg.h += BlockPadding;
	TwitchChatBlockBg.x -= BlockPadding * 0.5f;
	TwitchChatBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&TwitchChatBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcTwitchChatNick, &TwitchChatBlockBg);

	TwitchChatBlock.HSplitTop(LineSize, &Label, &TwitchChatBlock);
	CUIRect TwitchTitleLabel = Label;
	TwitchTitleLabel.VSplitRight(MarginSmall, &TwitchTitleLabel, nullptr);
	Ui()->DoLabel(&TwitchTitleLabel, BcLocalize("Twitch Chat"), HeadlineFontSize, TEXTALIGN_ML);
	TwitchChatBlock.HSplitTop(MarginSmall, nullptr, &TwitchChatBlock);

	TwitchChatBlock.HSplitTop(LineSize, &Button, &TwitchChatBlock);
	static CLineInput s_TwitchChatNickInput;
	s_TwitchChatNickInput.SetBuffer(g_Config.m_BcTwitchChatNick, sizeof(g_Config.m_BcTwitchChatNick));
	s_TwitchChatNickInput.SetEmptyText(BcLocalize("channel"));
	CUIRect TwitchNickLabel, TwitchNickField;
	Button.VSplitLeft(std::min(70.0f, Button.w * 0.28f), &TwitchNickLabel, &TwitchNickField);
	Ui()->DoLabel(&TwitchNickLabel, BcLocalize("Nick"), 14.0f, TEXTALIGN_ML);
	Ui()->DoClearableEditBox(&s_TwitchChatNickInput, &TwitchNickField, 14.0f);
	TwitchChatBlock.HSplitTop(MarginSmall, nullptr, &TwitchChatBlock);

	TwitchChatBlock.HSplitTop(LineSize, &Button, &TwitchChatBlock);
	CUIRect TwitchLogRect, TwitchStartButton;
	Button.VSplitRight(100.0f, &TwitchLogRect, &TwitchStartButton);
	TwitchLogRect.VSplitRight(MarginSmall, &TwitchLogRect, nullptr);
	static CButtonContainer s_TwitchStartButton;
	const bool TwitchActive = GameClient()->m_TwitchChat.IsActive();
	if(DoButton_Menu(&s_TwitchStartButton, TwitchActive ? BcLocalize("Stop") : BcLocalize("Start"), 0, &TwitchStartButton))
	{
		if(TwitchActive)
			GameClient()->m_TwitchChat.Stop();
		else
			GameClient()->m_TwitchChat.Start();
	}
	char aTwitchStatus[256];
	GameClient()->m_TwitchChat.GetStatusText(aTwitchStatus, sizeof(aTwitchStatus));
	Ui()->DoLabel(&TwitchLogRect, aTwitchStatus, TwitchLogLineSize, TEXTALIGN_ML);

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const float BrowserUtilsBlockHeight = 7.0f * LineSize + 6.0f * MarginSmall;

	CUIRect BrowserUtilsBlock;
	Column.HSplitTop(BrowserUtilsBlockHeight, &BrowserUtilsBlock, &Column);

	CUIRect BrowserUtilsBlockBg = BrowserUtilsBlock;
	BrowserUtilsBlockBg.w += BlockPadding;
	BrowserUtilsBlockBg.h += BlockPadding;
	BrowserUtilsBlockBg.x -= BlockPadding * 0.5f;
	BrowserUtilsBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&BrowserUtilsBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcAutoServerListRefresh, &BrowserUtilsBlockBg);

	BrowserUtilsBlock.HSplitTop(LineSize, &Label, &BrowserUtilsBlock);
	Ui()->DoLabel(&Label, BcLocalize("Browser Utils"), HeadlineFontSize, TEXTALIGN_ML);
	BrowserUtilsBlock.HSplitTop(MarginSmall, nullptr, &BrowserUtilsBlock);

	BrowserUtilsBlock.HSplitTop(LineSize, &Content, &BrowserUtilsBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcAutoServerListRefresh, BcLocalize("Auto server list refresh"), &g_Config.m_BcAutoServerListRefresh, &Content, LineSize);

	BrowserUtilsBlock.HSplitTop(MarginSmall, nullptr, &BrowserUtilsBlock);
	BrowserUtilsBlock.HSplitTop(LineSize, &Button, &BrowserUtilsBlock);
	Ui()->DoScrollbarOption(&g_Config.m_BcAutoServerListRefreshSeconds, &g_Config.m_BcAutoServerListRefreshSeconds, &Button, BcLocalize("Seconds"), 1, 300, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_DELAYUPDATE, BcLocalize(" s"));

	BrowserUtilsBlock.HSplitTop(MarginSmall, nullptr, &BrowserUtilsBlock);
	BrowserUtilsBlock.HSplitTop(LineSize, &Content, &BrowserUtilsBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcUseShortKogServerName, BcLocalize("Short EGO/KoG server name"), &g_Config.m_BcUseShortKogServerName, &Content, LineSize);

	BrowserUtilsBlock.HSplitTop(MarginSmall, nullptr, &BrowserUtilsBlock);
	BrowserUtilsBlock.HSplitTop(LineSize, &Content, &BrowserUtilsBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowFinishedMapOnEgo, BcLocalize("Show finished map on EGO"), &g_Config.m_BcShowFinishedMapOnEgo, &Content, LineSize);

	BrowserUtilsBlock.HSplitTop(MarginSmall, nullptr, &BrowserUtilsBlock);
	BrowserUtilsBlock.HSplitTop(LineSize, &Content, &BrowserUtilsBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcShowFinishedMapOnLegit, BcLocalize("Show finished map on Legit Network"), &g_Config.m_BcShowFinishedMapOnLegit, &Content, LineSize);

	BrowserUtilsBlock.HSplitTop(MarginSmall, nullptr, &BrowserUtilsBlock);
	BrowserUtilsBlock.HSplitTop(LineSize, &Content, &BrowserUtilsBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMastersrv, BcLocalize("Use BestClient MasterServer"), &g_Config.m_BcMastersrv, &Content, LineSize);

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const bool RollbackDemoExpanded = g_Config.m_ClReplays != 0;
	const float RollbackDemoHeaderHeight = LineSize + MarginSmall + LineSize;
	const float RollbackDemoExpandedTargetHeight = MarginSmall + LineSize + MarginSmall + LineSize;
	const float RollbackDemoExpandedHeight = BC_MODULE_REVEAL(RollbackDemoExpanded, RollbackDemoExpandedTargetHeight, Client()->RenderFrameTime());
	const float RollbackDemoBlockHeight = RollbackDemoHeaderHeight + RollbackDemoExpandedHeight;

	CUIRect RollbackDemoBlock;
	Column.HSplitTop(RollbackDemoBlockHeight, &RollbackDemoBlock, &Column);

	CUIRect RollbackDemoBlockBg = RollbackDemoBlock;
	RollbackDemoBlockBg.w += BlockPadding;
	RollbackDemoBlockBg.h += BlockPadding;
	RollbackDemoBlockBg.x -= BlockPadding * 0.5f;
	RollbackDemoBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&RollbackDemoBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_ClReplays, &RollbackDemoBlockBg);

	{
		CUIRect RollbackMain = RollbackDemoBlock;
		RollbackMain.HSplitTop(LineSize, &Label, &RollbackMain);
		Label.VSplitRight(MarginSmall, &Label, nullptr);
		Ui()->DoLabel(&Label, BcLocalize("Rollback Demo"), HeadlineFontSize, TEXTALIGN_ML);
		RollbackMain.HSplitTop(MarginSmall, nullptr, &RollbackMain);

		if(DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClReplays, BcLocalize("Enable"), &g_Config.m_ClReplays, &RollbackMain, LineSize))
		{
			if(Client()->State() == IClient::STATE_ONLINE)
				Client()->DemoRecorder_UpdateReplayRecorder();
		}

		if(RollbackDemoExpandedHeight > 0.5f)
		{
			CUIRect Visible;
			RollbackMain.HSplitTop(RollbackDemoExpandedHeight, &Visible, &RollbackMain);
			Ui()->ClipEnable(&Visible);

			CUIRect Expand = {Visible.x, Visible.y, Visible.w, RollbackDemoExpandedTargetHeight};
			Expand.HSplitTop(MarginSmall, nullptr, &Expand);

			Expand.HSplitTop(LineSize, &Button, &Expand);
			Ui()->DoScrollbarOption(&g_Config.m_ClReplayLength, &g_Config.m_ClReplayLength, &Button, BcLocalize("Rollback length"), 10, 300, &CUi::ms_LinearScrollbarScale, 0, BcLocalize(" s"));

			Expand.HSplitTop(MarginSmall, nullptr, &Expand);
			Expand.HSplitTop(LineSize, &Label, &Expand);
			static CButtonContainer s_RollbackBindReader;
			static CButtonContainer s_RollbackBindClear;
			DoLine_KeyReader(Label, s_RollbackBindReader, s_RollbackBindClear, BcLocalize("Rollback bind"), "BC_save_rollback");

			Ui()->ClipDisable();
		}
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	{
		const float Target = 3.0f * (MarginSmall + LineSize);
		const float Height = BC_MODULE_REVEAL(g_Config.m_BcViewer != 0, Target, Client()->RenderFrameTime());
		CUIRect Block, Row;
		Column.HSplitTop(2.0f * LineSize + MarginSmall + Height, &Block, &Column);
		CUIRect Background{Block.x - BlockPadding * 0.5f, Block.y - BlockPadding * 0.5f, Block.w + BlockPadding, Block.h + BlockPadding};
		BestClientUiTheme::DrawUiBlock(&Background, IGraphics::CORNER_ALL, 10.0f);
		BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcViewer, &Background);
		Block.HSplitTop(LineSize, &Label, &Block);
		BcMenuBadges::DrawNew(Graphics(), Ui(), TextRender(), &Label, MarginSmall);
		Ui()->DoLabel(&Label, BcLocalize("Viewer · Map runs"), HeadlineFontSize, TEXTALIGN_ML);
		Block.HSplitTop(MarginSmall, nullptr, &Block);
		Block.HSplitTop(LineSize, &Row, &Block);
		if(DoButton_CheckBox(&g_Config.m_BcViewer, BcLocalize("Show “Watch a run” in Esc"), g_Config.m_BcViewer, &Row))
			g_Config.m_BcViewer ^= 1;
		Ui()->DoToolTip(&g_Config.m_BcViewer, &Row, BcLocalize("Watch a run from your position on a 0.6 server. Local demos and DDNet work without an account."), 360.0f);
		if(Height > 0.5f)
		{
			Ui()->ClipEnable(&Block);
			Block.h = Target;
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClDdfileViewerUseDdnet, BcLocalize("Use DDNet archive"), &g_Config.m_ClDdfileViewerUseDdnet, &Block, LineSize);
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			Block.HSplitTop(LineSize, &Row, &Block);
			if(DoButton_CheckBox(&g_Config.m_ClDdfileViewerUseDdfile, BcLocalize("Use DDFile archive"), g_Config.m_ClDdfileViewerUseDdfile, &Row))
				g_Config.m_ClDdfileViewerUseDdfile ^= 1;
			Ui()->DoToolTip(&g_Config.m_ClDdfileViewerUseDdfile, &Row, BcLocalize("To find replays, DDFile receives the map name and may receive the public server address. Only the DDFile archive requires browser sign-in."), 360.0f);

			Block.HSplitTop(MarginSmall, nullptr, &Block);
			Block.HSplitTop(LineSize, &Row, &Block);
			auto &Viewer = GameClient()->m_DDFileViewer;
			const bool SigningIn = Viewer.LoginCode()[0] != '\0';
			const bool LoggedIn = Viewer.LoggedIn();
			if(SigningIn)
			{
				char aStatus[192];
				str_format(aStatus, sizeof(aStatus), BcLocalize("Confirm code %s in your browser"), Viewer.LoginCode());
				Row.VSplitRight(72.0f, &Label, &Row);
				Label.VSplitRight(MarginSmall, &Label, nullptr);
				Ui()->DoLabel(&Label, aStatus, 12.0f, TEXTALIGN_ML);
			}
			else if(LoggedIn && Viewer.AccountName()[0])
			{
				const float LogoutWidth = std::min(Row.w * 0.65f, TextRender()->TextWidth(14.0f, BcLocalize("Logout from DDFile")) + 24.0f);
				Row.VSplitRight(LogoutWidth, &Label, &Row);
				Label.VSplitRight(MarginSmall, &Label, nullptr);
				static char s_AccountNameId;
				SLabelProperties Props;
				Props.m_MaxWidth = Label.w;
				Props.m_EnableWidthCheck = false;
				Props.m_EllipsisAtEnd = true;
				Props.m_pTooltipId = &s_AccountNameId;
				Ui()->DoLabel(&Label, Viewer.AccountName(), 13.0f, TEXTALIGN_ML, Props);
			}
			static CButtonContainer s_DDFileLogin, s_DDFileLogout, s_DDFileCancel;
			auto *pAccountButton = SigningIn ? &s_DDFileCancel : LoggedIn ? &s_DDFileLogout :
											&s_DDFileLogin;
			const char *pAction = SigningIn ? BcLocalize("Cancel") : LoggedIn ? BcLocalize("Logout from DDFile") :
											    BcLocalize("Login to DDFile");
			if(DoButton_Menu(pAccountButton, pAction, 0, &Row))
				Viewer.ToggleLogin();
			if(LoggedIn)
				Ui()->DoToolTip(pAccountButton, &Row, BcLocalize("Sign out of DDFile on this device only."), 280.0f);
			if(const char *pError = Viewer.TakeLoginError())
				PopupMessage("DDFile", BcLocalize(pError), Localize("Ok"));
			Ui()->ClipDisable();
		}
	}

	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const bool FocusModeEnabled = g_Config.m_ClFocusMode != 0;
	const bool FocusModeAutoReplyEnabled = g_Config.m_ClFocusModeAutoReply != 0;
	const float FocusModeHeaderHeight = LineSize + MarginSmall + LineSize;
	const float FocusModeExpandedTargetHeight = ((BestClientPlatform::MOBILE ? 8.0f : 9.0f) + (FocusModeAutoReplyEnabled ? 1.0f : 0.0f)) * (MarginSmall + LineSize);
	const float FocusModeExpandedHeight = BC_MODULE_REVEAL(FocusModeEnabled, FocusModeExpandedTargetHeight, Client()->RenderFrameTime());
	const float FocusModeBlockHeight = FocusModeHeaderHeight + FocusModeExpandedHeight;

	CUIRect FocusModeBlock;
	Column.HSplitTop(FocusModeBlockHeight, &FocusModeBlock, &Column);

	CUIRect FocusModeBlockBg = FocusModeBlock;
	FocusModeBlockBg.w += BlockPadding;
	FocusModeBlockBg.h += BlockPadding;
	FocusModeBlockBg.x -= BlockPadding * 0.5f;
	FocusModeBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&FocusModeBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_ClFocusMode, &FocusModeBlockBg);

	{
		CUIRect FocusMain = FocusModeBlock;
		FocusMain.HSplitTop(LineSize, &Label, &FocusMain);
		Ui()->DoLabel(&Label, BcLocalize("Focus Mode"), HeadlineFontSize, TEXTALIGN_ML);
		FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);

		FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusMode, BcLocalize("Enable"), &g_Config.m_ClFocusMode, &Content, LineSize);

		if(FocusModeExpandedHeight > 0.5f)
		{
			CUIRect Visible = FocusMain;
			Visible.h = FocusModeExpandedHeight;
			Ui()->ClipEnable(&Visible);

			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusModeHideNames, BcLocalize("Hide Player Names"), &g_Config.m_ClFocusModeHideNames, &Content, LineSize);

			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusModeHideEffects, BcLocalize("Hide Visual Effects"), &g_Config.m_ClFocusModeHideEffects, &Content, LineSize);

			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusModeHideHud, BcLocalize("Hide HUD"), &g_Config.m_ClFocusModeHideHud, &Content, LineSize);

#if !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_IOS)
			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusModeHideSongPlayer, BcLocalize("Hide Song Player"), &g_Config.m_ClFocusModeHideSongPlayer, &Content, LineSize);
#endif

			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusModeHideUI, BcLocalize("Hide Unnecessary UI"), &g_Config.m_ClFocusModeHideUI, &Content, LineSize);

			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusModeHideChat, BcLocalize("Hide Chat"), &g_Config.m_ClFocusModeHideChat, &Content, LineSize);

			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusModeHideScoreboard, BcLocalize("Hide Scoreboard"), &g_Config.m_ClFocusModeHideScoreboard, &Content, LineSize);

			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
			DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFocusModeAutoReply, BcLocalize("Auto reply when chat is hidden"), &g_Config.m_ClFocusModeAutoReply, &Content, LineSize);

			if(FocusModeAutoReplyEnabled)
			{
				FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
				FocusMain.HSplitTop(LineSize, &Content, &FocusMain);
				static CLineInput s_FocusModeAutoReplyMessage(g_Config.m_ClFocusModeAutoReplyMessage, sizeof(g_Config.m_ClFocusModeAutoReplyMessage));
				s_FocusModeAutoReplyMessage.SetEmptyText(BcLocalize("my chat is hidden"));
				Ui()->DoEditBox(&s_FocusModeAutoReplyMessage, &Content, EditBoxFontSize);
			}

			FocusMain.HSplitTop(MarginSmall, nullptr, &FocusMain);
			FocusMain.HSplitTop(LineSize, &Label, &FocusMain);
			static CButtonContainer s_FocusModeBindReader;
			static CButtonContainer s_FocusModeBindClear;
			DoLine_KeyReader(Label, s_FocusModeBindReader, s_FocusModeBindClear, BcLocalize("Focus mode bind"), "toggle p_focus_mode 0 1");

			Ui()->ClipDisable();
		}
	}

#if !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_IOS)
	Column.HSplitTop(MarginBetweenViews, nullptr, &Column);

	const float DiscordLogoStyleHeight = g_Config.m_BcDiscordRPCModernLogo ? LineSize + MarginSmall : 0.0f;
	const float DiscordExpandedHeight = BC_MODULE_REVEAL(g_Config.m_BcDiscordRPC != 0, 3.0f * LineSize + MarginSmall + DiscordLogoStyleHeight, Client()->RenderFrameTime());
	CUIRect DiscordBlock;
	Column.HSplitTop(2.0f * LineSize + MarginSmall + DiscordExpandedHeight, &DiscordBlock, &Column);
	CUIRect DiscordBlockBg = DiscordBlock;
	DiscordBlockBg.w += BlockPadding;
	DiscordBlockBg.h += BlockPadding;
	DiscordBlockBg.x -= BlockPadding * 0.5f;
	DiscordBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&DiscordBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcDiscordRPC, &DiscordBlockBg);

	DiscordBlock.HSplitTop(LineSize, &Label, &DiscordBlock);
	Ui()->DoLabel(&Label, BcLocalize("Discord RPC"), HeadlineFontSize, TEXTALIGN_ML);
	DiscordBlock.HSplitTop(MarginSmall, nullptr, &DiscordBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDiscordRPC, BcLocalize("Enable"), &g_Config.m_BcDiscordRPC, &DiscordBlock, LineSize);
	if(DiscordExpandedHeight > 0.5f)
	{
		Ui()->ClipEnable(&DiscordBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDiscordRPCShowNick, BcLocalize("Show nickname and skin in Discord"), &g_Config.m_BcDiscordRPCShowNick, &DiscordBlock, LineSize);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcDiscordRPCShowMap, BcLocalize("Show map and player count in Discord"), &g_Config.m_BcDiscordRPCShowMap, &DiscordBlock, LineSize);

		auto RenderLogoButtons = [&](CButtonContainer *pButtons, const char *const *ppNames, int NumButtons, int &Selected) {
			DiscordBlock.HSplitTop(MarginSmall, nullptr, &DiscordBlock);
			DiscordBlock.HSplitTop(LineSize, &Button, &DiscordBlock);
			BestClientSettingsSearch::DrawItemHighlight(&Selected, &Button);
			if(&Selected == &g_Config.m_BcDiscordRPCModernLogo && DiscordLogoStyleHeight == 0.0f)
				BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcDiscordRPCLogoStyle, &Button);
			Button.HMargin(2.0f, &Button);
			const float Spacing = 2.0f;
			const float ButtonWidth = (Button.w - Spacing * (NumButtons - 1)) / NumButtons;
			for(int Index = 0; Index < NumButtons; ++Index)
			{
				const bool Last = Index == NumButtons - 1;
				CUIRect Segment = Button;
				if(!Last)
				{
					Button.VSplitLeft(ButtonWidth, &Segment, &Button);
					Button.VSplitLeft(Spacing, nullptr, &Button);
				}
				const int Corners = Index == 0 ? IGraphics::CORNER_L : Last ? IGraphics::CORNER_R :
											      IGraphics::CORNER_NONE;
				if(DoButton_Menu(&pButtons[Index], ppNames[Index], Selected == Index, &Segment, BUTTONFLAG_LEFT, nullptr, Corners))
					Selected = Index;
			}
		};

		static CButtonContainer s_aLogoModeButtons[2];
		const char *apLogoModes[] = {BcLocalize("Legacy"), BcLocalize("Modern")};
		RenderLogoButtons(s_aLogoModeButtons, apLogoModes, std::size(apLogoModes), g_Config.m_BcDiscordRPCModernLogo);

		if(DiscordLogoStyleHeight > 0.0f)
		{
			static CButtonContainer s_aLogoStyleButtons[5];
			const char *apLogoStyles[] = {BcLocalize("Default"), BcLocalize("Gold"), BcLocalize("Pink"), BcLocalize("Blue"), BcLocalize("Purple")};
			RenderLogoButtons(s_aLogoStyleButtons, apLogoStyles, std::size(apLogoStyles), g_Config.m_BcDiscordRPCLogoStyle);
		}
		Ui()->ClipDisable();
	}

#endif
#if !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_IOS)
	const bool VoiceExpanded = g_Config.m_BcVoiceChatEnable != 0;
	static float s_VoiceRevealPhase = 0.0f;
	BCUiAnimations::UpdateModuleRevealPhase(s_VoiceRevealPhase, VoiceExpanded, Client()->RenderFrameTime());
	const float VoiceSettingsBlockHeight = GameClient()->m_VoiceChat.GetMenuSettingsBlockHeight(s_VoiceRevealPhase) + LineSize + MarginSmall;

	CUIRect VoiceSettingsBlock;
	RightColumn.HSplitTop(VoiceSettingsBlockHeight, &VoiceSettingsBlock, &RightColumn);
	CUIRect VoiceSettingsBlockBg = VoiceSettingsBlock;
	VoiceSettingsBlockBg.w += BlockPadding;
	VoiceSettingsBlockBg.h += BlockPadding;
	VoiceSettingsBlockBg.x -= BlockPadding * 0.5f;
	VoiceSettingsBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&VoiceSettingsBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcVoiceChatEnable, &VoiceSettingsBlockBg);

	CUIRect VoiceSettingsContent = VoiceSettingsBlock;
	VoiceSettingsContent.HSplitBottom(LineSize, &VoiceSettingsContent, &Button);
	Button.VSplitRight(150.0f, nullptr, &Button);
	static CButtonContainer s_VoiceModerationButton;
	if(DoButton_Menu(&s_VoiceModerationButton, BcLocalize("Voice Moderation"), 0, &Button))
	{
		static SPopupMenuId s_PopupId;
		static SPopupVoiceModerationContext s_Context;
		s_Context.m_pMenus = this;
		Ui()->DoPopupMenu(&s_PopupId, Button.x, Button.y + Button.h, 300.0f, 260.0f, &s_Context, PopupVoiceModeration);
	}
	GameClient()->m_VoiceChat.RenderMenuSettingsBlock(VoiceSettingsContent, s_VoiceRevealPhase);
	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);

	const float VoiceBindsBlockHeight = LineSize + MarginSmall + 3.0f * LineSize + 2.0f * MarginSmall;
	CUIRect VoiceBindsBlock;
	RightColumn.HSplitTop(VoiceBindsBlockHeight, &VoiceBindsBlock, &RightColumn);
	CUIRect VoiceBindsBlockBg = VoiceBindsBlock;
	VoiceBindsBlockBg.w += BlockPadding;
	VoiceBindsBlockBg.h += BlockPadding;
	VoiceBindsBlockBg.x -= BlockPadding * 0.5f;
	VoiceBindsBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&VoiceBindsBlockBg, IGraphics::CORNER_ALL, 10.0f);
	VoiceBindsBlock.HSplitTop(LineSize, &Label, &VoiceBindsBlock);
	Ui()->DoLabel(&Label, BcLocalize("Voice Binds"), HeadlineFontSize, TEXTALIGN_ML);
	VoiceBindsBlock.HSplitTop(MarginSmall, nullptr, &VoiceBindsBlock);
	static CButtonContainer s_PttBindReader;
	static CButtonContainer s_PttBindClear;
	static CButtonContainer s_MicMuteBindReader;
	static CButtonContainer s_MicMuteBindClear;
	static CButtonContainer s_HeadphonesMuteBindReader;
	static CButtonContainer s_HeadphonesMuteBindClear;
	VoiceBindsBlock.HSplitTop(LineSize, &Button, &VoiceBindsBlock);
	DoLine_KeyReader(Button, s_PttBindReader, s_PttBindClear, BcLocalize("Push-to-talk"), "+voicechat");
	VoiceBindsBlock.HSplitTop(MarginSmall, nullptr, &VoiceBindsBlock);
	VoiceBindsBlock.HSplitTop(LineSize, &Button, &VoiceBindsBlock);
	DoLine_KeyReader(Button, s_MicMuteBindReader, s_MicMuteBindClear, BcLocalize("Mute microphone"), "toggle_voice_mic_mute");
	VoiceBindsBlock.HSplitTop(MarginSmall, nullptr, &VoiceBindsBlock);
	VoiceBindsBlock.HSplitTop(LineSize, &Button, &VoiceBindsBlock);
	DoLine_KeyReader(Button, s_HeadphonesMuteBindReader, s_HeadphonesMuteBindClear, BcLocalize("Mute headphones"), "toggle_voice_headphones_mute");

#else
	CUIRect VoiceBlock, VoiceLabel;
	RightColumn.HSplitTop(2.0f * LineSize + MarginSmall, &VoiceBlock, &RightColumn);
	CUIRect VoiceBackground = VoiceBlock;
	VoiceBackground.w += BlockPadding;
	VoiceBackground.h += BlockPadding;
	VoiceBackground.x -= BlockPadding * 0.5f;
	VoiceBackground.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&VoiceBackground, IGraphics::CORNER_ALL, 10.0f);
	VoiceBlock.HSplitTop(LineSize, &Label, &VoiceBlock);
	Ui()->DoLabel(&Label, BcLocalize("Voice Chat"), HeadlineFontSize, TEXTALIGN_ML);
	VoiceBlock.HSplitTop(MarginSmall, nullptr, &VoiceBlock);
	VoiceBlock.HSplitTop(LineSize, &VoiceLabel, &VoiceBlock);
	Ui()->DoLabel(&VoiceLabel, BcLocalize("Not supported on mobile devices."), 13.0f, TEXTALIGN_ML, {.m_MaxWidth = VoiceLabel.w});
#endif
	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);
	const bool ShowNamePlateSettings = g_Config.m_BcClientIndicatorInNamePlate != 0;
	const bool ShowScoreboardSettings = g_Config.m_BcClientIndicatorInScoreboard != 0;
	const float NamePlateSettingsHeight = ShowNamePlateSettings ? 2.0f * LineSize : 0.0f;
	const float ScoreboardSettingsHeight = ShowScoreboardSettings ? LineSize : 0.0f;
	const float ClientIndicatorBlockHeight = LineSize + MarginSmall + 4.0f * LineSize + NamePlateSettingsHeight + ScoreboardSettingsHeight;

	CUIRect ClientIndicatorBlock;
	RightColumn.HSplitTop(ClientIndicatorBlockHeight, &ClientIndicatorBlock, &RightColumn);

	CUIRect ClientIndicatorBlockBg = ClientIndicatorBlock;
	ClientIndicatorBlockBg.w += BlockPadding;
	ClientIndicatorBlockBg.h += BlockPadding;
	ClientIndicatorBlockBg.x -= BlockPadding * 0.5f;
	ClientIndicatorBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&ClientIndicatorBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcClientIndicatorInNamePlate, &ClientIndicatorBlockBg);

	ClientIndicatorBlock.HSplitTop(LineSize, &Label, &ClientIndicatorBlock);
	Ui()->DoLabel(&Label, BcLocalize("Client Indicator"), HeadlineFontSize, TEXTALIGN_ML);
	ClientIndicatorBlock.HSplitTop(MarginSmall, nullptr, &ClientIndicatorBlock);

	ClientIndicatorBlock.HSplitTop(LineSize, &Content, &ClientIndicatorBlock);
	int IndicatorEnabled = g_Config.m_BcClientIndicatorEnabled && g_Config.m_BcClientIndicatorServerAddress[0] != '\0';
	if(DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcClientIndicatorEnabled, BcLocalize("Enable Client Indicator"), &IndicatorEnabled, &Content, LineSize))
	{
		g_Config.m_BcClientIndicatorEnabled = IndicatorEnabled;
		if(IndicatorEnabled && !g_Config.m_BcClientIndicatorServerAddress[0])
			str_copy(g_Config.m_BcClientIndicatorServerAddress, DefaultConfig::BcClientIndicatorServerAddress);
	}

	ClientIndicatorBlock.HSplitTop(LineSize, &Content, &ClientIndicatorBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcClientIndicatorDetectOtherClients, BcLocalize("Detect RushieClient"), &g_Config.m_BcClientIndicatorDetectOtherClients, &Content, LineSize);

	ClientIndicatorBlock.HSplitTop(LineSize, &Content, &ClientIndicatorBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcClientIndicatorInNamePlate, BcLocalize("Show indicator in name plates"), &g_Config.m_BcClientIndicatorInNamePlate, &Content, LineSize);

	if(ShowNamePlateSettings)
	{
		ClientIndicatorBlock.HSplitTop(LineSize, &Content, &ClientIndicatorBlock);
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcClientIndicatorInNamePlateAboveSelf, BcLocalize("Show above yourself"), &g_Config.m_BcClientIndicatorInNamePlateAboveSelf, &Content, LineSize);

		ClientIndicatorBlock.HSplitTop(LineSize, &Button, &ClientIndicatorBlock);
		Ui()->DoScrollbarOption(&g_Config.m_BcClientIndicatorInNamePlateSize, &g_Config.m_BcClientIndicatorInNamePlateSize, &Button, BcLocalize("Name plate indicator size"), -50, 100);
	}

	ClientIndicatorBlock.HSplitTop(LineSize, &Content, &ClientIndicatorBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcClientIndicatorInScoreboard, BcLocalize("Show indicator in scoreboard"), &g_Config.m_BcClientIndicatorInScoreboard, &Content, LineSize);

	if(ShowScoreboardSettings)
	{
		ClientIndicatorBlock.HSplitTop(LineSize, &Button, &ClientIndicatorBlock);
		Ui()->DoScrollbarOption(&g_Config.m_BcClientIndicatorInSoreboardSize, &g_Config.m_BcClientIndicatorInSoreboardSize, &Button, BcLocalize("Scoreboard indicator size"), -50, 100);
	}

	RightColumn.HSplitTop(MarginBetweenViews, nullptr, &RightColumn);
	CUIRect MultiMappingBlock;
	RightColumn.HSplitTop(2.0f * LineSize + MarginSmall, &MultiMappingBlock, &RightColumn);
	CUIRect MultiMappingBlockBg = MultiMappingBlock;
	MultiMappingBlockBg.w += BlockPadding;
	MultiMappingBlockBg.h += BlockPadding;
	MultiMappingBlockBg.x -= BlockPadding * 0.5f;
	MultiMappingBlockBg.y -= BlockPadding * 0.5f;
	BestClientUiTheme::DrawUiBlock(&MultiMappingBlockBg, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcMultiMappingEnabled, &MultiMappingBlockBg);

	MultiMappingBlock.HSplitTop(LineSize, &Label, &MultiMappingBlock);
	Ui()->DoLabel(&Label, BcLocalize("MultiMapping"), HeadlineFontSize, TEXTALIGN_ML);
	MultiMappingBlock.HSplitTop(MarginSmall, nullptr, &MultiMappingBlock);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMultiMappingEnabled, BcLocalize("Enable MultiMapping"), &g_Config.m_BcMultiMappingEnabled, &MultiMappingBlock, LineSize);

	CUIRect OthersScrollContentRect;
	OthersScrollContentRect.x = OthersScrollContentX;
	OthersScrollContentRect.y = std::max(Column.y, RightColumn.y) + MarginSmall * 2.0f;
	OthersScrollContentRect.w = OthersScrollContentW;
	OthersScrollContentRect.h = 0.0f;
	s_OthersScrollRegion.AddRect(OthersScrollContentRect);
	s_OthersScrollRegion.End();
}

CUi::EPopupMenuFunctionResult CMenus::PopupVoiceModeration(void *pContext, CUIRect View, bool Active)
{
	SPopupVoiceModerationContext *pPopupContext = static_cast<SPopupVoiceModerationContext *>(pContext);
	CMenus *pMenus = pPopupContext->m_pMenus;
	CVoiceChat &Voice = pMenus->GameClient()->m_VoiceChat;
	const float RowH = 24.0f;
	const float Pad = 6.0f;

	(void)Active;
	View.Margin(10.0f, &View);

	CUIRect Row;
	if(!Voice.IsVoiceRegistered())
	{
		View.HSplitTop(RowH, &Row, &View);
		pMenus->Ui()->DoLabel(&Row, BcLocalize("Not connected to voice server"), 13.0f, TEXTALIGN_MC);
		return CUi::POPUP_KEEP_OPEN;
	}

	static CLineInputBuffered<128> s_VoiceModKeyInput;
	static CButtonContainer s_VoiceModAuthButton;
	static CButtonContainer s_VoiceModRefreshButton;
	static std::vector<CButtonContainer> s_vVoiceModMuteButtons;
	static int64_t s_LastVoiceModRefreshTick = 0;

	if(!Voice.IsVoiceModAuthed())
	{
		if(s_VoiceModKeyInput.IsEmpty() && g_Config.m_BcVoiceModKey[0] != '\0')
			s_VoiceModKeyInput.Set(g_Config.m_BcVoiceModKey);

		View.HSplitTop(RowH, &Row, &View);
		pMenus->Ui()->DoLabel(&Row, BcLocalize("Voice Moderator Login"), 14.0f, TEXTALIGN_MC);
		View.HSplitTop(Pad, nullptr, &View);

		CUIRect LabelRect, FieldRect;
		View.HSplitTop(RowH, &Row, &View);
		Row.VSplitLeft(80.0f, &LabelRect, &FieldRect);
		pMenus->Ui()->DoLabel(&LabelRect, BcLocalize("Mod key:"), 12.0f, TEXTALIGN_ML);
		FieldRect.HMargin(2.0f, &FieldRect);
		s_VoiceModKeyInput.SetHidden(true);
		pMenus->Ui()->DoEditBox(&s_VoiceModKeyInput, &FieldRect, 12.0f);

		View.HSplitTop(Pad, nullptr, &View);
		View.HSplitTop(RowH, &Row, &View);

		auto DoLogin = [&]() {
			const char *pKey = s_VoiceModKeyInput.GetString();
			str_copy(g_Config.m_BcVoiceModKey, pKey, sizeof(g_Config.m_BcVoiceModKey));
			Voice.VoiceModAuth(pKey);
		};

		if(Voice.IsVoiceModAuthPending())
		{
			pMenus->Ui()->DoLabel(&Row, BcLocalize("Authenticating..."), 12.0f, TEXTALIGN_MC);
		}
		else if(Voice.IsVoiceModAuthFailed())
		{
			CUIRect MsgRect, BtnRect;
			Row.VSplitRight(110.0f, &MsgRect, &BtnRect);
			pMenus->TextRender()->TextColor(ColorRGBA(1.0f, 0.3f, 0.3f, 1.0f));
			pMenus->Ui()->DoLabel(&MsgRect, BcLocalize("Wrong key"), 12.0f, TEXTALIGN_ML);
			pMenus->TextRender()->TextColor(pMenus->TextRender()->DefaultTextColor());
			if(pMenus->DoButton_Menu(&s_VoiceModAuthButton, BcLocalize("Try again"), 0, &BtnRect))
				DoLogin();
		}
		else if(pMenus->DoButton_Menu(&s_VoiceModAuthButton, BcLocalize("Login as Voice Mod"), 0, &Row))
		{
			DoLogin();
		}
		return CUi::POPUP_KEEP_OPEN;
	}

	View.HSplitTop(RowH, &Row, &View);
	CUIRect TitleRect, RefreshBtn;
	Row.VSplitRight(90.0f, &TitleRect, &RefreshBtn);
	pMenus->Ui()->DoLabel(&TitleRect, BcLocalize("Voice players on this server"), 13.0f, TEXTALIGN_ML);
	if(pMenus->DoButton_Menu(&s_VoiceModRefreshButton, BcLocalize("Refresh"), 0, &RefreshBtn))
	{
		Voice.VoiceModRefresh();
		s_LastVoiceModRefreshTick = time_get();
	}

	const int64_t Now = time_get();
	const int64_t Interval = time_freq() * 3;
	if(s_LastVoiceModRefreshTick == 0 || Now - s_LastVoiceModRefreshTick > Interval)
	{
		Voice.VoiceModRefresh();
		s_LastVoiceModRefreshTick = Now;
	}

	View.HSplitTop(Pad, nullptr, &View);
	const auto &Players = Voice.GetVoiceModPlayers();
	if(Players.empty())
	{
		View.HSplitTop(RowH, &Row, &View);
		pMenus->Ui()->DoLabel(&Row, BcLocalize("No players in current voice room"), 12.0f, TEXTALIGN_MC);
		return CUi::POPUP_KEEP_OPEN;
	}

	if(s_vVoiceModMuteButtons.size() != Players.size())
		s_vVoiceModMuteButtons.resize(Players.size());

	View.HSplitTop(18.0f, &Row, &View);
	CUIRect NameHeader, ActionHeader;
	Row.VSplitRight(80.0f, &NameHeader, &ActionHeader);
	pMenus->TextRender()->TextColor(ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f));
	pMenus->Ui()->DoLabel(&NameHeader, BcLocalize("Player"), 11.0f, TEXTALIGN_ML);
	pMenus->Ui()->DoLabel(&ActionHeader, BcLocalize("Action"), 11.0f, TEXTALIGN_MC);
	pMenus->TextRender()->TextColor(pMenus->TextRender()->DefaultTextColor());

	static CScrollRegion s_VoiceModScroll;
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollUnit = RowH + 4.0f;
	ScrollParams.m_ScrollbarMargin = 4.0f;
	s_VoiceModScroll.Begin(&View, &ScrollParams);

	for(size_t i = 0; i < Players.size(); ++i)
	{
		const CVoiceChat::SModPlayer &Player = Players[i];
		CUIRect PlayerRow;
		View.HSplitTop(RowH, &PlayerRow, &View);
		const bool Visible = s_VoiceModScroll.AddRect(PlayerRow);
		CUIRect Spacing;
		View.HSplitTop(4.0f, &Spacing, &View);
		s_VoiceModScroll.AddRect(Spacing);
		if(!Visible)
			continue;

		PlayerRow.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f), IGraphics::CORNER_ALL, 4.0f);
		CUIRect NameRect, MuteBtn;
		PlayerRow.VSplitRight(80.0f, &NameRect, &MuteBtn);
		NameRect.VMargin(4.0f, &NameRect);
		MuteBtn.HMargin(3.0f, &MuteBtn);

		char aName[96];
		if(Player.m_Name.empty())
			str_format(aName, sizeof(aName), BcLocalize("slot %d"), (int)Player.m_GameClientId);
		else
			str_copy(aName, Player.m_Name.c_str(), sizeof(aName));

		if(Player.m_IsMuted)
			pMenus->TextRender()->TextColor(ColorRGBA(1.0f, 0.4f, 0.4f, 1.0f));
		pMenus->Ui()->DoLabel(&NameRect, aName, 11.5f, TEXTALIGN_ML);
		if(Player.m_IsMuted)
			pMenus->TextRender()->TextColor(pMenus->TextRender()->DefaultTextColor());

		const char *pBtnLabel = Player.m_IsMuted ? BcLocalize("Unmute") : BcLocalize("Mute");
		if(pMenus->DoButton_Menu(&s_vVoiceModMuteButtons[i], pBtnLabel, 0, &MuteBtn))
			Voice.VoiceModMute(Player.m_SessionId, !Player.m_IsMuted);
	}

	s_VoiceModScroll.End();
	return CUi::POPUP_KEEP_OPEN;
}

void CMenus::RenderSettingsBestClientInfo(CUIRect MainView)
{
	const float LineSize = 20.0f;
	const float MarginSmall = 5.0f;
	const float MarginBetweenViews = 30.0f;
	const float HeadlineFontSize = 20.0f;
	const float HeadlineHeight = HeadlineFontSize;

	CUIRect LeftView, RightView, Button, Label, LowerLeftView;
	CUIRect GamesButton;
	MainView.HSplitTop(24.0f, &GamesButton, &MainView);
	static CButtonContainer s_GamesButton;
	if(DoButton_MenuTab(&s_GamesButton, BcLocalize("Mini games"), 0, &GamesButton, IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f))
		OpenBestClientFun();
	MainView.HSplitTop(10.0f, nullptr, &MainView);
	MainView.HSplitTop(20.0f, nullptr, &MainView);

	MainView.VSplitMid(&LeftView, &RightView, MarginBetweenViews);
	LeftView.VSplitLeft(MarginSmall, nullptr, &LeftView);
	RightView.VSplitRight(MarginSmall, &RightView, nullptr);
	LeftView.HSplitMid(&LeftView, &LowerLeftView, 0.0f);

	// ── BestClient Links ───────────────────────────────────────────────────
	LeftView.HSplitTop(HeadlineHeight, &Label, &LeftView);
	Ui()->DoLabel(&Label, BcLocalize("BestClient Links"), HeadlineFontSize, TEXTALIGN_ML);
	LeftView.HSplitTop(MarginSmall, nullptr, &LeftView);

	static CButtonContainer s_DiscordButton, s_WebsiteButton, s_TelegramButton;
	CUIRect ButtonLeft, ButtonRight;

	LeftView.HSplitTop(LineSize * 2.0f, &Button, &LeftView);
	Button.VSplitMid(&ButtonLeft, &ButtonRight, MarginSmall);
	if(DoButtonLineSize_Menu(&s_DiscordButton, BcLocalize("Discord"), 0, &ButtonLeft, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		Client()->ViewLink("https://discord.gg/bestclient");
	if(DoButtonLineSize_Menu(&s_TelegramButton, BcLocalize("Telegram"), 0, &ButtonRight, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		Client()->ViewLink("https://t.me/bestddnet");

	LeftView.HSplitTop(MarginSmall, nullptr, &LeftView);
	LeftView.HSplitTop(LineSize * 2.0f, &Button, &LeftView);
	Button.VSplitMid(&ButtonLeft, &ButtonRight, MarginSmall);
	if(DoButtonLineSize_Menu(&s_WebsiteButton, BcLocalize("Website"), 0, &ButtonLeft, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		Client()->ViewLink("https://bestclient.fun");
#if defined(CONF_AUTOUPDATE)
	static CButtonContainer s_CheckUpdateButton;
	if(DoButtonLineSize_Menu(&s_CheckUpdateButton, BcLocalize("Check update"), 0, &ButtonRight, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		Updater()->CheckForUpdate();
#endif

	LeftView.HSplitTop(MarginSmall, nullptr, &LeftView);
	LeftView.HSplitTop(LineSize * 2.0f, &Button, &LeftView);
	BestClientSettingsSearch::DrawItemHighlight(&g_Config.m_BcPrivacyVersion, &Button);
	static CButtonContainer s_PrivacySettings;
	if(DoButtonLineSize_Menu(&s_PrivacySettings, BcLocalize("Privacy settings"), 0, &Button, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		OpenPrivacyPopup(true);

	// ── Config Files (anchored to the bottom of the left column) ──────────
	LeftView = LowerLeftView;
	LeftView.HSplitBottom(LineSize * 2.0f + MarginSmall * 2.0f + HeadlineFontSize, nullptr, &LeftView);
	LeftView.HSplitTop(HeadlineHeight, &Label, &LeftView);
	Ui()->DoLabel(&Label, BcLocalize("Config Files"), HeadlineFontSize, TEXTALIGN_ML);
	LeftView.HSplitTop(MarginSmall, nullptr, &LeftView);

	char aBuf[128 + IO_MAX_PATH_LENGTH];
	CUIRect BestClientConfig;
	LeftView.HSplitTop(LineSize * 2.0f, &Button, &LeftView);
	BestClientConfig = Button;

	static CButtonContainer s_Config;
	if(DoButtonLineSize_Menu(&s_Config, BcLocalize("BestClient Settings"), 0, &BestClientConfig, LineSize, false, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
	{
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, s_aConfigDomains[ConfigDomain::BESTCLIENT].m_aConfigPath, aBuf, sizeof(aBuf));
		Client()->ViewFile(aBuf);
	}

	// ── BestClient Developers ─────────────────────────────────────────────
	RightView.HSplitTop(HeadlineHeight, &Label, &RightView);
	Ui()->DoLabel(&Label, BcLocalize("BestClient Developers"), HeadlineFontSize, TEXTALIGN_ML);
	RightView.HSplitTop(MarginSmall, nullptr, &RightView);
	RightView.HSplitTop(MarginSmall, nullptr, &RightView);

	const float TeeSize = 64.0f;
	const float DevNameFontSize = 24.0f;
	const float CardSize = TeeSize + MarginSmall * 2.0f;
	CUIRect TeeRect, DevCardRect;
	static CButtonContainer s_LinkButton1, s_LinkButton2, s_LinkButton3;
	{
		RightView.HSplitTop(CardSize, &DevCardRect, &RightView);
		DevCardRect.VSplitLeft(CardSize, &TeeRect, &Label);
		Label.VSplitLeft(TextRender()->TextWidth(DevNameFontSize, "RoflikBEST"), &Label, &Button);
		Button.VSplitLeft(MarginSmall, nullptr, &Button);
		Button.w = DevNameFontSize;
		Button.h = DevNameFontSize;
		Button.y = Label.y + (Label.h / 2.0f - Button.h / 2.0f);
		Ui()->DoLabel(&Label, "RoflikBEST", DevNameFontSize, TEXTALIGN_ML);
		if(Ui()->DoButton_FontIcon(&s_LinkButton1, FontIcon::ARROW_UP_RIGHT_FROM_SQUARE, 0, &Button, IGraphics::CORNER_ALL))
			Client()->ViewLink("https://github.com/roflikbest");
		RenderDevSkin(TeeRect.Center(), TeeSize, "10Nanami_glow", "nanami", true, 0, 0, 0, false, true, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), ColorRGBA(0.94f, 0.74f, 0.92f, 1.0f));
	}
	{
		RightView.HSplitTop(CardSize, &DevCardRect, &RightView);
		DevCardRect.VSplitLeft(CardSize, &TeeRect, &Label);
		Label.VSplitLeft(TextRender()->TextWidth(DevNameFontSize, "noxygalaxy"), &Label, &Button);
		Button.VSplitLeft(MarginSmall, nullptr, &Button);
		Button.w = DevNameFontSize;
		Button.h = DevNameFontSize;
		Button.y = Label.y + (Label.h / 2.0f - Button.h / 2.0f);
		Ui()->DoLabel(&Label, "noxygalaxy", DevNameFontSize, TEXTALIGN_ML);
		if(Ui()->DoButton_FontIcon(&s_LinkButton3, FontIcon::ARROW_UP_RIGHT_FROM_SQUARE, 0, &Button, IGraphics::CORNER_ALL))
			Client()->ViewLink("https://github.com/noxygalaxy");
		RenderDevSkin(TeeRect.Center(), TeeSize, "Niko_OneShot", "Niko_OneShot", false, 0, 0, 0, false, true);
	}
	{
		RightView.HSplitTop(CardSize, &DevCardRect, &RightView);
		DevCardRect.VSplitLeft(CardSize, &TeeRect, &Label);
		Label.VSplitLeft(TextRender()->TextWidth(DevNameFontSize, "sqwinix"), &Label, &Button);
		Button.VSplitLeft(MarginSmall, nullptr, &Button);
		Button.w = DevNameFontSize;
		Button.h = DevNameFontSize;
		Button.y = Label.y + (Label.h / 2.0f - Button.h / 2.0f);
		Ui()->DoLabel(&Label, "sqwinix", DevNameFontSize, TEXTALIGN_ML);
		if(Ui()->DoButton_FontIcon(&s_LinkButton2, FontIcon::ARROW_UP_RIGHT_FROM_SQUARE, 0, &Button, IGraphics::CORNER_ALL))
			Client()->ViewLink("https://github.com/sqwinixxx");
		RenderDevSkin(TeeRect.Center(), TeeSize, "sticker_nanami", "sticker_nanami", true, 0, 0, 0, false, true, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
	}

	// ── Hide Settings Tabs ────────────────────────────────────────────────
	RightView.HSplitTop(MarginSmall, nullptr, &RightView);
	RightView.HSplitTop(HeadlineHeight, &Label, &RightView);
	Ui()->DoLabel(&Label, BcLocalize("Hide Settings Tabs"), HeadlineFontSize, TEXTALIGN_ML);
	RightView.HSplitTop(MarginSmall, nullptr, &RightView);

	const char *apTabNames[] = {
		BcLocalize("Visuals"),
		BcLocalize("Gameplay"),
		BcLocalize("Others"),
		BcLocalize("Configs"),
		BcLocalize("Info"),
	};
	const int aTabOrder[NUM_BESTCLIENT_TABS] = {
		BESTCLIENT_TAB_VISUALS,
		BESTCLIENT_TAB_GAMEPLAY,
		BESTCLIENT_TAB_OTHERS,
		BESTCLIENT_TAB_CONFIGS,
		BESTCLIENT_TAB_INFO,
	};

	CUIRect LeftSettings, RightSettings;
	RightView.VSplitMid(&LeftSettings, &RightSettings, MarginSmall);

	static CButtonContainer s_aShowTabButtons[NUM_BESTCLIENT_TABS] = {};
	int HideableTabCount = 0;
	int HideableVisibleIndex = 0;
	for(const int Tab : aTabOrder)
	{
		if(Tab == BESTCLIENT_TAB_INFO)
			continue;

		++HideableTabCount;
		int Hidden = IsBestClientTabFlagSet(g_Config.m_BcBestClientSettingsTabs, Tab);
		CUIRect *pColumn = HideableVisibleIndex % 2 == 0 ? &LeftSettings : &RightSettings;
		DoButton_CheckBoxAutoVMarginAndSet(&s_aShowTabButtons[Tab], apTabNames[Tab], &Hidden, pColumn, LineSize);
		SetBestClientTabFlag(g_Config.m_BcBestClientSettingsTabs, Tab, Hidden);
		++HideableVisibleIndex;
	}
	const int HideableRows = (HideableTabCount + 1) / 2;
	RightView.HSplitTop(LineSize * (HideableRows + 0.5f), nullptr, &RightView);
}

void CMenus::RenderSettingsBestClientWeaponGlow(CUIRect &Column)
{
	constexpr float LineSize = 20.0f;
	constexpr float MarginSmall = 5.0f;
	constexpr float PreviewHeight = 106.0f;
	static int s_Weapon = 0;
	static CButtonContainer s_aWeaponButtons[3];
	static CButtonContainer s_aModeButtons[4];
	static CButtonContainer s_aResetColor[3];
	static CButtonContainer s_ResetButton;
	const char *apTitles[] = {BcLocalize("Laser Glow"), BcLocalize("Shotgun Glow"), BcLocalize("Rocket Glow")};
	const char *apWeapons[] = {BcLocalize("Laser"), BcLocalize("Shotgun"), BcLocalize("Rocket")};
	const char *apModes[] = {BcLocalize("Classic"), BcLocalize("Prism"), BcLocalize("Pulse"), BcLocalize("Crystal")};
	int *apEnabled[] = {&g_Config.m_BcLaserGlow, &g_Config.m_BcShotgunGlow, &g_Config.m_BcRocketGlow};
	int *apPower[] = {&g_Config.m_BcLaserGlowPower, &g_Config.m_BcShotgunGlowPower, &g_Config.m_BcRocketGlowPower};
	int *apMode[] = {&g_Config.m_BcLaserGlowMode, &g_Config.m_BcShotgunGlowMode, &g_Config.m_BcRocketGlowMode};
	unsigned *apColor[] = {&g_Config.m_BcLaserGlowColor, &g_Config.m_BcShotgunGlowColor, &g_Config.m_BcRocketGlowColor};
	const unsigned aDefaultColors[] = {DefaultConfig::BcLaserGlowColor, DefaultConfig::BcShotgunGlowColor, DefaultConfig::BcRocketGlowColor};
	const float NukeHeight = s_Weapon == 2 ? (g_Config.m_BcMemeNukeExplosion ? 4 : 2) * (LineSize + MarginSmall) : 0.0f;
	const float Height = 6 * (LineSize + MarginSmall) + PreviewHeight + MarginSmall + NukeHeight;
	CUIRect Block;
	Column.HSplitTop(Height, &Block, &Column);
	CUIRect Background = Block;
	Background.Margin(-10.0f, &Background);
	BestClientUiTheme::DrawUiBlock(&Background, IGraphics::CORNER_ALL, 10.0f);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcLaserGlow, &Background);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcShotgunGlow, &Background);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcRocketGlow, &Background);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_BcMemeNukeExplosion, &Background);
	CUIRect Row, Button;
	Block.HSplitTop(LineSize, &Row, &Block);
	CUIRect ResetButton;
	Row.VSplitRight(LineSize + 8.0f, &Row, &ResetButton);
	const bool ResetClicked = Ui()->DoButton_FontIcon(&s_ResetButton, FontIcon::ARROW_ROTATE_LEFT, 0, &ResetButton, BUTTONFLAG_LEFT);
	Ui()->DoToolTip(&s_ResetButton, &ResetButton, BcLocalize("Reset to defaults"));
	Ui()->DoLabel(&Row, apTitles[s_Weapon], 20.0f, TEXTALIGN_ML);
	Block.HSplitTop(MarginSmall, nullptr, &Block);
	Block.HSplitTop(LineSize, &Row, &Block);
	const float WeaponWidth = Row.w / 3.0f;
	int NextWeapon = s_Weapon;
	for(int i = 0; i < 3; ++i)
	{
		Row.VSplitLeft(WeaponWidth, &Button, &Row);
		Button.HMargin(2.0f, &Button);
		const int Corners = i == 0 ? IGraphics::CORNER_L : (i == 2 ? IGraphics::CORNER_R : IGraphics::CORNER_NONE);
		if(DoButton_Menu(&s_aWeaponButtons[i], apWeapons[i], s_Weapon == i, &Button, BUTTONFLAG_LEFT, nullptr, Corners))
			NextWeapon = i;
	}
	Block.HSplitTop(MarginSmall, nullptr, &Block);
	Block.HSplitTop(LineSize, &Row, &Block);
	DoButton_CheckBoxAutoVMarginAndSet(apEnabled[s_Weapon], BcLocalize("Enable"), apEnabled[s_Weapon], &Row, LineSize);
	Block.HSplitTop(MarginSmall, nullptr, &Block);
	Block.HSplitTop(LineSize, &Row, &Block);
	Ui()->DoScrollbarOption(apPower[s_Weapon], apPower[s_Weapon], &Row, BcLocalize("Power"), 0, 100, &CUi::ms_LinearScrollbarScale, 0u, "%");
	Block.HSplitTop(MarginSmall, nullptr, &Block);
	DoLine_ColorPicker(&s_aResetColor[s_Weapon], LineSize, 15.0f, MarginSmall, &Block, BcLocalize("Color"), apColor[s_Weapon],
		color_cast<ColorRGBA>(ColorHSLA(aDefaultColors[s_Weapon])), false, nullptr, false);
	CUIRect Preview;
	Block.HSplitTop(PreviewHeight, &Preview, &Block);
	Ui()->ClipEnable(&Preview);
	if(s_Weapon == 0)
		DoLaserPreview(&Preview, ColorHSLA(g_Config.m_ClLaserRifleOutlineColor), ColorHSLA(g_Config.m_ClLaserRifleInnerColor), LASERTYPE_RIFLE);
	else if(s_Weapon == 1)
		DoLaserPreview(&Preview, ColorHSLA(g_Config.m_ClLaserShotgunOutlineColor), ColorHSLA(g_Config.m_ClLaserShotgunInnerColor), LASERTYPE_SHOTGUN);
	else
		DoRocketPreview(&Preview);
	Ui()->ClipDisable();
	Block.HSplitTop(MarginSmall, nullptr, &Block);
	Block.HSplitTop(LineSize, &Row, &Block);
	const float ModeWidth = Row.w / 4.0f;
	for(int i = 0; i < 4; ++i)
	{
		Row.VSplitLeft(ModeWidth, &Button, &Row);
		Button.HMargin(2.0f, &Button);
		const int Corners = i == 0 ? IGraphics::CORNER_L : (i == 3 ? IGraphics::CORNER_R : IGraphics::CORNER_NONE);
		if(DoButton_Menu(&s_aModeButtons[i], apModes[i], *apMode[s_Weapon] == i, &Button, BUTTONFLAG_LEFT, nullptr, Corners))
			*apMode[s_Weapon] = i;
	}
	if(s_Weapon == 2)
	{
		Block.HSplitTop(MarginSmall, nullptr, &Block);
		Block.HSplitTop(LineSize, &Row, &Block);
		Ui()->DoLabel(&Row, BcLocalize("Nuke effects"), 16.0f, TEXTALIGN_ML);
		Block.HSplitTop(MarginSmall, nullptr, &Block);
		Block.HSplitTop(LineSize, &Row, &Block);
		const bool NukeExpanded = g_Config.m_BcMemeNukeExplosion != 0;
		DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_BcMemeNukeExplosion, BcLocalize("Enable"), &g_Config.m_BcMemeNukeExplosion, &Row, LineSize);
		if(NukeExpanded)
		{
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			Block.HSplitTop(LineSize, &Row, &Block);
			Ui()->DoScrollbarOption(&g_Config.m_BcMemeNukeShake, &g_Config.m_BcMemeNukeShake, &Row, BcLocalize("Screen shake"), 0, 200, &CUi::ms_LinearScrollbarScale, 0u, "%");
			Block.HSplitTop(MarginSmall, nullptr, &Block);
			Block.HSplitTop(LineSize, &Row, &Block);
			Ui()->DoScrollbarOption(&g_Config.m_BcMemeNukeScale, &g_Config.m_BcMemeNukeScale, &Row, BcLocalize("Nuke size"), 20, 300, &CUi::ms_LinearScrollbarScale, 0u, "%");
		}
	}
	if(ResetClicked)
	{
		const int aDefaultEnabled[] = {DefaultConfig::BcLaserGlow, DefaultConfig::BcShotgunGlow, DefaultConfig::BcRocketGlow};
		const int aDefaultPower[] = {DefaultConfig::BcLaserGlowPower, DefaultConfig::BcShotgunGlowPower, DefaultConfig::BcRocketGlowPower};
		const int aDefaultModes[] = {DefaultConfig::BcLaserGlowMode, DefaultConfig::BcShotgunGlowMode, DefaultConfig::BcRocketGlowMode};
		*apEnabled[s_Weapon] = aDefaultEnabled[s_Weapon];
		*apPower[s_Weapon] = aDefaultPower[s_Weapon];
		*apMode[s_Weapon] = aDefaultModes[s_Weapon];
		*apColor[s_Weapon] = aDefaultColors[s_Weapon];
		if(s_Weapon == 2)
		{
			g_Config.m_BcMemeNukeExplosion = DefaultConfig::BcMemeNukeExplosion;
			g_Config.m_BcMemeNukeShake = DefaultConfig::BcMemeNukeShake;
			g_Config.m_BcMemeNukeScale = DefaultConfig::BcMemeNukeScale;
		}
	}
	s_Weapon = NextWeapon;
}

void CMenus::DoRocketPreview(const CUIRect *pRect)
{
	CUIRect Section = *pRect;

	const vec2 From = vec2(Section.x + 36.0f, Section.y + Section.h * 0.5f);
	const vec2 Pos = vec2(Section.x + Section.w - 36.0f, Section.y + Section.h * 0.5f);

	if(g_Config.m_BcRocketGlow)
	{
		const float Power = (float)g_Config.m_BcRocketGlowPower;
		const int Mode = std::clamp(g_Config.m_BcRocketGlowMode, 0, 3);
		const int NumPoints = 16;
		vec2 aPoints[16];
		float aAlphas[16];
		const float GlobalTime = Client()->GlobalTime();

		for(int i = 0; i < NumPoints; ++i)
		{
			float t = (float)i / (float)(NumPoints - 1);
			float Arc = std::sin(t * pi) * 10.0f * std::sin(GlobalTime * 3.0f + t * 2.0f);
			aPoints[i] = mix(Pos, From, t) + vec2(0.0f, Arc);
			aAlphas[i] = 1.0f;
		}
		GameClient()->m_WeaponVfx.RenderRocketTrajectory(aPoints, aAlphas, NumPoints, Mode, Power);
	}

	Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteWeaponGrenade);
	Graphics()->SelectSprite(SPRITE_WEAPON_GRENADE_BODY);
	Graphics()->QuadsBegin();
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->DrawSprite(From.x, From.y, 48.0f);
	Graphics()->QuadsEnd();

	if(GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[WEAPON_GRENADE].IsValid())
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[WEAPON_GRENADE]);
		Graphics()->SelectSprite(SPRITE_WEAPON_GRENADE_PROJ);
		Graphics()->QuadsBegin();
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		Graphics()->DrawSprite(Pos.x, Pos.y, 24.0f);
		Graphics()->QuadsEnd();
	}
}

struct CChangelogLine
{
	std::string m_Text;
	float m_FontSize = 13.5f;
	float m_Height = 16.0f;
	float m_TextHeight = 13.5f;
	float m_WrapOffset = 0.0f;
	ColorRGBA m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
};

static void TrimChangelogLine(std::string &Line)
{
	while(!Line.empty() && (Line.back() == ' ' || Line.back() == '\t' || Line.back() == '\r'))
		Line.pop_back();
	size_t Start = 0;
	while(Start < Line.size() && (Line[Start] == ' ' || Line[Start] == '\t'))
		++Start;
	if(Start > 0)
		Line.erase(0, Start);
}

static void CleanChangelogInline(std::string &Text)
{
	std::string Out;
	Out.reserve(Text.size());
	for(size_t i = 0; i < Text.size();)
	{
		if(Text[i] == '!' && i + 1 < Text.size() && Text[i + 1] == '[')
		{
			const size_t Close = Text.find(']', i + 2);
			const size_t End = Close == std::string::npos ? std::string::npos : Text.find(')', Close);
			if(Close != std::string::npos && End != std::string::npos && Text[Close + 1] == '(')
			{
				i = End + 1;
				continue;
			}
		}
		if(Text[i] == '[')
		{
			const size_t Close = Text.find(']', i + 1);
			if(Close != std::string::npos && Close + 1 < Text.size() && Text[Close + 1] == '(')
			{
				const size_t End = Text.find(')', Close + 2);
				if(End != std::string::npos)
				{
					Out.append(Text, i + 1, Close - i - 1);
					i = End + 1;
					continue;
				}
			}
		}
		if((Text[i] == '*' || Text[i] == '_') && i + 1 < Text.size() && Text[i + 1] == Text[i])
		{
			i += 2;
			continue;
		}
		if(Text[i] == '`')
		{
			++i;
			continue;
		}
		Out.push_back(Text[i]);
		++i;
	}
	Text = std::move(Out);
}

static unsigned HashChangelogRelease(const CChangelog::CRelease &Release)
{
	unsigned Hash = 2166136261u;
	auto Mix = [&](const std::string &Text) {
		for(unsigned char Byte : Text)
			Hash = (Hash ^ Byte) * 16777619u;
		Hash ^= 0xFFu;
	};
	Mix(Release.m_Tag);
	Mix(Release.m_Title);
	Mix(Release.m_Date);
	Mix(Release.m_Body);
	Mix(Release.m_Url);
	Hash ^= Release.m_Prerelease ? 0x1u : 0x2u;
	Hash ^= Release.m_Latest ? 0x4u : 0x8u;
	return Hash;
}

static float MeasureChangelogText(ITextRender *pTextRender, float FontSize, float Width, float StartX, const char *pText)
{
	CTextCursor Cursor;
	Cursor.m_Flags = 0;
	Cursor.SetPosition(vec2(0.0f, 0.0f));
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineWidth = Width;
	if(StartX > 0.0f)
		Cursor.m_StartX = StartX;
	pTextRender->TextEx(&Cursor, pText, -1);
	return std::max(FontSize, Cursor.Height());
}

static std::vector<CChangelogLine> BuildChangelogLines(ITextRender *pTextRender, float Width, const std::string &Body)
{
	std::vector<CChangelogLine> vLines;
	const ColorRGBA DefaultColor = pTextRender->DefaultTextColor();
	auto AddSpacer = [&]() {
		CChangelogLine Line;
		Line.m_Height = 8.0f;
		Line.m_TextHeight = 0.0f;
		Line.m_Color = DefaultColor;
		vLines.push_back(std::move(Line));
	};
	auto AddNoDescription = [&]() {
		CChangelogLine Line;
		Line.m_Text = BcLocalize("No description");
		Line.m_Color = DefaultColor;
		Line.m_Color.a *= 0.65f;
		Line.m_TextHeight = MeasureChangelogText(pTextRender, Line.m_FontSize, Width, 0.0f, Line.m_Text.c_str());
		Line.m_Height = std::max(16.0f, Line.m_TextHeight);
		vLines.push_back(std::move(Line));
	};

	if(Body.empty())
	{
		AddNoDescription();
		return vLines;
	}

	size_t Start = 0;
	while(Start <= Body.size())
	{
		const size_t End = Body.find('\n', Start);
		std::string Raw = Body.substr(Start, End == std::string::npos ? std::string::npos : End - Start);
		Start = End == std::string::npos ? Body.size() + 1 : End + 1;
		TrimChangelogLine(Raw);
		if(Raw.size() >= 3 && Raw[0] == '`' && Raw[1] == '`' && Raw[2] == '`')
			continue;
		if(Raw == "---" || Raw == "***")
		{
			AddSpacer();
			continue;
		}
		if(Raw.empty())
		{
			AddSpacer();
			continue;
		}

		CChangelogLine Line;
		Line.m_Color = DefaultColor;
		Line.m_FontSize = 13.5f;
		float MinHeight = 16.0f;
		int Level = 0;
		while(Level < (int)Raw.size() && Level < 3 && Raw[Level] == '#')
			++Level;
		if(Level > 0 && Level < (int)Raw.size() && Raw[Level] == ' ')
		{
			Raw.erase(0, Level + 1);
			TrimChangelogLine(Raw);
			Line.m_FontSize = Level == 1 ? 18.0f : Level == 2 ? 16.0f :
									    14.5f;
			MinHeight = Line.m_FontSize + 4.0f;
		}
		else if(Raw.size() >= 2 && (Raw[0] == '-' || Raw[0] == '*' || Raw[0] == '+') && Raw[1] == ' ')
		{
			Raw.erase(0, 2);
			Raw.insert(0, "• ");
			Line.m_WrapOffset = pTextRender->TextWidth(Line.m_FontSize, "• ");
		}
		else if(Raw.size() >= 2 && Raw[0] == '>' && Raw[1] == ' ')
		{
			Raw.erase(0, 2);
			Line.m_Color.a *= 0.75f;
		}

		CleanChangelogInline(Raw);
		Line.m_Text = std::move(Raw);
		if(Line.m_Text.empty())
		{
			AddSpacer();
			continue;
		}
		Line.m_TextHeight = MeasureChangelogText(pTextRender, Line.m_FontSize, Width, Line.m_WrapOffset, Line.m_Text.c_str());
		Line.m_Height = std::max(MinHeight, Line.m_TextHeight);
		vLines.push_back(std::move(Line));
	}

	if(vLines.empty())
		AddNoDescription();
	return vLines;
}

static void RenderChangelogTextLine(ITextRender *pTextRender, const CUIRect &Rect, const CChangelogLine &Line)
{
	if(Line.m_Text.empty())
		return;

	CTextCursor Cursor;
	const float OffsetY = std::max(0.0f, (Rect.h - Line.m_TextHeight) / 2.0f);
	Cursor.SetPosition(vec2(Rect.x, Rect.y + OffsetY));
	Cursor.m_FontSize = Line.m_FontSize;
	Cursor.m_Flags = TEXTFLAG_RENDER;
	Cursor.m_LineWidth = Rect.w;
	if(Line.m_WrapOffset > 0.0f)
		Cursor.m_StartX = Rect.x + Line.m_WrapOffset;
	pTextRender->TextColor(Line.m_Color);
	pTextRender->TextEx(&Cursor, Line.m_Text.c_str(), -1);
	pTextRender->TextColor(pTextRender->DefaultTextColor());
}

void CMenus::RenderChangelog(CUIRect MainView)
{
	GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_NEWS);
	CChangelog &Changelog = GameClient()->m_BestClient.Changelog();
	Changelog.NotifyPageOpen(Http());

	MainView.Draw(ms_ColorTabbarActive, IGraphics::CORNER_B, 10.0f);
	MainView.HSplitTop(10.0f, nullptr, &MainView);
	MainView.HSplitBottom(8.0f, &MainView, nullptr);
	MainView.VSplitLeft(12.0f, nullptr, &MainView);
	MainView.VSplitRight(8.0f, &MainView, nullptr);

	CUIRect Header;
	MainView.HSplitTop(22.0f, &Header, &MainView);
	CUIRect Refresh;
	Header.VSplitRight(96.0f, &Header, &Refresh);
	Header.VSplitRight(8.0f, &Header, nullptr);
	Ui()->DoLabel(&Header, BcLocalize("Changelog"), 18.0f, TEXTALIGN_ML);

	static CButtonContainer s_RefreshButton;
	if(DoButton_Menu(&s_RefreshButton, BcLocalize("Refresh"), 0, &Refresh, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		Changelog.RequestRefresh(Http());

	const std::vector<CChangelog::CRelease> &vReleases = Changelog.Releases();
	if(Changelog.Loading() && !vReleases.empty())
	{
		CUIRect Status;
		MainView.HSplitTop(4.0f, nullptr, &MainView);
		MainView.HSplitTop(14.0f, &Status, &MainView);
		Ui()->DoLabel(&Status, BcLocalize("Updating..."), 12.0f, TEXTALIGN_ML);
	}
	else if(Changelog.HasError() && !vReleases.empty())
	{
		CUIRect Status;
		MainView.HSplitTop(4.0f, nullptr, &MainView);
		MainView.HSplitTop(14.0f, &Status, &MainView);
		TextRender()->TextColor(ColorRGBA(1.0f, 0.45f, 0.4f, 1.0f));
		Ui()->DoLabel(&Status, BcLocalize(Changelog.Error()), 12.0f, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	MainView.HSplitTop(8.0f, nullptr, &MainView);

	if(vReleases.empty())
	{
		if(Changelog.Loading())
		{
			SProgressSpinnerProperties Props;
			Props.m_Color = ms_GuiColor;
			Ui()->RenderProgressSpinner(vec2(MainView.x + MainView.w * 0.5f, MainView.y + 24.0f), 10.0f, Props);
			CUIRect Label;
			MainView.HSplitTop(46.0f, nullptr, &MainView);
			MainView.HSplitTop(18.0f, &Label, &MainView);
			Ui()->DoLabel(&Label, BcLocalize("Loading releases..."), 14.0f, TEXTALIGN_MC);
		}
		else if(Changelog.HasError())
		{
			TextRender()->TextColor(ColorRGBA(1.0f, 0.45f, 0.4f, 1.0f));
			Ui()->DoLabel(&MainView, BcLocalize(Changelog.Error()), 14.0f, TEXTALIGN_MC);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
		else
		{
			Ui()->DoLabel(&MainView, BcLocalize("No releases"), 14.0f, TEXTALIGN_MC);
		}
		return;
	}

	static CScrollRegion s_ScrollRegion;
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollUnit = 48.0f;
	s_ScrollRegion.Begin(&MainView, &ScrollParams);
	MainView.VSplitRight(4.0f, &MainView, nullptr);

	const float TextWidth = std::max(20.0f, MainView.w - 22.0f);
	const int WidthKey = (int)std::round(TextWidth * 2.0f);
	static int s_CachedWidthKey = -1;
	static std::vector<unsigned> s_vCachedHash;
	static std::vector<std::vector<CChangelogLine>> s_vCachedLines;
	static std::vector<float> s_vCachedTitleHeight;
	static std::vector<float> s_vCachedTitleTextHeight;
	static std::vector<float> s_vCachedCardHeight;
	static CButtonContainer s_aOpenButtons[CChangelog::MAX_RELEASES];
	static std::string s_CachedLanguage;

	bool Rebuild = s_CachedWidthKey != WidthKey || s_vCachedHash.size() != vReleases.size() || s_CachedLanguage != g_Config.m_ClLanguagefile;
	if(!Rebuild)
	{
		for(size_t i = 0; i < vReleases.size(); ++i)
		{
			if(s_vCachedHash[i] != HashChangelogRelease(vReleases[i]))
			{
				Rebuild = true;
				break;
			}
		}
	}
	if(Rebuild)
	{
		s_CachedWidthKey = WidthKey;
		s_CachedLanguage = g_Config.m_ClLanguagefile;
		s_vCachedHash.clear();
		s_vCachedLines.clear();
		s_vCachedTitleHeight.clear();
		s_vCachedTitleTextHeight.clear();
		s_vCachedCardHeight.clear();
		const size_t Count = std::min(vReleases.size(), std::size(s_aOpenButtons));
		s_vCachedHash.reserve(Count);
		s_vCachedLines.reserve(Count);
		s_vCachedTitleHeight.reserve(Count);
		s_vCachedTitleTextHeight.reserve(Count);
		s_vCachedCardHeight.reserve(Count);
		for(size_t i = 0; i < Count; ++i)
		{
			const CChangelog::CRelease &Release = vReleases[i];
			std::vector<CChangelogLine> vLines = BuildChangelogLines(TextRender(), TextWidth, Release.m_Body);
			float TitleHeight = 0.0f;
			float TitleTextHeight = 0.0f;
			if(!Release.m_Title.empty())
			{
				TitleTextHeight = MeasureChangelogText(TextRender(), 15.0f, TextWidth, 0.0f, Release.m_Title.c_str());
				TitleHeight = std::max(18.0f, TitleTextHeight);
			}

			float CardHeight = 8.0f + 18.0f;
			if(TitleHeight > 0.0f)
				CardHeight += 4.0f + TitleHeight;
			CardHeight += 6.0f;
			for(const CChangelogLine &Line : vLines)
				CardHeight += Line.m_Height;
			if(!Release.m_Url.empty())
				CardHeight += 6.0f + 20.0f;
			CardHeight += 8.0f;

			s_vCachedHash.push_back(HashChangelogRelease(Release));
			s_vCachedLines.push_back(std::move(vLines));
			s_vCachedTitleHeight.push_back(TitleHeight);
			s_vCachedTitleTextHeight.push_back(TitleTextHeight);
			s_vCachedCardHeight.push_back(CardHeight);
		}
	}

	const size_t Count = std::min(vReleases.size(), s_vCachedLines.size());
	for(size_t i = 0; i < Count; ++i)
	{
		const CChangelog::CRelease &Release = vReleases[i];
		const std::vector<CChangelogLine> &vLines = s_vCachedLines[i];
		const float TitleHeight = s_vCachedTitleHeight[i];
		const float TitleTextHeight = s_vCachedTitleTextHeight[i];
		const float CardHeight = s_vCachedCardHeight[i];
		const bool HasTitle = TitleHeight > 0.0f;

		CUIRect Card;
		MainView.HSplitTop(CardHeight, &Card, &MainView);
		CUIRect Gap;
		MainView.HSplitTop(8.0f, &Gap, &MainView);
		s_ScrollRegion.AddRect(Gap);
		if(!s_ScrollRegion.AddRect(Card))
			continue;

		const ColorRGBA CardColor = Release.m_Latest ? ColorRGBA(0.0f, 0.0f, 0.0f, 0.16f) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.30f);
		Card.Draw(CardColor, IGraphics::CORNER_ALL, 6.0f);
		CUIRect Accent = Card;
		Accent.w = 3.0f;
		ColorRGBA AccentColor = ms_GuiColor;
		if(!Release.m_Latest)
			AccentColor.a *= 0.45f;
		Accent.Draw(AccentColor, IGraphics::CORNER_L, 6.0f);

		CUIRect Inner = Card;
		Inner.VSplitLeft(12.0f, nullptr, &Inner);
		Inner.VSplitRight(10.0f, &Inner, nullptr);
		Inner.HSplitTop(8.0f, nullptr, &Inner);

		CUIRect Row;
		Inner.HSplitTop(18.0f, &Row, &Inner);
		if(!s_ScrollRegion.RectClipped(Row))
		{
			if(!Release.m_Date.empty())
			{
				const float DateWidth = TextRender()->TextWidth(11.0f, Release.m_Date.c_str());
				CUIRect DateRect;
				Row.VSplitRight(DateWidth, &Row, &DateRect);
				Row.VSplitRight(8.0f, &Row, nullptr);
				ColorRGBA DateColor = TextRender()->DefaultTextColor();
				DateColor.a *= 0.65f;
				TextRender()->TextColor(DateColor);
				Ui()->DoLabel(&DateRect, Release.m_Date.c_str(), 11.0f, TEXTALIGN_MR);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
			}

			const char *pTag = Release.m_Tag.empty() ? Release.m_Title.c_str() : Release.m_Tag.c_str();
			const float PillWidth = std::clamp(TextRender()->TextWidth(11.0f, pTag) + 12.0f, 0.0f, std::max(0.0f, Row.w));
			CUIRect Pill;
			Row.VSplitLeft(PillWidth, &Pill, &Row);
			Row.VSplitLeft(6.0f, nullptr, &Row);
			ColorRGBA PillColor = ms_GuiColor;
			PillColor.a = 0.30f;
			Pill.Draw(PillColor, IGraphics::CORNER_ALL, Pill.h * 0.5f);
			Ui()->DoLabel(&Pill, pTag, 11.0f, TEXTALIGN_MC);

			auto DrawBadge = [&](const char *pText, ColorRGBA Color) {
				const float BadgeWidth = TextRender()->TextWidth(11.0f, pText) + 8.0f;
				if(Row.w < BadgeWidth)
					return;
				CUIRect Badge;
				Row.VSplitLeft(BadgeWidth, &Badge, &Row);
				Row.VSplitLeft(4.0f, nullptr, &Row);
				TextRender()->TextColor(Color);
				Ui()->DoLabel(&Badge, pText, 11.0f, TEXTALIGN_ML);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
			};
			if(Release.m_Latest)
				DrawBadge(BcLocalize("Latest"), ms_GuiColor);
			if(Release.m_Prerelease)
				DrawBadge(BcLocalize("Pre-release"), ColorRGBA(0.95f, 0.72f, 0.35f, 1.0f));
		}

		if(HasTitle)
		{
			Inner.HSplitTop(4.0f, nullptr, &Inner);
			CUIRect Title;
			Inner.HSplitTop(TitleHeight, &Title, &Inner);
			if(!s_ScrollRegion.RectClipped(Title))
			{
				CChangelogLine TitleLine;
				TitleLine.m_Text = Release.m_Title;
				TitleLine.m_FontSize = 15.0f;
				TitleLine.m_Height = TitleHeight;
				TitleLine.m_TextHeight = TitleTextHeight;
				TitleLine.m_Color = TextRender()->DefaultTextColor();
				RenderChangelogTextLine(TextRender(), Title, TitleLine);
			}
		}

		Inner.HSplitTop(6.0f, nullptr, &Inner);
		for(const CChangelogLine &Line : vLines)
		{
			CUIRect LineRect;
			Inner.HSplitTop(Line.m_Height, &LineRect, &Inner);
			if(!s_ScrollRegion.RectClipped(LineRect))
				RenderChangelogTextLine(TextRender(), LineRect, Line);
		}

		if(!Release.m_Url.empty())
		{
			Inner.HSplitTop(6.0f, nullptr, &Inner);
			CUIRect ButtonRow;
			Inner.HSplitTop(20.0f, &ButtonRow, &Inner);
			CUIRect Open;
			ButtonRow.VSplitRight(78.0f, nullptr, &Open);
			if(!s_ScrollRegion.RectClipped(Open) && DoButton_Menu(&s_aOpenButtons[i], BcLocalize("Open"), 0, &Open, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
				Client()->ViewLink(Release.m_Url.c_str());
		}
	}

	s_ScrollRegion.End();
}

namespace
{
	using TEditor = CTrainingEditor;

	struct STrainingMenu
	{
		enum EDialog
		{
			CLOSED,
			OPEN,
			SAVE,
			REPLACE,
			DISCARD,
			SWITCH,
			RESET,
			RESET_CONFIRM
		};
		EDialog m_Dialog = CLOSED;
		CTrainingCatalog m_Catalog;
		TEditor m_Edit;
		CLineInputBuffered<256> m_Search;
		CLineInputBuffered<IO_MAX_PATH_LENGTH> m_Input;
		CListBox m_List;
		CScrollRegion m_Objects;
		std::vector<TEditor::SObject> m_vObjectOrder;
		CButtonContainer m_aButtons[64];
		bool m_Opening = false;
		bool m_Fit = true;
		bool m_Panning = false;
		float m_Scale = 1.0f;
		vec2 m_Center = vec2(0, 0);
		vec2 m_PanAnchor = vec2(0, 0);
		STrainingPoint m_GhostPoint;
		STrainingScene m_Ghost;
		bool m_GhostValid = false;
		std::string m_OpenName;
		const char *m_pReason = nullptr;
		std::optional<STrainingScene> m_SliderStart;
	};

	CUIRect TrainingRow(CUIRect &View, float Height)
	{
		CUIRect Row;
		View.HSplitTop(Height, &Row, &View);
		Row.HMargin(1, &Row);
		return Row;
	}

	CUIRect TrainingColumn(CUIRect &Row, float Width)
	{
		CUIRect Col;
		Row.VSplitLeft(Width, &Col, &Row);
		Col.VMargin(1, &Col);
		return Col;
	}
}

void CMenus::ReturnToTraining()
{
	m_Popup = POPUP_NONE;
	if(Client()->State() == IClient::STATE_ONLINE)
		m_GamePage = PAGE_SETTINGS;
	else
		SetMenuPage(PAGE_SETTINGS);
	SetShowStart(false);
	g_Config.m_UiSettingsPage = SETTINGS_TRAINING;
	SetActive(true);
}

void CMenus::RenderTraining(CUIRect MainView)
{
	if constexpr(BestClientPlatform::MOBILE)
	{
		Ui()->DoLabel(&MainView, BcLocalize("Not supported on mobile devices."), 18.0f, TEXTALIGN_MC);
		return;
	}
	MainView.HSplitTop(6.0f, nullptr, &MainView);
	const bool NeedRestart = m_NeedRestartGraphics || m_NeedRestartSound || m_NeedRestartUpdate;
	MainView.h += NeedRestart ? 5.0f : 15.0f;
	static std::optional<STrainingMenu> s_Menu(std::in_place);
	auto &Hub = GameClient()->m_Training;
	auto &Menu = *s_Menu;
	auto &Catalog = Menu.m_Catalog;
	auto &Edit = Menu.m_Edit;
	auto &Scene = Hub.m_Scene;
	auto &Map = Hub.m_Map;
	auto &Dialog = Menu.m_Dialog;
	using D = STrainingMenu;
	const char *apSteps[] = {BcLocalize("Map"), BcLocalize("Area"), BcLocalize("Setup")};
	const char *apTools[] = {BcLocalize("Player"), BcLocalize("Dummy"), BcLocalize("Door"), BcLocalize("Platform"), BcLocalize("Finish")};
	const bool Compact = MainView.w < 700.0f;
	const float Font = Compact ? 11.0f : 12.0f;
	const float Height = Font + 12;
	constexpr float StepHeight = 22.0f;
	const float PrimaryWidth = Compact ? 116.0f : 126.0f;
	const ColorRGBA Background(0.01f, 0.04f, 0.08f, 0.26f);
	const ColorRGBA PreviewSurface(0.0f, 0.0f, 0.0f, 0.5f);
	const ColorRGBA Accent(0x72ffed);
	const ColorRGBA White(1, 1, 1, 1);
	const ColorRGBA Muted(0xd0dfec);
	const ColorRGBA Gold(0xffe185);
	const char *apIcons[] = {FontIcon::USER, FontIcon::ICON_USERS, "\uF52B", "\uF1B3", FontIcon::FLAG_CHECKERED};
	const ColorRGBA aColors[] = {ColorRGBA(0xa2e3ff), ColorRGBA(0xffb9d7), Accent, ColorRGBA(0xe6cd98), Gold};
	char aText[512];
	auto Text = [&](CUIRect Rect, const char *pText, float Size, ColorRGBA Color, int Align = TEXTALIGN_ML) {
		if(Rect.w <= 1 || Rect.h <= 0)
			return;
		SLabelProperties Props;
		Props.m_MaxWidth = Rect.w;
		Props.m_EllipsisAtEnd = true;
		Props.m_MinimumFontSize = Size * 0.87f;
		Props.SetColor(Color);
		Ui()->DoLabel(&Rect, pText, Size, Align, Props);
	};
	auto Icon = [&](CUIRect Rect, const char *pIcon, float Size, ColorRGBA Color) {
		const auto Previous = TextRender()->GetTextColor();
		TextRender()->TextColor(Color);
		RenderFontIcon(Rect, pIcon, Size, TEXTALIGN_MC);
		TextRender()->TextColor(Previous);
	};
	auto Label = [&](CUIRect Rect, const char *pText) {
		Rect.VMargin(3, &Rect);
		Text(Rect, pText, Font, White);
	};
	auto Button = [&](int Id, CUIRect Rect, const char *pText, bool Checked = false, const char *pIcon = nullptr, ColorRGBA Tint = ColorRGBA(0xffffff), bool Enabled = true) {
		auto *pButton = &Menu.m_aButtons[Id];
		const bool Hot = Enabled && Ui()->MouseHovered(&Rect);
		const bool Primary = Id == 5 || (Id == 6 && Dialog == D::OPEN) || Id == 17 || Id == 38 || Id == 40;
		const bool Reset = Id >= 44 && Id <= 46;
		const bool Tool = Id >= 23 && Id <= 27;
		ColorRGBA Fill = White.WithAlpha(Checked ? 0.31f : Tool ? 0.11f :
									  0.17f);
		if(Primary)
			Fill = ColorRGBA(0x268753).WithAlpha(0.84f);
		else if(Reset)
			Fill = ColorRGBA(0xa72f36).WithAlpha(0.9f);
		else if(Id == 36)
			Fill = ColorRGBA(0xc74349).WithAlpha(0.36f);
		Rect.Draw(Enabled ? Fill : White.WithAlpha(0.08f), IGraphics::CORNER_ALL, 5);
		if(Hot)
			Rect.Draw(White.WithAlpha(Ui()->ActiveItem() == pButton ? 0.23f : 0.13f), IGraphics::CORNER_ALL, 5);
		CUIRect Content = Rect;
		Content.VMargin(2, &Content);
		const float Size = Font + (Primary ? 1 : 0);
		const float IconSize = Primary ? Font + 3 : Size - 1;
		const ColorRGBA Ink = Enabled ? White : White.WithAlpha(0.4f);
		if(pIcon && pText[0])
		{
			const float Width = std::min(Content.w, TextRender()->TextWidth(Size, pText) + IconSize + 5);
			Content.VMargin((Content.w - Width) / 2, &Content);
			Icon(TrainingColumn(Content, IconSize + 4), pIcon, IconSize, Enabled ? Tint : Ink);
		}
		if(pText[0])
			Text(Content, pText, Size, Ink, TEXTALIGN_MC);
		else if(pIcon)
			Icon(Content, pIcon, Size, Enabled ? Tint : Ink);
		return Enabled && Ui()->DoButtonLogic(pButton, Checked, &Rect, BUTTONFLAG_LEFT) != 0;
	};
	auto Dirty = [&]() {
		Menu.m_GhostPoint = {};
		Hub.m_Dirty = !Edit.m_Saved || *Edit.m_Saved != Scene;
		Menu.m_pReason = Map.Validate(Scene);
	};
	auto Commit = [&](STrainingScene Next) {
		if(const char *pError = Map.Validate(Next, nullptr, false))
		{
			Hub.m_Error = pError;
			return false;
		}
		Edit.Commit(Scene, std::move(Next));
		Dirty();
		Hub.m_Error.clear();
		return true;
	};
	auto Browse = [&](std::string Folder, int Type = IStorage::TYPE_ALL) {
		Catalog.Change(std::move(Folder), Type);
		Menu.m_Search.Set("");
		Hub.m_Error.clear();
	};
	auto Install = [&]() {
		Hub.ClearMap();
		Map = std::move(Catalog.m_Map);
		Scene = std::move(Catalog.m_Scene);
		Catalog.m_Map = {};
		Edit = {};
		Menu.m_GhostPoint = {};
		Hub.m_Saved = Map.HasSavePath();
		if(!Hub.m_Saved)
			Scene.m_Area = {};
		Edit.m_Saved = Scene;
		Hub.m_Dirty = false;
		Hub.m_Title = Hub.m_Saved ? Menu.m_OpenName : Map.Name();
		Hub.m_Step = Hub.m_Saved ? 2 : 1;
		Menu.m_pReason = Map.Validate(Scene);
		Menu.m_SliderStart.reset();
		Menu.m_Fit = Catalog.m_Refresh = true;
		Menu.m_Opening = false;
		if(Scene.m_Dummy)
			Edit.Select({TEditor::DUMMY});
		else if(Hub.m_Saved)
			Edit.Select({TEditor::PLAYER});
		Dialog = D::CLOSED;
		Hub.m_Error.clear();
	};
	auto Open = [&](const char *pPath) {
		Menu.m_OpenName = fs_filename(pPath);
		if(str_endswith_nocase(Menu.m_OpenName.c_str(), ".tmap"))
			Menu.m_OpenName.resize(Menu.m_OpenName.size() - 5);
		if(Hub.m_Dirty)
		{
			Dialog = D::DISCARD;
			Menu.m_Opening = true;
		}
		else
			Install();
	};
	auto FinishSave = [&]() {
		Edit.m_Saved = Scene;
		Hub.m_Saved = true;
		Hub.m_Dirty = false;
		Hub.m_Error.clear();
		Dialog = D::CLOSED;
		Catalog.m_Refresh = true;
		if(Menu.m_Opening)
			Install();
	};
	auto Save = [&]() {
		if(!Map.HasSavePath())
		{
			Menu.m_Input.Set(Hub.m_Title.c_str());
			Dialog = D::SAVE;
			Hub.m_Error.clear();
		}
		else if(const char *pError = Map.SaveCurrent(Storage(), Scene))
			Hub.m_Error = pError;
		else
			FinishSave();
	};
	const STrainingRect Bounds{0, 0, Map.Width(), Map.Height()};
	auto HasArea = [&]() { return Bounds.Contains(Scene.m_Area); };
	auto Cancel = [&]() {
		if(Menu.m_Opening)
			Hub.m_Step = HasArea() ? 2 : 1;
		Dialog = D::CLOSED;
		Menu.m_Opening = Menu.m_Panning = false;
		Menu.m_GhostPoint = {};
		Edit.m_Drag = {};
		Edit.m_Pending.reset();
		Hub.m_Error.clear();
		Ui()->SetActiveItem(nullptr);
	};
	if(Hub.m_Step == 2 && !HasArea())
		Hub.m_Step = 1;
	CUIRect Top = TrainingRow(MainView, StepHeight + 4);
	BestClientSettingsSearch::DrawBlockHighlight(&g_Config.m_UiSettingsPage, &Top);
	CUIRect Steps;
	Top.VSplitRight(std::min(320.0f, Top.w * 0.57f), &Top, &Steps);
	Steps.HMargin(2, &Steps);
	const char *pDraftStatus = Hub.m_Dirty || Hub.m_Saved ? (Hub.m_Dirty ? BcLocalize("Unsaved") : BcLocalize("Saved")) : "";
	const ColorRGBA StatusColor = Hub.m_Dirty ? Gold : Muted;
	if(Hub.m_Step == 2)
		Text(Top, Hub.m_Title.c_str(), 17, White);
	else
		Text(Top, BcLocalize("Training"), 21, White);
	const float StepWidth = Steps.w / 3;
	for(int I = 0; I < 3; ++I)
	{
		auto Step = TrainingColumn(Steps, StepWidth);
		const bool Available = !Hub.Waiting() && Dialog == D::CLOSED && !Edit.m_Pending && !Edit.m_Drag.m_Active &&
				       Map.Width() && I != Hub.m_Step && (I != 2 || HasArea());
		Step.Draw(Hub.m_Step == I ? White.WithAlpha(0.20f) : Available && Ui()->MouseHovered(&Step) ? White.WithAlpha(0.1f) :
													      Background,
			IGraphics::CORNER_ALL, 5);
		if(Available && Ui()->DoButtonLogic(&Menu.m_aButtons[41 + I], 0, &Step, BUTTONFLAG_LEFT))
		{
			Menu.m_Fit = true;
			Hub.m_Step = I;
			return;
		}
		Step.VMargin(5, &Step);
		auto Badge = TrainingColumn(Step, 19);
		Badge.HMargin((Badge.h - 17) / 2, &Badge);
		if(I < Hub.m_Step)
			Icon(Badge, "\uF00C", 10, ColorRGBA(0x94efad));
		else
		{
			str_format(aText, sizeof(aText), "%d", I + 1);
			Text(Badge, aText, 10, White, TEXTALIGN_MC);
		}
		Text(Step, apSteps[I], Font, White, TEXTALIGN_MC);
	}
	MainView.HSplitTop(5, nullptr, &MainView);
	if(Hub.Waiting())
	{
		CUIRect Box = MainView;
		Box.VMargin(std::max(0.0f, (Box.w - 330) / 2), &Box);
		Box.HMargin(std::max(0.0f, (Box.h - 110) / 2), &Box);
		Box.Draw(Background, IGraphics::CORNER_ALL, 8);
		Box.Margin(12, &Box);
		Text(TrainingRow(Box, 28), BcLocalize("Training server"), 16, White, TEXTALIGN_MC);
		const char *pStatus = Hub.m_Starting   ? Localize("Waiting for local server to start…") :
				      Hub.m_Connecting ? Localize("Connecting to") :
				      Hub.m_Attempt    ? Hub.m_Title.c_str() :
							 BcLocalize("Waiting for training to start…");
		Text(TrainingRow(Box, 28), pStatus, Font, Muted, TEXTALIGN_MC);
		if(Button(0, TrainingRow(Box, Height), BcLocalize("Cancel")) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
			Hub.Leave();
		return;
	}
	if(Dialog != D::CLOSED)
	{
		MainView.Draw(ColorRGBA(0, 0, 0, 0.56f), IGraphics::CORNER_NONE, 0);
		if(Dialog == D::RESET || Dialog == D::RESET_CONFIRM)
		{
			const bool Final = Dialog == D::RESET_CONFIRM;
			const float Width = std::min(410.0f, MainView.w - 20);
			const float BoxHeight = 72 + StepHeight;
			CUIRect Box{MainView.x + (MainView.w - Width) * 0.5f, MainView.y + (MainView.h - BoxHeight) * 0.5f, Width, BoxHeight};
			Box.Draw(ColorRGBA(0x191b1f), IGraphics::CORNER_ALL, 8);
			Box.Margin(12, &Box);
			Text(TrainingRow(Box, Height), Final ? BcLocalize("Discard the entire training draft?") : BcLocalize("Reset Training Hub?"), Font + 3, White);
			Text(TrainingRow(Box, Height), Final ? BcLocalize("Saved files will not be changed.") : BcLocalize("The map selection and unsaved changes will be cleared."), Font, Muted);
			CUIRect Actions, Left, Right;
			Box.HSplitBottom(StepHeight, nullptr, &Actions);
			Actions.VSplitMid(&Left, &Right, 6);
			if(Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE) || Button(8, Final ? Left : Right, BcLocalize("Cancel")))
				Cancel();
			else if(Button(Final ? 46 : 45, Final ? Right : Left, Final ? BcLocalize("Reset everything") : BcLocalize("Continue")))
			{
				if(!Final)
					Dialog = D::RESET_CONFIRM;
				else
				{
					Menu.m_Search.Deactivate();
					Menu.m_Input.Deactivate();
					Ui()->SetActiveItem(nullptr);
					if(Hub.Busy())
						Hub.Leave();
					Hub.ClearMap();
					Hub.m_Map = {};
					Hub.m_Scene = {};
					Hub.m_Step = 0;
					Hub.m_Dirty = Hub.m_Saved = false;
					Hub.m_Title.clear();
					Hub.m_Error.clear();
					s_Menu.emplace();
				}
			}
			return;
		}
		const bool InputField = Dialog == D::SAVE || Dialog == D::OPEN;
		const bool ThreeChoices = Dialog == D::DISCARD || Dialog == D::REPLACE;
		const bool HasError = !Hub.m_Error.empty();
		const float BoxWidth = std::min(500.0f, MainView.w - 20);
		const float BoxHeight = (Dialog == D::SAVE ? 34 + 3 * Height : 108 + (InputField ? Height + 6 : 0)) + (HasError ? Height : 0);
		CUIRect Box{MainView.x + (MainView.w - BoxWidth) * 0.5f, MainView.y + (MainView.h - BoxHeight) * 0.5f, BoxWidth, BoxHeight};
		Box.Draw(ColorRGBA(0x191b1f), IGraphics::CORNER_ALL, 8);
		Box.Margin(12, &Box);
		const char *apTitles[] = {"", BcLocalize("Full path to a map or folder"), BcLocalize("Training name"), BcLocalize("Replace existing training?"), BcLocalize("Save the current draft?"), BcLocalize("Leave this server and start training?")};
		Text(TrainingRow(Box, Height + 2), apTitles[Dialog], Font + 3, White);
		if(Dialog == D::DISCARD)
			Text(TrainingRow(Box, Height), BcLocalize("You have unsaved changes."), Font, Muted);
		if(InputField)
		{
			auto InputBox = TrainingRow(Box, Height);
			Ui()->DoEditBox(&Menu.m_Input, &InputBox, Font);
		}
		if(HasError)
			Text(TrainingRow(Box, Height), BcLocalize(Hub.m_Error.c_str()), Font, ColorRGBA(0xffb7b7));
		CUIRect Buttons;
		Box.HSplitBottom(StepHeight, nullptr, &Buttons);
		const bool PrimaryDialog = Dialog == D::OPEN || Dialog == D::SWITCH;
		const float ActionWidth = PrimaryDialog ? PrimaryWidth : (Buttons.w - (ThreeChoices ? 12 : 6)) / (ThreeChoices ? 3 : 2);
		if(PrimaryDialog)
			Buttons.VMargin(std::max(0.0f, (Buttons.w - 2 * PrimaryWidth - 6) * 0.5f), &Buttons);
		CUIRect MainAction;
		Buttons.VSplitLeft(ActionWidth, &MainAction, &Buttons);
		Buttons.VSplitLeft(6, nullptr, &Buttons);
		CUIRect OtherAction;
		if(ThreeChoices)
		{
			OtherAction = TrainingColumn(Buttons, ActionWidth);
			Buttons.VSplitLeft(6, nullptr, &Buttons);
		}
		if(Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
		{
			Cancel();
			return;
		}
		if(Dialog == D::DISCARD)
		{
			if(Button(3, MainAction, BcLocalize("Save")))
				Save();
			if(Button(4, OtherAction, BcLocalize("Discard draft")))
				Install();
		}
		else if(Dialog == D::SWITCH)
		{
			if(Button(5, MainAction, BcLocalize("Play"), false, FontIcon::PLAY))
			{
				Dialog = D::CLOSED;
				Hub.Start();
			}
		}
		else
		{
			const char *pName = Menu.m_Input.GetString();
			const char *pAction = Dialog == D::OPEN ? BcLocalize("Open") : Dialog == D::REPLACE ? BcLocalize("Replace") :
													      BcLocalize("Save");
			const char *pIcon = Dialog == D::OPEN ? FontIcon::FOLDER_OPEN : nullptr;
			if(Button(6, MainAction, pAction, false, pIcon) || (InputField && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)))
			{
				if(Dialog == D::OPEN)
				{
					if(fs_is_dir(pName))
					{
						Browse(pName, IStorage::TYPE_ABSOLUTE);
						Dialog = D::CLOSED;
					}
					else if(const char *pError = Catalog.m_Map.Open(Storage(), pName, IStorage::TYPE_ABSOLUTE, Catalog.m_Scene))
						Hub.m_Error = pError;
					else
					{
						Catalog.m_Refresh = true;
						Open(pName);
					}
				}
				else if(const char *pError = Map.Save(Storage(), pName, Scene, Dialog == D::REPLACE))
				{
					if(str_comp(pError, "Training already exists") == 0)
						Dialog = D::REPLACE;
					else
					{
						Dialog = D::SAVE;
						Hub.m_Error = pError;
					}
				}
				else
				{
					Hub.m_Title = pName;
					if(str_endswith_nocase(Hub.m_Title.c_str(), ".tmap"))
						Hub.m_Title.resize(Hub.m_Title.size() - 5);
					FinishSave();
				}
			}
			if(ThreeChoices && Button(7, OtherAction, BcLocalize("Rename")))
				Dialog = D::SAVE;
		}
		if(Button(8, Buttons, BcLocalize("Cancel")))
			Cancel();
		return;
	}
	auto Markers = [&](const STrainingScene &Show, vec2 Origin, float Scale, bool Captions, float Alpha = 1.0f) {
		auto Marker = [&](STrainingPoint P, bool Dummy) {
			const vec2 Pos = Origin + TEditor::Center(P) * Scale;
			CTeeRenderInfo Skin;
			Skin.Apply(GameClient()->m_Skins.Find(Dummy ? g_Config.m_ClDummySkin : g_Config.m_ClPlayerSkin));
			if(Dummy)
				Skin.ApplyColors(g_Config.m_ClDummyUseCustomColor, g_Config.m_ClDummyColorBody, g_Config.m_ClDummyColorFeet);
			else
				Skin.ApplyColors(g_Config.m_ClPlayerUseCustomColor, g_Config.m_ClPlayerColorBody, g_Config.m_ClPlayerColorFeet);
			GameClient()->m_BestClient.ApplyClientSideSkinForSlot(Skin, Dummy);
			Skin.m_Size = std::max(12.0f, Scale * 1.9f);
			if(Dummy && Show.m_Dummy->m_Hold)
				CUIRect{Pos.x - Scale * 0.7f, Pos.y - Scale, Scale * 1.4f, Scale * 1.5f}.Draw(ColorRGBA(0xb9eaff).WithAlpha(0.4f), IGraphics::CORNER_ALL, 4);
			RenderTools()->RenderTee(CAnimState::GetIdle(), &Skin, Dummy ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes, vec2(Dummy ? -1 : 1, 0), Pos, Alpha);
			if(!Captions)
				return;
			const bool Close = Show.m_Dummy && Show.m_Player.m_X >= 0 && distance(TEditor::Center(Show.m_Player), TEditor::Center(Show.m_Dummy->m_Position)) * Scale < 52;
			CUIRect Caption{Pos.x - 54, Dummy && Close ? Pos.y + Skin.m_Size * 0.55f : Pos.y - Skin.m_Size * 0.6f - Font, 108, Font};
			if(Dummy && Show.m_Dummy->m_Timed)
				str_format(aText, sizeof(aText), BcLocalize("Dummy · %d s"), Show.m_Dummy->m_Seconds);
			else
				str_copy(aText, apTools[Dummy ? TEditor::DUMMY : TEditor::PLAYER]);
			Text(Caption, aText, Font, White, TEXTALIGN_MC);
		};
		if(Show.m_Player.m_X >= 0)
			Marker(Show.m_Player, false);
		if(Show.m_Dummy)
			Marker(Show.m_Dummy->m_Position, true);
	};
	CUIRect Footer, FooterStatus;
	MainView.HSplitBottom(StepHeight + 15, &MainView, &Footer);
	Footer.HSplitTop(StepHeight, &Footer, &FooterStatus);
	const float FooterCenter = Footer.x + Footer.w * 0.5f;
	auto Hint = [&](CUIRect Rect, const char *pLabel, ColorRGBA Color) {
		if(Rect.w <= 1)
			return;
		const float Size = Font + 3;
		const float Padding = std::min(7.0f, Rect.w * 0.08f);
		const float Width = std::min(Rect.w, TextRender()->TextWidth(Size, pLabel) + 2 * Padding);
		Rect.x = std::clamp(FooterCenter - Width * 0.5f, Rect.x, Rect.x + (Rect.w - Width));
		Rect.w = Width;
		Rect.Draw(PreviewSurface, IGraphics::CORNER_ALL, 5);
		Rect.VMargin(Padding, &Rect);
		Text(Rect, pLabel, Size, Color, TEXTALIGN_MC);
	};
	MainView.HSplitBottom(8, &MainView, nullptr);
	if(Hub.m_Step == 0)
	{
		CUIRect Detail;
		auto PathBar = TrainingRow(MainView, Height + 2);
		CUIRect OpenFile;
		PathBar.VSplitRight(PrimaryWidth, &PathBar, &OpenFile);
		OpenFile.HMargin((OpenFile.h - StepHeight) * 0.5f, &OpenFile);
		MainView.HSplitTop(5, nullptr, &MainView);
		MainView.VSplitLeft(std::max(202.0f, MainView.w * 0.35f), &MainView, &Detail);
		Detail.VSplitLeft(8, nullptr, &Detail);
		Detail.Draw(PreviewSurface, IGraphics::CORNER_ALL, 6);
		if(Button(9, TrainingColumn(PathBar, 28), "", false, Catalog.m_Folder == "maps" ? FontIcon::FOLDER_OPEN : FontIcon::CHEVRON_LEFT))
		{
			const auto Pos = Catalog.m_Folder.find_last_of("/\\");
			if(Pos == std::string::npos || !Pos)
				Browse("maps");
			else
			{
				const auto Parent = Catalog.m_Folder.substr(0, Pos);
				Browse(Parent, Parent == "maps" ? IStorage::TYPE_ALL : Catalog.m_Source);
			}
		}
		CUIRect Total;
		PathBar.VSplitRight(100, &PathBar, &Total);
		Total.VSplitRight(8, &Total, nullptr);
		Label(PathBar, Catalog.m_Folder.c_str());
		auto Search = TrainingColumn(Footer, std::min(156.0f, Footer.w * 0.29f));
		bool Filter = Ui()->DoEditBox_Search(&Menu.m_Search, &Search, Font, true);
		if(Input()->KeyPress(KEY_F5))
			Catalog.m_Refresh = true;
		if(Button(12, OpenFile, BcLocalize("Open file…"), false, FontIcon::ARROW_UP_RIGHT_FROM_SQUARE))
		{
			Hub.m_Error.clear();
#if defined(CONF_FAMILY_WINDOWS)
			if(const auto Path = CTrainingCatalog::ChooseFile())
			{
				if(const char *pError = Catalog.m_Map.Open(Storage(), Path->c_str(), IStorage::TYPE_ABSOLUTE, Catalog.m_Scene))
				{
					Menu.m_Input.Set(Path->c_str());
					Dialog = D::OPEN;
					Hub.m_Error = pError;
				}
				else
				{
					Catalog.m_Refresh = true;
					Open(Path->c_str());
				}
			}
			return;
#else
			Menu.m_Input.Set("");
			Dialog = D::OPEN;
#endif
		}
		auto Header = TrainingRow(MainView, Height);
		Header.Draw(White.WithAlpha(0.18f), IGraphics::CORNER_T, 5);
		if(Ui()->DoButtonLogic(&Menu.m_aButtons[13], 0, &Header, BUTTONFLAG_LEFT))
		{
			Catalog.m_Descending = !Catalog.m_Descending;
			Filter = true;
		}
		CUIRect Arrow;
		Header.VSplitRight(24, &Header, &Arrow);
		Icon(Arrow, Catalog.m_Descending ? FontIcon::SORT_DOWN : FontIcon::SORT_UP, 11, White);
		Label(Header, BcLocalize("Name"));
		if(Catalog.m_Refresh || Filter)
		{
			if(Catalog.m_Refresh)
				Catalog.Read(Storage());
			Catalog.Filter(Menu.m_Search.GetString());
			Menu.m_List.Reset();
		}
		const int NumFiles = std::count_if(Catalog.m_vRows.begin(), Catalog.m_vRows.end(), [&](size_t Index) {
			return !Catalog.m_vEntries[Index].m_Dir;
		});
		str_format(aText, sizeof(aText), "%s · %d", BcLocalize("Files"), NumFiles);
		Text(Total, aText, Font - 1, Muted, TEXTALIGN_MR);
		auto &List = Menu.m_List;
		List.DoStart(Height - 3, Catalog.m_vRows.size(), 1, 3, Catalog.m_Index, &MainView, true, IGraphics::CORNER_ALL, true);
		for(size_t Index : Catalog.m_vRows)
		{
			const auto &Entry = Catalog.m_vEntries[Index];
			const auto Item = List.DoNextItem(&Entry);
			if(!Item.m_Visible)
				continue;
			CUIRect Row = Item.m_Rect;
			if(Entry.m_Training)
				Row.Draw(ColorRGBA(0.05f, 0.78f, 0.68f, 0.26f), IGraphics::CORNER_ALL, 3);
			auto Name = Row;
			const ColorRGBA EntryColor = Entry.m_Training ? ColorRGBA(0x99ffe1) : Entry.m_Dir ? White :
													    Muted;
			Icon(TrainingColumn(Name, 18), Entry.m_Dir ? FontIcon::FOLDER : Entry.m_Training ? "\uF5A0" :
													   FontIcon::MAP,
				Font, EntryColor);
			Text(Name, Entry.m_Name.c_str(), Font, EntryColor);
		}
		const int Selected = List.DoEnd();
		if(Selected != Catalog.m_Index)
			Catalog.Select(Selected);
		const auto *pEntry = Catalog.Selected();
		CUIRect Action, Draft;
		Footer.VSplitRight(PrimaryWidth, &Footer, &Action);
		Footer.VSplitRight(5, &Footer, nullptr);
		if(Map.Width())
			Footer.VSplitRight(92, &Footer, &Draft);
		Hint(Footer, BcLocalize("Select a map"), Gold);
		if(Map.Width() && Button(16, Draft, BcLocalize("Draft"), false, FontIcon::CHEVRON_LEFT))
		{
			Hub.m_Step = HasArea() ? 2 : 1;
			Menu.m_Fit = true;
			return;
		}
		auto Title = TrainingRow(Detail, Height);
		Title.Draw(White.WithAlpha(0.19f), IGraphics::CORNER_T, 5);
		Text(Title, !pEntry ? BcLocalize("Select a map") : pEntry->m_Dir ? BcLocalize("Folder") :
							   pEntry->m_Training    ? BcLocalize("Training") :
										   BcLocalize("Map"),
			Font + 1, White, TEXTALIGN_MC);
		Detail.Margin(8, &Detail);
		const bool Activate = Button(17, Action, BcLocalize("Open"), false, pEntry && pEntry->m_Dir ? FontIcon::FOLDER_OPEN : FontIcon::CHEVRON_RIGHT, White, pEntry) || List.WasItemActivated();
		if(!pEntry)
		{
			Text(Detail, BcLocalize("No maps found"), Font, Muted, TEXTALIGN_MC);
			return;
		}
		if(pEntry->m_Dir)
		{
			const float IconHeight = 55;
			Detail.HMargin(std::max(0.0f, (Detail.h - IconHeight - Height) * 0.5f), &Detail);
			Icon(TrainingRow(Detail, IconHeight), FontIcon::FOLDER_OPEN, 40, Muted.WithAlpha(0.55f));
			Text(TrainingRow(Detail, Height), pEntry->m_Name.c_str(), Font + 2, White, TEXTALIGN_MC);
			if(Activate)
				Browse(pEntry->m_Path, pEntry->m_Type);
			return;
		}
		if(Catalog.m_PreviewAt && (Activate || time_get() >= Catalog.m_PreviewAt))
		{
			Catalog.m_PreviewAt = 0;
			if(const char *pReason = Catalog.m_Map.Open(Storage(), pEntry->m_Path.c_str(), pEntry->m_Type, Catalog.m_Scene))
				Catalog.m_Error = pReason;
		}
		if(!Catalog.m_Error.empty())
			Label(Detail, BcLocalize(Catalog.m_Error.c_str()));
		else if(Catalog.m_Map.Width())
		{
			const auto &Preview = Catalog.m_Scene;
			const auto &Area = Preview.m_Area;
			CUIRect Picture;
			const int InfoRows = pEntry->m_Training ? (Preview.m_Dummy ? 6 : 5) : 2;
			const float InfoHeight = Height + 10 + InfoRows * (Height - 3);
			Detail.HSplitTop(std::max(1.0f, Detail.h - InfoHeight), &Picture, &Detail);
			const float Scale = std::min(Picture.w / Area.m_Width, Picture.h / Area.m_Height);
			if(Scale > 0)
			{
				const vec2 Origin(Picture.x + (Picture.w - Area.m_Width * Scale) / 2 - Area.m_X * Scale, Picture.y + (Picture.h - Area.m_Height * Scale) / 2 - Area.m_Y * Scale);
				Ui()->ClipEnable(&Picture);
				Hub.RenderPreview(Catalog.m_Map, Preview, Picture, Origin, Scale);
				if(pEntry->m_Training)
				{
					Graphics()->TextureClear();
					Graphics()->LinesBegin();
					for(const auto &Door : Preview.m_vDoors)
					{
						const vec2 A = Origin + TEditor::Center(Door.m_Start) * Scale;
						const vec2 B = Origin + TEditor::End(Door) * Scale;
						Graphics()->SetColor(ColorRGBA(Door.m_Color));
						IGraphics::CLineItem Line(A.x, A.y, B.x, B.y);
						Graphics()->LinesDraw(&Line, 1);
					}
					Graphics()->LinesEnd();
					Markers(Preview, Origin, Scale, false);
				}
				Ui()->ClipDisable();
				Hub.m_Preview.RoundCorners(Picture, PreviewSurface, 6);
			}
			Detail.HSplitTop(7, nullptr, &Detail);
			Text(TrainingRow(Detail, Height), pEntry->m_Name.c_str(), Font + 2, pEntry->m_Training ? Accent : White);
			auto Info = [&](const char *pLeft, const char *pValue, const char *pRight, const char *pOther) {
				auto Row = TrainingRow(Detail, Height - 3);
				auto Field = [&](CUIRect Cell, const char *pLabel, const char *pText) {
					const float Width = std::min(Cell.w * 0.57f, TextRender()->TextWidth(Font - 1, pLabel) + 7);
					Text(TrainingColumn(Cell, Width), pLabel, Font - 1, Muted);
					Text(Cell, pText[0] ? pText : "—", Font - 1, White, TEXTALIGN_MR);
				};
				Field(TrainingColumn(Row, Row.w * 0.50f - 9), pLeft, pValue);
				Row.VSplitLeft(18, nullptr, &Row);
				Field(Row, pRight, pOther);
			};
			const auto &Source = Catalog.m_Map;
			str_format(aText, sizeof(aText), "%d × %d", Source.Width(), Source.Height());
			Info(BcLocalize("Map dimensions"), aText, BcLocalize("File type"), pEntry->m_Training ? ".tmap" : ".map");
			Info(BcLocalize("Author"), Source.Author(), BcLocalize("Map version"), Source.Version());
			if(pEntry->m_Training)
			{
				str_format(aText, sizeof(aText), "%d × %d", Area.m_Width, Area.m_Height);
				Info(BcLocalize("Map"), Source.Name(), BcLocalize("Area"), aText);
				Info(BcLocalize("Doors"), std::to_string(Preview.m_vDoors.size()).c_str(), BcLocalize("Platforms"), std::to_string(Preview.m_vPlatforms.size()).c_str());
				str_format(aText, sizeof(aText), BcLocalize("%d s"), Preview.m_RetrySeconds);
				Info(BcLocalize("Finish"), Preview.m_FinishBoth ? BcLocalize("Player + dummy") : BcLocalize("Player"), BcLocalize("Retry after freeze"), Preview.m_RetryOnFreeze ? aText : BcLocalize("Off"));
				if(Preview.m_Dummy)
				{
					str_format(aText, sizeof(aText), BcLocalize("%d s"), Preview.m_Dummy->m_Seconds);
					Info(BcLocalize("Dummy timer"), Preview.m_Dummy->m_Timed ? aText : BcLocalize("Off"), BcLocalize("Hold"), Preview.m_Dummy->m_Hold ? BcLocalize("Until contact") : BcLocalize("Off"));
				}
			}
			if(Activate)
				Open(pEntry->m_Path.c_str());
		}
		return;
	}
	const bool Area = Hub.m_Step == 1;
	const auto &Frame = Scene.m_Area;
	CUIRect Panel;
	const float PanelWidth = std::clamp(MainView.w * 0.29f, 166.0f, 224.0f);
	if(!Area)
	{
		MainView.VSplitRight(PanelWidth, &MainView, &Panel);
		MainView.VSplitRight(8, &MainView, nullptr);
	}
	MainView.Draw(PreviewSurface, IGraphics::CORNER_ALL, 7);
	MainView.Margin(Compact ? 6 : 9, &MainView);
	auto Toolbar = TrainingRow(MainView, 28);
	MainView.HSplitTop(5, nullptr, &MainView);
	CUIRect History;
	const float HistorySize = Compact ? 24 : 27;
	Toolbar.VSplitRight(HistorySize * 2 + 4, &Toolbar, &History);
	Toolbar.VSplitRight(Area ? 4 : 9, &Toolbar, nullptr);
	History.HMargin((History.h - HistorySize) * 0.5f, &History);
	CUIRect Undo;
	History.VSplitLeft(HistorySize, &Undo, &History);
	History.VSplitLeft(4, nullptr, &History);
	if(Button(20, Undo, "", false, FontIcon::ARROW_ROTATE_LEFT, White, !Edit.m_vUndo.empty() || Edit.m_Pending.has_value()) || (Input()->ModifierIsPressed() && Input()->KeyPress(KEY_Z)))
	{
		if(Edit.m_Pending || Edit.m_Drag.m_Active)
			Cancel();
		else
			Edit.History(Scene, false);
		Dirty();
	}
	if(Button(21, History, "", false, FontIcon::ARROW_ROTATE_RIGHT, White, !Edit.m_vRedo.empty()) || (Input()->ModifierIsPressed() && Input()->KeyPress(KEY_Y)))
	{
		Cancel();
		Edit.History(Scene, true);
		Dirty();
	}
	if(!Area && !HasArea())
	{
		Hub.m_Step = 1;
		Menu.m_Fit = true;
		return;
	}
	if(Area)
	{
		const float TitleWidth = std::min(TextRender()->TextWidth(Font + 2, Hub.m_Title.c_str()) + 10, Toolbar.w - (pDraftStatus[0] ? 72 : 0));
		Text(TrainingColumn(Toolbar, TitleWidth), Hub.m_Title.c_str(), Font + 2, White);
		Text(Toolbar, pDraftStatus, Font - 1, StatusColor);
	}
	else
	{
		auto Tools = Toolbar;
		if(Edit.m_Pending)
		{
			if(Button(22, TrainingColumn(Tools, 85), BcLocalize("Cancel")))
				Cancel();
			Label(Tools, BcLocalize("Select the door zone"));
		}
		else
		{
			const float Width = Tools.w / (static_cast<float>(TEditor::NONE) + 0.35f);
			for(int I = 0; I < TEditor::NONE; ++I)
			{
				const CUIRect Tool = TrainingColumn(Tools, I == TEditor::PLATFORM ? Width * 1.35f : Width);
				if(Button(23 + I, Tool, apTools[I], Edit.m_Tool == I, apIcons[I], aColors[I]))
					Edit.m_Tool = (TEditor::ETool)I;
			}
		}
		auto ToolColor = [&](TEditor::SObject Obj) {
			if(Obj.m_Type == TEditor::DOOR)
				for(const auto &Door : Scene.m_vDoors)
					if(Door.m_Id == Obj.m_Id)
						return ColorRGBA(Door.m_Color);
			return aColors[Obj.m_Type];
		};
		const auto Sel = Edit.SingleSelection();
		const bool HasSelection = Edit.SelectionCount() != 0;
		const bool Multiple = Edit.SelectionCount() > 1;
		const float RowH = Compact ? 21 : 23;
		int Rows = 3;
		if(Edit.m_Pending || !HasSelection)
			Rows = 2;
		else if(Sel.m_Type == TEditor::DUMMY && Scene.m_Dummy)
			Rows = Scene.m_Dummy->m_Timed ? 5 : 3;
		else if(Sel.m_Type == TEditor::PLAYER)
			Rows = Scene.m_RetryOnFreeze ? 3 : 1;
		else if(Sel.m_Type == TEditor::FINISH)
			Rows = 2;
		else if(Sel.m_Type == TEditor::PLATFORM)
			Rows = 1;
		CUIRect Objects;
		const float PropertyHeight = Edit.m_Pending || !HasSelection ? Height * Rows + 16 :
									       (Multiple ? 2 : Rows + 2) * RowH + 29;
		Panel.HSplitTop(std::min(std::max(0.0f, Panel.h - 64), PropertyHeight), &Panel, &Objects);
		Objects.HSplitTop(8, nullptr, &Objects);
		Panel.Draw(PreviewSurface, IGraphics::CORNER_ALL, 7);
		Objects.Draw(PreviewSurface, IGraphics::CORNER_ALL, 7);
		Panel.Margin(8, &Panel);
		Objects.Margin(8, &Objects);
		if(Edit.m_Pending)
		{
			Label(TrainingRow(Panel, Height), BcLocalize("Select the door zone"));
			Label(TrainingRow(Panel, Height), "Esc");
		}
		else
		{
			STrainingScene Next = Scene;
			auto Choice = [&](int Id, const char *pLabel, bool Selected) {
				auto Row = TrainingRow(Panel, RowH);
				auto Box = TrainingColumn(Row, 19);
				Box.HMargin((Box.h - 16) * 0.5f, &Box);
				const float ColorMul = Ui()->ButtonColorMul(&Menu.m_aButtons[Id]);
				BestClientUiTheme::DrawUiCheckbox(&Box, White.WithAlpha(0.25f * ColorMul), false, IGraphics::CORNER_ALL, 3.0f);
				if(Selected)
					BestClientUiTheme::DrawCheckBoxChecked(&Box, ColorMul);
				Row.VSplitLeft(3, nullptr, &Row);
				Text(Row, pLabel, Font, White);
				const CUIRect Hit{Panel.x, Row.y, Panel.w, Row.h};
				return Ui()->DoButtonLogic(&Menu.m_aButtons[Id], Selected, &Hit, BUTTONFLAG_LEFT) != 0;
			};
			auto Checked = [&](int Id, const char *pLabel, bool &Value) {
				if(Choice(Id, pLabel, Value))
					Value = !Value;
			};
			auto Seconds = [&](int Id, int &Value, int Minimum, int Limit) {
				auto Caption = TrainingRow(Panel, RowH);
				str_format(aText, sizeof(aText), BcLocalize("%d s"), Value);
				Text(TrainingColumn(Caption, Caption.w - 34), Limit == 30 ? BcLocalize("Contact time") : BcLocalize("Delay"), Font - 1, Muted);
				Text(Caption, aText, Font, White, TEXTALIGN_MR);
				auto Row = TrainingRow(Panel, RowH);
				Value = Minimum + round_to_int((Limit - Minimum) * Ui()->DoScrollbarH(&Menu.m_aButtons[Id], &Row, float(Value - Minimum) / (Limit - Minimum)));
			};
			auto Dimensions = [&](STrainingRect R) {
				str_format(aText, sizeof(aText), "%d × %d", R.m_Width, R.m_Height);
				Text(TrainingRow(Panel, RowH), aText, Font, Muted);
			};
			if(!HasSelection)
				Text(Panel, BcLocalize("Select an object"), Font, Muted, TEXTALIGN_MC);
			else if(Multiple)
			{
				auto Title = TrainingRow(Panel, RowH + 2);
				Text(TrainingColumn(Title, Title.w - 30), BcLocalize("Selected objects"), Font + 3, White);
				Text(Title, std::to_string(Edit.SelectionCount()).c_str(), Font, Muted, TEXTALIGN_MR);
			}
			else
			{
				const auto Color = ToolColor(Sel);
				auto Title = TrainingRow(Panel, RowH + 2);
				Icon(TrainingColumn(Title, 21), apIcons[Sel.m_Type], 14, Color);
				str_format(aText, sizeof(aText), "%s%s", apTools[Sel.m_Type], Sel.m_Type == TEditor::PLATFORM ? (" " + std::to_string(Sel.m_Id)).c_str() : "");
				if(Sel.m_Type == TEditor::PLAYER || (Sel.m_Type == TEditor::DUMMY && Next.m_Dummy))
				{
					const auto &Point = Sel.m_Type == TEditor::PLAYER ? Next.m_Player : Next.m_Dummy->m_Position;
					CUIRect Coords;
					Title.VSplitRight(Title.w * 0.49f, &Title, &Coords);
					char aCoords[48];
					str_format(aCoords, sizeof(aCoords), "X %d · Y %d", Point.m_X, Point.m_Y);
					Text(Coords, aCoords, Font - 2, Muted, TEXTALIGN_MR);
				}
				Text(Title, aText, Font + 3, White);
				CUIRect Divider;
				Panel.HSplitTop(1, &Divider, &Panel);
				Divider.Draw(White.WithAlpha(0.14f), 0, 0);
				Panel.HSplitTop(3, nullptr, &Panel);
				if(Sel.m_Type == TEditor::PLAYER)
				{
					Checked(29, BcLocalize("Retry after freeze"), Next.m_RetryOnFreeze);
					if(Scene.m_RetryOnFreeze)
						Seconds(30, Next.m_RetrySeconds, 0, 5);
				}
				if(Sel.m_Type == TEditor::DUMMY && Next.m_Dummy)
				{
					Checked(31, BcLocalize("Reach dummy in time"), Next.m_Dummy->m_Timed);
					if(Scene.m_Dummy->m_Timed)
						Seconds(32, Next.m_Dummy->m_Seconds, 1, 30);
					Checked(33, BcLocalize("Hold until contact"), Next.m_Dummy->m_Hold);
					Text(TrainingRow(Panel, RowH), Next.m_Dummy->m_Hold ? BcLocalize("No gravity until contact") : BcLocalize("Passive dummy"), Font - 1, Muted);
				}
				if(Sel.m_Type == TEditor::FINISH)
				{
					Dimensions(Next.m_Finish);
					Checked(34, BcLocalize("+dummy"), Next.m_FinishBoth);
				}
				if(Sel.m_Type == TEditor::DOOR)
				{
					for(auto &Door : Next.m_vDoors)
					{
						if(Door.m_Id != Sel.m_Id)
							continue;
						Text(TrainingRow(Panel, RowH), BcLocalize("When the zone is empty"), Font - 1, Muted);
						if(Choice(35, BcLocalize("Close the door"), Door.m_Close))
							Door.m_Close = true;
						if(Choice(51, BcLocalize("Keep open"), !Door.m_Close))
							Door.m_Close = false;
					}
				}
				if(Sel.m_Type == TEditor::PLATFORM)
					for(auto &Platform : Next.m_vPlatforms)
						if(Platform.m_Id == Sel.m_Id)
							Dimensions(Platform.m_Rect);
			}
			if(HasSelection)
			{
				Panel.HSplitTop(5, nullptr, &Panel);
				auto Delete = TrainingRow(Panel, RowH + 2);
				if(Button(36, Delete, BcLocalize("Delete"), false, FontIcon::TRASH) || Input()->KeyPress(KEY_DELETE))
					Edit.Remove(Next);
			}
			if(Ui()->ActiveItem() == &Menu.m_aButtons[30] || Ui()->ActiveItem() == &Menu.m_aButtons[32])
			{
				if(!Menu.m_SliderStart)
					Menu.m_SliderStart = Scene;
				Scene = std::move(Next);
				Hub.m_Dirty = !Edit.m_Saved || Scene != *Edit.m_Saved;
			}
			else
			{
				if(Menu.m_SliderStart)
				{
					Scene = std::move(*Menu.m_SliderStart);
					Menu.m_SliderStart.reset();
				}
				if(Next != Scene)
					Commit(std::move(Next));
			}
		}
		const int Count = (Scene.m_Player.m_X >= 0) + (int)Scene.m_Dummy.has_value() + (Scene.m_Finish.m_Width > 0) + (int)Scene.m_vDoors.size() + (int)Scene.m_vPlatforms.size();
		auto Heading = TrainingRow(Objects, Height + 1);
		Text(TrainingColumn(Heading, Heading.w - 30), BcLocalize("Objects"), Font + 3, White);
		Text(Heading, std::to_string(Count).c_str(), Font, Muted, TEXTALIGN_MR);
		Objects.HSplitTop(4, nullptr, &Objects);
		Menu.m_Objects.Begin(&Objects);
		Menu.m_vObjectOrder.clear();
		TEditor::SObject Clicked;
		auto Object = [&](TEditor::SObject Obj, const void *pId, const char *pDetail = "") {
			Menu.m_vObjectOrder.push_back(Obj);
			CUIRect Row = TrainingRow(Objects, RowH + 2);
			if(!Menu.m_Objects.AddRect(Row))
				return;
			const bool Selected = Edit.IsSelected(Obj);
			Row.Draw(White.WithAlpha(Selected ? 0.22f : Ui()->MouseHovered(&Row) ? 0.14f :
											       0.05f),
				IGraphics::CORNER_ALL, 4);
			if(!Edit.m_Pending && Ui()->DoButtonLogic(pId, Selected, &Row, BUTTONFLAG_LEFT))
				Clicked = Obj;
			Row.VMargin(4, &Row);
			Icon(TrainingColumn(Row, 18), apIcons[Obj.m_Type], Font, ToolColor(Obj));
			CUIRect Arrow;
			Row.VSplitRight(13, &Row, &Arrow);
			Icon(Arrow, FontIcon::CHEVRON_RIGHT, 9, Muted);
			if(pDetail[0])
			{
				CUIRect Detail;
				Row.VSplitRight(std::min(Row.w * 0.43f, TextRender()->TextWidth(Font - 1, pDetail) + 3), &Row, &Detail);
				Text(Detail, pDetail, Font - 1, Muted, TEXTALIGN_MR);
			}
			char aTitle[128];
			str_format(aTitle, sizeof(aTitle), "%s%s", apTools[Obj.m_Type], Obj.m_Type == TEditor::PLATFORM ? (" " + std::to_string(Obj.m_Id)).c_str() : "");
			Text(Row, aTitle, Font, White);
		};
		if(Scene.m_Player.m_X >= 0)
			Object({TEditor::PLAYER}, &Scene.m_Player);
		if(Scene.m_Dummy)
		{
			str_format(aText, sizeof(aText), BcLocalize("%d s"), Scene.m_Dummy->m_Seconds);
			Object({TEditor::DUMMY}, &Scene.m_Dummy, Scene.m_Dummy->m_Timed ? aText : "");
		}
		for(const auto &Door : Scene.m_vDoors)
			Object({TEditor::DOOR, Door.m_Id}, &Door, BcLocalize("Zone"));
		for(const auto &Platform : Scene.m_vPlatforms)
		{
			str_format(aText, sizeof(aText), "%d × %d", Platform.m_Rect.m_Width, Platform.m_Rect.m_Height);
			Object({TEditor::PLATFORM, Platform.m_Id}, &Platform, aText);
		}
		if(Scene.m_Finish.m_Width)
		{
			str_format(aText, sizeof(aText), "%d × %d", Scene.m_Finish.m_Width, Scene.m_Finish.m_Height);
			Object({TEditor::FINISH}, &Scene.m_Finish, aText);
		}
		Menu.m_Objects.End();
		if(Clicked.m_Type != TEditor::NONE)
			Edit.SelectFromList(Clicked, Menu.m_vObjectOrder, Input()->ShiftIsPressed(), Input()->ModifierIsPressed());
	}
	CUIRect View, Zoom;
	MainView.VSplitRight(15, &View, &Zoom);
	View.Draw(Background, IGraphics::CORNER_ALL, 5);
	const vec2 Middle(View.x + View.w * 0.5f, View.y + View.h * 0.5f);
	const float Min = std::min(View.w / Map.Width(), View.h / Map.Height()) * 0.85f;
	const float Max = std::max(80.0f, Min * 2);
	if(Menu.m_Fit)
	{
		const auto Focus = Area ? STrainingRect{0, 0, Map.Width(), Map.Height()} : Frame;
		Menu.m_Scale = std::min(View.w / Focus.m_Width, View.h / Focus.m_Height) * 0.94f;
		Menu.m_Center = vec2(Focus.m_X + Focus.m_Width * 0.5f, Focus.m_Y + Focus.m_Height * 0.5f);
		Menu.m_Fit = false;
	}
	auto &Scale = Menu.m_Scale;
	Scale = std::clamp(Scale, Min, Max);
	const vec2 Mouse = Ui()->MousePos();
	const bool Hover = Ui()->MouseHovered(&View) && !Ui()->CheckActiveItem(&Menu.m_Scale);
	const bool Captured = Edit.m_Drag.m_Active || Menu.m_Panning || Edit.m_Pending;
	if((Captured && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE)) || !static_cast<IEngineGraphics *>(Graphics())->WindowActive())
		Cancel();
	if(Ui()->MouseHovered(&Zoom))
	{
		Ui()->SetHotItem(&Menu.m_Scale);
		if(Ui()->MouseButtonClicked(0))
			Ui()->SetActiveItem(&Menu.m_Scale);
	}
	const float Span = std::log(Max / Min);
	const float Track = std::max(1.0f, Zoom.h - 26);
	if(Ui()->CheckActiveItem(&Menu.m_Scale))
	{
		if(!Ui()->MouseButton(0))
			Ui()->SetActiveItem(nullptr);
		else
			Scale = Max * std::exp(-Span * std::clamp((Mouse.y - Zoom.y - 13) / Track, 0.0f, 1.0f));
	}
	if(Hover && !Edit.m_Drag.m_Active)
	{
		const float Previous = Scale;
		if(Ui()->ConsumeHotkey(CUi::HOTKEY_SCROLL_UP))
			Scale = std::min(Max, Scale * 1.22f);
		if(Ui()->ConsumeHotkey(CUi::HOTKEY_SCROLL_DOWN))
			Scale = std::max(Min, Scale / 1.22f);
		Menu.m_Center += (Mouse - Middle) * (1 / Previous - 1 / Scale);
		if(Ui()->MouseButtonClicked(1))
		{
			Menu.m_Panning = true;
			Menu.m_PanAnchor = Menu.m_Center + (Mouse - Middle) / Scale;
		}
	}
	Menu.m_Panning = Menu.m_Panning && Ui()->MouseButton(1);
	if(Menu.m_Panning)
		Menu.m_Center = Menu.m_PanAnchor - (Mouse - Middle) / Scale;
	Menu.m_Center.x = std::clamp(Menu.m_Center.x, 0.0f, (float)Map.Width());
	Menu.m_Center.y = std::clamp(Menu.m_Center.y, 0.0f, (float)Map.Height());
	CUIRect Rail{Zoom.x + 5, Zoom.y, 6, Zoom.h};
	Rail.Draw(White.WithAlpha(0.25f), IGraphics::CORNER_ALL, 3);
	CUIRect Handle{Rail.x, Rail.y + Track * std::log(Max / Scale) / Span, 6, 26};
	Handle.Draw(CUi::ms_ScrollBarColorFunction.GetColor(Ui()->ActiveItem() == &Scale, Ui()->HotItem() == &Scale), IGraphics::CORNER_ALL, 3);
	const vec2 Origin = Middle - Menu.m_Center * Scale;
	const vec2 Tile = (Mouse - Origin) / Scale;
	const STrainingPoint Point{(int)std::floor(Tile.x), (int)std::floor(Tile.y)};
	const float Radius = std::clamp(7.0f / Scale, 0.18f, 1.0f);
	if(Hover && !Menu.m_Panning && Ui()->MouseButtonClicked(0))
	{
		Menu.m_GhostPoint = {};
		Edit.Begin(Scene, Tile, Area, Radius, HasArea());
		if(Bounds.Contains(Point) || Edit.m_Drag.m_Edges)
			Ui()->SetActiveItem(&Edit.m_Drag);
		else
			Edit.m_Drag = {};
	}
	STrainingScene Preview;
	const STrainingScene *pShow = &Scene;
	if(Edit.m_Drag.m_Active && !Ui()->CheckActiveItem(&Edit.m_Drag))
		Cancel();
	const char *pInvalid = nullptr;
	if(Edit.m_Drag.m_Active)
	{
		Preview = Scene;
		const auto Obj = Edit.Preview(Preview, Point, Area);
		if(Ui()->MouseButton(0))
		{
			pShow = &Preview;
			const bool Line = Obj.m_Type == TEditor::DOOR && Edit.m_Drag.m_Hit.m_Type == TEditor::NONE && !Edit.m_Pending;
			if(Line)
			{
				auto &Door = Preview.m_vDoors.back();
				Door.m_Zone = {Door.m_Start.m_X, Door.m_Start.m_Y, 1, 1};
			}
			pInvalid = Map.Validate(Preview, nullptr, false);
			if(Line)
				Preview.m_vDoors.back().m_Zone = {};
		}
		else
		{
			Ui()->SetActiveItem(nullptr);
			if(Hover && (!Area || Edit.m_Drag.m_Start != Point))
			{
				if(Obj.m_Type == TEditor::DOOR && Edit.m_Drag.m_Hit.m_Type == TEditor::NONE)
				{
					const bool Zone = Edit.m_Pending.has_value();
					auto &Door = Preview.m_vDoors.back();
					if(!Zone)
						Door.m_Zone = {Door.m_Start.m_X, Door.m_Start.m_Y, 1, 1};
					if(const char *pError = Map.Validate(Preview, nullptr, false))
						Hub.m_Error = pError;
					else if(Zone)
					{
						if(Commit(std::move(Preview)))
						{
							Edit.Select(Obj);
							Edit.m_Pending.reset();
						}
					}
					else
					{
						Door.m_Zone = {};
						Edit.m_Pending = Door;
						Hub.m_Error.clear();
					}
				}
				else if(Commit(std::move(Preview)))
				{
					Edit.Select(Obj);
				}
			}
			Edit.m_Drag = {};
		}
	}
	if(!Edit.m_Drag.m_Active && Edit.m_Pending)
	{
		Preview = Scene;
		Preview.m_vDoors.push_back(*Edit.m_Pending);
		pShow = &Preview;
	}
	const auto &Show = *pShow;
	auto Gesture = Edit.m_Drag;
	auto &Ghost = Menu.m_Ghost;
	bool Placing = false;
	if(Hover && !Menu.m_Panning && !Gesture.m_Active && Bounds.Contains(Point))
	{
		Edit.Begin(Scene, Tile, Area, Radius, HasArea());
		Gesture = Edit.m_Drag;
		Placing = !Area && Gesture.m_Hit.m_Type == TEditor::NONE && Frame.Contains(Point);
		if(Placing && Point != Menu.m_GhostPoint)
		{
			Menu.m_GhostPoint = Point;
			Ghost = {};
			auto Candidate = Scene;
			const auto Obj = Edit.Preview(Candidate, Point, false);
			if(Obj.m_Type == TEditor::PLAYER)
				Ghost.m_Player = Point;
			else if(Obj.m_Type == TEditor::DUMMY)
				Ghost.m_Dummy = Candidate.m_Dummy;
			else if(Obj.m_Type == TEditor::FINISH)
				Ghost.m_Finish = Candidate.m_Finish;
			else if(Obj.m_Type == TEditor::PLATFORM)
				Ghost.m_vPlatforms.push_back(Candidate.m_vPlatforms.back());
			else if(Obj.m_Type == TEditor::DOOR)
			{
				Ghost.m_vDoors.push_back(Candidate.m_vDoors.back());
				if(!Edit.m_Pending)
					Candidate.m_vDoors.back().m_Zone = {Point.m_X, Point.m_Y, 1, 1};
			}
			Menu.m_GhostValid = !Map.Validate(Candidate, nullptr, false);
		}
		Edit.m_Drag = {};
	}
	if(!Placing)
		Menu.m_GhostPoint = {};
	const bool Valid = !Placing || Menu.m_GhostValid;
	Ui()->ClipEnable(&View);
	Hub.RenderPreview(Map, Show, View, Origin, Scale);
	auto ToRect = [&](STrainingRect R) -> CUIRect {
		return {Origin.x + R.m_X * Scale, Origin.y + R.m_Y * Scale, R.m_Width * Scale, R.m_Height * Scale};
	};
	const auto Focus = ToRect(Show.m_Area);
	auto Shade = [&](float X, float Y, float W, float H) {
		if(W > 0 && H > 0)
			CUIRect{X, Y, W, H}.Draw(ColorRGBA(0, 0, 0, 0.46f), 0, 0);
	};
	const bool ShowArea = Show.m_Area.m_Width > 0 && Show.m_Area.m_Height > 0;
	if(ShowArea)
	{
		Shade(View.x, View.y, View.w, Focus.y - View.y);
		Shade(View.x, Focus.y + Focus.h, View.w, View.y + View.h - Focus.y - Focus.h);
		Shade(View.x, Focus.y, Focus.x - View.x, Focus.h);
		Shade(Focus.x + Focus.w, Focus.y, View.x + View.w - Focus.x - Focus.w, Focus.h);
	}
	Graphics()->TextureClear();
	Graphics()->LinesBegin();
	auto Line = [&](vec2 A, vec2 B) {
		IGraphics::CLineItem Segment(A.x, A.y, B.x, B.y);
		Graphics()->LinesDraw(&Segment, 1);
	};
	auto Outline = [&](CUIRect R, ColorRGBA Color) {
		Graphics()->SetColor(Color);
		Line({R.x, R.y}, {R.x + R.w, R.y});
		Line({R.x, R.y}, {R.x, R.y + R.h});
		Line({R.x + R.w, R.y}, {R.x + R.w, R.y + R.h});
		Line({R.x, R.y + R.h}, {R.x + R.w, R.y + R.h});
	};
	const ColorRGBA Invalid(1.0f, 0.25f, 0.16f, 1.0f);
	if(ShowArea)
		Outline(Focus, pInvalid ? Invalid : Accent);
	for(const auto &Door : Show.m_vDoors)
	{
		const ColorRGBA Color = pInvalid ? Invalid : ColorRGBA(Door.m_Color);
		const vec2 A = Origin + TEditor::Center(Door.m_Start) * Scale;
		const vec2 B = Origin + TEditor::End(Door) * Scale;
		const vec2 Offset = normalize(vec2(A.y - B.y, B.x - A.x));
		Graphics()->SetColor(ColorRGBA(0.06f, 0.16f, 0.22f, 1));
		for(int I = -3; I <= 3; ++I)
			Line(A + Offset * I, B + Offset * I);
		Graphics()->SetColor(Color);
		for(int I = -2; I <= 2; ++I)
			Line(A + Offset * I, B + Offset * I);
		Graphics()->SetColor(White);
		Line(A, B);
		if(Door.m_Zone.m_Width)
			Outline(ToRect(Door.m_Zone), Color);
	}
	for(const auto &Platform : Show.m_vPlatforms)
		if(Edit.IsSelected({TEditor::PLATFORM, Platform.m_Id}))
			Outline(ToRect(Platform.m_Rect), Accent);
	if(Show.m_Finish.m_Width)
		Outline(ToRect(Show.m_Finish), Edit.IsSelected({TEditor::FINISH}) ? Accent : White);
	if(Hover && Bounds.Contains(Point))
	{
		Outline(ToRect({Point.m_X, Point.m_Y, 1, 1}), Valid ? White.WithAlpha(0.65f) : Invalid);
		const bool Move = Menu.m_Panning || Gesture.m_Hit.m_Type != TEditor::NONE || Gesture.m_Edges;
		const int Edges = Gesture.m_Line ? 0 : Gesture.m_Edges;
		Graphics()->SetColor(Move ? Accent : White);
		for(int Axis = 0; Axis < 2; ++Axis)
		{
			if(Edges && !(Edges & (Axis == 0 ? 3 : 12)))
				continue;
			const vec2 Dir = Axis ? vec2(0, 1) : vec2(1, 0);
			const vec2 Side(-Dir.y, Dir.x);
			Line(Mouse - Dir * 6, Mouse + Dir * 6);
			if(Move)
				for(int Sign : {-1, 1})
					for(int Wing : {-1, 1})
						Line(Mouse + Dir * (6 * Sign), Mouse + Dir * (3 * Sign) + Side * (2 * Wing));
		}
	}
	Graphics()->LinesEnd();
	auto Tag = [&](vec2 Pos, const char *pText, ColorRGBA Color) {
		const float Width = TextRender()->TextWidth(Font - 1, pText) + 10;
		CUIRect Badge{Pos.x - Width / 2, Pos.y - Font - 8, Width, Font + 5};
		Text(Badge, pText, Font - 1, Color, TEXTALIGN_MC);
	};
	for(const auto &Door : Show.m_vDoors)
	{
		const auto Color = ColorRGBA(Door.m_Color);
		const vec2 Start = Origin + TEditor::Center(Door.m_Start) * Scale;
		const vec2 End = Origin + TEditor::End(Door) * Scale;
		for(const auto Tip : {Start, End})
		{
			const bool Selected = Edit.IsSelected({TEditor::DOOR, Door.m_Id});
			CUIRect{Tip.x - 4, Tip.y - 4, 8, 8}.Draw(Selected ? White : ColorRGBA(0x143848), IGraphics::CORNER_ALL, 2);
			CUIRect{Tip.x - 3, Tip.y - 3, 6, 6}.Draw(Color, IGraphics::CORNER_ALL, 1);
		}
		if(Scale > 9)
			Tag({(Start.x + End.x) / 2, std::min(Start.y, End.y) - 5}, BcLocalize("Door"), Color);
		if(!Door.m_Zone.m_Width)
			continue;
		const auto Zone = ToRect(Door.m_Zone);
		Zone.Draw(Color.WithAlpha(0.30f), 0, 0);
		if(Scale > 9)
			Tag({Zone.x + Zone.w / 2, Zone.y}, BcLocalize("Zone"), Color);
	}
	if(Scale > 9)
	{
		for(const auto &Platform : Show.m_vPlatforms)
		{
			const auto Rect = ToRect(Platform.m_Rect);
			str_format(aText, sizeof(aText), "%s %d", BcLocalize("Platform"), Platform.m_Id);
			Tag({Rect.x + Rect.w / 2, Rect.y}, aText, aColors[TEditor::PLATFORM]);
		}
		if(Show.m_Finish.m_Width)
		{
			const auto Goal = ToRect(Show.m_Finish);
			Tag({Goal.x + Goal.w / 2, Goal.y}, BcLocalize("Finish"), Gold);
		}
	}
	Markers(Show, Origin, Scale, true);
	auto Handles = [&](STrainingRect Rect) {
		const auto R = ToRect(Rect);
		for(int X = 0; X <= 2; ++X)
			for(int Y = 0; Y <= 2; ++Y)
			{
				if((X == 1 && Y == 1) || (X == 1 && R.w < 26) || (Y == 1 && R.h < 26))
					continue;
				const vec2 Pos(R.x + R.w * 0.5f * X, R.y + R.h * 0.5f * Y);
				const float Size = distance(Pos, Mouse) < 7 ? 9 : 7;
				CUIRect Dot{Pos.x - Size / 2, Pos.y - Size / 2, Size, Size};
				Dot.Draw(ColorRGBA(0x133543), IGraphics::CORNER_ALL, 3);
				Dot.Margin(1, &Dot);
				Dot.Draw(White, IGraphics::CORNER_ALL, 2);
			}
	};
	if(Area)
	{
		if(ShowArea)
			Handles(Show.m_Area);
	}
	else
	{
		const auto Selected = Edit.SingleSelection();
		if(Selected.m_Type == TEditor::FINISH && Show.m_Finish.m_Width)
			Handles(Show.m_Finish);
		for(const auto &Platform : Show.m_vPlatforms)
			if(Selected == TEditor::SObject{TEditor::PLATFORM, Platform.m_Id})
				Handles(Platform.m_Rect);
		for(const auto &Door : Show.m_vDoors)
			if(Selected == TEditor::SObject{TEditor::DOOR, Door.m_Id} && Door.m_Zone.m_Width)
				Handles(Door.m_Zone);
	}
	if(Placing)
	{
		const auto Cell = ToRect({Point.m_X, Point.m_Y, 1, 1});
		Hub.RenderTiles(Map, Ghost, View, Origin, Scale, false, 0.56f);
		Markers(Ghost, Origin, Scale, false, 0.56f);
		if(!Ghost.m_vDoors.empty())
		{
			const auto &Door = Ghost.m_vDoors.front();
			const auto Color = Valid ? ColorRGBA(Door.m_Color) : Invalid;
			if(Edit.m_Pending)
				Cell.Draw(Color.WithAlpha(0.5f), 0, 0);
			else
			{
				const vec2 Start = Origin + TEditor::Center(Point) * Scale;
				CUIRect{Start.x - 2, Start.y, 4, Scale}.Draw(Color.WithAlpha(0.8f), IGraphics::CORNER_ALL, 2);
			}
		}
		if(!Valid)
			Cell.Draw(Invalid.WithAlpha(0.5f), 0, 0);
	}
	if(ShowArea)
	{
		str_format(aText, sizeof(aText), "%d × %d", Show.m_Area.m_Width, Show.m_Area.m_Height);
		CUIRect SizeTag{View.x + 5, View.y + View.h - 23, TextRender()->TextWidth(Font - 1, aText) + 12, 18};
		Text(SizeTag, aText, Font - 1, White, TEXTALIGN_MC);
	}
	Ui()->ClipDisable();
	Hub.m_Preview.RoundCorners(View, PreviewSurface, 6);
	if(Button(37, TrainingColumn(Footer, 84), BcLocalize("Back"), false, FontIcon::CHEVRON_LEFT))
	{
		Cancel();
		--Hub.m_Step;
		Menu.m_Fit = true;
		return;
	}
	if(!Area)
	{
		Footer.VSplitLeft(4, nullptr, &Footer);
		if(Button(44, TrainingColumn(Footer, 80), Localize("Reset"), false, nullptr, White, !Edit.m_Pending && !Edit.m_Drag.m_Active))
		{
			Dialog = D::RESET;
			return;
		}
	}
	CUIRect Actions, SaveButton;
	Footer.VSplitRight(Area ? PrimaryWidth : PanelWidth, &Footer, &Actions);
	Footer.VSplitRight(8, &Footer, nullptr);
	if(!Area)
		Actions.VSplitMid(&SaveButton, &Actions, 4);
	const char *pReason = Area ? nullptr : Menu.m_pReason;
	if(pInvalid)
		Hint(Footer, BcLocalize(pInvalid), Gold);
	else if(!Hub.m_Error.empty())
		Hint(Footer, BcLocalize(Hub.m_Error.c_str()), ColorRGBA(0xffb7b7));
	else if(Area)
		Hint(Footer, HasArea() ? BcLocalize("Adjust the area or click Next") : BcLocalize("Select a training area"), Gold);
	else if(Edit.m_Pending)
		Hint(Footer, BcLocalize("Select the door zone"), Gold);
	else if(pReason)
	{
		const bool MissingStartAndFinish = Scene.m_Player.m_X < 0 && !Scene.m_Finish.m_Width;
		Hint(Footer, MissingStartAndFinish ? BcLocalize("Add a player start and a finish") : BcLocalize(pReason), Gold);
	}
	if(Area)
	{
		if(Button(38, Actions, BcLocalize("Next"), false, FontIcon::CHEVRON_RIGHT, White, HasArea() && !Edit.m_Drag.m_Active))
		{
			Hub.m_Step = 2;
			Menu.m_Fit = true;
		}
	}
	else if(!Edit.m_Pending)
	{
		CUIRect Status{SaveButton.x, FooterStatus.y, SaveButton.w, FooterStatus.h};
		Text(Status, pDraftStatus, Font - 1, StatusColor, TEXTALIGN_MC);
		if(Button(39, SaveButton, BcLocalize("Save"), false, FontIcon::FLOPPY_DISK, White, !pReason))
			Save();
		if(Button(40, Actions, BcLocalize("Play"), false, FontIcon::PLAY, White, !pReason))
		{
			if(Client()->State() == IClient::STATE_ONLINE && !Hub.Active())
				Dialog = D::SWITCH;
			else
				Hub.Start();
		}
	}
}
