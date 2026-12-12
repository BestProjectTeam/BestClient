#include <engine/external/json-parser/json.h>

#include <game/editor/bestclient/multimapping_room.h>

#include <curl/curl.h>

#include <algorithm>
#include <cassert>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

using namespace Multimapping;
using CJson = std::unique_ptr<json_value, decltype(&json_value_free)>;
const std::string BASE = "http://127.0.0.1:17834";

class CClient
{
	const std::string m_Secret;
	int m_Sequence = 1;

	static size_t Read(char *pData, size_t Size, size_t Count, void *pUser)
	{
		auto &Out = *static_cast<std::string *>(pUser);
		const size_t Bytes = Size * Count;
		if(Bytes > 1024 * 1024 - Out.size())
			return 0;
		Out.append(pData, Bytes);
		return Bytes;
	}

	std::pair<long, std::string> Request(const std::string &Path, const char *pBody)
	{
		std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> pCurl(curl_easy_init(), curl_easy_cleanup);
		assert(pCurl);
		const std::string Url = BASE + Path;
		std::string Out;
		curl_slist *pHeaders = curl_slist_append(nullptr, ("Authorization: Bearer " + m_Secret).c_str());
		pHeaders = curl_slist_append(pHeaders, "Content-Type: application/json");
		std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> pRelease(pHeaders, curl_slist_free_all);
		curl_easy_setopt(pCurl.get(), CURLOPT_URL, Url.c_str());
		curl_easy_setopt(pCurl.get(), CURLOPT_NOPROXY, "*");
		curl_easy_setopt(pCurl.get(), CURLOPT_HTTPHEADER, pHeaders);
		curl_easy_setopt(pCurl.get(), CURLOPT_TIMEOUT_MS, 5000L);
		curl_easy_setopt(pCurl.get(), CURLOPT_WRITEFUNCTION, Read);
		curl_easy_setopt(pCurl.get(), CURLOPT_WRITEDATA, &Out);
		if(pBody)
			curl_easy_setopt(pCurl.get(), CURLOPT_POSTFIELDS, pBody);
		const auto Result = curl_easy_perform(pCurl.get());
		if(Result != CURLE_OK)
			std::cerr << curl_easy_strerror(Result) << '\n';
		assert(Result == CURLE_OK);
		long Status = 0;
		curl_easy_getinfo(pCurl.get(), CURLINFO_RESPONSE_CODE, &Status);
		return {Status, std::move(Out)};
	}

	static CJson Parse(const std::string &Data)
	{
		return CJson(json_parse(Data.data(), Data.size()), json_value_free);
	}

public:
	std::string m_Room;
	CRoom m_State;

	explicit CClient(char Digit) :
		m_Secret(32, Digit)
	{
	}

	void Create()
	{
		const auto [Code, Data] = Request("/v2/rooms", "{}");
		assert(Code == 201);
		const auto pJson = Parse(Data);
		const json_value &Room = (*pJson)["room"];
		assert(Room.type == json_string);
		m_Room.assign(Room.u.string.ptr, Room.u.string.length);
		assert(CRoom::IsToken(m_Room, 32) && m_State.ReadSnapshot((*pJson)["snapshot"], m_Sequence));
	}

	void Join(const std::string &Room)
	{
		m_Room = Room;
		const auto [Code, Data] = Request("/v2/rooms/" + m_Room + "/join", "{}");
		const auto pJson = Parse(Data);
		assert(Code == 200 && pJson && m_State.ReadSnapshot(*pJson, m_Sequence));
	}

	int Send(const SOperation &Op, long Want = 200)
	{
		const auto [Code, Data] = Request("/v2/rooms/" + m_Room + "/ops", Op.Encode(m_Sequence).c_str());
		assert(Code == Want);
		if(Code != 200)
			return 0;
		const auto pJson = Parse(Data);
		SRecord Record{};
		assert(pJson && CRoom::ReadRecord(*pJson, Record) && Record.m_Sequence == m_Sequence++);
		return Record.m_Operation.m_Id;
	}

	void Poll()
	{
		const auto [Code, Data] = Request("/v2/rooms/" + m_Room + "/events?after=" + std::to_string(m_State.m_Revision), nullptr);
		const auto pJson = Parse(Data);
		assert(Code == 200 && pJson && pJson->type == json_array && pJson->u.array.length);
		for(const auto *pRecord : pJson->u.array)
		{
			SRecord Record{};
			assert(CRoom::ReadRecord(*pRecord, Record) && m_State.Apply(Record));
		}
	}

	void LeaveAndResume()
	{
		assert(Request("/v2/rooms/" + m_Room + "/leave", "{}").first == 204);
		assert(Request("/v2/rooms/" + m_Room + "/resume?after=" + std::to_string(m_State.m_Revision), "{}").first == 204);
	}
};

void Compare(const CRoom &First, const CRoom &Second)
{
	assert(First.m_Revision == Second.m_Revision);
	assert(First.m_vGroups.size() == Second.m_vGroups.size() && First.m_vLayers.size() == Second.m_vLayers.size());
	for(const auto &Group : First.m_vGroups)
	{
		const auto *pOther = Second.Group(Group.m_Id);
		assert(pOther && Group.m_Name == pOther->m_Name && Group.m_Version == pOther->m_Version);
	}
	for(const auto &Layer : First.m_vLayers)
	{
		const auto *pOther = Second.Layer(Layer.m_Id);
		assert(pOther && Layer.m_Name == pOther->m_Name && Layer.m_Version == pOther->m_Version &&
			Layer.m_Group == pOther->m_Group && Layer.m_aTiles == pOther->m_aTiles);
	}
}

int main()
{
	assert(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
	CClient Alice('a'), Bob('b'), Late('c');
	Alice.Create();
	Bob.Join(Alice.m_Room);
	SOperation Paint;
	Paint.m_Kind = "paint";
	Paint.m_Id = 2;
	for(int i = 0; i < MAX_BATCH; ++i)
		Paint.m_vCells.push_back({i % SIDE, i / SIDE, i % 7 + 1});
	Alice.Send(Paint);
	Paint.m_vCells = {{0, 0, 7}, {63, 63, 8}};
	Bob.Send(Paint);
	SOperation Group;
	Group.m_Kind = "add_group";
	Group.m_Name = "Second";
	const int GroupId = Alice.Send(Group);
	SOperation Layer;
	Layer.m_Kind = "add_layer";
	Layer.m_Name = "Paint";
	Layer.m_Group = GroupId;
	Layer.m_Version = 1;
	Bob.Send(Layer);
	Alice.Send(Layer, 409);
	Alice.Poll();
	Bob.LeaveAndResume();
	Bob.Poll();
	Late.Join(Alice.m_Room);
	Compare(Alice.m_State, Bob.m_State);
	Compare(Alice.m_State, Late.m_State);
	assert(Alice.m_State.m_Revision == 4 && Alice.m_State.Layer(2)->m_aTiles.front() == 7 && Alice.m_State.Layer(2)->m_aTiles.back() == 8);
	curl_global_cleanup();
	std::cout << "Two native C++ replicas and late join agree at revision 4\n";
}
