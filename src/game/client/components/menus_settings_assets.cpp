#include "menus.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/config.h>
#include <engine/font_icons.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

// bestclient
#include <game/client/components/bestclient/better_preview.h>
// bestclient
#include <game/client/gameclient.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <generated/client_data.h>

#include <algorithm>
#include <chrono>

using namespace std::chrono_literals;

typedef std::function<void()> TMenuAssetScanLoadedFunc;

struct SMenuAssetScanUser
{
	void *m_pUser;
	TMenuAssetScanLoadedFunc m_LoadedFunc;
};

// IDs of the tabs in the Assets menu
enum
{
	ASSETS_TAB_ENTITIES = 0,
	ASSETS_TAB_GAME = 1,
	ASSETS_TAB_EMOTICONS = 2,
	ASSETS_TAB_PARTICLES = 3,
	ASSETS_TAB_HUD = 4,
	ASSETS_TAB_EXTRAS = 5,
	ASSETS_TAB_CURSOR = 6,
	ASSETS_TAB_ARROW = 7,
	ASSETS_TAB_AUDIO = 8,
	NUMBER_OF_ASSETS_TABS = 9,
};

void CMenus::LoadEntities(SCustomEntities *pEntitiesItem, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;

	char aPath[IO_MAX_PATH_LENGTH];
	if(str_comp(pEntitiesItem->m_aName, "default") == 0)
	{
		for(int i = 0; i < MAP_IMAGE_MOD_TYPE_COUNT; ++i)
		{
			str_format(aPath, sizeof(aPath), "editor/entities_clear/%s.png", gs_apModEntitiesNames[i]);
			pEntitiesItem->m_aImages[i].m_Texture = pThis->Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL);
			if(!pEntitiesItem->m_RenderTexture.IsValid() || pEntitiesItem->m_RenderTexture.IsNullTexture())
				pEntitiesItem->m_RenderTexture = pEntitiesItem->m_aImages[i].m_Texture;
		}
	}
	else
	{
		char aFolderPath[IO_MAX_PATH_LENGTH];
		str_format(aFolderPath, sizeof(aFolderPath), "assets/entities/%s", pEntitiesItem->m_aName);
		const bool IsFolder = pThis->Storage()->FolderExists(aFolderPath, IStorage::TYPE_ALL);

		bool FallbackLoaded = false;
		IGraphics::CTextureHandle FallbackTexture;

		for(int i = 0; i < MAP_IMAGE_MOD_TYPE_COUNT; ++i)
		{
			if(IsFolder)
			{
				str_format(aPath, sizeof(aPath), "assets/entities/%s/%s.png", pEntitiesItem->m_aName, gs_apModEntitiesNames[i]);
				pEntitiesItem->m_aImages[i].m_Texture = pThis->Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL);
			}

			if(!pEntitiesItem->m_aImages[i].m_Texture.IsValid() || pEntitiesItem->m_aImages[i].m_Texture.IsNullTexture())
			{
				if(!FallbackLoaded)
				{
					str_format(aPath, sizeof(aPath), "assets/entities/%s.png", pEntitiesItem->m_aName);
					FallbackTexture = pThis->Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL);
					FallbackLoaded = true;
				}
				pEntitiesItem->m_aImages[i].m_Texture = FallbackTexture;
			}
			if(!pEntitiesItem->m_RenderTexture.IsValid() || pEntitiesItem->m_RenderTexture.IsNullTexture())
				pEntitiesItem->m_RenderTexture = pEntitiesItem->m_aImages[i].m_Texture;
		}
	}
	pEntitiesItem->m_PreviewLoaded = true;
}

int CMenus::EntitiesScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	if(IsDir)
	{
		if(pName[0] == '.')
			return 0;

		// default is reserved
		if(str_comp(pName, "default") == 0)
			return 0;

		SCustomEntities EntitiesItem;
		str_copy(EntitiesItem.m_aName, pName);
		pThis->m_vEntitiesList.push_back(EntitiesItem);
	}
	else
	{
		if(str_endswith(pName, ".png"))
		{
			char aName[IO_MAX_PATH_LENGTH];
			str_truncate(aName, sizeof(aName), pName, str_length(pName) - 4);
			// default is reserved
			if(str_comp(aName, "default") == 0)
				return 0;

			SCustomEntities EntitiesItem;
			str_copy(EntitiesItem.m_aName, aName);
			pThis->m_vEntitiesList.push_back(EntitiesItem);
		}
	}

	pRealUser->m_LoadedFunc();

	return 0;
}

template<typename TName>
static void LoadAsset(TName *pAssetItem, const char *pAssetName, IGraphics *pGraphics)
{
	char aPath[IO_MAX_PATH_LENGTH];
	if(str_comp(pAssetItem->m_aName, "default") == 0)
	{
		str_format(aPath, sizeof(aPath), "%s.png", pAssetName);
		pAssetItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
	}
	else
	{
		str_format(aPath, sizeof(aPath), "assets/%s/%s.png", pAssetName, pAssetItem->m_aName);
		pAssetItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
		if(pAssetItem->m_RenderTexture.IsNullTexture())
		{
			str_format(aPath, sizeof(aPath), "assets/%s/%s/%s.png", pAssetName, pAssetItem->m_aName, pAssetName);
			pAssetItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
		}
	}
	pAssetItem->m_PreviewLoaded = true;
}

template<typename TName>
static int AssetScan(const char *pName, int IsDir, int DirType, std::vector<TName> &vAssetList, const char *pAssetName, IGraphics *pGraphics, void *pUser, bool LoadPreview)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	if(IsDir)
	{
		if(pName[0] == '.')
			return 0;

		// default is reserved
		if(str_comp(pName, "default") == 0)
			return 0;

		TName AssetItem;
		str_copy(AssetItem.m_aName, pName);
		if(LoadPreview)
			LoadAsset(&AssetItem, pAssetName, pGraphics);
		vAssetList.push_back(AssetItem);
	}
	else
	{
		if(str_endswith(pName, ".png"))
		{
			char aName[IO_MAX_PATH_LENGTH];
			str_truncate(aName, sizeof(aName), pName, str_length(pName) - 4);
			// default is reserved
			if(str_comp(aName, "default") == 0)
				return 0;

			TName AssetItem;
			str_copy(AssetItem.m_aName, aName);
			if(LoadPreview)
				LoadAsset(&AssetItem, pAssetName, pGraphics);
			vAssetList.push_back(AssetItem);
		}
	}

	pRealUser->m_LoadedFunc();

	return 0;
}

int CMenus::GameScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	IGraphics *pGraphics = pThis->Graphics();
	return AssetScan(pName, IsDir, DirType, pThis->m_vGameList, "game", pGraphics, pUser, false);
}

int CMenus::EmoticonsScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	IGraphics *pGraphics = pThis->Graphics();
	return AssetScan(pName, IsDir, DirType, pThis->m_vEmoticonList, "emoticons", pGraphics, pUser, true);
}

int CMenus::ParticlesScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	IGraphics *pGraphics = pThis->Graphics();
	return AssetScan(pName, IsDir, DirType, pThis->m_vParticlesList, "particles", pGraphics, pUser, true);
}

int CMenus::HudScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	IGraphics *pGraphics = pThis->Graphics();
	return AssetScan(pName, IsDir, DirType, pThis->m_vHudList, "hud", pGraphics, pUser, true);
}

int CMenus::ExtrasScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	IGraphics *pGraphics = pThis->Graphics();
	return AssetScan(pName, IsDir, DirType, pThis->m_vExtrasList, "extras", pGraphics, pUser, true);
}

static int FavoriteAssetTabFromString(const char *pTab)
{
	if(str_comp_nocase(pTab, "entities") == 0)
		return ASSETS_TAB_ENTITIES;
	if(str_comp_nocase(pTab, "game") == 0)
		return ASSETS_TAB_GAME;
	if(str_comp_nocase(pTab, "emoticons") == 0)
		return ASSETS_TAB_EMOTICONS;
	if(str_comp_nocase(pTab, "particles") == 0)
		return ASSETS_TAB_PARTICLES;
	if(str_comp_nocase(pTab, "hud") == 0)
		return ASSETS_TAB_HUD;
	if(str_comp_nocase(pTab, "extras") == 0)
		return ASSETS_TAB_EXTRAS;
	if(str_comp_nocase(pTab, "cursor") == 0)
		return ASSETS_TAB_CURSOR;
	if(str_comp_nocase(pTab, "arrow") == 0)
		return ASSETS_TAB_ARROW;
	if(str_comp_nocase(pTab, "audio") == 0)
		return ASSETS_TAB_AUDIO;
	return -1;
}

static const char *FavoriteAssetTabToString(int Tab)
{
	switch(Tab)
	{
	case ASSETS_TAB_ENTITIES:
		return "entities";
	case ASSETS_TAB_GAME:
		return "game";
	case ASSETS_TAB_EMOTICONS:
		return "emoticons";
	case ASSETS_TAB_PARTICLES:
		return "particles";
	case ASSETS_TAB_HUD:
		return "hud";
	case ASSETS_TAB_EXTRAS:
		return "extras";
	case ASSETS_TAB_CURSOR:
		return "cursor";
	case ASSETS_TAB_ARROW:
		return "arrow";
	case ASSETS_TAB_AUDIO:
		return "audio";
	default:
		return "";
	}
}

