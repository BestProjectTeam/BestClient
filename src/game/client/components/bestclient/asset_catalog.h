/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_ASSET_CATALOG_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_ASSET_CATALOG_H

#include <memory>

class CEditor;
class CGameClient;
class CMenus;
class CUIRect;

class CAssetCatalog
{
	class CImpl;
	std::unique_ptr<CImpl> m_pImpl;

public:
	CAssetCatalog();
	~CAssetCatalog();
	void Update(CMenus &Menus);
	void Shutdown(CMenus &Menus);
	void Render(CMenus &Menus, CUIRect View);

	static CAssetCatalog &ForGame(CGameClient &Game);
	bool IsMapEditorOpen(const CEditor &Editor) const;
	void OpenMapEditor(CEditor &Editor);
	void CloseMapEditor(CEditor &Editor);
	void RenderMapEditor(CEditor &Editor);
	void FinishMapEditor(CEditor &Editor, bool Active);
};

#endif
