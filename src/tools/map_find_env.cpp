#include <base/logger.h>
#include <base/os.h>
#include <base/str.h>

#include <engine/map.h>
#include <engine/storage.h>

#include <game/mapitems.h>

// bestclient
#include <vector>
// bestclient

static constexpr const char *const TOOL_NAME = "map_find_env";

class CEnvelopedQuad
{
public:
	int m_GroupId;
	int m_LayerId;
	int m_TilePosX;
	int m_TilePosY;
};

static bool GetLayerGroupIds(IMap *pMap, const int LayerNumber, int &GroupId, int &LayerRelativeId)
{
	int Start, Num;
	pMap->GetType(MAPITEMTYPE_GROUP, &Start, &Num);

	for(int i = 0; i < Num; i++)
	{
		CMapItemGroup *pItem = (CMapItemGroup *)pMap->GetItem(Start + i);
		if(LayerNumber >= pItem->m_StartLayer && LayerNumber <= pItem->m_StartLayer + pItem->m_NumLayers)
		{
			GroupId = i;
			LayerRelativeId = LayerNumber - pItem->m_StartLayer - 1;
			return true;
		}
	}

	return false;
}

static int FxToTilePos(const int FxPos)
{
	return std::floor(fx2f(FxPos) / 32);
}

// bestclient
static void GetEnvelopedQuads(const CQuad *pQuads, const int NumQuads, const int EnvId, const int GroupId, const int LayerId, std::vector<CEnvelopedQuad> &vEnvQuads)
{ // bestclient
	for(int i = 0; i < NumQuads; i++)
	{
		if(pQuads[i].m_PosEnv != EnvId && pQuads[i].m_ColorEnv != EnvId)
			continue;

		// bestclient
		vEnvQuads.push_back({GroupId, LayerId, FxToTilePos(pQuads[i].m_aPoints[4].x), FxToTilePos(pQuads[i].m_aPoints[4].y)});
	}
}

static void PrintEnvelopedQuads(const std::vector<CEnvelopedQuad> &vEnvQuads, const int EnvId)
{
	if(vEnvQuads.empty()) // bestclient
	{
		log_info(TOOL_NAME, "No quads found with env number #%d", EnvId + 1);
		return;
	}

	// bestclient
	log_info(TOOL_NAME, "Found %" PRIzu " quads with env number #%d:", vEnvQuads.size(), EnvId + 1);
	const int Digits = (int)std::log10(vEnvQuads.size()) + 1;
	for(size_t i = 0; i < vEnvQuads.size(); i++)
		log_info(TOOL_NAME, "%*" PRIzu ". Group: #%d - Layer: #%d - Pos: %d,%d", Digits, i + 1, vEnvQuads[i].m_GroupId, vEnvQuads[i].m_LayerId, vEnvQuads[i].m_TilePosX, vEnvQuads[i].m_TilePosY);
	// bestclient
}

static bool FindEnv(const char aFilename[64], const int EnvId)
{
	std::unique_ptr<IStorage> pStorage = CreateLocalStorage();
	if(!pStorage)
	{
		log_error(TOOL_NAME, "Error creating local storage");
		return false;
	}

	std::shared_ptr<IMap> pMap = CreateMap();
	if(!pMap->Load(pStorage.get(), aFilename, IStorage::TYPE_ABSOLUTE))
	{
		log_error(TOOL_NAME, "Unable to open map '%s'", aFilename);
		return false;
	}

	// bestclient
	int LayersStart, LayersCount;
	pMap->GetType(MAPITEMTYPE_LAYER, &LayersStart, &LayersCount);
	std::vector<CEnvelopedQuad> vEnvQuads;
	// bestclient

	for(int i = 0; i < LayersCount; i++)
	{
		// bestclient
		const int ItemSize = pMap->GetItemSize(LayersStart + i);
		const auto *pQuadLayer = static_cast<const CMapItemLayerQuads *>(pMap->GetItem(LayersStart + i));
		if(ItemSize < (int)sizeof(CMapItemLayer))
			return false;
		if(pQuadLayer->m_Layer.m_Type != LAYERTYPE_QUADS)
			continue;
		if(ItemSize < (int)(sizeof(*pQuadLayer) - sizeof(pQuadLayer->m_aName)) || pQuadLayer->m_NumQuads < 0)
			return false;
		if(pQuadLayer->m_NumQuads == 0)
			continue;
		const auto *pQuads = static_cast<const CQuad *>(pMap->GetDataSwapped(pQuadLayer->m_Data));
		if(!pQuads || pQuadLayer->m_NumQuads > pMap->GetDataSize(pQuadLayer->m_Data) / (int)sizeof(CQuad))
			return false;
		// bestclient

		int GroupId = 0, LayerRelativeId = 0;
		if(!GetLayerGroupIds(pMap.get(), i + 1, GroupId, LayerRelativeId))
			return false;

		// bestclient
		GetEnvelopedQuads(pQuads, pQuadLayer->m_NumQuads, EnvId, GroupId, LayerRelativeId, vEnvQuads);
	}

	PrintEnvelopedQuads(vEnvQuads, EnvId);
	// bestclient

	return true;
}

int main(int argc, const char **argv)
{
	CCmdlineFix CmdlineFix(&argc, &argv);
	log_set_global_logger_default();

	if(argc < 3)
	{
		log_error(TOOL_NAME, "Invalid arguments");
		log_error(TOOL_NAME, "Usage: %s <input_map> <env_number>", argc > 0 ? argv[0] : TOOL_NAME);
		log_error(TOOL_NAME, "Note: returned quads positions are relative to their layers");

		return -1;
	}

	char aFilename[64];
	str_copy(aFilename, argv[1]);
	int EnvId = str_toint(argv[2]) - 1;
	log_info(TOOL_NAME, "input_map='%s'; env_number='#%d';", aFilename, EnvId + 1);

	return FindEnv(aFilename, EnvId);
}
