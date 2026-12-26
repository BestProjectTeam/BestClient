/* Copyright © 2026 BestProject Team */
#include "skin_folders.h"

#include "ui_theme/style.h"

#include <base/str.h>

#include <engine/console.h>
#include <engine/font_icons.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/gameclient.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <algorithm>
#include <iterator>
#include <utility>

static void CleanFolderName(char *pName, const char *pText, int Size, int MaxChars)
{
	str_utf8_copy_num(pName, str_utf8_skip_whitespaces(pText), Size, MaxChars);
	str_sanitize_cc(pName);
	str_utf8_trim_right(pName);
}

CSkinFolders::CFolder *CSkinFolders::Find(bool Sixup, const char *pName)
{
	for(auto &Folder : m_aFolders[Sixup])
		if(str_utf8_comp_nocase(Folder.m_Name.c_str(), pName) == 0)
			return &Folder;
	return nullptr;
}

void CSkinFolders::OnConsoleInit(CGameClient *pGameClient, IConfigManager *pConfigManager)
{
	m_pGameClient = pGameClient;
	if(pConfigManager)
		pConfigManager->RegisterCallback(ConfigSaveCallback, this, ConfigDomain::BESTCLIENT);

	pGameClient->Console()->Register("bc_skin_folder", "i[version] s[folder] ?s[skin]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUserData) {
		auto *pThis = static_cast<CSkinFolders *>(pUserData);
		const int Version = pResult->GetInteger(0);
		if(Version != 6 && Version != 7)
			return;

		char aName[MAX_NAME_SIZE];
		CleanFolderName(aName, pResult->GetString(1), sizeof(aName), MAX_NAME_CHARS);
		if(!aName[0])
			return;

		const bool Sixup = Version == 7;
		CFolder *pFolder = pThis->Find(Sixup, aName);
		if(!pFolder)
		{
			pFolder = &pThis->m_aFolders[Sixup].emplace_back();
			pFolder->m_Name = aName;
		}
		if(pResult->NumArguments() > 2)
		{
			const char *pSkin = pResult->GetString(2);
			if(pSkin[0] && str_length(pSkin) < MAX_SKIN_LENGTH && !str_has_cc(pSkin))
			{
				if(pFolder->m_Skins.insert(pSkin).second && !Sixup)
					pThis->m_RestoreSkinsPending = true;
				pThis->m_FilterDirty = true;
			}
		} }, this, "Restore a skin folder or add a skin to it");
}

void CSkinFolders::ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData)
{
	const auto *pThis = static_cast<CSkinFolders *>(pUserData);
	for(int i = 0; i < 2; ++i)
	{
		for(const auto &Folder : pThis->m_aFolders[i])
		{
			char aLine[2 * (MAX_NAME_SIZE + MAX_SKIN_LENGTH) + 32];
			str_format(aLine, sizeof(aLine), "bc_skin_folder %d \"", i + 6);
			char *pDst = aLine + str_length(aLine);
			str_escape(&pDst, Folder.m_Name.c_str(), std::end(aLine));
			str_append(aLine, "\"");
			if(Folder.m_Skins.empty())
				pConfigManager->WriteLine(aLine, ConfigDomain::BESTCLIENT);
			str_append(aLine, " \"");
			char *pStart = aLine + str_length(aLine);
			for(const auto &Skin : Folder.m_Skins)
			{
				pDst = pStart;
				str_escape(&pDst, Skin.c_str(), std::end(aLine));
				str_append(aLine, "\"");
				pConfigManager->WriteLine(aLine, ConfigDomain::BESTCLIENT);
			}
		}
	}
}

void CSkinFolders::OnSkinsRefresh(CSkins &Skins)
{
	m_RestoreSkinsPending = true;
	RestoreSkinsIfNeeded(Skins);
}

