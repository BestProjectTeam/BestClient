/* Copyright © 2026 BestProject Team */
#include "browser_cache.h"

#include "version_label.h"

#include <base/net.h>
#include <base/str.h>

#include <engine/external/json-parser/json.h>

#include <cstring>
#include <string>
#include <unordered_map>

namespace
{
	struct CParsedPlayerInfo
	{
		bool m_Developer = false;
		bool m_Fake = false;
		bool m_Light = false;
		bool m_Verified = false;
		std::string m_Version;
	};

	constexpr unsigned MAX_BROWSER_PLAYERS = 5000;

	struct CParsedPlayers
	{
		std::unordered_map<std::string, std::unordered_map<std::string, CParsedPlayerInfo>> m_Players;
		unsigned m_Count = 0;
		bool m_Valid = true;
	};

	const char *GetStringField(const json_value &Json, const char *pField)
	{
		const json_value &Field = Json[pField];
		return Field.type == json_string && Field.u.string.length == std::strlen(Field.u.string.ptr) ? Field.u.string.ptr : nullptr;
	}

	bool GetBoolField(const json_value &Json, const char *pField)
	{
		const json_value &Field = Json[pField];
		return Field.type == json_boolean && Field.u.boolean != 0;
	}

	bool NormalizeServerAddress(const char *pAddress, char *pBuffer, int BufferSize)
	{
		if(!pAddress || pAddress[0] == '\0')
			return false;

		while(*pAddress != '\0' && str_isspace(*pAddress))
			++pAddress;

		char aToken[MAX_SERVER_ADDRESSES * NETADDR_MAXSTRSIZE];
		int Length = 0;
		while(pAddress[Length] != '\0' && pAddress[Length] != ',')
			++Length;
		while(Length > 0 && str_isspace(pAddress[Length - 1]))
			--Length;
		str_truncate(aToken, sizeof(aToken), pAddress, Length);
		if(aToken[0] == '\0')
			return false;

		NETADDR Addr;
		if(net_addr_from_url(&Addr, aToken, nullptr, 0) == 0 || net_addr_from_str(&Addr, aToken) == 0)
		{
			net_addr_str(&Addr, pBuffer, BufferSize, true);
			return true;
		}

		str_copy(pBuffer, aToken, BufferSize);
		return true;
	}

	void AddPlayer(CParsedPlayers &Map, const char *pServerAddress, const char *pName, bool Developer = false, bool Fake = false, const char *pVersion = nullptr, bool Light = false, bool Verified = false)
	{
		if(!Map.m_Valid || Map.m_Count >= MAX_BROWSER_PLAYERS || !pServerAddress || str_length(pServerAddress) > 128 ||
			!pName || str_length(pName) > 64 || (pVersion && str_length(pVersion) > 64))
		{
			Map.m_Valid = false;
			return;
		}
		++Map.m_Count;
		if(pName[0] == '\0')
			return;

		char aNormalizedAddress[MAX_SERVER_ADDRESSES * NETADDR_MAXSTRSIZE];
		if(!NormalizeServerAddress(pServerAddress, aNormalizedAddress, sizeof(aNormalizedAddress)))
		{
			Map.m_Valid = false;
			return;
		}

		CParsedPlayerInfo &Info = Map.m_Players[aNormalizedAddress][pName];
		Info.m_Developer = Info.m_Developer || Developer;
		Info.m_Fake = Info.m_Fake || Fake;
		Info.m_Light = Info.m_Light || Light;
		if(pVersion && pVersion[0] != '\0' && Info.m_Version.empty())
		{
			Info.m_Version = pVersion;
			Info.m_Verified = Verified;
		}
	}