static void LoadCursorPreview(CMenus::SCustomCursor *pCursorItem, IGraphics *pGraphics)
{
	char aPath[IO_MAX_PATH_LENGTH];
	if(str_comp(pCursorItem->m_aName, "default") == 0)
	{
		pCursorItem->m_RenderTexture = g_pData->m_aImages[IMAGE_CURSOR].m_Id;
		return;
	}

	str_format(aPath, sizeof(aPath), "assets/cursor/%s.png", pCursorItem->m_aName);
	pCursorItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
	if(pCursorItem->m_RenderTexture.IsNullTexture())
	{
		str_format(aPath, sizeof(aPath), "assets/cursor/%s/gui_cursor.png", pCursorItem->m_aName);
		pCursorItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
		if(pCursorItem->m_RenderTexture.IsNullTexture())
		{
			str_format(aPath, sizeof(aPath), "assets/cursor/%s/cursor.png", pCursorItem->m_aName);
			pCursorItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
		}
	}
}

int CMenus::CursorScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	IGraphics *pGraphics = pThis->Graphics();

	auto Exists = [&](const char *pItemName) {
		for(const auto &Item : pThis->m_vCursorList)
		{
			if(str_comp(Item.m_aName, pItemName) == 0)
				return true;
		}
		return false;
	};

	if(IsDir)
	{
		if(pName[0] == '.')
			return 0;
		if(str_comp(pName, "default") == 0)
			return 0;
		if(Exists(pName))
			return 0;

		SCustomCursor CursorItem;
		str_copy(CursorItem.m_aName, pName);
		LoadCursorPreview(&CursorItem, pGraphics);
		pThis->m_vCursorList.push_back(CursorItem);
	}
	else
	{
		if(str_endswith(pName, ".png"))
		{
			char aName[IO_MAX_PATH_LENGTH];
			str_truncate(aName, sizeof(aName), pName, str_length(pName) - 4);
			if(str_comp(aName, "default") == 0)
				return 0;
			if(Exists(aName))
				return 0;

			SCustomCursor CursorItem;
			str_copy(CursorItem.m_aName, aName);
			LoadCursorPreview(&CursorItem, pGraphics);
			pThis->m_vCursorList.push_back(CursorItem);
		}
	}

	pRealUser->m_LoadedFunc();
	return 0;
}

static void LoadArrowPreview(CMenus::SCustomArrow *pArrowItem, IGraphics *pGraphics)
{
	char aPath[IO_MAX_PATH_LENGTH];
	if(str_comp(pArrowItem->m_aName, "default") == 0)
	{
		pArrowItem->m_RenderTexture = g_pData->m_aImages[IMAGE_ARROW].m_Id;
		return;
	}

	str_format(aPath, sizeof(aPath), "assets/arrow/%s.png", pArrowItem->m_aName);
	pArrowItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
	if(pArrowItem->m_RenderTexture.IsNullTexture())
	{
		str_format(aPath, sizeof(aPath), "assets/arrow/%s/arrow.png", pArrowItem->m_aName);
		pArrowItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
	}
}

int CMenus::ArrowScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	IGraphics *pGraphics = pThis->Graphics();

	auto Exists = [&](const char *pItemName) {
		for(const auto &Item : pThis->m_vArrowList)
		{
			if(str_comp(Item.m_aName, pItemName) == 0)
				return true;
		}
		return false;
	};

	if(IsDir)
	{
		if(pName[0] == '.')
			return 0;
		if(str_comp(pName, "default") == 0)
			return 0;
		if(Exists(pName))
			return 0;

		SCustomArrow ArrowItem;
		str_copy(ArrowItem.m_aName, pName);
		LoadArrowPreview(&ArrowItem, pGraphics);
		pThis->m_vArrowList.push_back(ArrowItem);
	}
	else
	{
		if(str_endswith(pName, ".png"))
		{
			char aName[IO_MAX_PATH_LENGTH];
			str_truncate(aName, sizeof(aName), pName, str_length(pName) - 4);
			if(str_comp(aName, "default") == 0)
				return 0;
			if(Exists(aName))
				return 0;

			SCustomArrow ArrowItem;
			str_copy(ArrowItem.m_aName, aName);
			LoadArrowPreview(&ArrowItem, pGraphics);
			pThis->m_vArrowList.push_back(ArrowItem);
		}
	}

	pRealUser->m_LoadedFunc();
	return 0;
}

static bool AudioPackExists(const std::vector<CMenus::SCustomAudioPack> &vList, const char *pName)
{
	for(const auto &Item : vList)
	{
		if(str_comp(Item.m_aName, pName) == 0)
			return true;
	}
	return false;
}

int CMenus::AudioPackScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;

	if(!IsDir || pName[0] == '.')
		return 0;
	if(str_comp(pName, "default") == 0)
		return 0;
	if(AudioPackExists(pThis->m_vAudioPackList, pName))
		return 0;

	SCustomAudioPack PackItem;
	str_copy(PackItem.m_aName, pName);
	PackItem.m_RenderTexture = IGraphics::CTextureHandle();
	pThis->m_vAudioPackList.push_back(PackItem);

	pRealUser->m_LoadedFunc();
	return 0;
}

static void ClearCursorAssetList(std::vector<CMenus::SCustomCursor> &vList, IGraphics *pGraphics)
{
	for(CMenus::SCustomCursor &Asset : vList)
	{
		if(str_comp(Asset.m_aName, "default") == 0)
			continue;
		pGraphics->UnloadTexture(&Asset.m_RenderTexture);
	}
	vList.clear();
}

static void ClearArrowAssetList(std::vector<CMenus::SCustomArrow> &vList, IGraphics *pGraphics)
{
	for(CMenus::SCustomArrow &Asset : vList)
	{
		if(str_comp(Asset.m_aName, "default") == 0)
			continue;
		pGraphics->UnloadTexture(&Asset.m_RenderTexture);
	}
	vList.clear();
}

void CMenus::ConAddFavoriteAsset(IConsole::IResult *pResult, void *pUserData)
{
	auto *pSelf = static_cast<CMenus *>(pUserData);
	pSelf->AddFavoriteAsset(pResult->GetString(0), pResult->GetString(1));
}

void CMenus::ConRemoveFavoriteAsset(IConsole::IResult *pResult, void *pUserData)
{
	auto *pSelf = static_cast<CMenus *>(pUserData);
	pSelf->RemoveFavoriteAsset(pResult->GetString(0), pResult->GetString(1));
}

void CMenus::ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData)
{
	auto *pSelf = static_cast<CMenus *>(pUserData);
	pSelf->OnConfigSave(pConfigManager);
}