void CSkinFolders::RestoreSkinsIfNeeded(CSkins &Skins)
{
	if(!g_Config.m_BcSkinFolders || !m_RestoreSkinsPending)
		return;
	m_RestoreSkinsPending = false;
	for(const auto &Folder : m_aFolders[0])
		for(const auto &Skin : Folder.m_Skins)
			Skins.FindContainerOrNullptr(Skin.c_str());
}

void CSkinFolders::Select(CFolder *pFolder)
{
	m_pSelected = pFolder;
	m_ScrollToFolder = pFolder != nullptr;
	m_ResetList = true;
	m_FilterDirty = true;
}

bool CSkinFolders::Matches(const char *pSkin) const
{
	return !m_pSelected || m_pSelected->m_Skins.count(pSkin) != 0;
}

std::vector<CSkins::CSkinListEntry> &CSkinFolders::Filter(std::vector<CSkins::CSkinListEntry> &vSkins)
{
	if(!m_pSelected)
		return vSkins;
	if(m_FilterDirty)
	{
		m_vFiltered.clear();
		std::copy_if(vSkins.begin(), vSkins.end(), std::back_inserter(m_vFiltered), [this](const auto &Entry) {
			return Matches(Entry.SkinContainer()->Name());
		});
		m_FilterDirty = false;
	}
	return m_vFiltered;
}

bool CSkinFolders::RenderNameInput(CUIRect Row, CNameInput &Input, CFolder *pEditing, const char *pSkin)
{
	CUIRect Field, Button;
	Row.VSplitRight(pEditing ? 72.0f : Row.h, &Field, &Button);
	Field.VSplitRight(4.0f, &Field, nullptr);
	Input.SetEmptyText(BcLocalize("New folder..."));
	Ui()->DoEditBox(&Input, &Field, 12.0f);

	char aName[MAX_NAME_SIZE];
	CleanFolderName(aName, Input.GetString(), sizeof(aName), MAX_NAME_CHARS);
	const CFolder *pExisting = Find(m_Sixup, aName);
	const bool Duplicate = (pExisting && pExisting != pEditing) || str_utf8_comp_nocase(aName, BcLocalize("All skins")) == 0;
	static CButtonContainer s_BarButton, s_PopupButton;
	auto *pButton = &Input == &m_NewName ? &s_BarButton : &s_PopupButton;
	const bool Submit = pEditing ?
				    m_pGameClient->m_Menus.DoButton_Menu(pButton, BcLocalize("Rename"), 0, &Button) :
				    Ui()->DoButton_FontIcon(pButton, Duplicate ? FontIcon::TRIANGLE_EXCLAMATION : FontIcon::PLUS, 0, &Button, BUTTONFLAG_LEFT);
	const bool Enter = Input.IsActive() && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
	if(Duplicate)
	{
		Ui()->DoToolTip(pButton, &Button, BcLocalize("A folder with this name already exists"));
		return false;
	}
	if(!pEditing)
		Ui()->DoToolTip(pButton, &Button, BcLocalize("Create folder"));
	if(!Submit && !Enter)
		return false;
	if(!aName[0])
	{
		Ui()->SetActiveItem(&Input);
		return false;
	}

	if(pEditing)
		pEditing->m_Name = aName;
	else
	{
		auto &Folder = m_aFolders[m_Sixup].emplace_back();
		Folder.m_Name = aName;
		if(pSkin)
			Folder.m_Skins.insert(pSkin);
		else
			Select(nullptr);
		m_ScrollToFolder = true;
	}
	Input.Clear();
	return true;
}