	void ParsePlayerObject(CParsedPlayers &Map, const char *pServerAddress, const json_value &Player)
	{
		if(Player.type != json_object || Player.u.object.length > MAX_BROWSER_PLAYERS ||
			(Player["name"].type != json_none && !GetStringField(Player, "name")) ||
			(Player["player_name"].type != json_none && !GetStringField(Player, "player_name")))
		{
			Map.m_Valid = false;
			return;
		}
		const bool Developer = GetBoolField(Player, "developer");
		const bool Fake = GetBoolField(Player, "fake");
		const bool Light = GetBoolField(Player, "light");
		const char *pVersion = GetStringField(Player, "version");

		if(const char *pName = GetStringField(Player, "name"))
		{
			AddPlayer(Map, pServerAddress, pName, Developer, Fake, pVersion, Light, GetBoolField(Player, "verified"));
			return;
		}
		if(const char *pName = GetStringField(Player, "player_name"))
		{
			AddPlayer(Map, pServerAddress, pName, Developer, Fake, pVersion, Light, GetBoolField(Player, "verified"));
			return;
		}

		for(unsigned int i = 0; i < Player.u.object.length; ++i)
		{
			const auto &Entry = Player.u.object.values[i];
			if(Entry.value->type == json_object)
			{
				if(const char *pName = GetStringField(*Entry.value, "name"))
					AddPlayer(Map, pServerAddress, pName, GetBoolField(*Entry.value, "developer"), GetBoolField(*Entry.value, "fake"), GetStringField(*Entry.value, "version"), GetBoolField(*Entry.value, "light"), GetBoolField(*Entry.value, "verified"));
			}
			else if(Entry.value->type == json_string)
			{
				AddPlayer(Map, pServerAddress, Entry.value->u.string.ptr);
			}
			else
			{
				AddPlayer(Map, pServerAddress, Entry.name);
			}
		}
	}

	void ParsePlayersValue(CParsedPlayers &Map, const char *pServerAddress, const json_value &Players)
	{
		if(!pServerAddress || pServerAddress[0] == '\0' || (Players.type != json_array && Players.type != json_object) ||
			(Players.type == json_array && Players.u.array.length > MAX_BROWSER_PLAYERS))
		{
			Map.m_Valid = false;
			return;
		}

		if(Players.type == json_array)
		{
			for(unsigned int i = 0; Map.m_Valid && i < Players.u.array.length; ++i)
			{
				const json_value &Player = *Players.u.array.values[i];
				if(Player.type == json_string)
					AddPlayer(Map, pServerAddress, Player.u.string.ptr);
				else
					ParsePlayerObject(Map, pServerAddress, Player);
			}
		}
		else if(Players.type == json_object)
		{
			ParsePlayerObject(Map, pServerAddress, Players);
		}
	}
}

bool CBrowserCache::Load(const json_value &Json)
{
	CParsedPlayers Parsed;

	if(Json.type == json_array && Json.u.array.length <= MAX_BROWSER_PLAYERS)
	{
		for(unsigned int i = 0; i < Json.u.array.length; ++i)
		{
			const json_value &Entry = *Json.u.array.values[i];
			if(Entry.type != json_object)
				return false;
			const char *pServerAddress = GetStringField(Entry, "server_address");
			if(!pServerAddress)
				pServerAddress = GetStringField(Entry, "address");
			if(!pServerAddress)
				pServerAddress = GetStringField(Entry, "server");
			if(!pServerAddress)
				return false;

			const json_value &Players = Entry["players"];
			if(Players.type != json_none)
				ParsePlayersValue(Parsed, pServerAddress, Players);
			else if(!GetStringField(Entry, "name") && !GetStringField(Entry, "player_name"))
				return false;

			if(const char *pName = GetStringField(Entry, "name"))
				AddPlayer(Parsed, pServerAddress, pName);
			if(const char *pName = GetStringField(Entry, "player_name"))
				AddPlayer(Parsed, pServerAddress, pName);
			if(!Parsed.m_Valid)
				return false;
		}
	}
	else if(Json.type == json_object && Json.u.object.length <= MAX_BROWSER_PLAYERS)
	{
		for(unsigned int i = 0; i < Json.u.object.length; ++i)
		{
			const auto &Entry = Json.u.object.values[i];
			ParsePlayersValue(Parsed, Entry.name, *Entry.value);
			if(!Parsed.m_Valid)
				return false;
		}
	}
	else
		return false;

	m_vPlayers.clear();
	m_PlayerVersionsByServer.clear();
	m_DeveloperByServer.clear();
	m_FakeByServer.clear();
	m_LightByServer.clear();
	for(const auto &ServerEntry : Parsed.m_Players)
	{
		for(const auto &Name : ServerEntry.second)
		{
			IServerBrowser::CBestClientPlayerEntry Entry{};
			str_copy(Entry.m_aServerAddress, ServerEntry.first.c_str(), sizeof(Entry.m_aServerAddress));
			str_copy(Entry.m_aName, Name.first.c_str(), sizeof(Entry.m_aName));
			Entry.m_Developer = Name.second.m_Developer;
			Entry.m_Fake = Name.second.m_Fake;
			Entry.m_Light = Name.second.m_Light;
			auto &Version = m_PlayerVersionsByServer[ServerEntry.first][Name.first];
			Version = Name.second.m_Version.empty() ? "under" : BestClientDisplayVersion(Name.second.m_Version, Name.second.m_Verified && !Entry.m_Fake);
			Entry.m_Ego = Version == BESTCLIENT_EGO_VERSION;
			m_DeveloperByServer[ServerEntry.first][Name.first] = Name.second.m_Developer;
			m_FakeByServer[ServerEntry.first][Name.first] = Name.second.m_Fake;
			m_LightByServer[ServerEntry.first][Name.first] = Name.second.m_Light;
			m_vPlayers.push_back(Entry);
		}
	}
	return true;
}

