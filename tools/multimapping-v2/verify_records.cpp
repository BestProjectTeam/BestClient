#include <engine/external/json-parser/json.h>

#include <game/editor/bestclient/multimapping_room.h>

#include <cstring>
#include <iostream>
#include <memory>

int main()
{
	using Multimapping::CRoom;
	using Multimapping::SRecord;
	const auto Read = [](const char *pText, SRecord &Record) {
		const std::unique_ptr<json_value, decltype(&json_value_free)> pJson(json_parse(pText, std::strlen(pText)), &json_value_free);
		return pJson && CRoom::ReadRecord(*pJson, Record);
	};
	SRecord Patch{};
	const char *pPatch = R"({"rev":1,"member":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","seq":1,"op":{"kind":"native_patch","id":1,"patch":[{"layer":3,"x":75,"y":25,"tile":3,"before":0},{"layer":6,"x":75,"y":25,"tile":5,"before":0}]}})";
	if(!Read(pPatch, Patch) || Patch.m_Operation.m_Version != 0 || Patch.m_Operation.m_vPatch.size() != 2 || Patch.m_Operation.m_vPatch[1].m_Value.m_Tile != 5)
		return 1;
	SRecord Checkpoint{};
	const char *pCheckpoint = R"({"rev":1,"member":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","seq":1,"op":{"kind":"native_checkpoint","id":1,"name":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"}})";
	if(!Read(pCheckpoint, Checkpoint) || Checkpoint.m_Operation.m_Kind != "native_checkpoint" || Checkpoint.m_Operation.m_Version != 0)
		return 2;
	SRecord Undo{};
	const char *pUndo = R"({"rev":2,"member":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","seq":2,"op":{"kind":"native_undo","id":1,"version":1,"patch":[{"layer":1,"x":125,"y":25,"tile":0,"before":3,"before_flags":8,"before_aux":7}]}})";
	if(!Read(pUndo, Undo) || Undo.m_Operation.m_Version != 1 || Undo.m_Operation.m_vPatch[0].m_Before.m_Aux != 7)
		return 3;
	const char *pDuplicate = R"({"rev":2,"member":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","seq":2,"op":{"kind":"native_patch","id":1,"version":1,"patch":[{"layer":1,"x":125,"y":25,"tile":6,"before":0},{"layer":1,"x":125,"y":25,"tile":7,"before":0}]}})";
	SRecord Duplicate{};
	if(Read(pDuplicate, Duplicate))
		return 4;
	std::cout << "Native patch, checkpoint and undo record parsing passed\n";
	return 0;
}
