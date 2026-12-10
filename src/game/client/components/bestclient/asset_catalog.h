/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_ASSET_CATALOG_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_ASSET_CATALOG_H

#include <memory>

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
};

#endif
