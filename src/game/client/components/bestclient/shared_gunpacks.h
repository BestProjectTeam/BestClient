/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_SHARED_GUNPACKS_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_SHARED_GUNPACKS_H

#include <engine/graphics.h>

#include <memory>

class CGameClient;
class CImageInfo;

class CSharedGunpacks
{
	class CImpl;
	std::unique_ptr<CImpl> m_pImpl;

public:
	CSharedGunpacks();
	~CSharedGunpacks();

	void OnAssetLoaded(CGameClient &Game, const char *pPath, const CImageInfo *pStock);
	void OnUpdate(CGameClient &Game);
	void OnNewSnapshot(CGameClient &Game);
	void OnStateChange(CGameClient &Game, int NewState);
	void OnShutdown(CGameClient &Game);
	IGraphics::CTextureHandle WeaponTexture(const CGameClient &Game, int ClientId, int Weapon, bool Ghost);
};

#endif