bool CSkinFolders::RenderBar(CUIRect &View, CListBox &ListBox, bool Sixup)
{
	if(m_Sixup != Sixup)
	{
		m_Sixup = Sixup;
		Select(nullptr);
		m_Tabs.Reset();
		m_NewName.Clear();
	}
	if(!g_Config.m_BcSkinFolders)
	{
		if(m_pSelected || m_ResetList)
		{
			Select(nullptr);
			ListBox.Reset();
			m_ResetList = false;
		}
		return Sixup && std::exchange(m_FilterDirty, false);
	}

	CUIRect Bar, Create;
	View.HSplitTop(26.0f, &Bar, &View);
	Bar.VSplitRight(std::min(165.0f, Bar.w * 0.32f), &Bar, &Create);
	Bar.VSplitRight(8.0f, &Bar, nullptr);
	Create.h = 20.0f;
	RenderNameInput(Create, m_NewName, nullptr, nullptr);

	auto DrawTab = [&](CButtonContainer *pId, CFolder *pFolder, const char *pText, const CUIRect &Tab, const char *pCount = nullptr) {
		const bool Selected = pFolder == m_pSelected;
		const ColorRGBA Inactive(1.0f, 1.0f, 1.0f, Ui()->HotItem() == pId ? 0.30f : 0.14f);
		BestClientUiTheme::DrawUiNavTab(&Tab, Selected ? ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f) : Inactive, Selected, IGraphics::CORNER_ALL, 4.0f);
		CUIRect Label;
		Tab.VMargin(8.0f, &Label);
		if(pCount)
		{
			CUIRect Count;
			Label.VSplitRight(TextRender()->TextWidth(11.0f, pCount) + 4.0f, &Label, &Count);
			Ui()->DoLabel(&Count, pCount, 11.0f, TEXTALIGN_MR);
		}
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_MinimumFontSize = 10.0f;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Label, pText, 12.0f, TEXTALIGN_MC, Props);
		const int Click = Ui()->DoButtonLogic(pId, Selected, &Tab, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
		if(Click == 1)
			Select(pFolder);
		else if(Click == 2 && pFolder)
			OpenPopup(Tab, pFolder, nullptr);
		if(pFolder)
			Ui()->DoToolTip(pId, &Tab, BcLocalize("Right-click to rename or delete"));
	};

	CUIRect All;
	const char *pAll = BcLocalize("All skins");
	Bar.VSplitLeft(TextRender()->TextWidth(12.0f, pAll) + 18.0f, &All, &Bar);
	All.h = 20.0f;
	DrawTab(&m_AllTab, nullptr, pAll, All);
	Bar.VSplitLeft(4.0f, nullptr, &Bar);
	CScrollRegionParams Params;
	Params.m_ScrollHorizontal = true;
	Params.m_ScrollbarThickness = 6.0f;
	Params.m_ScrollbarMargin = 1.0f;
	Params.m_ScrollUnit = 100.0f;
	m_Tabs.Begin(&Bar, &Params);
	auto &Folders = m_aFolders[m_Sixup];
	for(auto &Folder : Folders)
	{
		char aCount[16];
		str_format(aCount, sizeof(aCount), "%d", (int)Folder.m_Skins.size());
		const float Width = std::min(TextRender()->TextWidth(12.0f, Folder.m_Name.c_str()) + TextRender()->TextWidth(11.0f, aCount) + 22.0f, 170.0f);
		CUIRect Tab{Bar.x, Bar.y, Width, 20.0f};
		Bar.x += Width + 4.0f;
		const bool ScrollHere = m_ScrollToFolder && &Folder == (m_pSelected ? m_pSelected : &Folders.back());
		if(m_Tabs.AddRect(Tab, ScrollHere))
			DrawTab(&Folder.m_Tab, &Folder, Folder.m_Name.c_str(), Tab, aCount);
	}
	m_Tabs.End();
	m_ScrollToFolder = false;
	if(m_ResetList)
	{
		ListBox.Reset();
		m_ResetList = false;
	}
	ListBox.SetActive(!m_NewName.IsActive() && !Ui()->IsPopupOpen());
	return Sixup && std::exchange(m_FilterDirty, false);
}