void CMenus::OnConfigSave(IConfigManager *pConfigManager)
{
	for(int Tab = 0; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
	{
		const char *pTabName = FavoriteAssetTabToString(Tab);
		for(const auto &Favorite : m_aAssetFavorites[Tab])
		{
			char aBuffer[IO_MAX_PATH_LENGTH + 64];
			const char *pEnd = aBuffer + sizeof(aBuffer) - 2;

			str_copy(aBuffer, "add_favorite_asset \"");
			char *pDst = aBuffer + str_length(aBuffer);
			str_escape(&pDst, pTabName, pEnd);
			str_append(aBuffer, "\" \"");
			pDst = aBuffer + str_length(aBuffer);
			str_escape(&pDst, Favorite.c_str(), pEnd);
			str_append(aBuffer, "\"");

			pConfigManager->WriteLine(aBuffer, ConfigDomain::TCLIENT);
		}
	}
}

static bool gs_aInitCustomList[NUMBER_OF_ASSETS_TABS] = {
	true,
};

void CMenus::AddFavoriteAsset(const char *pTab, const char *pName)
{
	AddFavoriteAsset(FavoriteAssetTabFromString(pTab), pName);
}

void CMenus::RemoveFavoriteAsset(const char *pTab, const char *pName)
{
	RemoveFavoriteAsset(FavoriteAssetTabFromString(pTab), pName);
}

void CMenus::AddFavoriteAsset(int Tab, const char *pName)
{
	if(Tab < 0 || Tab >= NUMBER_OF_ASSETS_TABS)
	{
		log_error("menus", "Invalid favorite asset tab '%d'", Tab);
		return;
	}
	if(pName[0] == '\0')
		return;

	const auto &[_, Inserted] = m_aAssetFavorites[Tab].emplace(pName);
	if(Inserted)
	{
		gs_aInitCustomList[Tab] = true;
	}
}

void CMenus::RemoveFavoriteAsset(int Tab, const char *pName)
{
	if(Tab < 0 || Tab >= NUMBER_OF_ASSETS_TABS)
	{
		log_error("menus", "Invalid favorite asset tab '%d'", Tab);
		return;
	}

	const auto FavoriteIt = m_aAssetFavorites[Tab].find(pName);
	if(FavoriteIt != m_aAssetFavorites[Tab].end())
	{
		m_aAssetFavorites[Tab].erase(FavoriteIt);
		gs_aInitCustomList[Tab] = true;
	}
}

bool CMenus::IsFavoriteAsset(int Tab, const char *pName) const
{
	return Tab >= 0 && Tab < NUMBER_OF_ASSETS_TABS && m_aAssetFavorites[Tab].contains(pName);
}

static void AssetsGetRelativePaths(int Tab, const char *pName, char *pFilePath, int FilePathSize, char *pFolderPath, int FolderPathSize, char *pAltFolderPath, int AltFolderPathSize)
{
	pFilePath[0] = '\0';
	pFolderPath[0] = '\0';
	if(pAltFolderPath != nullptr)
		pAltFolderPath[0] = '\0';

	const char *pTabFolder = FavoriteAssetTabToString(Tab);
	if(pTabFolder[0] == '\0' || pName == nullptr || pName[0] == '\0')
		return;

	if(Tab == ASSETS_TAB_AUDIO)
	{
		str_format(pFolderPath, FolderPathSize, "assets/audio/%s", pName);
		if(pAltFolderPath != nullptr)
			str_format(pAltFolderPath, AltFolderPathSize, "audio/%s", pName);
		return;
	}

	str_format(pFilePath, FilePathSize, "assets/%s/%s.png", pTabFolder, pName);
	str_format(pFolderPath, FolderPathSize, "assets/%s/%s", pTabFolder, pName);
}

bool CMenus::CanDeleteCustomAsset(int Tab, const char *pName) const
{
	if(Tab < 0 || Tab >= NUMBER_OF_ASSETS_TABS || pName == nullptr || pName[0] == '\0')
		return false;
	if(str_comp(pName, "default") == 0)
		return false;

	char aFilePath[IO_MAX_PATH_LENGTH];
	char aFolderPath[IO_MAX_PATH_LENGTH];
	char aAltFolderPath[IO_MAX_PATH_LENGTH];
	AssetsGetRelativePaths(Tab, pName, aFilePath, sizeof(aFilePath), aFolderPath, sizeof(aFolderPath), aAltFolderPath, sizeof(aAltFolderPath));

	if(aFilePath[0] != '\0' && Storage()->FileExists(aFilePath, IStorage::TYPE_SAVE))
		return true;
	if(aFolderPath[0] != '\0' && Storage()->FolderExists(aFolderPath, IStorage::TYPE_SAVE))
		return true;
	if(aAltFolderPath[0] != '\0' && Storage()->FolderExists(aAltFolderPath, IStorage::TYPE_SAVE))
		return true;
	return false;
}

struct SAssetsDeleteFolderContext
{
	IStorage *m_pStorage;
	char m_aBasePath[IO_MAX_PATH_LENGTH];
	bool m_Success = true;
	int m_Depth = 0;
};

static int AssetsDeleteFolderContents(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pContext = static_cast<SAssetsDeleteFolderContext *>(pUser);
	// Skip only "." / ".." — other dotfiles (e.g. .DS_Store) must be removed or RemoveFolder fails.
	if(pName[0] == '.' && (pName[1] == '\0' || (pName[1] == '.' && pName[2] == '\0')))
		return 0;

	char aPath[IO_MAX_PATH_LENGTH];
	str_format(aPath, sizeof(aPath), "%s/%s", pContext->m_aBasePath, pName);
	if(IsDir)
	{
		if(pContext->m_Depth >= 16)
		{
			pContext->m_Success = false;
			return 0;
		}
		SAssetsDeleteFolderContext ChildContext;
		ChildContext.m_pStorage = pContext->m_pStorage;
		ChildContext.m_Depth = pContext->m_Depth + 1;
		str_copy(ChildContext.m_aBasePath, aPath);
		pContext->m_pStorage->ListDirectory(IStorage::TYPE_SAVE, aPath, AssetsDeleteFolderContents, &ChildContext);
		if(!ChildContext.m_Success || !pContext->m_pStorage->RemoveFolder(aPath, IStorage::TYPE_SAVE))
			pContext->m_Success = false;
	}
	else if(!pContext->m_pStorage->RemoveFile(aPath, IStorage::TYPE_SAVE))
	{
		pContext->m_Success = false;
	}
	return 0;
}

static bool AssetsDeleteSavePath(IStorage *pStorage, const char *pPath, bool IsFolder)
{
	if(pPath == nullptr || pPath[0] == '\0')
		return true;

	if(IsFolder)
	{
		if(!pStorage->FolderExists(pPath, IStorage::TYPE_SAVE))
			return true;

		SAssetsDeleteFolderContext Context;
		Context.m_pStorage = pStorage;
		str_copy(Context.m_aBasePath, pPath);
		pStorage->ListDirectory(IStorage::TYPE_SAVE, pPath, AssetsDeleteFolderContents, &Context);
		if(!Context.m_Success)
			return false;
		return pStorage->RemoveFolder(pPath, IStorage::TYPE_SAVE);
	}

	if(!pStorage->FileExists(pPath, IStorage::TYPE_SAVE))
		return true;
	return pStorage->RemoveFile(pPath, IStorage::TYPE_SAVE);
}

bool CMenus::DeleteCustomAsset(int Tab, const char *pName)
{
	if(!CanDeleteCustomAsset(Tab, pName))
		return false;

	char aFilePath[IO_MAX_PATH_LENGTH];
	char aFolderPath[IO_MAX_PATH_LENGTH];
	char aAltFolderPath[IO_MAX_PATH_LENGTH];
	AssetsGetRelativePaths(Tab, pName, aFilePath, sizeof(aFilePath), aFolderPath, sizeof(aFolderPath), aAltFolderPath, sizeof(aAltFolderPath));

	// Best-effort: remove every SAVE path. Success = nothing deletable remains
	// (handles partial deletes where e.g. the png is gone but a leftover folder stays).
	AssetsDeleteSavePath(Storage(), aFilePath, false);
	AssetsDeleteSavePath(Storage(), aFolderPath, true);
	AssetsDeleteSavePath(Storage(), aAltFolderPath, true);
	return !CanDeleteCustomAsset(Tab, pName);
}

static void AssetsResetSelectedToDefault(int Tab)
{
	if(Tab == ASSETS_TAB_ENTITIES)
		str_copy(g_Config.m_ClAssetsEntities, "default");
	else if(Tab == ASSETS_TAB_GAME)
		str_copy(g_Config.m_ClAssetGame, "default");
	else if(Tab == ASSETS_TAB_EMOTICONS)
		str_copy(g_Config.m_ClAssetEmoticons, "default");
	else if(Tab == ASSETS_TAB_PARTICLES)
		str_copy(g_Config.m_ClAssetParticles, "default");
	else if(Tab == ASSETS_TAB_HUD)
		str_copy(g_Config.m_ClAssetHud, "default");
	else if(Tab == ASSETS_TAB_EXTRAS)
		str_copy(g_Config.m_ClAssetExtras, "default");
	else if(Tab == ASSETS_TAB_CURSOR)
		str_copy(g_Config.m_ClAssetCursor, "default");
	else if(Tab == ASSETS_TAB_ARROW)
		str_copy(g_Config.m_ClAssetArrow, "default");
	else if(Tab == ASSETS_TAB_AUDIO)
		str_copy(g_Config.m_SndPack, "default");
}

static bool AssetsIsCurrentlySelected(int Tab, const char *pName)
{
	if(Tab == ASSETS_TAB_ENTITIES)
		return str_comp(pName, g_Config.m_ClAssetsEntities) == 0;
	if(Tab == ASSETS_TAB_GAME)
		return str_comp(pName, g_Config.m_ClAssetGame) == 0;
	if(Tab == ASSETS_TAB_EMOTICONS)
		return str_comp(pName, g_Config.m_ClAssetEmoticons) == 0;
	if(Tab == ASSETS_TAB_PARTICLES)
		return str_comp(pName, g_Config.m_ClAssetParticles) == 0;
	if(Tab == ASSETS_TAB_HUD)
		return str_comp(pName, g_Config.m_ClAssetHud) == 0;
	if(Tab == ASSETS_TAB_EXTRAS)
		return str_comp(pName, g_Config.m_ClAssetExtras) == 0;
	if(Tab == ASSETS_TAB_CURSOR)
		return str_comp(pName, g_Config.m_ClAssetCursor) == 0;
	if(Tab == ASSETS_TAB_ARROW)
		return str_comp(pName, g_Config.m_ClAssetArrow) == 0;
	if(Tab == ASSETS_TAB_AUDIO)
		return str_comp(pName, g_Config.m_SndPack) == 0;
	return false;
}

void CMenus::PopupConfirmDeleteAsset()
{
	if(m_DeleteAssetTab < 0 || m_DeleteAssetTab >= NUMBER_OF_ASSETS_TABS || m_aDeleteAssetName[0] == '\0')
		return;

	const int Tab = m_DeleteAssetTab;
	const bool WasSelected = AssetsIsCurrentlySelected(Tab, m_aDeleteAssetName);
	if(!DeleteCustomAsset(Tab, m_aDeleteAssetName))
	{
		char aError[128 + sizeof(m_aDeleteAssetName)];
		str_format(aError, sizeof(aError), Localize("Unable to delete the asset '%s'"), m_aDeleteAssetName);
		PopupMessage(Localize("Error"), aError, Localize("Ok"));
		m_aDeleteAssetName[0] = '\0';
		m_DeleteAssetTab = -1;
		return;
	}

	RemoveFavoriteAsset(Tab, m_aDeleteAssetName);
	if(WasSelected)
		AssetsResetSelectedToDefault(Tab);

	// Drop only the deleted entry — full ClearCustomItems reloads every preview texture and causes hitch.
	RemoveCustomAssetFromList(Tab, m_aDeleteAssetName);

	if(WasSelected)
	{
		if(Tab == ASSETS_TAB_ENTITIES)
			GameClient()->m_MapImages.ChangeEntitiesPath(g_Config.m_ClAssetsEntities);
		else if(Tab == ASSETS_TAB_GAME)
			GameClient()->LoadGameSkin(g_Config.m_ClAssetGame);
		else if(Tab == ASSETS_TAB_EMOTICONS)
			GameClient()->LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
		else if(Tab == ASSETS_TAB_PARTICLES)
			GameClient()->LoadParticlesSkin(g_Config.m_ClAssetParticles);
		else if(Tab == ASSETS_TAB_HUD)
			GameClient()->LoadHudSkin(g_Config.m_ClAssetHud);
		else if(Tab == ASSETS_TAB_EXTRAS)
			GameClient()->LoadExtrasSkin(g_Config.m_ClAssetExtras);
		else if(Tab == ASSETS_TAB_CURSOR)
			GameClient()->LoadCursorAsset(g_Config.m_ClAssetCursor);
		else if(Tab == ASSETS_TAB_ARROW)
			GameClient()->LoadArrowAsset(g_Config.m_ClAssetArrow);
		else if(Tab == ASSETS_TAB_AUDIO)
			GameClient()->m_Sounds.Clear();
	}

	gs_aInitCustomList[Tab] = true;
	m_aDeleteAssetName[0] = '\0';
	m_DeleteAssetTab = -1;
}

static void AssetsUnloadEntitiesPreview(CMenus::SCustomEntities &Entity, IGraphics *pGraphics)
{
	for(int i = 0; i < MAP_IMAGE_MOD_TYPE_COUNT; ++i)
	{
		IGraphics::CTextureHandle &Tex = Entity.m_aImages[i].m_Texture;
		if(!Tex.IsValid() || Tex.IsNullTexture())
			continue;

		const int TextureId = Tex.Id();
		for(int j = i + 1; j < MAP_IMAGE_MOD_TYPE_COUNT; ++j)
		{
			if(Entity.m_aImages[j].m_Texture.IsValid() && !Entity.m_aImages[j].m_Texture.IsNullTexture() && Entity.m_aImages[j].m_Texture.Id() == TextureId)
				Entity.m_aImages[j].m_Texture.Invalidate();
		}
		if(Entity.m_RenderTexture.IsValid() && !Entity.m_RenderTexture.IsNullTexture() && Entity.m_RenderTexture.Id() == TextureId)
			Entity.m_RenderTexture.Invalidate();

		pGraphics->UnloadTexture(&Tex);
	}
	Entity.m_RenderTexture.Invalidate();
}

template<typename TName>
static void AssetsEraseNamedPreview(std::vector<TName> &vList, IGraphics *pGraphics, const char *pName, bool UnloadTexture)
{
	for(auto It = vList.begin(); It != vList.end();)
	{
		if(str_comp(It->m_aName, pName) != 0)
		{
			++It;
			continue;
		}
		if(UnloadTexture)
			pGraphics->UnloadTexture(&It->m_RenderTexture);
		It = vList.erase(It);
	}
}

void CMenus::RemoveCustomAssetFromList(int Tab, const char *pName)
{
	if(Tab == ASSETS_TAB_ENTITIES)
	{
		for(auto It = m_vEntitiesList.begin(); It != m_vEntitiesList.end();)
		{
			if(str_comp(It->m_aName, pName) != 0)
			{
				++It;
				continue;
			}
			AssetsUnloadEntitiesPreview(*It, Graphics());
			It = m_vEntitiesList.erase(It);
		}
	}
	else if(Tab == ASSETS_TAB_GAME)
		AssetsEraseNamedPreview(m_vGameList, Graphics(), pName, true);
	else if(Tab == ASSETS_TAB_EMOTICONS)
		AssetsEraseNamedPreview(m_vEmoticonList, Graphics(), pName, true);
	else if(Tab == ASSETS_TAB_PARTICLES)
		AssetsEraseNamedPreview(m_vParticlesList, Graphics(), pName, true);
	else if(Tab == ASSETS_TAB_HUD)
		AssetsEraseNamedPreview(m_vHudList, Graphics(), pName, true);
	else if(Tab == ASSETS_TAB_EXTRAS)
		AssetsEraseNamedPreview(m_vExtrasList, Graphics(), pName, true);
	else if(Tab == ASSETS_TAB_CURSOR)
		AssetsEraseNamedPreview(m_vCursorList, Graphics(), pName, true);
	else if(Tab == ASSETS_TAB_ARROW)
		AssetsEraseNamedPreview(m_vArrowList, Graphics(), pName, true);
	else if(Tab == ASSETS_TAB_AUDIO)
		AssetsEraseNamedPreview(m_vAudioPackList, Graphics(), pName, false);
}

void CMenus::MarkCustomAssetsDeletable(int Tab)
{
	auto MarkList = [this, Tab](auto &vList) {
		for(auto &Asset : vList)
			Asset.m_Deletable = CanDeleteCustomAsset(Tab, Asset.m_aName);
	};

	if(Tab == ASSETS_TAB_ENTITIES)
		MarkList(m_vEntitiesList);
	else if(Tab == ASSETS_TAB_GAME)
		MarkList(m_vGameList);
	else if(Tab == ASSETS_TAB_EMOTICONS)
		MarkList(m_vEmoticonList);
	else if(Tab == ASSETS_TAB_PARTICLES)
		MarkList(m_vParticlesList);
	else if(Tab == ASSETS_TAB_HUD)
		MarkList(m_vHudList);
	else if(Tab == ASSETS_TAB_EXTRAS)
		MarkList(m_vExtrasList);
	else if(Tab == ASSETS_TAB_CURSOR)
		MarkList(m_vCursorList);
	else if(Tab == ASSETS_TAB_ARROW)
		MarkList(m_vArrowList);
	else if(Tab == ASSETS_TAB_AUDIO)
		MarkList(m_vAudioPackList);
}

static std::vector<CMenus::SCustomEntities *> gs_vpSearchEntitiesList;
static std::vector<CMenus::SCustomGame *> gs_vpSearchGamesList;
static std::vector<CMenus::SCustomEmoticon *> gs_vpSearchEmoticonsList;
static std::vector<CMenus::SCustomParticle *> gs_vpSearchParticlesList;
static std::vector<CMenus::SCustomHud *> gs_vpSearchHudList;
static std::vector<CMenus::SCustomExtras *> gs_vpSearchExtrasList;
static std::vector<CMenus::SCustomCursor *> gs_vpSearchCursorList;
static std::vector<CMenus::SCustomArrow *> gs_vpSearchArrowList;
static std::vector<CMenus::SCustomAudioPack *> gs_vpSearchAudioPackList;

static size_t gs_aCustomListSize[NUMBER_OF_ASSETS_TABS] = {
	0,
};

static CLineInputBuffered<64> s_aFilterInputs[NUMBER_OF_ASSETS_TABS];

static int s_CurCustomTab = ASSETS_TAB_ENTITIES;

static CMenus::SCustomItem *GetCustomItem(int CurTab, size_t Index)
{
	if(CurTab == ASSETS_TAB_ENTITIES)
		return gs_vpSearchEntitiesList[Index];
	else if(CurTab == ASSETS_TAB_GAME)
		return gs_vpSearchGamesList[Index];
	else if(CurTab == ASSETS_TAB_EMOTICONS)
		return gs_vpSearchEmoticonsList[Index];
	else if(CurTab == ASSETS_TAB_PARTICLES)
		return gs_vpSearchParticlesList[Index];
	else if(CurTab == ASSETS_TAB_HUD)
		return gs_vpSearchHudList[Index];
	else if(CurTab == ASSETS_TAB_EXTRAS)
		return gs_vpSearchExtrasList[Index];
	else if(CurTab == ASSETS_TAB_CURSOR)
		return gs_vpSearchCursorList[Index];
	else if(CurTab == ASSETS_TAB_ARROW)
		return gs_vpSearchArrowList[Index];
	else if(CurTab == ASSETS_TAB_AUDIO)
		return gs_vpSearchAudioPackList[Index];
	dbg_assert_failed("Invalid CurTab: %d", CurTab);
}

template<typename TName>
static void ClearAssetList(std::vector<TName> &vList, IGraphics *pGraphics)
{
	for(TName &Asset : vList)
	{
		pGraphics->UnloadTexture(&Asset.m_RenderTexture);
	}
	vList.clear();
}

// bestclient
void CMenus::RefreshGameAssets()
{
	ClearAssetList(m_vGameList, Graphics());
	gs_aInitCustomList[ASSETS_TAB_GAME] = true;
}

void CMenus::RefreshCatalogAssetList(const char *pCategory)
{
	const int Tab = FavoriteAssetTabFromString(pCategory);
	if(Tab == ASSETS_TAB_GAME)
		RefreshGameAssets();
	else if(Tab == ASSETS_TAB_ENTITIES)
	{
		for(auto &Entity : m_vEntitiesList)
			AssetsUnloadEntitiesPreview(Entity, Graphics());
		m_vEntitiesList.clear();
	}
	else if(Tab == ASSETS_TAB_EMOTICONS)
		ClearAssetList(m_vEmoticonList, Graphics());
	else if(Tab == ASSETS_TAB_PARTICLES)
		ClearAssetList(m_vParticlesList, Graphics());
	else
		return;
	gs_aInitCustomList[Tab] = true;
}
// bestclient

void CMenus::ClearCustomItems(int CurTab)
{
	if(CurTab == ASSETS_TAB_ENTITIES)
	{
		for(auto &Entity : m_vEntitiesList)
		{
			AssetsUnloadEntitiesPreview(Entity, Graphics());
		}
		m_vEntitiesList.clear();

		// reload current entities
		GameClient()->m_MapImages.ChangeEntitiesPath(g_Config.m_ClAssetsEntities);
	}
	else if(CurTab == ASSETS_TAB_GAME)
	{
		ClearAssetList(m_vGameList, Graphics());

		// reload current game skin
		GameClient()->LoadGameSkin(g_Config.m_ClAssetGame);
	}
	else if(CurTab == ASSETS_TAB_EMOTICONS)
	{
		ClearAssetList(m_vEmoticonList, Graphics());

		// reload current emoticons skin
		GameClient()->LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
	}
	else if(CurTab == ASSETS_TAB_PARTICLES)
	{
		ClearAssetList(m_vParticlesList, Graphics());

		// reload current particles skin
		GameClient()->LoadParticlesSkin(g_Config.m_ClAssetParticles);
	}
	else if(CurTab == ASSETS_TAB_HUD)
	{
		ClearAssetList(m_vHudList, Graphics());

		// reload current hud skin
		GameClient()->LoadHudSkin(g_Config.m_ClAssetHud);
	}
	else if(CurTab == ASSETS_TAB_EXTRAS)
	{
		ClearAssetList(m_vExtrasList, Graphics());

		// reload current DDNet particles skin
		GameClient()->LoadExtrasSkin(g_Config.m_ClAssetExtras);
	}
	else if(CurTab == ASSETS_TAB_CURSOR)
	{
		ClearCursorAssetList(m_vCursorList, Graphics());
		GameClient()->LoadCursorAsset(g_Config.m_ClAssetCursor);
	}
	else if(CurTab == ASSETS_TAB_ARROW)
	{
		ClearArrowAssetList(m_vArrowList, Graphics());
		GameClient()->LoadArrowAsset(g_Config.m_ClAssetArrow);
	}
	else if(CurTab == ASSETS_TAB_AUDIO)
	{
		m_vAudioPackList.clear();
		GameClient()->m_Sounds.Clear();
	}
	else
	{
		dbg_assert_failed("Invalid CurTab: %d", CurTab);
	}
	gs_aInitCustomList[CurTab] = true;
}

template<typename TName, typename TCaller>
static void InitAssetList(std::vector<TName> &vAssetList, const char *pAssetPath, const char *pAssetName, FS_LISTDIR_CALLBACK pfnCallback, IGraphics *pGraphics, IStorage *pStorage, TCaller Caller)
{
	if(vAssetList.empty())
	{
		TName AssetItem;
		str_copy(AssetItem.m_aName, "default");
		LoadAsset(&AssetItem, pAssetName, pGraphics);
		vAssetList.push_back(AssetItem);

		// load assets
		pStorage->ListDirectory(IStorage::TYPE_ALL, pAssetPath, pfnCallback, Caller);
		std::sort(vAssetList.begin(), vAssetList.end());
	}
	if(vAssetList.size() != gs_aCustomListSize[s_CurCustomTab])
		gs_aInitCustomList[s_CurCustomTab] = true;
}

template<typename TName>
static int InitSearchList(std::vector<TName *> &vpSearchList, std::vector<TName> &vAssetList)
{
	vpSearchList.clear();
	int ListSize = vAssetList.size();
	for(int i = 0; i < ListSize; ++i)
	{
		TName *pAsset = &vAssetList[i];

		// filter quick search
		if(!s_aFilterInputs[s_CurCustomTab].IsEmpty() && !str_utf8_find_nocase(pAsset->m_aName, s_aFilterInputs[s_CurCustomTab].GetString()))
			continue;

		vpSearchList.push_back(pAsset);
	}
	return vAssetList.size();
}

void CMenus::RenderSettingsAssets(CUIRect MainView)
{
	CUIRect TabBar, CustomList, QuickSearch, DirectoryButton, ReloadButton;
	auto SortSearchList = [this](auto &vpSearchList) {
		std::sort(vpSearchList.begin(), vpSearchList.end(), [this](const auto *pLeft, const auto *pRight) {
			const bool LeftFavorite = IsFavoriteAsset(s_CurCustomTab, pLeft->m_aName);
			const bool RightFavorite = IsFavoriteAsset(s_CurCustomTab, pRight->m_aName);
			if(LeftFavorite != RightFavorite)
				return LeftFavorite;
			return str_comp(pLeft->m_aName, pRight->m_aName) < 0;
		});
	};

	// bestclient
	const bool EditorExplore = m_AssetsEditorState.m_Open && m_AssetsEditorState.m_ExploreSide >= 0;
	static bool s_CatalogOpen = false;
#if defined(CONF_PLATFORM_EMSCRIPTEN)
	constexpr bool ShowCatalog = false;
#else
	const bool ShowCatalog = !EditorExplore;
#endif
	const auto SetCatalogOpen = [&](bool Open) {
		if(auto *pActiveInput = CLineInput::GetActiveInput())
			pActiveInput->Deactivate();
		Ui()->ClosePopupMenus();
		Ui()->SetActiveItem(nullptr);
		s_CatalogOpen = Open;
	};
	MainView.HSplitTop(20.0f, &TabBar, &MainView);
	const int VisibleAssetTabs = EditorExplore ? ASSETS_TAB_AUDIO : NUMBER_OF_ASSETS_TABS;
	if(EditorExplore && s_CurCustomTab >= VisibleAssetTabs)
		s_CurCustomTab = ASSETS_TAB_ENTITIES;
	const float TabWidth = TabBar.w / (float)VisibleAssetTabs;
	// bestclient
	static CButtonContainer s_aPageTabs[NUMBER_OF_ASSETS_TABS] = {};
	const char *apTabNames[NUMBER_OF_ASSETS_TABS] = {
		Localize("Entities"),
		Localize("Game"),
		Localize("Emoticons"),
		Localize("Particles"),
		Localize("HUD"),
		Localize("Extras"),
		Localize("Cursor"),
		Localize("Arrow"),
		Localize("Audio")};

	// bestclient
	for(int Tab = ASSETS_TAB_ENTITIES; Tab < VisibleAssetTabs; ++Tab)
	{
		CUIRect Button;
		TabBar.VSplitLeft(TabWidth, &Button, &TabBar);
		const int Corners = Tab == ASSETS_TAB_ENTITIES ? IGraphics::CORNER_L : (Tab == VisibleAssetTabs - 1 ? IGraphics::CORNER_R : IGraphics::CORNER_NONE);
		const bool CatalogOpen = ShowCatalog && s_CatalogOpen;
		if(DoButton_MenuTab(&s_aPageTabs[Tab], apTabNames[Tab], !CatalogOpen && s_CurCustomTab == Tab, &Button, Corners, nullptr, nullptr, nullptr, nullptr, 4.0f))
		{
			if(CatalogOpen)
				SetCatalogOpen(false);
			s_CurCustomTab = Tab;
		}
	}
	if(ShowCatalog && s_CatalogOpen)
	{
		m_AssetCatalog.Render(*this, MainView);
		return;
	}
	// bestclient

	auto LoadStartTime = time_get_nanoseconds();
	SMenuAssetScanUser User;
	User.m_pUser = this;
	User.m_LoadedFunc = [&]() {
		if(time_get_nanoseconds() - LoadStartTime > 500ms)
			RenderLoading(Localize("Loading assets"), "", 0);
	};
	if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
	{
		if(m_vEntitiesList.empty())
		{
			SCustomEntities EntitiesItem;
			str_copy(EntitiesItem.m_aName, "default");
			LoadEntities(&EntitiesItem, &User);
			m_vEntitiesList.push_back(EntitiesItem);

			// load entities
			Storage()->ListDirectory(IStorage::TYPE_ALL, "assets/entities", EntitiesScan, &User);
			std::sort(m_vEntitiesList.begin(), m_vEntitiesList.end());
			MarkCustomAssetsDeletable(ASSETS_TAB_ENTITIES);
		}
		if(m_vEntitiesList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
	}
	else if(s_CurCustomTab == ASSETS_TAB_GAME)
	{
		const bool WasEmpty = m_vGameList.empty();
		InitAssetList(m_vGameList, "assets/game", "game", GameScan, Graphics(), Storage(), &User);
		if(WasEmpty)
			MarkCustomAssetsDeletable(ASSETS_TAB_GAME);
	}
	else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
	{
		const bool WasEmpty = m_vEmoticonList.empty();
		InitAssetList(m_vEmoticonList, "assets/emoticons", "emoticons", EmoticonsScan, Graphics(), Storage(), &User);
		if(WasEmpty)
			MarkCustomAssetsDeletable(ASSETS_TAB_EMOTICONS);
	}
	else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
	{
		const bool WasEmpty = m_vParticlesList.empty();
		InitAssetList(m_vParticlesList, "assets/particles", "particles", ParticlesScan, Graphics(), Storage(), &User);
		if(WasEmpty)
			MarkCustomAssetsDeletable(ASSETS_TAB_PARTICLES);
	}
	else if(s_CurCustomTab == ASSETS_TAB_HUD)
	{
		const bool WasEmpty = m_vHudList.empty();
		InitAssetList(m_vHudList, "assets/hud", "hud", HudScan, Graphics(), Storage(), &User);
		if(WasEmpty)
			MarkCustomAssetsDeletable(ASSETS_TAB_HUD);
	}
	else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
	{
		const bool WasEmpty = m_vExtrasList.empty();
		InitAssetList(m_vExtrasList, "assets/extras", "extras", ExtrasScan, Graphics(), Storage(), &User);
		if(WasEmpty)
			MarkCustomAssetsDeletable(ASSETS_TAB_EXTRAS);
	}
	else if(s_CurCustomTab == ASSETS_TAB_CURSOR)
	{
		if(m_vCursorList.empty())
		{
			SCustomCursor CursorItem;
			str_copy(CursorItem.m_aName, "default");
			LoadCursorPreview(&CursorItem, Graphics());
			m_vCursorList.push_back(CursorItem);

			Storage()->ListDirectory(IStorage::TYPE_ALL, "assets/cursor", CursorScan, &User);
			std::sort(m_vCursorList.begin(), m_vCursorList.end());
			MarkCustomAssetsDeletable(ASSETS_TAB_CURSOR);
		}
		if(m_vCursorList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
	}
	else if(s_CurCustomTab == ASSETS_TAB_ARROW)
	{
		const bool WasEmpty = m_vArrowList.empty();
		InitAssetList(m_vArrowList, "assets/arrow", "arrow", ArrowScan, Graphics(), Storage(), &User);
		if(WasEmpty)
			MarkCustomAssetsDeletable(ASSETS_TAB_ARROW);
	}
	else if(s_CurCustomTab == ASSETS_TAB_AUDIO)
	{
		if(m_vAudioPackList.empty())
		{
			SCustomAudioPack DefaultItem;
			str_copy(DefaultItem.m_aName, "default");
			DefaultItem.m_RenderTexture = IGraphics::CTextureHandle();
			m_vAudioPackList.push_back(DefaultItem);

			Storage()->ListDirectory(IStorage::TYPE_SAVE, "assets/audio", AudioPackScan, &User);
			std::sort(m_vAudioPackList.begin(), m_vAudioPackList.end());
			MarkCustomAssetsDeletable(ASSETS_TAB_AUDIO);
		}
		if(m_vAudioPackList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
	}
	else
	{
		dbg_assert_failed("Invalid s_CurCustomTab: %d", s_CurCustomTab);
	}

	MainView.HSplitTop(10.0f, nullptr, &MainView);

	// skin selector
	MainView.HSplitTop(MainView.h - 10.0f - ms_ButtonHeight, &CustomList, &MainView);
	if(gs_aInitCustomList[s_CurCustomTab])
	{
		int ListSize = 0;
		if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
		{
			gs_vpSearchEntitiesList.clear();
			ListSize = m_vEntitiesList.size();
			for(int i = 0; i < ListSize; ++i)
			{
				SCustomEntities *pEntity = &m_vEntitiesList[i];

				// filter quick search
				if(!s_aFilterInputs[s_CurCustomTab].IsEmpty() && !str_utf8_find_nocase(pEntity->m_aName, s_aFilterInputs[s_CurCustomTab].GetString()))
					continue;

				gs_vpSearchEntitiesList.push_back(pEntity);
			}
			SortSearchList(gs_vpSearchEntitiesList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_GAME)
		{
			ListSize = InitSearchList(gs_vpSearchGamesList, m_vGameList);
			SortSearchList(gs_vpSearchGamesList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
		{
			ListSize = InitSearchList(gs_vpSearchEmoticonsList, m_vEmoticonList);
			SortSearchList(gs_vpSearchEmoticonsList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
		{
			ListSize = InitSearchList(gs_vpSearchParticlesList, m_vParticlesList);
			SortSearchList(gs_vpSearchParticlesList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_HUD)
		{
			ListSize = InitSearchList(gs_vpSearchHudList, m_vHudList);
			SortSearchList(gs_vpSearchHudList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
		{
			ListSize = InitSearchList(gs_vpSearchExtrasList, m_vExtrasList);
			SortSearchList(gs_vpSearchExtrasList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_CURSOR)
		{
			ListSize = InitSearchList(gs_vpSearchCursorList, m_vCursorList);
			SortSearchList(gs_vpSearchCursorList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_ARROW)
		{
			ListSize = InitSearchList(gs_vpSearchArrowList, m_vArrowList);
			SortSearchList(gs_vpSearchArrowList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_AUDIO)
		{
			ListSize = InitSearchList(gs_vpSearchAudioPackList, m_vAudioPackList);
			SortSearchList(gs_vpSearchAudioPackList);
		}
		gs_aInitCustomList[s_CurCustomTab] = false;
		gs_aCustomListSize[s_CurCustomTab] = ListSize;
	}

	int OldSelected = -1;
	float Margin = 10;
	float TextureWidth = 150;
	float TextureHeight = 150;
	// bestclient
	const bool BetterPreview = g_Config.m_BcBetterPreview != 0;
	const bool BetterPreviewEntities = BetterPreview && s_CurCustomTab == ASSETS_TAB_ENTITIES;
	const bool BetterPreviewGunpacks = BetterPreview && s_CurCustomTab == ASSETS_TAB_GAME;
	// bestclient

	size_t SearchListSize = 0;

	if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
	{
		SearchListSize = gs_vpSearchEntitiesList.size();
		// bestclient
		if(BetterPreviewEntities)
		{
			TextureWidth = 200;
			TextureHeight = 200;
		}
		// bestclient
	}
	else if(s_CurCustomTab == ASSETS_TAB_GAME)
	{
		SearchListSize = gs_vpSearchGamesList.size();
		// bestclient
		if(BetterPreviewGunpacks)
		{
			TextureWidth = 170;
			TextureHeight = 210;
		}
		else
		{
			TextureHeight = 75;
		}
		// bestclient
	}
	else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
	{
		SearchListSize = gs_vpSearchEmoticonsList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
	{
		SearchListSize = gs_vpSearchParticlesList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_HUD)
	{
		SearchListSize = gs_vpSearchHudList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
	{
		SearchListSize = gs_vpSearchExtrasList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_CURSOR)
	{
		SearchListSize = gs_vpSearchCursorList.size();
		// bestclient
		TextureHeight = 64;
		TextureWidth = 64;
		// bestclient
	}
	else if(s_CurCustomTab == ASSETS_TAB_ARROW)
	{
		SearchListSize = gs_vpSearchArrowList.size();
		// bestclient
		TextureHeight = 64;
		TextureWidth = 64;
		// bestclient
	}
	else if(s_CurCustomTab == ASSETS_TAB_AUDIO)
	{
		SearchListSize = gs_vpSearchAudioPackList.size();
	}

	// bestclient
	const float ItemHeight = s_CurCustomTab == ASSETS_TAB_AUDIO ? 28.0f : (BetterPreviewGunpacks ? (TextureHeight + Margin) : (TextureHeight + 15.0f + 10.0f + Margin));
	// bestclient
	const int ItemsPerRow = s_CurCustomTab == ASSETS_TAB_AUDIO ? 1 : std::max(1, (int)(CustomList.w / (Margin + TextureWidth)));

	static CListBox s_ListBox;
	s_ListBox.DoStart(ItemHeight, SearchListSize, ItemsPerRow, 1, OldSelected, &CustomList, false);
	bool SkipSelectionBecauseDelete = false;
	for(size_t i = 0; i < SearchListSize; ++i)
	{
		SCustomItem *pItem = GetCustomItem(s_CurCustomTab, i);
		if(pItem == nullptr)
			continue;

		if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
		{
			if(str_comp(pItem->m_aName, g_Config.m_ClAssetsEntities) == 0)
				OldSelected = i;
		}
		else if(s_CurCustomTab == ASSETS_TAB_GAME)
		{
			if(str_comp(pItem->m_aName, g_Config.m_ClAssetGame) == 0)
				OldSelected = i;
		}
		else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
		{
			if(str_comp(pItem->m_aName, g_Config.m_ClAssetEmoticons) == 0)
				OldSelected = i;
		}
		else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
		{
			if(str_comp(pItem->m_aName, g_Config.m_ClAssetParticles) == 0)
				OldSelected = i;
		}
		else if(s_CurCustomTab == ASSETS_TAB_HUD)
		{
			if(str_comp(pItem->m_aName, g_Config.m_ClAssetHud) == 0)
				OldSelected = i;
		}
		else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
		{
			if(str_comp(pItem->m_aName, g_Config.m_ClAssetExtras) == 0)
				OldSelected = i;
		}
		else if(s_CurCustomTab == ASSETS_TAB_CURSOR)
		{
			if(str_comp(pItem->m_aName, g_Config.m_ClAssetCursor) == 0)
				OldSelected = i;
		}
		else if(s_CurCustomTab == ASSETS_TAB_ARROW)
		{
			if(str_comp(pItem->m_aName, g_Config.m_ClAssetArrow) == 0)
				OldSelected = i;
		}
		else if(s_CurCustomTab == ASSETS_TAB_AUDIO)
		{
			if(str_comp(pItem->m_aName, g_Config.m_SndPack) == 0)
				OldSelected = i;
		}

		const bool Favorite = IsFavoriteAsset(s_CurCustomTab, pItem->m_aName);
		const bool CanDelete = pItem->m_Deletable;
		const CListboxItem Item = s_ListBox.DoNextItem(pItem, OldSelected >= 0 && (size_t)OldSelected == i);
		CUIRect ItemRect = Item.m_Rect;
		ItemRect.Margin(Margin / 2, &ItemRect);
		if(!Item.m_Visible)
			continue;

		if(!pItem->m_PreviewLoaded)
		{
			if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
				LoadEntities(static_cast<SCustomEntities *>(pItem), &User);
			else if(s_CurCustomTab == ASSETS_TAB_GAME)
				LoadAsset(static_cast<SCustomGame *>(pItem), "game", Graphics());
		}

		CUIRect FavoriteButton, DeleteButton;
		if(s_CurCustomTab == ASSETS_TAB_AUDIO)
		{
			// Thin rows: keep both icons on one line so they don't overlap.
			CUIRect RightButtons = ItemRect;
			RightButtons.VSplitRight(20.0f, &RightButtons, &FavoriteButton);
			if(CanDelete)
				RightButtons.VSplitRight(20.0f, nullptr, &DeleteButton);
			else
				DeleteButton = {0, 0, 0, 0};
		}
		else
		{
			ItemRect.HSplitTop(20.0f, &FavoriteButton, nullptr);
			FavoriteButton.VSplitRight(20.0f, nullptr, &FavoriteButton);
			if(CanDelete)
			{
				ItemRect.HSplitBottom(20.0f, nullptr, &DeleteButton);
				DeleteButton.VSplitRight(20.0f, nullptr, &DeleteButton);
			}
			else
				DeleteButton = {0, 0, 0, 0};
		}

		if(s_CurCustomTab == ASSETS_TAB_AUDIO)
		{
			CUIRect LabelRect = ItemRect;
			LabelRect.VSplitRight(CanDelete ? 44.0f : 24.0f, &LabelRect, nullptr);
			Ui()->DoLabel(&LabelRect, pItem->m_aName, 14.0f, TEXTALIGN_ML);
		}
		// bestclient
		else if(BetterPreviewGunpacks)
		{
			BestClientBetterPreview::RenderGunpackCard(Graphics(), Ui(), pItem->m_RenderTexture, ItemRect, pItem->m_aName);
		}
		// bestclient
		else
		{
			CUIRect TextureRect;
			ItemRect.HSplitTop(15, &ItemRect, &TextureRect);
			TextureRect.HSplitTop(10, nullptr, &TextureRect);
			Ui()->DoLabel(&ItemRect, pItem->m_aName, ItemRect.h - 2, TEXTALIGN_MC);
			// bestclient
			if(BetterPreviewEntities)
			{
				const auto *pEntitiesItem = static_cast<const SCustomEntities *>(pItem);
				IGraphics::CTextureHandle Texture;
				for(int m = 0; m < MAP_IMAGE_MOD_TYPE_COUNT && !Texture.IsValid(); m++)
					Texture = pEntitiesItem->m_aImages[m].m_Texture;
				if(!Texture.IsValid())
					Texture = pItem->m_RenderTexture;

				BestClientBetterPreview::RenderEntities(Graphics(), Texture, TextureRect, TextureWidth);
			}
			else if(pItem->m_RenderTexture.IsValid())
			// bestclient
			{
				Graphics()->WrapClamp();
				Graphics()->TextureSet(pItem->m_RenderTexture);
				Graphics()->QuadsBegin();
				Graphics()->SetColor(1, 1, 1, 1);
				IGraphics::CQuadItem QuadItem(TextureRect.x + (TextureRect.w - TextureWidth) / 2, TextureRect.y + (TextureRect.h - TextureHeight) / 2, TextureWidth, TextureHeight);
				Graphics()->QuadsDrawTL(&QuadItem, 1);
				Graphics()->QuadsEnd();
				Graphics()->WrapNormal();
			}
		}

		if(CanDelete)
		{
			if(Ui()->HotItem() == pItem || Ui()->HotItem() == &pItem->m_DeleteButtonId)
			{
				TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
				TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
				const float Alpha = Ui()->HotItem() == &pItem->m_DeleteButtonId ? 0.2f : 0.0f;
				TextRender()->TextColor(ColorRGBA(0.95f, 0.35f, 0.35f, 0.8f + Alpha));
				SLabelProperties DeleteProps;
				DeleteProps.m_MaxWidth = DeleteButton.w;
				Ui()->DoLabel(&DeleteButton, FontIcon::TRASH, 12.0f, TEXTALIGN_MC, DeleteProps);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
				TextRender()->SetRenderFlags(0);
				TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
			}

			if(Ui()->DoButtonLogic(&pItem->m_DeleteButtonId, 0, &DeleteButton, BUTTONFLAG_LEFT))
			{
				SkipSelectionBecauseDelete = true;
				str_copy(m_aDeleteAssetName, pItem->m_aName);
				m_DeleteAssetTab = s_CurCustomTab;
				char aBuf[128 + sizeof(pItem->m_aName)];
				str_format(aBuf, sizeof(aBuf), Localize("Are you sure that you want to delete '%s'?"), pItem->m_aName);
				PopupConfirm(Localize("Delete asset"), aBuf, Localize("Yes"), Localize("No"), &CMenus::PopupConfirmDeleteAsset);
			}
			Ui()->DoToolTip(&pItem->m_DeleteButtonId, &DeleteButton, Localize("Delete this asset from your assets directory."));
		}

		if(DoButton_Favorite(&pItem->m_FavoriteButtonId, pItem, Favorite, &FavoriteButton))
		{
			if(Favorite)
				RemoveFavoriteAsset(s_CurCustomTab, pItem->m_aName);
			else
				AddFavoriteAsset(s_CurCustomTab, pItem->m_aName);
		}
		Ui()->DoToolTip(&pItem->m_FavoriteButtonId, &FavoriteButton,
			Favorite ? Localize("Click to remove this item from your favorites.") : Localize("Click to add this item to your favorites."));
	}

	const int NewSelected = s_ListBox.DoEnd();
	// bestclient
	const bool EditorPick = m_AssetsEditorState.m_Open && m_AssetsEditorState.m_ExploreSide >= 0;
	const bool EditorPickClicked = EditorPick && s_ListBox.WasItemSelected() && NewSelected >= 0 && !SkipSelectionBecauseDelete;
	auto ApplyAssetConfig = [this](const SCustomItem *pSelectedItem) {
		if(pSelectedItem == nullptr || pSelectedItem->m_aName[0] == '\0')
			return;
		if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
		{
			str_copy(g_Config.m_ClAssetsEntities, pSelectedItem->m_aName);
			GameClient()->m_MapImages.ChangeEntitiesPath(pSelectedItem->m_aName);
		}
		else if(s_CurCustomTab == ASSETS_TAB_GAME)
		{
			str_copy(g_Config.m_ClAssetGame, pSelectedItem->m_aName);
			GameClient()->LoadGameSkin(g_Config.m_ClAssetGame);
		}
		else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
		{
			str_copy(g_Config.m_ClAssetEmoticons, pSelectedItem->m_aName);
			GameClient()->LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
		}
		else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
		{
			str_copy(g_Config.m_ClAssetParticles, pSelectedItem->m_aName);
			GameClient()->LoadParticlesSkin(g_Config.m_ClAssetParticles);
		}
		else if(s_CurCustomTab == ASSETS_TAB_HUD)
		{
			str_copy(g_Config.m_ClAssetHud, pSelectedItem->m_aName);
			GameClient()->LoadHudSkin(g_Config.m_ClAssetHud);
		}
		else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
		{
			str_copy(g_Config.m_ClAssetExtras, pSelectedItem->m_aName);
			GameClient()->LoadExtrasSkin(g_Config.m_ClAssetExtras);
		}
		else if(s_CurCustomTab == ASSETS_TAB_CURSOR)
		{
			str_copy(g_Config.m_ClAssetCursor, pSelectedItem->m_aName);
			GameClient()->LoadCursorAsset(g_Config.m_ClAssetCursor);
		}
		else if(s_CurCustomTab == ASSETS_TAB_ARROW)
		{
			str_copy(g_Config.m_ClAssetArrow, pSelectedItem->m_aName);
			GameClient()->LoadArrowAsset(g_Config.m_ClAssetArrow);
		}
		else if(s_CurCustomTab == ASSETS_TAB_AUDIO)
		{
			str_copy(g_Config.m_SndPack, pSelectedItem->m_aName);
			GameClient()->m_Sounds.Clear();
		}
	};
	// bestclient
	if((!EditorPick && OldSelected != NewSelected && NewSelected >= 0 && !SkipSelectionBecauseDelete) || EditorPickClicked)
	{
		const SCustomItem *pSelectedItem = GetCustomItem(s_CurCustomTab, NewSelected);
		if(pSelectedItem != nullptr && pSelectedItem->m_aName[0] != '\0')
		{
			// bestclient
			if(m_AssetsEditorState.m_Open && m_AssetsEditorState.m_ExploreSide >= 0)
			{
				if(s_CurCustomTab != ASSETS_TAB_AUDIO)
					AssetsEditorAssignPickedAsset(m_AssetsEditorState.m_ExploreSide, s_CurCustomTab, pSelectedItem->m_aName);
			}
			else
				ApplyAssetConfig(pSelectedItem);
			// bestclient
		}
	}

	// Quick search
	MainView.HSplitBottom(ms_ButtonHeight, &MainView, &QuickSearch);
	// bestclient
	constexpr float EditorW = 25.0f;
	constexpr float ReloadW = 25.0f;
	constexpr float Gap = 10.0f;
	constexpr float CatalogW = 125.0f;
	constexpr float CatalogGap = 5.0f;
	const float DirectoryW = ShowCatalog ? std::clamp(QuickSearch.w * 0.25f, 90.0f, 175.0f) : 175.0f;
	const float RightClusterW = EditorW + 2.0f * Gap + DirectoryW + ReloadW;
	const bool ShowBetterPreview = s_CurCustomTab == ASSETS_TAB_ENTITIES || s_CurCustomTab == ASSETS_TAB_GAME;
	const float LeadingButtonsW = ShowBetterPreview ? 60.0f : 30.0f;
	const float SearchW = ShowCatalog ? std::clamp(QuickSearch.w - RightClusterW - LeadingButtonsW - CatalogW - CatalogGap, 55.0f, 220.0f) : 220.0f;
	QuickSearch.VSplitLeft(SearchW, &QuickSearch, &DirectoryButton);
	// bestclient
	QuickSearch.HSplitTop(5.0f, nullptr, &QuickSearch);
	if(Ui()->DoEditBox_Search(&s_aFilterInputs[s_CurCustomTab], &QuickSearch, 14.0f, !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive()))
	{
		gs_aInitCustomList[s_CurCustomTab] = true;
	}

	DirectoryButton.HSplitTop(5.0f, nullptr, &DirectoryButton);
	// bestclient
	if(ShowCatalog)
	{
		CUIRect CatalogButton;
		DirectoryButton.VSplitLeft(CatalogGap, nullptr, &DirectoryButton);
		DirectoryButton.VSplitLeft(CatalogW, &CatalogButton, &DirectoryButton);
		static CButtonContainer s_AssetsCatalogButton;
		if(DoButton_Menu(&s_AssetsCatalogButton, BcLocalize("Assets Catalog"), 0, &CatalogButton))
			SetCatalogOpen(true);
	}
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	if(ShowBetterPreview)
	{
		CUIRect ToggleRect;
		DirectoryButton.VSplitLeft(5.0f, nullptr, &DirectoryButton);
		DirectoryButton.VSplitLeft(25.0f, &ToggleRect, &DirectoryButton);
		static CButtonContainer s_BetterPreviewToggleId;
		if(DoButton_Menu(&s_BetterPreviewToggleId, g_Config.m_BcBetterPreview ? FontIcon::EYE : FontIcon::IMAGE, g_Config.m_BcBetterPreview, &ToggleRect))
			g_Config.m_BcBetterPreview ^= 1;
		Ui()->DoToolTip(&s_BetterPreviewToggleId, &ToggleRect, Localize("Toggle between composed preview and raw texture"));
	}
	if(!EditorExplore)
	{
		CUIRect RandomAssetButton;
		DirectoryButton.VSplitLeft(5.0f, nullptr, &DirectoryButton);
		DirectoryButton.VSplitLeft(25.0f, &RandomAssetButton, &DirectoryButton);
		static CButtonContainer s_RandomAssetButton;
		static const char *s_apDice[] = {FontIcon::DICE_ONE, FontIcon::DICE_TWO, FontIcon::DICE_THREE, FontIcon::DICE_FOUR, FontIcon::DICE_FIVE, FontIcon::DICE_SIX};
		static int s_CurrentDie = rand() % std::size(s_apDice);
		if(DoButton_Menu(&s_RandomAssetButton, s_apDice[s_CurrentDie], 0, &RandomAssetButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, -0.2f))
		{
			if(SearchListSize > 0)
			{
				ApplyAssetConfig(GetCustomItem(s_CurCustomTab, rand() % SearchListSize));
				s_CurrentDie = rand() % std::size(s_apDice);
			}
		}
		Ui()->DoToolTip(&s_RandomAssetButton, &RandomAssetButton, Localize("Select a random asset"));
	}
	{
		CUIRect RightCluster, AssetsEditorButton;
		DirectoryButton.VSplitRight(RightClusterW, nullptr, &RightCluster);
		RightCluster.VSplitRight(ReloadW, &RightCluster, &ReloadButton);
		RightCluster.VSplitRight(Gap, &RightCluster, nullptr);
		RightCluster.VSplitRight(DirectoryW, &RightCluster, &DirectoryButton);
		RightCluster.VSplitRight(Gap, &RightCluster, nullptr);
		AssetsEditorButton = RightCluster;
		static CButtonContainer s_AssetsEditorButton;
		if(DoButton_Menu(&s_AssetsEditorButton, FontIcon::PEN_TO_SQUARE, 0, &AssetsEditorButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, -0.2f))
		{
			m_AssetsEditorState.m_Open = true;
			m_AssetsEditorState.m_ExploreSide = -1;
		}
		Ui()->DoToolTip(&s_AssetsEditorButton, &AssetsEditorButton, Localize("Assets editor"));
	}
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	// bestclient
	static CButtonContainer s_AssetsDirId;
	if(DoButton_Menu(&s_AssetsDirId, Localize("Assets directory"), 0, &DirectoryButton))
	{
		char aBuf[IO_MAX_PATH_LENGTH];
		char aBufFull[IO_MAX_PATH_LENGTH + 7];
		if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
			str_copy(aBufFull, "assets/entities");
		else if(s_CurCustomTab == ASSETS_TAB_GAME)
			str_copy(aBufFull, "assets/game");
		else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
			str_copy(aBufFull, "assets/emoticons");
		else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
			str_copy(aBufFull, "assets/particles");
		else if(s_CurCustomTab == ASSETS_TAB_HUD)
			str_copy(aBufFull, "assets/hud");
		else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
			str_copy(aBufFull, "assets/extras");
		else if(s_CurCustomTab == ASSETS_TAB_CURSOR)
			str_copy(aBufFull, "assets/cursor");
		else if(s_CurCustomTab == ASSETS_TAB_ARROW)
			str_copy(aBufFull, "assets/arrow");
		else if(s_CurCustomTab == ASSETS_TAB_AUDIO)
			str_copy(aBufFull, "assets/audio");
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, aBufFull, aBuf, sizeof(aBuf));
		Storage()->CreateFolder("assets", IStorage::TYPE_SAVE);
		Storage()->CreateFolder(aBufFull, IStorage::TYPE_SAVE);
		Client()->ViewFile(aBuf);
	}
	Ui()->DoToolTip(&s_AssetsDirId, &DirectoryButton, Localize("Open the directory to add custom assets"));

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	static CButtonContainer s_AssetsReloadBtnId;
	if(DoButton_Menu(&s_AssetsReloadBtnId, FontIcon::ARROW_ROTATE_RIGHT, 0, &ReloadButton) || Input()->KeyPress(KEY_F5) || (Input()->KeyPress(KEY_R) && Input()->ModifierIsPressed()))
	{
		ClearCustomItems(s_CurCustomTab);
	}
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
}

void CMenus::ConchainAssetsEntities(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetsEntities) != 0)
		{
			pThis->GameClient()->m_MapImages.ChangeEntitiesPath(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetGame(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetGame) != 0)
		{
			pThis->GameClient()->LoadGameSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetParticles(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetParticles) != 0)
		{
			pThis->GameClient()->LoadParticlesSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetEmoticons(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetEmoticons) != 0)
		{
			pThis->GameClient()->LoadEmoticonsSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetHud(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetHud) != 0)
		{
			pThis->GameClient()->LoadHudSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetExtras(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetExtras) != 0)
		{
			pThis->GameClient()->LoadExtrasSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainSndPack(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	char aOldSndPack[64];
	str_copy(aOldSndPack, g_Config.m_SndPack, sizeof(aOldSndPack));
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() == 1)
	{
		if(str_comp(aOldSndPack, g_Config.m_SndPack) != 0)
			pThis->GameClient()->m_Sounds.Clear();
	}
}
