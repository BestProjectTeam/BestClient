/* Copyright © 2026 BestProject Team */
#include "show_points.h"

#include "http_json.h"

#include <base/mem.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/http.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>

#include <game/client/gameclient.h>

#include <algorithm>

namespace
{
	bool IsJsonObject(const json_value *pValue)
	{
		return pValue && pValue != &json_value_none && pValue->type == json_object;
	}

	CShowPoints::EProvider LegitProviderFromGameType(const char *pGameType)
	{
		if(!pGameType || !pGameType[0])
			return CShowPoints::EProvider::None;
		if(str_find_nocase(pGameType, "ddrace") != nullptr)
			return CShowPoints::EProvider::LegitDdrace;
		if(str_find_nocase(pGameType, "gores") != nullptr)
			return CShowPoints::EProvider::LegitGores;
		return CShowPoints::EProvider::None;
	}

	bool ParsePoints(CShowPoints::EProvider Provider, const json_value *pRoot, int *pPoints)
	{
		if(!IsJsonObject(pRoot) || !pPoints)
			return false;

		if(Provider == CShowPoints::EProvider::Ego ||
			Provider == CShowPoints::EProvider::LegitGores ||
			Provider == CShowPoints::EProvider::LegitDdrace)
		{
			const json_value *pPointsVal = json_object_get(pRoot, "points");
			if(pPointsVal == &json_value_none)
				return false;
			if(pPointsVal->type == json_integer)
			{
				*pPoints = (int)pPointsVal->u.integer;
				return true;
			}
			if(pPointsVal->type == json_double)
			{
				*pPoints = (int)pPointsVal->u.dbl;
				return true;
			}
			return false;
		}

		const json_value *pPointsObj = json_object_get(pRoot, "points");
		if(!IsJsonObject(pPointsObj))
			return false;

		const json_value *pPointsVal = json_object_get(pPointsObj, "points");
		if(pPointsVal == &json_value_none)
			return false;
		if(pPointsVal->type == json_integer)
		{
			*pPoints = (int)pPointsVal->u.integer;
			return true;
		}
		if(pPointsVal->type == json_double)
		{
			*pPoints = (int)pPointsVal->u.dbl;
			return true;
		}
		return false;
	}
}

bool CShowPoints::Enabled() const
{
	return g_Config.m_BcShowPointsInTab != 0;
}

int CShowPoints::ProviderIndex(EProvider Provider)
{
	switch(Provider)
	{
	case EProvider::Ego:
		return 1;
	case EProvider::LegitGores:
		return 2;
	case EProvider::LegitDdrace:
		return 3;
	case EProvider::None:
	case EProvider::Ddnet:
		return 0;
	}
	return 0;
}

const char *CShowPoints::CurrentCommunityId() const
{
	m_aCommunityIdBuf[0] = '\0';

	const CServerInfo &ServerInfo = Client()->ServerInfo();

	if(ServerInfo.m_aCommunityId[0] != '\0')
	{
		str_copy(m_aCommunityIdBuf, ServerInfo.m_aCommunityId, sizeof(m_aCommunityIdBuf));
		return m_aCommunityIdBuf;
	}

	if(GameClient()->m_ConnectServerInfo.has_value() && GameClient()->m_ConnectServerInfo->m_aCommunityId[0] != '\0')
	{
		str_copy(m_aCommunityIdBuf, GameClient()->m_ConnectServerInfo->m_aCommunityId, sizeof(m_aCommunityIdBuf));
		return m_aCommunityIdBuf;
	}

	const IServerBrowser::CServerEntry *pEntry = ServerBrowser()->Find(Client()->ServerAddress());
	if(pEntry && pEntry->m_Info.m_aCommunityId[0] != '\0')
	{
		str_copy(m_aCommunityIdBuf, pEntry->m_Info.m_aCommunityId, sizeof(m_aCommunityIdBuf));
		return m_aCommunityIdBuf;
	}

	return m_aCommunityIdBuf;
}

