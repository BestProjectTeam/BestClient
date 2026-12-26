/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_SKIN_FOLDERS_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_SKIN_FOLDERS_H

#include <game/client/components/skins.h>
#include <game/client/lineinput.h>
#include <game/client/ui_scrollregion.h>

#include <list>
#include <set>
#include <string>
#include <vector>

class CGameClient;
class CListBox;
class IConfigManager;

class CSkinFolders : private CUIElementBase
{
	struct CFolder
	{
		std::string m_Name;
		std::set<std::string, std::less<>> m_Skins;
		CButtonContainer m_Tab;
		CButtonContainer m_CheckBox;
	};

	static constexpr int MAX_NAME_CHARS = 20;
	static constexpr int MAX_NAME_SIZE = MAX_NAME_CHARS * UTF8_BYTE_LENGTH + 1;
	using CNameInput = CLineInputBuffered<MAX_NAME_SIZE, MAX_NAME_CHARS>;

	CGameClient *m_pGameClient = nullptr;
	std::list<CFolder> m_aFolders[2];
	bool m_Sixup = false;
	CFolder *m_pSelected = nullptr;
	CFolder *m_pEditing = nullptr;
	bool m_ConfirmDelete = false;
	bool m_ScrollToFolder = false;
	bool m_ResetList = false;
	bool m_FilterDirty = true;
	bool m_RestoreSkinsPending = false;
	std::vector<CSkins::CSkinListEntry> m_vFiltered;

	CScrollRegion m_Tabs;
	CScrollRegion m_CheckBoxes;
	CButtonContainer m_AllTab;
	CNameInput m_NewName;
	CNameInput m_PopupName;
	SPopupMenuId m_PopupId;
	std::string m_PopupSkin;

	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);
	CFolder *Find(bool Sixup, const char *pName);
	void Select(CFolder *pFolder);
	bool RenderNameInput(CUIRect Row, CNameInput &Input, CFolder *pEditing, const char *pSkin);
	void OpenPopup(const CUIRect &Anchor, CFolder *pEditing, const char *pSkin);
	static CUi::EPopupMenuFunctionResult Popup(void *pContext, CUIRect View, bool Active);
	CUi::EPopupMenuFunctionResult RenderPopup(CUIRect View);

public:
	void OnConsoleInit(CGameClient *pGameClient, IConfigManager *pConfigManager);
	void OnSkinsRefresh(CSkins &Skins);
	void RestoreSkinsIfNeeded(CSkins &Skins);
	void InvalidateFilter() { m_FilterDirty = true; }
	bool RenderBar(CUIRect &View, CListBox &ListBox, bool Sixup);
	bool Matches(const char *pSkin) const;
	std::vector<CSkins::CSkinListEntry> &Filter(std::vector<CSkins::CSkinListEntry> &vSkins);
	void RenderIcon(const CUIRect &Item, const char *pSkin, const void *pId);
	bool RenderEmpty(const CUIRect &View) const;
};

#endif