bool CBrowserCache::HasPlayer(const char *pServerAddress, const char *pName, bool *pDeveloper, bool *pFake, bool *pLight) const
{
	if(pDeveloper)
		*pDeveloper = false;
	if(pFake)
		*pFake = false;
	if(pLight)
		*pLight = false;
	if(!pServerAddress || !pName || pServerAddress[0] == '\0' || pName[0] == '\0')
		return false;

	char aNormalizedAddress[MAX_SERVER_ADDRESSES * NETADDR_MAXSTRSIZE];
	if(!NormalizeServerAddress(pServerAddress, aNormalizedAddress, sizeof(aNormalizedAddress)))
		return false;

	const auto ServerIt = m_DeveloperByServer.find(aNormalizedAddress);
	if(ServerIt == m_DeveloperByServer.end())
		return false;

	const auto PlayerIt = ServerIt->second.find(pName);
	if(PlayerIt == ServerIt->second.end())
		return false;

	if(pDeveloper)
		*pDeveloper = PlayerIt->second;
	if(pFake)
	{
		const auto FakeServerIt = m_FakeByServer.find(aNormalizedAddress);
		if(FakeServerIt != m_FakeByServer.end())
		{
			const auto FakePlayerIt = FakeServerIt->second.find(pName);
			if(FakePlayerIt != FakeServerIt->second.end())
				*pFake = FakePlayerIt->second;
		}
	}
	if(pLight)
	{
		const auto LightServerIt = m_LightByServer.find(aNormalizedAddress);
		if(LightServerIt != m_LightByServer.end())
		{
			const auto LightPlayerIt = LightServerIt->second.find(pName);
			if(LightPlayerIt != LightServerIt->second.end())
				*pLight = LightPlayerIt->second;
		}
	}
	return true;
}

bool CBrowserCache::GetPlayerVersion(const char *pServerAddress, const char *pName, char *pVersion, int VersionSize) const
{
	if(!pVersion || VersionSize <= 0)
		return false;
	pVersion[0] = '\0';
	if(!pServerAddress || !pName || pServerAddress[0] == '\0' || pName[0] == '\0')
		return false;

	char aNormalizedAddress[MAX_SERVER_ADDRESSES * NETADDR_MAXSTRSIZE];
	if(!NormalizeServerAddress(pServerAddress, aNormalizedAddress, sizeof(aNormalizedAddress)))
		return false;

	const auto ServerIt = m_PlayerVersionsByServer.find(aNormalizedAddress);
	if(ServerIt == m_PlayerVersionsByServer.end())
		return false;

	const auto PlayerIt = ServerIt->second.find(pName);
	if(PlayerIt == ServerIt->second.end() || PlayerIt->second.empty())
		return false;

	str_copy(pVersion, PlayerIt->second.c_str(), VersionSize);
	return true;
}