void CSkinFolders::RenderIcon(const CUIRect &Item, const char *pSkin, const void *pId)
{
	if(!g_Config.m_BcSkinFolders)
		return;

	CUIRect Icon;
	Item.HSplitBottom(20.0f, nullptr, &Icon);
	Icon.VSplitRight(20.0f, nullptr, &Icon);
	const auto &Folders = m_aFolders[m_Sixup];
	const bool Assigned = !m_pSelected && std::any_of(Folders.begin(), Folders.end(), [pSkin](const auto &Folder) {
		return Folder.m_Skins.count(pSkin) != 0;
	});
	if(Assigned || Ui()->MouseHovered(&Item) || (!m_pSelected && Ui()->HotItem() == pId))
	{
		const float Alpha = Ui()->HotItem() == pId ? 1.0f : 0.8f;
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
		const ColorRGBA FolderColor = Assigned ? ColorRGBA(1.0f, 0.85f, 0.3f, Alpha) : ColorRGBA(0.5f, 0.5f, 0.5f, Alpha);
		TextRender()->TextColor(m_pSelected ? ColorRGBA(1.0f, 0.25f, 0.25f, Alpha) : FolderColor);
		SLabelProperties Props;
		Props.m_MaxWidth = Icon.w;
		Ui()->DoLabel(&Icon, m_pSelected ? FontIcon::TRASH : FontIcon::FOLDER, 12.0f, TEXTALIGN_MC, Props);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		TextRender()->SetRenderFlags(0);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	}
	if(Ui()->DoButtonLogic(pId, 0, &Icon, BUTTONFLAG_LEFT))
	{
		if(m_pSelected)
		{
			m_pSelected->m_Skins.erase(pSkin);
			InvalidateFilter();
		}
		else
			OpenPopup(Icon, nullptr, pSkin);
	}
	Ui()->DoToolTip(pId, &Icon, m_pSelected ? BcLocalize("Remove from this folder") : BcLocalize("Add to folder"));
}

bool CSkinFolders::RenderEmpty(const CUIRect &View) const
{
	if(!m_pSelected)
		return false;
	const char *pMessage = BcLocalize("Open All skins and click the folder icon on a skin to add it here");
	if(!m_pSelected->m_Skins.empty())
	{
		if(g_Config.m_ClSkinFilterString[0] && !m_Sixup)
			return false;
		pMessage = Localize("No skins match your filter criteria");
	}
	SLabelProperties Props;
	Props.m_MaxWidth = View.w - 20.0f;
	Ui()->DoLabel(&View, pMessage, 14.0f, TEXTALIGN_MC, Props);
	return true;
}

void CSkinFolders::OpenPopup(const CUIRect &Anchor, CFolder *pEditing, const char *pSkin)
{
	m_pEditing = pEditing;
	m_ConfirmDelete = false;
	m_PopupSkin = pSkin ? pSkin : "";
	m_PopupName.Set(pEditing ? pEditing->m_Name.c_str() : "");
	m_CheckBoxes.Reset();
	const int Rows = std::min(8, (int)m_aFolders[m_Sixup].size());
	const float Height = pEditing ? 80.0f : 60.0f + Rows * 22.0f;
	Ui()->DoPopupMenu(&m_PopupId, Anchor.x, Anchor.y + Anchor.h, 250.0f, Height, this, Popup);
	if(pEditing || Rows == 0)
	{
		Ui()->SetActiveItem(&m_PopupName);
		m_PopupName.SelectAll();
	}
}

CUi::EPopupMenuFunctionResult CSkinFolders::Popup(void *pContext, CUIRect View, bool Active)
{
	return Active ? static_cast<CSkinFolders *>(pContext)->RenderPopup(View) : CUi::POPUP_KEEP_OPEN;
}