CShowPoints::EProvider CShowPoints::CurrentProvider() const
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return EProvider::None;

	const CServerInfo &ServerInfo = Client()->ServerInfo();
	const IServerBrowser::CServerEntry *pEntry = ServerBrowser()->Find(Client()->ServerAddress());
	const char *pCommunityId = CurrentCommunityId();
	if(pCommunityId[0] != '\0')
	{
		if(str_comp_nocase(pCommunityId, IServerBrowser::COMMUNITY_DDNET) == 0)
			return EProvider::Ddnet;
		if(str_comp_nocase(pCommunityId, "ego") == 0)
			return EProvider::Ego;
	}

	if(str_find_nocase(ServerInfo.m_aName, "EGO |") ||
		str_find_nocase(ServerInfo.m_aName, "eternal-gores") ||
		str_find_nocase(ServerInfo.m_aName, "eternal gores"))
	{
		return EProvider::Ego;
	}

	const bool IsLegit = str_comp_nocase(pCommunityId, "legit") == 0 ||
			     str_find_nocase(ServerInfo.m_aName, "Legit Network") != nullptr;
	if(IsLegit)
	{
		EProvider Provider = LegitProviderFromGameType(ServerInfo.m_aGameType);
		if(Provider != EProvider::None)
			return Provider;

		if(GameClient()->m_ConnectServerInfo.has_value())
		{
			Provider = LegitProviderFromGameType(GameClient()->m_ConnectServerInfo->m_aGameType);
			if(Provider != EProvider::None)
				return Provider;
		}

		if(pEntry)
		{
			Provider = LegitProviderFromGameType(pEntry->m_Info.m_aGameType);
			if(Provider != EProvider::None)
				return Provider;
		}

		Provider = LegitProviderFromGameType(GameClient()->m_GameInfo.m_aGameType);
		if(Provider != EProvider::None)
			return Provider;

		if(str_find_nocase(ServerInfo.m_aName, "Gores") != nullptr)
			return EProvider::LegitGores;
	}

	return EProvider::None;
}

bool CShowPoints::ActiveOnCurrentServer() const
{
	return Enabled() && CurrentProvider() != EProvider::None;
}

bool CShowPoints::IsCacheFresh(const SCacheEntry &Entry) const
{
	const int64_t AgeMs = (time_get() - Entry.m_FetchedAt) * 1000 / time_freq();
	if(Entry.m_Failed)
		return AgeMs < FAILURE_TTL_MS;
	return AgeMs < SUCCESS_TTL_MS;
}

bool CShowPoints::IsQueuedOrInFlight(const std::string &Name) const
{
	for(const std::string &Queued : m_Queue)
	{
		if(Queued == Name)
			return true;
	}
	return std::ranges::any_of(m_vInFlight, [&Name](const SInFlight &InFlight) { return InFlight.m_Name == Name; });
}

bool CShowPoints::TryGetPoints(const char *pName, int *pPoints) const
{
	if(!pName || !pName[0] || !pPoints)
		return false;

	const EProvider Provider = CurrentProvider();
	if(Provider == EProvider::None)
		return false;

	const auto &Cache = m_aCache[ProviderIndex(Provider)];
	const auto It = Cache.find(pName);
	if(It == Cache.end())
		return false;
	if(!IsCacheFresh(It->second) || It->second.m_Failed || !It->second.m_HasPoints)
		return false;

	*pPoints = It->second.m_Points;
	return true;
}

void CShowPoints::RequestPoints(const char *pName)
{
	if(!pName || !pName[0] || !Enabled())
		return;

	const EProvider Provider = CurrentProvider();
	if(Provider == EProvider::None)
		return;

	const auto &Cache = m_aCache[ProviderIndex(Provider)];
	const auto It = Cache.find(pName);
	if(It != Cache.end() && IsCacheFresh(It->second))
		return;

	if(IsQueuedOrInFlight(pName))
		return;

	if((int)m_Queue.size() >= MAX_QUEUE)
		return;

	m_Queue.emplace_back(pName);
}

void CShowPoints::ClearPending()
{
	for(SInFlight &InFlight : m_vInFlight)
	{
		if(InFlight.m_pTask)
			InFlight.m_pTask->Abort();
	}
	m_vInFlight.clear();
	m_Queue.clear();
}

void CShowPoints::OnReset()
{
	ClearPending();
}

void CShowPoints::OnStateChange(int NewState, int OldState)
{
	(void)OldState;
	if(NewState == IClient::STATE_OFFLINE || NewState == IClient::STATE_QUITTING || NewState == IClient::STATE_RESTARTING)
	{
		ClearPending();
		m_LastProvider = EProvider::None;
	}
}

void CShowPoints::StartRequest(const std::string &Name, EProvider Provider)
{
	char aUrl[512];
	if(Provider == EProvider::Ego)
	{
		char aEscaped[256];
		EscapeUrl(aEscaped, sizeof(aEscaped), Name.c_str());
		str_format(aUrl, sizeof(aUrl), "https://eternal-gores.com/api/profiles/by-nick/%s", aEscaped);
	}
	else if(Provider == EProvider::LegitGores || Provider == EProvider::LegitDdrace)
	{
		char aEscaped[256];
		EscapeUrl(aEscaped, sizeof(aEscaped), Name.c_str());
		str_format(aUrl, sizeof(aUrl), "https://legit.tw/api_points.php?name=%s&mode=%s", aEscaped, Provider == EProvider::LegitDdrace ? "ddrace" : "gores");
	}
	else
	{
		char aEscaped[256];
		EscapeUrl(aEscaped, sizeof(aEscaped), Name.c_str());
		str_format(aUrl, sizeof(aUrl), "https://ru.ddnet.org/players/?json2=%s", aEscaped);
	}

	std::shared_ptr<IHttpRequest> pReq = HttpGet(aUrl);
	pReq->MaxResponseSize(4 * 1024 * 1024);
	pReq->Timeout(CTimeout{8000, 0, 500, 5});
	pReq->LogProgress(HTTPLOG::SENSITIVE);
	pReq->FailOnErrorStatus(false);

	SInFlight Job;
	Job.m_Name = Name;
	Job.m_Provider = Provider;
	Job.m_pTask = std::move(pReq);
	Http()->Run(Job.m_pTask);
	m_vInFlight.push_back(std::move(Job));
}

void CShowPoints::ProcessInFlight()
{
	for(size_t i = 0; i < m_vInFlight.size();)
	{
		SInFlight &Job = m_vInFlight[i];
		if(!Job.m_pTask || !Job.m_pTask->Done())
		{
			++i;
			continue;
		}

		SCacheEntry Entry;
		Entry.m_FetchedAt = time_get();

		if(Job.m_pTask->State() == EHttpState::DONE && Job.m_pTask->StatusCode() == 200)
		{
			json_value *pRoot = BestClient::ParseHttpJson(*Job.m_pTask, 32 * 1024 * 1024);
			int Points = 0;
			if(pRoot && ParsePoints(Job.m_Provider, pRoot, &Points))
			{
				Entry.m_HasPoints = true;
				Entry.m_Points = Points;
			}
			else
			{
				Entry.m_Failed = true;
			}
			if(pRoot)
				json_value_free(pRoot);
		}
		else
		{
			Entry.m_Failed = true;
		}

		m_aCache[ProviderIndex(Job.m_Provider)][Job.m_Name] = Entry;
		m_vInFlight.erase(m_vInFlight.begin() + i);
	}
}

void CShowPoints::PumpQueue()
{
	const EProvider Provider = CurrentProvider();
	if(Provider == EProvider::None)
	{
		ClearPending();
		m_LastProvider = EProvider::None;
		return;
	}

	if(m_LastProvider != EProvider::None && m_LastProvider != Provider)
		ClearPending();
	m_LastProvider = Provider;

	while((int)m_vInFlight.size() < MAX_CONCURRENT && !m_Queue.empty())
	{
		const std::string Name = std::move(m_Queue.front());
		m_Queue.pop_front();

		const auto &Cache = m_aCache[ProviderIndex(Provider)];
		const auto It = Cache.find(Name);
		if(It != Cache.end() && IsCacheFresh(It->second))
			continue;
		if(IsQueuedOrInFlight(Name))
			continue;

		StartRequest(Name, Provider);
	}
}

void CShowPoints::OnUpdate()
{
	if(!Enabled())
	{
		ClearPending();
		return;
	}

	if(m_vInFlight.empty() && !GameClient()->m_Scoreboard.IsActive())
		return;

	if(CurrentProvider() == EProvider::None)
	{
		ClearPending();
		m_LastProvider = EProvider::None;
		return;
	}

	ProcessInFlight();

	if(GameClient()->m_Scoreboard.IsActive())
		PumpQueue();
}