CUi::EPopupMenuFunctionResult CSkinFolders::RenderPopup(CUIRect View)
{
	CUIRect Title, Row;
	View.HSplitTop(20.0f, &Title, &View);
	View.HSplitTop(5.0f, nullptr, &View);
	if(m_pEditing)
	{
		char aTitle[160];
		str_format(aTitle, sizeof(aTitle), "%s · %s", m_ConfirmDelete ? BcLocalize("Delete folder?") : BcLocalize("Skin folders"), m_pEditing->m_Name.c_str());
		Ui()->DoLabel(&Title, aTitle, 14.0f, TEXTALIGN_ML);
		View.HSplitTop(20.0f, &Row, &View);
		View.HSplitTop(5.0f, nullptr, &View);
		static CButtonContainer s_Delete, s_Confirm, s_Cancel;
		if(m_ConfirmDelete)
		{
			Ui()->DoLabel(&Row, BcLocalize("The skins will be kept"), 12.0f, TEXTALIGN_ML);
			CUIRect Cancel, Confirm;
			View.VSplitMid(&Cancel, &Confirm, 5.0f);
			if(m_pGameClient->m_Menus.DoButton_Menu(&s_Cancel, Localize("Cancel"), 0, &Cancel))
				m_ConfirmDelete = false;
			if(m_pGameClient->m_Menus.DoButton_Menu(&s_Confirm, Localize("Delete"), 0, &Confirm))
			{
				if(m_pSelected == m_pEditing)
					Select(nullptr);
				m_aFolders[m_Sixup].remove_if([this](const CFolder &Folder) { return &Folder == m_pEditing; });
				m_pEditing = nullptr;
				return CUi::POPUP_CLOSE_CURRENT;
			}
		}
		else
		{
			if(RenderNameInput(Row, m_PopupName, m_pEditing, nullptr))
				return CUi::POPUP_CLOSE_CURRENT;
			if(m_pGameClient->m_Menus.DoButton_Menu(&s_Delete, BcLocalize("Delete folder"), 0, &View))
				m_ConfirmDelete = true;
		}
		return CUi::POPUP_KEEP_OPEN;
	}

	char aTitle[160];
	str_format(aTitle, sizeof(aTitle), "%s · %s", BcLocalize("Add to folder"), m_PopupSkin.c_str());
	SLabelProperties Props;
	Props.m_MaxWidth = Title.w;
	Ui()->DoLabel(&Title, aTitle, 14.0f, TEXTALIGN_ML, Props);
	View.HSplitBottom(20.0f, &View, &Row);
	View.HSplitBottom(5.0f, &View, nullptr);
	if(!m_aFolders[m_Sixup].empty())
	{
		CScrollRegionParams Params;
		Params.m_ScrollUnit = 44.0f;
		Params.m_ScrollbarThickness = 12.0f;
		Params.m_ScrollbarMargin = 2.0f;
		m_CheckBoxes.Begin(&View, &Params);
		for(auto &Folder : m_aFolders[m_Sixup])
		{
			CUIRect CheckBox;
			View.HSplitTop(22.0f, &CheckBox, &View);
			if(!m_CheckBoxes.AddRect(CheckBox))
				continue;
			const bool Checked = Folder.m_Skins.contains(m_PopupSkin);
			if(m_pGameClient->m_Menus.DoButton_CheckBox(&Folder.m_CheckBox, "", Checked, &CheckBox))
			{
				if(Checked)
					Folder.m_Skins.erase(m_PopupSkin);
				else
					Folder.m_Skins.insert(m_PopupSkin);
				m_FilterDirty = true;
			}
			CheckBox.VSplitLeft(CheckBox.h + 5.0f, nullptr, &CheckBox);
			Props.m_MaxWidth = CheckBox.w;
			Props.m_MinimumFontSize = 10.0f;
			Props.m_EllipsisAtEnd = true;
			Ui()->DoLabel(&CheckBox, Folder.m_Name.c_str(), 13.0f, TEXTALIGN_ML, Props);
		}
		m_CheckBoxes.End();
	}
	if(RenderNameInput(Row, m_PopupName, nullptr, m_PopupSkin.c_str()))
		return CUi::POPUP_CLOSE_CURRENT;
	return CUi::POPUP_KEEP_OPEN;
}
