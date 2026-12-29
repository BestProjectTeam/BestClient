#include "multimapping_session.h"

#include <base/hash_ctxt.h>
#include <base/log.h>
#include <base/math.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/sound.h>
#include <engine/textrender.h>

#include <game/client/lineinput.h>
#include <game/editor/editor.h>
#include <game/editor/editor_actions.h>
#include <game/editor/mapitems.h>
#include <game/editor/mapitems/envelope.h>
#include <game/editor/mapitems/image.h>
#include <game/editor/mapitems/layer_quads.h>
#include <game/editor/mapitems/layer_sounds.h>
#include <game/editor/mapitems/layer_speedup.h>
#include <game/editor/mapitems/layer_switch.h>
#include <game/editor/mapitems/layer_tele.h>
#include <game/editor/mapitems/layer_tiles.h>
#include <game/editor/mapitems/layer_tune.h>
#include <game/editor/mapitems/sound.h>
#include <game/localization.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>

using namespace MultiMappingProtocol;

static const uint8_t s_aAuthKeyObfuscated[32] = {
	0x1e,
	0x2f,
	0x3b,
	0x37,
	0x3b,
	0x2b,
	0x3e,
	0x2b,
	0x6b,
	0x78,
	0x7e,
	0x7a,
	0x6e,
	0x6b,
	0x7b,
	0x6b,
	0x29,
	0x3f,
	0x2b,
	0x3d,
	0x3f,
	0x2b,
	0x4b,
	0x7b,
	0x7b,
	0x3c,
	0x3d,
	0x3e,
	0x3f,
	0x60,
	0x62,
	0x63,
};
static constexpr uint8_t AUTH_XOR_KEY = 0x5A;

static void DeobfuscateKey(uint8_t *pOut)
{
	for(int i = 0; i < 32; i++)
		pOut[i] = s_aAuthKeyObfuscated[i] ^ AUTH_XOR_KEY;
}

void CMultiMappingSession::OnInit(CEditor *pEditor)
{
	CEditorComponent::OnInit(pEditor);
}

void CMultiMappingSession::PushLog(const char *pText)
{
	// shift entries down, newest at index 0
	for(int i = LOG_CAPACITY - 1; i > 0; i--)
		m_aLog[i] = m_aLog[i - 1];
	str_copy(m_aLog[0].m_aText, pText);
	if(m_LogCount < LOG_CAPACITY)
		m_LogCount++;
}

void CMultiMappingSession::SanitizeMapName(const char *pIn, char *pOut, int OutSize)
{
	// Defense against path traversal: a malicious peer fully controls this
	// string. Strip any directory component and keep only a safe basename,
	// then force a .map extension so the result can only ever be a map file
	// inside maps/. Never trust the wire value for filesystem paths.
	const char *pBase = pIn;
	for(const char *p = pIn; *p; p++)
	{
		if(*p == '/' || *p == '\\')
			pBase = p + 1;
	}

	int Len = 0;
	char aClean[128];
	for(const char *p = pBase; *p && Len < (int)sizeof(aClean) - 1; p++)
	{
		char c = *p;
		bool Ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
		// reject "." sequences that could form ".." traversal
		if(c == '.' && (p == pBase || p[1] == '.' || p[1] == '\0'))
			Ok = false;
		if(Ok)
			aClean[Len++] = c;
	}
	aClean[Len] = '\0';

	if(Len == 0)
		str_copy(aClean, "unnamed");

	// strip existing extension and force .map
	char aNoExt[128];
	fs_split_file_extension(aClean, aNoExt, sizeof(aNoExt));
	if(aNoExt[0] == '\0')
		str_copy(aNoExt, "unnamed");
	str_format(pOut, OutSize, "%s.map", aNoExt);
}

void CMultiMappingSession::OnReset()
{
	InvalidateLayerCache();
	if(!m_ApplyingRemote && !m_OwnerLoadingMap)
	{
		if(m_State == STATE_LIVE && m_IsCreator)
			return;
		Disconnect();
	}
}

void CMultiMappingSession::OnUpdate()
{
	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcMultiMappingEnabled)
	{
		if(m_Socket)
			Disconnect();
		return;
	}

	if(m_State == STATE_IDLE || m_State == STATE_ERROR)
		return;

	if(m_Socket == nullptr)
		return;

	if(m_State == STATE_CONNECTING && m_ConnectStartTime != 0)
	{
		const int ConnectResult = net_tcp_connect_poll(m_Socket);
		if(ConnectResult > 0)
		{
			m_ConnectStartTime = 0;
			SendHello();
		}
		else if(ConnectResult < 0 || time_get() - m_ConnectStartTime >= 5 * time_freq())
		{
			CloseSocket();
			str_copy(m_aErrorMsg, "Failed to connect");
			m_State = STATE_ERROR;
		}
		return;
	}

	int64_t Now = time_get();
	int64_t Freq = time_freq();

	// Cursor sync at ~30 Hz РІР‚вЂќ only while actively mapping, so the partner's
	// cursor disappears when we open a dialog / picker / extra editor.
	if(m_State == STATE_LIVE && m_LastLocalActivity == ACTIVITY_MAPPING && Now - m_LastCursorSendTime > Freq / 30)
	{
		SendCursor(Editor()->m_MouseWorldNoParaPos.x, Editor()->m_MouseWorldNoParaPos.y);
		m_LastCursorSendTime = Now;
	}

	// Flush batched tile edits
	if(IsLive())
	{
		FlushEdits();
		FeedEdits();
	}

	// Drain outbound TCP buffer non-blocking
	DrainSendBuf();
}

// fixed per-slot palette РІР‚вЂќ shared knowledge baked into every client build, so
// only the 1-byte slot id needs to travel over the wire, never RGB.
static const ColorRGBA s_aMultiMappingSlotColors[MultiMappingProtocol::MAX_MULTIMAPPING_PLAYERS] = {
	ColorRGBA(0.20f, 0.80f, 1.00f, 0.85f), // 0: cyan
	ColorRGBA(1.00f, 0.55f, 0.10f, 0.85f), // 1: orange
	ColorRGBA(1.00f, 0.25f, 0.75f, 0.85f), // 2: pink
	ColorRGBA(0.35f, 0.90f, 0.25f, 0.85f), // 3: green
};

void CMultiMappingSession::OnRender(CUIRect View)
{
	if(m_State != STATE_LIVE)
		return;

	std::shared_ptr<CLayerGroup> pGameGroup;
	for(const auto &pGroup : Editor()->Map()->m_vpGroups)
	{
		if(pGroup->m_GameGroup)
		{
			pGameGroup = pGroup;
			break;
		}
	}
	if(!pGameGroup)
		return;

	float aPoints[4];
	pGameGroup->Mapping(aPoints);
	float WorldWidth = aPoints[2] - aPoints[0];
	float WorldHeight = aPoints[3] - aPoints[1];
	if(WorldWidth <= 0.0f || WorldHeight <= 0.0f)
		return;

	const CUIRect *pScreen = Ui()->Screen();

	for(int Slot = 0; Slot < MultiMappingProtocol::MAX_MULTIMAPPING_PLAYERS; Slot++)
	{
		if(Slot == m_LocalSlot)
			continue;
		const SPeer &Peer = m_aPeers[Slot];
		if(!Peer.m_Connected || !Peer.m_HasCursor)
			continue;

		float ScreenX = (Peer.m_CursorX - aPoints[0]) / WorldWidth * pScreen->w;
		float ScreenY = (Peer.m_CursorY - aPoints[1]) / WorldHeight * pScreen->h;

		if(ScreenX < View.x || ScreenX > View.x + View.w || ScreenY < View.y || ScreenY > View.y + View.h)
			continue;

		const ColorRGBA &Color = s_aMultiMappingSlotColors[Slot];

		Graphics()->WrapClamp();
		Graphics()->TextureSet(Editor()->m_aCursorTextures[CEditor::CURSOR_NORMAL]);
		Graphics()->QuadsBegin();
		Graphics()->SetColor(Color.r, Color.g, Color.b, Color.a);
		IGraphics::CQuadItem QuadItem(ScreenX, ScreenY, 16.0f, 16.0f);
		Graphics()->QuadsDrawTL(&QuadItem, 1);
		Graphics()->QuadsEnd();
		Graphics()->WrapNormal();

		if(Peer.m_aNickname[0])
		{
			CUIRect LabelRect;
			LabelRect.x = ScreenX + 12.0f;
			LabelRect.y = ScreenY - 2.0f;
			LabelRect.w = 120.0f;
			LabelRect.h = 12.0f;
			TextRender()->TextColor(Color.r, Color.g, Color.b, 1.0f);
			Ui()->DoLabel(&LabelRect, Peer.m_aNickname, 8.0f, TEXTALIGN_ML);
			TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
		}
	}
}

void CMultiMappingSession::Connect(const char *pRoomCode, bool Create)
{
	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcMultiMappingEnabled)
	{
		str_copy(m_aErrorMsg, BcLocalize("MultiMapping is disabled in privacy settings"));
		m_State = STATE_ERROR;
		return;
	}
	Disconnect();
	m_IsCreator = Create;
	m_MapReady = Create;
	m_ParticipantCount = 0;
	m_aErrorMsg[0] = '\0';
	m_vRecvBuf.clear();
	m_RecvBufLen = 0;
	m_LastHeartbeatTime = time_get();
	m_LastCursorSendTime = time_get();
	m_LocalSlot = 0;
	for(auto &Peer : m_aPeers)
		Peer = SPeer();
	m_vPendingLateJoinTargets.clear();
	m_PendingMapTransferTarget = 0xFF;
	str_copy(m_aLocalNickname, g_Config.m_PlayerName, sizeof(m_aLocalNickname));
	str_utf8_fix_truncation(m_aLocalNickname); // str_copy truncates by raw byte count, which can cut a multi-byte UTF-8 character in half

	if(pRoomCode)
		str_copy(m_aRoomCode, pRoomCode, sizeof(m_aRoomCode));
	else
		m_aRoomCode[0] = '\0';

	NETADDR Addr;
	mem_zero(&Addr, sizeof(Addr));
	{
		static const uint8_t s_aEnc[] = {0x7a, 0x72, 0x78, 0x65, 0x79, 0x78, 0x65, 0x79, 0x7b, 0x7a, 0x65, 0x7a, 0x79, 0x7e, 0x71, 0x7e, 0x7e, 0x7e, 0x7e};
		char aAddr[32];
		for(int i = 0; i < (int)sizeof(s_aEnc); i++)
			aAddr[i] = s_aEnc[i] ^ 0x4B;
		aAddr[sizeof(s_aEnc)] = '\0';
		if(net_addr_from_str(&Addr, aAddr) != 0)
		{
			str_copy(m_aErrorMsg, "Invalid server address");
			m_State = STATE_ERROR;
			return;
		}
	}
	m_ServerAddr = Addr;

	OpenSocket();
	if(m_Socket == nullptr)
	{
		str_copy(m_aErrorMsg, "Failed to connect");
		m_State = STATE_ERROR;
		return;
	}
	m_State = STATE_CONNECTING;
	m_ConnectStartTime = time_get();
	m_LastServerPacketTime = time_get();
}

void CMultiMappingSession::Disconnect()
{
	if(m_State >= STATE_CONNECTING)
		SendGoodbye();
	CloseSocket();
	m_State = STATE_IDLE;
	for(auto &Peer : m_aPeers)
		Peer = SPeer();
	m_LastLocalActivity = ACTIVITY_MAPPING;
	m_RemoteDisconnected = false;
	m_LogCount = 0;
	m_ParticipantCount = 0;
	m_RecvBufLen = 0;
	m_vRecvBuf.clear();
	m_TileBatches.clear();
	m_vQuadBatch.clear();
	m_vPendingLateJoinTargets.clear();
	m_PendingMapTransferTarget = 0xFF;
}

void CMultiMappingSession::OpenSocket()
{
	NETADDR Bind;
	mem_zero(&Bind, sizeof(Bind));
	Bind.type = NETTYPE_IPV4;
	Bind.port = 0;
	m_Socket = net_tcp_create(Bind);
	if(m_Socket == nullptr)
		return;
	// Editing traffic is a stream of small latency-sensitive messages; Nagle
	// held them back behind the delayed-ACK timer, which on a high-RTT link
	// showed up as blocks taking hundreds of ms to appear for everyone else.
	net_tcp_set_nodelay(m_Socket);
	net_tcp_connect_non_blocking(m_Socket, m_ServerAddr);
}

void CMultiMappingSession::CloseSocket(bool PreserveEdits)
{
	if(m_Socket != nullptr)
	{
		net_tcp_close(m_Socket);
		m_Socket = nullptr;
	}
	m_vSendBufPrio.clear();
	m_SendBufPrioOffset = 0;
	m_SendBufPrioFrameEnd = 0;
	m_vSendBuf.clear();
	m_SendBufOffset = 0;
	m_SendBufFrameEnd = 0;
	if(PreserveEdits)
		return;
	m_Revision = m_LastRemoteRevision = 0;
	m_pRequestedHistory = nullptr;
	m_pRequestedAction.reset();
	m_HistorySteps = 0;
	m_HistoryRequested = m_ExecutingHistory = m_EndHistory = m_RemoteEvent = false;
	m_PendingEdits.clear();
	m_PendingBytes = m_SentEdits = m_StructuralEdits = 0;
	m_RecvOffset = 0;
	m_MapReady = m_Replaying = m_ResendMap = false;
	m_vEnvelopes.clear();
	m_vEnvelopeOrder.clear();
	m_MapTransferActive = m_PendingMapTransfer = false;
	m_EnvDirty = m_LocalTestingActive = false;
	m_LastPingSentTime = m_LastPingTime = 0;
	m_PingMs = -1;
	m_TileBatches.clear();
	m_vQuadBatch.clear();
	m_vPendingLateJoinTargets.clear();
	std::vector<uint8_t>().swap(m_vMapTransferBuf);
	InvalidateLayerCache();
	m_MapSendActive = false;
	m_MapSendOffset = 0;
	m_vMapSendBuf.clear();
	m_vMapSendBuf.shrink_to_fit();
}

void CMultiMappingSession::Fail(const char *pReason, bool PreserveEdits)
{
	str_copy(m_aErrorMsg, pReason);
	PushLog(m_aErrorMsg);
	m_State = STATE_ERROR;
	CloseSocket(PreserveEdits);
}

void CMultiMappingSession::SendFrame(const std::vector<uint8_t> &vPayload)
{
	const uint8_t Type = vPayload[4];
	if(Type >= PACKET_QUAD_ADD && Type <= PACKET_QUAD_POINT_PROP && !(Type == PACKET_QUAD_PROP && vPayload[18] == (int)EQuadProp::ORDER))
	{
		if(!IsLive() || m_ApplyingRemote)
			return;
		if(!m_TileBatches.empty() || m_vQuadBatch.size() + vPayload.size() + 2 > 16384 ||
			(!m_vQuadBatch.empty() && m_vQuadBatch[12] != Type))
			FlushEdits();
		if(m_vQuadBatch.empty())
			WriteHeader(m_vQuadBatch, PACKET_QUAD_BATCH);
		WriteU16(m_vQuadBatch, (uint16_t)vPayload.size());
		WriteBytes(m_vQuadBatch, vPayload.data(), (int)vPayload.size());
		return;
	}
	FlushEdits();
	QueueFrame(vPayload);
}

void CMultiMappingSession::QueueFrame(const std::vector<uint8_t> &vPayload)
{
	const uint8_t Type = vPayload[4];
	if(!m_Socket)
		return;
	if(IsEdit(Type))
	{
		if(!IsLive() || m_ApplyingRemote)
			return;
		if(vPayload.size() > 32 * 1024 * 1024 || m_PendingBytes + vPayload.size() > 64 * 1024 * 1024 || m_PendingEdits.size() >= 65536)
		{
			Fail("Unacknowledged edit limit reached");
			return;
		}
		if(!ValidateEdit(vPayload))
		{
			Fail("Invalid local edit", true);
			return;
		}
		m_PendingEdits.push_back({m_Revision, vPayload});
		m_PendingBytes += vPayload.size();
		m_StructuralEdits += ChangesIndices(vPayload);
		return;
	}
	if(vPayload.size() > 32 * 1024 * 1024 || m_vSendBuf.size() - m_SendBufOffset + vPayload.size() + 4 > 64 * 1024 * 1024)
	{
		Fail("Send buffer overflow");
		return;
	}
	uint32_t Size = (uint32_t)vPayload.size();
	m_vSendBuf.push_back((Size >> 24) & 0xFF);
	m_vSendBuf.push_back((Size >> 16) & 0xFF);
	m_vSendBuf.push_back((Size >> 8) & 0xFF);
	m_vSendBuf.push_back(Size & 0xFF);
	m_vSendBuf.insert(m_vSendBuf.end(), vPayload.begin(), vPayload.end());
}

void CMultiMappingSession::FeedEdits()
{
	while(m_SentEdits < m_PendingEdits.size() && m_vSendBuf.size() - m_SendBufOffset < 512 * 1024)
	{
		const auto &vData = m_PendingEdits[m_SentEdits++].m_vPayload;
		WriteU32(m_vSendBuf, (uint32_t)vData.size() + 8);
		WriteBytes(m_vSendBuf, vData.data(), (int)vData.size());
		WriteU64(m_vSendBuf, m_Revision);
	}
	if(m_SentEdits != m_PendingEdits.size())
		return;
	if(m_EndHistory)
	{
		m_EndHistory = false;
		std::vector<uint8_t> v;
		WriteHeader(v, PACKET_HISTORY_END);
		QueueFrame(v);
	}
	if(m_pRequestedHistory && !m_HistoryRequested && m_PendingEdits.empty() && !m_EnvDirty && !Editor()->Input()->KeyIsPressed(KEY_MOUSE_1))
	{
		m_HistoryRequested = true;
		std::vector<uint8_t> v;
		WriteHeader(v, PACKET_HISTORY_BEGIN);
		QueueFrame(v);
	}
}

bool CMultiMappingSession::RequestHistory(CEditorHistory *pHistory, bool Undo)
{
	if(!IsLive() || m_ExecutingHistory)
		return false;
	if(!m_pRequestedHistory)
	{
		m_pRequestedHistory = pHistory;
		m_pRequestedAction = Undo ? pHistory->m_vpUndoActions.back() : pHistory->m_vpRedoActions.back();
	}
	if(m_pRequestedHistory != pHistory || (m_HistorySteps && (m_HistorySteps > 0) != Undo))
		PushLog("Undo/Redo already pending");
	else if(std::abs(m_HistorySteps) < (int)(Undo ? pHistory->m_vpUndoActions.size() : pHistory->m_vpRedoActions.size()))
		m_HistorySteps += Undo ? 1 : -1;
	return true;
}

void CMultiMappingSession::RunHistory()
{
	auto *pMap = Editor()->Map();
	auto *pHistory = m_pRequestedHistory;
	const int Steps = m_HistorySteps;
	const bool Undo = Steps > 0;
	const auto pAction = m_pRequestedAction.lock();
	m_pRequestedAction.reset();
	m_pRequestedHistory = nullptr;
	m_HistorySteps = 0;
	m_HistoryRequested = false;
	m_EndHistory = true;
	if(!pAction || (pHistory != &pMap->m_EditorHistory && pHistory != &pMap->m_EnvelopeEditorHistory && pHistory != &pMap->m_ServerSettingsHistory))
	{
		PushLog("Undo/Redo skipped: history changed");
		return;
	}
	const auto &Actions = Undo ? pHistory->m_vpUndoActions : pHistory->m_vpRedoActions;
	if(Actions.empty() || Actions.back() != pAction || !m_PendingEdits.empty() || m_EnvDirty || Editor()->Input()->KeyIsPressed(KEY_MOUSE_1))
	{
		PushLog("Undo/Redo skipped: edits in progress");
		return;
	}
	bool Modified = false;
	m_ExecutingHistory = true;
	for(int i = 0; i < std::abs(Steps) && IsLive() && !Actions.empty(); ++i)
	{
		Modified |= Undo ? pHistory->Undo() : pHistory->Redo();
	}
	m_ExecutingHistory = false;
	if(Modified)
		pMap->OnModify();
	if(m_EnvDirty && IsLive())
	{
		m_EnvDirty = false;
		TriggerEnvelopeResync();
	}
	FlushEdits();
}

template<typename F>
static void FilterHistory(CEditorHistory &History, F Keep)
{
	for(auto *pStack : {&History.m_vpUndoActions, &History.m_vpRedoActions})
		for(const auto &pAction : *pStack)
			if(!pAction->m_HistoryConflict && !Keep(pAction.get()))
				pAction->m_HistoryConflict = true;
}

void CMultiMappingSession::ExcludeTiles(CLayerTiles *pLayer, int X, int Y, int Count)
{
	auto Remove = [=](auto &Changes) {
		auto Row = Changes.find(Y);
		if(Row == Changes.end())
			return;
		auto &Line = Row->second;
		Line.erase(Line.lower_bound(X), Line.lower_bound(X + Count));
		if(Line.empty())
			Changes.erase(Row);
	};
	auto *pMap = Editor()->Map();
	Remove(pLayer->m_TilesHistory);
	if(pLayer == pMap->m_pTeleLayer.get())
		Remove(pMap->m_pTeleLayer->m_History);
	else if(pLayer == pMap->m_pSpeedupLayer.get())
		Remove(pMap->m_pSpeedupLayer->m_History);
	else if(pLayer == pMap->m_pSwitchLayer.get())
		Remove(pMap->m_pSwitchLayer->m_History);
	else if(pLayer == pMap->m_pTuneLayer.get())
		Remove(pMap->m_pTuneLayer->m_History);
	auto Keep = [&](auto &&Self, IEditorAction *pAction) -> bool {
		if(auto *pBulk = dynamic_cast<CEditorActionBulk *>(pAction))
		{
			auto &v = pBulk->m_vpActions;
			v.erase(std::remove_if(v.begin(), v.end(), [&](const auto &p) { return !Self(Self, p.get()); }), v.end());
			return !v.empty();
		}
		if(auto *pBrush = dynamic_cast<CEditorBrushDrawAction *>(pAction))
		{
			auto &v = pBrush->m_vTileChanges;
			for(auto &Pair : v)
				if(Pair.first.lock().get() == pLayer)
					Remove(Pair.second);
			v.erase(std::remove_if(v.begin(), v.end(), [](const auto &Pair) { return Pair.second.empty(); }), v.end());
			if(pLayer == pMap->m_pTeleLayer.get())
				Remove(pBrush->m_TeleTileChanges);
			else if(pLayer == pMap->m_pSpeedupLayer.get())
				Remove(pBrush->m_SpeedupTileChanges);
			else if(pLayer == pMap->m_pSwitchLayer.get())
				Remove(pBrush->m_SwitchTileChanges);
			else if(pLayer == pMap->m_pTuneLayer.get())
				Remove(pBrush->m_TuneTileChanges);
			return !pBrush->IsEmpty();
		}
		if(auto *pTiles = dynamic_cast<CEditorActionTileChanges *>(pAction))
		{
			if(pTiles->m_pLayer.get() == pLayer)
				Remove(pTiles->m_Changes);
			return !pTiles->m_Changes.empty();
		}
		return true;
	};
	FilterHistory(pMap->m_EditorHistory, [&](auto *pAction) { return Keep(Keep, pAction); });
}

void CMultiMappingSession::InvalidateHistory(std::span<const uint8_t> Edit)
{
	const uint8_t *pData = Edit.data();
	auto *pMap = Editor()->Map();
	const int Type = pData[4];
	if(Type == PACKET_QUAD_BATCH || Type == PACKET_EDITOR_SETTINGS || Type == PACKET_MAP_NEW)
		return;
	const int Index = IndexAt(pData + 6);
	if(IsSetting(Type))
	{
		auto &History = pMap->m_ServerSettingsHistory;
		for(auto *pStack : {&History.m_vpUndoActions, &History.m_vpRedoActions})
		{
			for(auto It = pStack->rbegin(); It != pStack->rend(); ++It)
			{
				auto *pCommand = dynamic_cast<CEditorCommandAction *>(It->get());
				if(pCommand && pCommand->m_Type == CEditorCommandAction::EType::EDIT)
				{
					if(Type == PACKET_SETTING_EDIT && pCommand->m_CommandIndex != Index)
						continue;
					if(Type != PACKET_SETTING_EDIT)
					{
						uint8_t aEdit[10] = {};
						aEdit[4] = PACKET_SETTING_EDIT;
						SetIndex(aEdit + 6, pCommand->m_CommandIndex);
						if(RemapEdit(aEdit, Edit, true))
						{
							pCommand->m_CommandIndex = IndexAt(aEdit + 6);
							continue;
						}
					}
				}
				pStack->erase(pStack->begin(), It.base());
				break;
			}
		}
		return;
	}
	const bool Envelope = IsEnvelope(Type);
	const bool References = Type == PACKET_QUAD_DEL || Type == PACKET_QUAD_ADD || Type == PACKET_STRUCT_ADD_SOUND_SOURCE || Type == PACKET_STRUCT_DEL_SOUND_SOURCE ||
				(Type == PACKET_QUAD_PROP && (pData[18] == (int)EQuadProp::ORDER || pData[18] == (int)EQuadProp::POS_ENV || pData[18] == (int)EQuadProp::COLOR_ENV)) ||
				(Type == PACKET_STRUCT_EDIT_SOUND_SOURCE && (pData[18] == (int)ESoundProp::POS_ENV || pData[18] == (int)ESoundProp::SOUND_ENV)) ||
				(Type == PACKET_STRUCT_LAYER_PROP && pData[14] == (int)ETilesProp::COLOR_ENV) || Type == PACKET_STRUCT_DEL_LAYER || Type == PACKET_STRUCT_DEL_GROUP;
	if(Envelope || References)
	{
		auto &History = pMap->m_EnvelopeEditorHistory;
		for(auto *pStack : {&History.m_vpUndoActions, &History.m_vpRedoActions})
		{
			for(auto It = pStack->rbegin(); It != pStack->rend(); ++It)
			{
				auto Keep = [&](auto &&Self, IEditorAction *pAction) -> bool {
					if(auto *pBulk = dynamic_cast<CEditorActionBulk *>(pAction))
						return std::all_of(pBulk->m_vpActions.begin(), pBulk->m_vpActions.end(), [&](const auto &p) { return Self(Self, p.get()); });
					int *pIndex = nullptr;
					if(auto *pPointTime = dynamic_cast<CEditorActionEnvelopeEditPointTime *>(pAction))
						pIndex = &pPointTime->m_EnvelopeIndex;
					else if(auto *pPoint = dynamic_cast<CEditorActionEnvelopeEditPoint *>(pAction))
						pIndex = &pPoint->m_EnvelopeIndex;
					else if(auto *pAddPoint = dynamic_cast<CEditorActionAddEnvelopePoint *>(pAction))
						pIndex = &pAddPoint->m_EnvelopeIndex;
					else if(auto *pDeletePoint = dynamic_cast<CEditorActionDeleteEnvelopePoint *>(pAction))
						pIndex = &pDeletePoint->m_EnvelopeIndex;
					else if(auto *pPointValue = dynamic_cast<CEditorActionEditEnvelopePointValue *>(pAction))
						pIndex = &pPointValue->m_EnvelopeIndex;
					else if(auto *pEnvelopeEdit = dynamic_cast<CEditorActionEnvelopeEdit *>(pAction))
					{
						if(pEnvelopeEdit->m_EditType == CEditorActionEnvelopeEdit::EEditType::ORDER)
							return References;
						pIndex = &pEnvelopeEdit->m_EnvelopeIndex;
					}
					if(!pIndex || References)
						return pIndex != nullptr;
					if(Type == PACKET_ENVELOPE)
						return *pIndex != Index;
					uint8_t aEdit[10] = {};
					aEdit[4] = PACKET_ENVELOPE;
					SetIndex(aEdit + 6, *pIndex);
					if(!RemapEdit(aEdit, Edit, true))
						return false;
					*pIndex = IndexAt(aEdit + 6);
					return true;
				};
				if(!Keep(Keep, It->get()))
				{
					pStack->erase(pStack->begin(), It.base());
					break;
				}
			}
		}
	}
	if(Type == PACKET_ENVELOPE)
		return;
	const bool GroupOnly = Type == PACKET_GROUP_PROP || Type == PACKET_STRUCT_RENAME_GROUP || Type == PACKET_STRUCT_ADD_GROUP || Type == PACKET_STRUCT_DEL_GROUP;
	const bool LayerEdit = Type == PACKET_TILE_EDIT || Type == PACKET_SHIFT || (Type >= PACKET_QUAD_ADD && Type <= PACKET_LAYER_FLAGS) ||
			       (Type >= PACKET_STRUCT_SET_SOUND && Type <= PACKET_STRUCT_EDIT_SOUND_SOURCE) || Type == PACKET_STRUCT_LAYER_PROP || Type == PACKET_STRUCT_SET_IMAGE ||
			       Type == PACKET_STRUCT_RENAME_LAYER || Type == PACKET_STRUCT_ADD_LAYER || Type == PACKET_STRUCT_DEL_LAYER;
	const int Layer = LayerEdit ? IndexAt(pData + 10) : -1;
	const bool Tiles = Type == PACKET_TILE_EDIT || Type == PACKET_SHIFT;
	auto Keep = [&](auto &&Self, IEditorAction *pAction) -> bool {
		if(auto *pBulk = dynamic_cast<CEditorActionBulk *>(pAction))
			return std::all_of(pBulk->m_vpActions.begin(), pBulk->m_vpActions.end(), [&](const auto &p) { return Self(Self, p.get()); });
		if(dynamic_cast<CEditorBrushDrawAction *>(pAction) || dynamic_cast<CEditorActionTileChanges *>(pAction))
			return Type != PACKET_SHIFT;
		if(auto *pGroup = dynamic_cast<CEditorActionGroup *>(pAction))
			return Envelope || ((GroupOnly || LayerEdit) && pGroup->m_GroupIndex != Index);
		if(auto *pGroup = dynamic_cast<CEditorActionEditGroupProp *>(pAction))
			return Type != PACKET_GROUP_PROP || pGroup->m_GroupIndex != Index || (int)pGroup->m_Prop != pData[10];
		if(auto *pLayer = dynamic_cast<CEditorActionLayerBase *>(pAction))
		{
			if(auto *pProp = dynamic_cast<CEditorActionEditLayerTilesProp *>(pLayer))
			{
				if(Envelope)
					return pProp->m_Prop != ETilesProp::COLOR_ENV;
				if(Tiles && (pProp->m_Prop == ETilesProp::WIDTH || pProp->m_Prop == ETilesProp::HEIGHT))
					return false;
				if(Tiles && pProp->m_Prop != ETilesProp::SHIFT)
					return true;
			}
			if(Envelope)
				return dynamic_cast<CEditorActionEditQuadPointProp *>(pLayer) == nullptr;
			return !LayerEdit || pLayer->m_GroupIndex != Index || pLayer->m_LayerIndex != Layer;
		}
		return Envelope || !(GroupOnly || LayerEdit || Type == PACKET_LAYER_MOVE);
	};
	FilterHistory(pMap->m_EditorHistory, [&](auto *pAction) { return Keep(Keep, pAction); });
}

void CMultiMappingSession::ReceiveEdit(const uint8_t *pData, int Size, bool Structural)
{
	m_LastRemoteRevision = m_Revision;
	if(m_PendingEdits.empty() || (!Structural && !m_StructuralEdits))
	{
		HandleMessage(pData, Size);
		return;
	}
	std::vector<uint8_t> vRemote(pData, pData + Size);
	if(Structural)
		m_SentEdits = 0;
	for(auto It = m_PendingEdits.begin(); It != m_PendingEdits.end() && !vRemote.empty();)
	{
		auto &vLocal = It->m_vPayload;
		const size_t OldSize = vLocal.size();
		const bool LocalStructure = ChangesIndices(vLocal);
		RebaseEdits(vLocal, vRemote);
		m_PendingBytes -= OldSize - vLocal.size();
		if(vLocal.empty())
		{
			m_StructuralEdits -= LocalStructure;
			It = m_PendingEdits.erase(It);
		}
		else
			++It;
	}
	if(!vRemote.empty())
		HandleMessage(vRemote.data(), (int)vRemote.size());
}

void CMultiMappingSession::SendFramePrio(const std::vector<uint8_t> &vPayload)
{
	if(m_Socket == nullptr)
		return;
	// Cursor updates are produced at 30 Hz regardless of how fast the link
	// drains, so on a congested connection this queue would grow without bound.
	// They're superseded by the next one anyway: once a backlog builds, drop
	// the new sample rather than queueing it (ping/pong/heartbeat frames are
	// tiny and rare enough that this cap never affects them in practice).
	if(vPayload[4] == PACKET_CURSOR && m_vSendBufPrio.size() > (size_t)m_SendBufPrioOffset + 1024)
		return;
	uint32_t Size = (uint32_t)vPayload.size();
	m_vSendBufPrio.push_back((Size >> 24) & 0xFF);
	m_vSendBufPrio.push_back((Size >> 16) & 0xFF);
	m_vSendBufPrio.push_back((Size >> 8) & 0xFF);
	m_vSendBufPrio.push_back(Size & 0xFF);
	m_vSendBufPrio.insert(m_vSendBufPrio.end(), vPayload.begin(), vPayload.end());
}

// Sends as much of vBuf as the socket accepts right now. Returns true when the
// queue is left exactly at a frame boundary, i.e. it is safe to start writing
// the other queue into the shared TCP stream; false when a frame is still half
// written (or the connection died — check m_Socket).
bool CMultiMappingSession::DrainQueue(std::vector<uint8_t> &vBuf, int &Offset, int &FrameEnd)
{
	const bool FinishFrame = Offset != FrameEnd && !m_vSendBufPrio.empty() && &vBuf == &m_vSendBuf;
	const int End = FinishFrame ? FrameEnd : (int)vBuf.size();
	const int Limit = minimum(End, Offset + 128 * 1024);
	while(Offset < Limit)
	{
		int Sent = net_tcp_send(m_Socket, vBuf.data() + Offset, Limit - Offset);
		if(Sent > 0)
		{
			Offset += Sent;
			// Keep FrameEnd on the end of the frame that Offset now sits inside,
			// walking over any frames the kernel accepted whole.
			while(FrameEnd < Offset && FrameEnd + 4 <= (int)vBuf.size())
			{
				uint32_t Size = ((uint32_t)vBuf[FrameEnd] << 24) | ((uint32_t)vBuf[FrameEnd + 1] << 16) |
						((uint32_t)vBuf[FrameEnd + 2] << 8) | (uint32_t)vBuf[FrameEnd + 3];
				FrameEnd += 4 + (int)Size;
			}
			continue;
		}
		if(Sent < 0 && net_would_block())
			break;
		str_copy(m_aErrorMsg, "Connection lost");
		m_State = STATE_ERROR;
		CloseSocket();
		return false;
	}

	if(Offset >= (int)vBuf.size())
	{
		vBuf.clear();
		Offset = 0;
		FrameEnd = 0;
		return true;
	}
	if(Offset >= 256 * 1024 && Offset >= (int)vBuf.size() / 2)
	{
		vBuf.erase(vBuf.begin(), vBuf.begin() + Offset);
		FrameEnd -= Offset;
		Offset = 0;
	}
	return Offset == FrameEnd;
}

void CMultiMappingSession::DrainSendBuf()
{
	if(m_Socket == nullptr)
		return;

	// Both queues feed one TCP stream, so a queue may only be switched away
	// from at a frame boundary. The old code drained the priority queue and
	// then unconditionally started on the normal queue — as soon as a partial
	// send happened (which is exactly what a congested/high-latency link does)
	// tile-edit bytes got spliced into the middle of a half-sent cursor frame.
	// The relay then read the payload as a length prefix, saw a nonsense frame
	// size and dropped the connection: the "connection lost every minute with
	// 500+ ping" reports.
	if(!m_vSendBuf.empty() && m_SendBufOffset != m_SendBufFrameEnd)
	{
		// normal queue was left mid-frame — it has to finish first
		if(!DrainQueue(m_vSendBuf, m_SendBufOffset, m_SendBufFrameEnd) || m_Socket == nullptr)
			return;
	}

	if(!m_vSendBufPrio.empty())
	{
		if(!DrainQueue(m_vSendBufPrio, m_SendBufPrioOffset, m_SendBufPrioFrameEnd) || m_Socket == nullptr)
			return;
	}

	if(!m_vSendBuf.empty())
		DrainQueue(m_vSendBuf, m_SendBufOffset, m_SendBufFrameEnd);
}

void CMultiMappingSession::SendHello()
{
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_HELLO);
	WriteU16(vPacket, 100); // client build
	WriteU8(vPacket, m_IsCreator ? 1 : 0);
	int CodeLen = str_length(m_aRoomCode);
	WriteString(vPacket, m_aRoomCode, CodeLen);
	int NickLen = minimum(str_length(m_aLocalNickname), MAX_NICKNAME_LEN);
	WriteU8(vPacket, static_cast<uint8_t>(NickLen));
	WriteBytes(vPacket, reinterpret_cast<const uint8_t *>(m_aLocalNickname), NickLen);
	WriteU64(vPacket, static_cast<uint64_t>(time(nullptr)));
	AppendAuth(vPacket);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendHeartbeat()
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_HEARTBEAT);
	// Priority queue: the heartbeat is what keeps the relay from treating us as
	// stale, so it must not queue behind a multi-megabyte map transfer.
	SendFramePrio(vPacket);
}

void CMultiMappingSession::SendCursor(float WorldX, float WorldY)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_CURSOR);
	WriteS32(vPacket, static_cast<int32_t>(WorldX * 1000.0f));
	WriteS32(vPacket, static_cast<int32_t>(WorldY * 1000.0f));
	SendFramePrio(vPacket);
}

void CMultiMappingSession::FlushEdits()
{
	auto Batches = std::exchange(m_TileBatches, {});
	for(const auto &Entry : Batches)
	{
		if(!Entry.second.Data().empty())
			QueueFrame(Entry.second.Data());
	}
	if(!m_vQuadBatch.empty())
	{
		QueueFrame(m_vQuadBatch);
		m_vQuadBatch.clear();
	}
}

void CMultiMappingSession::SendGoodbye()
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_GOODBYE);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendPing()
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_PING);
	m_LastPingSentTime = time_get();
	WriteU64(vPacket, m_LastPingSentTime);
	SendFramePrio(vPacket);
}

void CMultiMappingSession::AppendAuth(std::vector<uint8_t> &vPacket) const
{
	uint8_t aKey[32];
	DeobfuscateKey(aKey);

	uint8_t aKeyPad[64];
	memset(aKeyPad, 0, 64);
	memcpy(aKeyPad, aKey, 32);

	uint8_t aIpad[64], aOpad[64];
	for(int i = 0; i < 64; i++)
	{
		aIpad[i] = aKeyPad[i] ^ 0x36;
		aOpad[i] = aKeyPad[i] ^ 0x5c;
	}

	SHA256_CTX Ctx;
	sha256_init(&Ctx);
	sha256_update(&Ctx, aIpad, 64);
	sha256_update(&Ctx, vPacket.data(), vPacket.size());
	SHA256_DIGEST Inner = sha256_finish(&Ctx);

	sha256_init(&Ctx);
	sha256_update(&Ctx, aOpad, 64);
	sha256_update(&Ctx, Inner.data, 32);
	SHA256_DIGEST Hmac = sha256_finish(&Ctx);

	WriteBytes(vPacket, Hmac.data, 32);
}

void CMultiMappingSession::ProcessNetwork()
{
	if(m_Socket == nullptr)
		return;

	if(m_RecvOffset && m_RecvOffset >= m_RecvBufLen / 2)
	{
		m_RecvBufLen -= m_RecvOffset;
		memmove(m_vRecvBuf.data(), m_vRecvBuf.data() + m_RecvOffset, m_RecvBufLen);
		m_RecvOffset = 0;
	}
	const int ChunkSize = 64 * 1024;
	const int MaxBytesPerTick = 512 * 1024;
	int TotalRead = 0;
	bool NeedMore = m_RecvBufLen - m_RecvOffset < 4;
	if(!NeedMore)
	{
		CPacketReader Prefix(m_vRecvBuf.data() + m_RecvOffset, 4);
		NeedMore = Prefix.ReadU32() > (uint32_t)(m_RecvBufLen - m_RecvOffset - 4);
	}
	while(NeedMore && TotalRead < MaxBytesPerTick)
	{
		if((int)m_vRecvBuf.size() < m_RecvBufLen + ChunkSize)
			m_vRecvBuf.resize(m_RecvBufLen + ChunkSize);
		int Bytes = net_tcp_recv(m_Socket, m_vRecvBuf.data() + m_RecvBufLen, ChunkSize);
		if(Bytes > 0)
		{
			m_RecvBufLen += Bytes;
			TotalRead += Bytes;
			if(Bytes < ChunkSize)
				break; // socket drained
			continue;
		}
		if(Bytes == 0)
		{
			str_copy(m_aErrorMsg, "Connection closed");
			m_State = STATE_ERROR;
			CloseSocket();
			return;
		}
		if(!net_would_block())
		{
			Fail("Receive failed");
			return;
		}
		break;
	}

	int Offset = m_RecvOffset;
	const int64_t Deadline = time_get() + time_freq() / 500;
	while(Offset + 4 <= m_RecvBufLen && (Offset == m_RecvOffset || time_get() < Deadline))
	{
		uint32_t MsgLen = (static_cast<uint32_t>(m_vRecvBuf[Offset]) << 24) |
				  (static_cast<uint32_t>(m_vRecvBuf[Offset + 1]) << 16) |
				  (static_cast<uint32_t>(m_vRecvBuf[Offset + 2]) << 8) |
				  static_cast<uint32_t>(m_vRecvBuf[Offset + 3]);
		if(MsgLen < MULTIMAPPING_HEADER_SIZE || MsgLen > 32 * 1024 * 1024 + 15)
		{
			Fail("Invalid packet size");
			return;
		}
		if(Offset + 4 + (int)MsgLen > m_RecvBufLen)
			break; // wait for more data
		const auto *pMessage = m_vRecvBuf.data() + Offset + 4;
		if(IsLive() && Editor()->m_ActiveExtraEditor == CEditor::EXTRAEDITOR_ENVELOPES && Editor()->Input()->KeyIsPressed(KEY_MOUSE_1) &&
			(pMessage[4] == PACKET_MAP_END || (pMessage[4] == PACKET_EVENT && MsgLen >= 21 && IsEnvelope(pMessage[19]))))
		{
			m_LastServerPacketTime = time_get();
			break;
		}
		HandleMessage(pMessage, (int)MsgLen);
		Offset += 4 + (int)MsgLen;
		if(!m_Socket)
			return;
	}
	m_RecvOffset = Offset;
	if(Offset == m_RecvBufLen)
		m_RecvOffset = m_RecvBufLen = 0;

	// A burst (map transfer, layer resync) can grow the buffer to many MB and it
	// would otherwise stay that big for the whole session.
	if(m_RecvBufLen == 0 && m_vRecvBuf.size() > 1024 * 1024)
	{
		m_vRecvBuf.clear();
		m_vRecvBuf.shrink_to_fit();
	}
}

static void WriteQuad(std::vector<uint8_t> &v, const CQuad &q)
{
	for(const auto &Point : q.m_aPoints)
	{
		MultiMappingProtocol::WriteS32(v, Point.x);
		MultiMappingProtocol::WriteS32(v, Point.y);
	}
	for(const auto &Color : q.m_aColors)
	{
		MultiMappingProtocol::WriteS32(v, Color.r);
		MultiMappingProtocol::WriteS32(v, Color.g);
		MultiMappingProtocol::WriteS32(v, Color.b);
		MultiMappingProtocol::WriteS32(v, Color.a);
	}
	for(const auto &Texcoord : q.m_aTexcoords)
	{
		MultiMappingProtocol::WriteS32(v, Texcoord.x);
		MultiMappingProtocol::WriteS32(v, Texcoord.y);
	}
	MultiMappingProtocol::WriteS32(v, q.m_PosEnv);
	MultiMappingProtocol::WriteS32(v, q.m_PosEnvOffset);
	MultiMappingProtocol::WriteS32(v, q.m_ColorEnv);
	MultiMappingProtocol::WriteS32(v, q.m_ColorEnvOffset);
}

static bool ReadQuad(MultiMappingProtocol::CPacketReader &r, CQuad &q)
{
	for(auto &Point : q.m_aPoints)
	{
		Point.x = r.ReadS32();
		Point.y = r.ReadS32();
	}
	for(auto &Color : q.m_aColors)
	{
		Color.r = r.ReadS32();
		Color.g = r.ReadS32();
		Color.b = r.ReadS32();
		Color.a = r.ReadS32();
	}
	for(auto &Texcoord : q.m_aTexcoords)
	{
		Texcoord.x = r.ReadS32();
		Texcoord.y = r.ReadS32();
	}
	q.m_PosEnv = r.ReadS32();
	q.m_PosEnvOffset = r.ReadS32();
	q.m_ColorEnv = r.ReadS32();
	q.m_ColorEnvOffset = r.ReadS32();
	return true;
}

static void WriteSoundSource(std::vector<uint8_t> &v, const CSoundSource &s)
{
	MultiMappingProtocol::WriteS32(v, s.m_Position.x);
	MultiMappingProtocol::WriteS32(v, s.m_Position.y);
	MultiMappingProtocol::WriteS32(v, s.m_Loop);
	MultiMappingProtocol::WriteS32(v, s.m_Pan);
	MultiMappingProtocol::WriteS32(v, s.m_TimeDelay);
	MultiMappingProtocol::WriteS32(v, s.m_Falloff);
	MultiMappingProtocol::WriteS32(v, s.m_PosEnv);
	MultiMappingProtocol::WriteS32(v, s.m_PosEnvOffset);
	MultiMappingProtocol::WriteS32(v, s.m_SoundEnv);
	MultiMappingProtocol::WriteS32(v, s.m_SoundEnvOffset);
	MultiMappingProtocol::WriteU8(v, (uint8_t)s.m_Shape.m_Type);
	MultiMappingProtocol::WriteS32(v, s.m_Shape.m_Circle.m_Radius);
	MultiMappingProtocol::WriteS32(v, s.m_Shape.m_Rectangle.m_Height);
}

static bool ReadSoundSource(MultiMappingProtocol::CPacketReader &r, CSoundSource &s)
{
	s.m_Position.x = r.ReadS32();
	s.m_Position.y = r.ReadS32();
	s.m_Loop = r.ReadS32();
	s.m_Pan = r.ReadS32();
	s.m_TimeDelay = r.ReadS32();
	s.m_Falloff = r.ReadS32();
	s.m_PosEnv = r.ReadS32();
	s.m_PosEnvOffset = r.ReadS32();
	s.m_SoundEnv = r.ReadS32();
	s.m_SoundEnvOffset = r.ReadS32();
	s.m_Shape.m_Type = r.ReadU8();
	s.m_Shape.m_Circle.m_Radius = r.ReadS32();
	s.m_Shape.m_Rectangle.m_Height = r.ReadS32();
	return true;
}

void CMultiMappingSession::HandleMessage(const uint8_t *pData, int Size)
{
	CPacketReader Reader(pData, Size);
	EPacketType Type;
	if(!Reader.ValidateHeader(&Type))
	{
		Fail("Incompatible MultiMapping protocol");
		return;
	}

	m_LastServerPacketTime = time_get();

	if(IsEdit(Type))
	{
		const std::span<const uint8_t> Edit(pData, Size);
		if(!ValidateEdit(Edit))
		{
			Fail("Malformed edit", true);
			return;
		}
		if(m_RemoteEvent && Type != PACKET_TILE_EDIT)
			InvalidateHistory(Edit);
	}

	if(Type >= PACKET_STRUCT_ADD_GROUP && Type <= PACKET_STRUCT_DEL_LAYER)
		InvalidateLayerCache();

	if(Type >= PACKET_QUAD_ADD && Type <= PACKET_LAYER_FLAGS)
		m_DbgQuadRecv++;

	switch(Type)
	{
	case PACKET_HELLO_ACK:
	{
		uint16_t CodeLen = Reader.ReadU16();
		if(CodeLen > 0 && CodeLen <= ROOM_CODE_LEN)
		{
			Reader.ReadBytes(reinterpret_cast<uint8_t *>(m_aRoomCode), CodeLen);
			m_aRoomCode[CodeLen] = '\0';
		}
		m_LocalSlot = Reader.ReadU8();
		m_State = STATE_WAITING;
		if(m_IsCreator)
		{
			char aBuf[64];
			str_format(aBuf, sizeof(aBuf), "Room created: %s", m_aRoomCode);
			PushLog(aBuf);
		}
		else
		{
			PushLog("Waiting for session start...");
		}
		break;
	}
	case PACKET_ROOM_STATE:
	{
		m_ParticipantCount = Reader.ReadU8();
		uint8_t Live = Reader.ReadU8();
		if(Live && m_State != STATE_LIVE)
		{
			m_State = STATE_LIVE;
			m_EnvDirty = false;
		}
		break;
	}
	case PACKET_ROSTER:
	{
		uint8_t Count = Reader.ReadU8();
		bool aSeen[MAX_MULTIMAPPING_PLAYERS] = {};
		for(uint8_t i = 0; i < Count; i++)
		{
			if(!Reader.HasBytes(4))
				break;
			uint8_t Slot = Reader.ReadU8();
			uint8_t IsCreator = Reader.ReadU8();
			uint8_t Connected = Reader.ReadU8();
			uint8_t NickLen = Reader.ReadU8();
			if(Slot >= MAX_MULTIMAPPING_PLAYERS || NickLen > MAX_NICKNAME_LEN || !Reader.HasBytes(NickLen))
				break;
			char aNick[MAX_NICKNAME_LEN + 1] = {};
			Reader.ReadBytes(reinterpret_cast<uint8_t *>(aNick), NickLen);
			aNick[NickLen] = '\0';

			aSeen[Slot] = true;
			bool WasConnected = m_aPeers[Slot].m_Connected;
			if(Slot != m_LocalSlot && !WasConnected && Connected)
			{
				char aMsg[160];
				str_format(aMsg, sizeof(aMsg), "%s joined", aNick[0] ? aNick : "Player");
				PushLog(aMsg);
			}
			m_aPeers[Slot].m_Connected = Connected != 0;
			m_aPeers[Slot].m_IsCreator = IsCreator != 0;
			str_copy(m_aPeers[Slot].m_aNickname, aNick);
			if(!Connected)
				m_aPeers[Slot].m_HasCursor = false;
			// authority handoff: the server reassigns isCreator on disconnect РІР‚вЂќ
			// mirror it locally so TriggerEnvelopeResync/late-join logic follow
			if(Slot == m_LocalSlot && m_IsCreator != (IsCreator != 0))
			{
				m_IsCreator = IsCreator != 0;
				if(m_IsCreator)
					PushLog("You are now the room host");
			}
		}
		for(int Slot = 0; Slot < MAX_MULTIMAPPING_PLAYERS; Slot++)
		{
			if(!aSeen[Slot] && m_aPeers[Slot].m_Connected)
			{
				if(Slot != m_LocalSlot)
				{
					char aMsg[160];
					str_format(aMsg, sizeof(aMsg), "%s disconnected", m_aPeers[Slot].m_aNickname[0] ? m_aPeers[Slot].m_aNickname : "Player");
					PushLog(aMsg);
				}
				m_aPeers[Slot].m_Connected = false;
				m_aPeers[Slot].m_HasCursor = false;
			}
		}
		// "Alone in room" only means no OTHER peer is currently connected РІР‚вЂќ
		// with up to 4 players, one person leaving must not blank the status
		// for everyone else who is still here and mapping fine.
		bool AnyOtherConnected = false;
		for(int Slot = 0; Slot < MAX_MULTIMAPPING_PLAYERS; Slot++)
		{
			if(Slot != m_LocalSlot && m_aPeers[Slot].m_Connected)
			{
				AnyOtherConnected = true;
				break;
			}
		}
		m_RemoteDisconnected = !AnyOtherConnected;
		break;
	}
	case PACKET_START:
	{
		m_State = STATE_LIVE;
		if(m_IsCreator)
			RememberEnvelopes();
		PushLog("Session started");
		break;
	}
	case PACKET_CURSOR_RELAY:
	{
		uint8_t Slot = Reader.ReadU8();
		int32_t wx = Reader.ReadS32();
		int32_t wy = Reader.ReadS32();
		if(Slot >= MAX_MULTIMAPPING_PLAYERS)
			break;
		m_aPeers[Slot].m_CursorX = static_cast<float>(wx) / 1000.0f;
		m_aPeers[Slot].m_CursorY = static_cast<float>(wy) / 1000.0f;
		// Only show the cursor while that peer is actively mapping. A late
		// cursor relay must not resurrect the cursor we hid on activity change.
		m_aPeers[Slot].m_HasCursor = (m_aPeers[Slot].m_Activity == ACTIVITY_MAPPING);
		break;
	}
	case PACKET_SNAPSHOT_REQUEST:
	{
		const uint8_t Target = Reader.ReadU8();
		if(Target == 0xff)
			m_ResendMap = true;
		else if(Target < MAX_MULTIMAPPING_PLAYERS && std::find(m_vPendingLateJoinTargets.begin(), m_vPendingLateJoinTargets.end(), Target) == m_vPendingLateJoinTargets.end())
			m_vPendingLateJoinTargets.push_back(Target);
		break;
	}
	case PACKET_HISTORY_BEGIN:
		if(!m_HistoryRequested || Reader.Remaining() != 8 || Reader.ReadU64() != m_Revision)
		{
			Fail("Unexpected history revision");
			return;
		}
		RunHistory();
		FeedEdits();
		break;
	case PACKET_EVENT:
	case PACKET_ACK:
	{
		if(!Reader.HasBytes(8) || Reader.ReadU64() != m_Revision + 1)
		{
			Fail("Edit sequence gap", true);
			return;
		}
		if(Type == PACKET_EVENT)
		{
			if(!Reader.HasBytes(1 + MULTIMAPPING_HEADER_SIZE))
			{
				Fail("Truncated room edit", true);
				return;
			}
			const bool Structural = Reader.ReadU8() != 0;
			const std::span<const uint8_t> Edit(pData + Size - Reader.Remaining(), Reader.Remaining());
			if(!ValidateEdit(Edit))
			{
				Fail("Invalid room edit", true);
				return;
			}
			++m_Revision;
			m_RemoteEvent = true;
			ReceiveEdit(Edit.data(), (int)Edit.size(), Structural || ChangesIndices(Edit));
			m_RemoteEvent = false;
		}
		else
		{
			if(!m_SentEdits || m_PendingEdits.empty())
			{
				Fail("Unexpected edit acknowledgement", true);
				return;
			}
			++m_Revision;
			auto Edit = std::move(m_PendingEdits.front());
			m_PendingEdits.pop_front();
			--m_SentEdits;
			m_StructuralEdits -= ChangesIndices(Edit.m_vPayload);
			m_PendingBytes -= Edit.m_vPayload.size();
			const uint8_t Kind = Edit.m_vPayload[4];
			const bool Absolute = Kind == PACKET_TILE_EDIT || Kind == PACKET_ENVELOPE || Kind == PACKET_STRUCT_EDIT_SOUND_SOURCE ||
					      Kind == PACKET_STRUCT_RENAME_GROUP || Kind == PACKET_STRUCT_RENAME_LAYER || Kind == PACKET_STRUCT_SET_SOUND ||
					      Kind == PACKET_STRUCT_SET_IMAGE || Kind == PACKET_LAYER_FLAGS || Kind == PACKET_SETTING_EDIT || Kind == PACKET_EDITOR_SETTINGS ||
					      (Kind == PACKET_GROUP_PROP && Edit.m_vPayload[10] != (int)EGroupProp::ORDER) ||
					      (Kind == PACKET_STRUCT_LAYER_PROP && Edit.m_vPayload[14] > (int)ETilesProp::HEIGHT) ||
					      (Kind == PACKET_QUAD_BATCH && Edit.m_vPayload[12] >= PACKET_QUAD_POINTS);
			if(Edit.m_Revision < m_LastRemoteRevision && Absolute)
				HandleMessage(Edit.m_vPayload.data(), (int)Edit.m_vPayload.size());
		}
		break;
	}
	case PACKET_CAUGHT_UP:
	{
		if(!m_Replaying || !Reader.HasBytes(8))
		{
			Fail("Unexpected snapshot completion");
			return;
		}
		m_Revision = Reader.ReadU64();
		m_LastRemoteRevision = m_Revision;
		m_Replaying = false;
		m_MapReady = true;
		RememberEnvelopes();
		for(const auto &Edit : m_PendingEdits)
		{
			HandleMessage(Edit.m_vPayload.data(), (int)Edit.m_vPayload.size());
			if(!m_Socket)
				return;
		}
		break;
	}
	case PACKET_QUAD_BATCH:
	{
		while(Reader.HasBytes(2))
		{
			const int Length = Reader.ReadU16();
			if(Length < 6 || !Reader.HasBytes(Length))
			{
				Fail("Malformed quad batch");
				return;
			}
			const auto *pQuad = pData + Size - Reader.Remaining();
			if(pQuad[4] < PACKET_QUAD_ADD || pQuad[4] > PACKET_QUAD_POINT_PROP)
			{
				Fail("Invalid quad operation");
				return;
			}
			HandleMessage(pQuad, Length);
			if(!m_Socket)
				return;
			Reader.Skip(Length);
		}
		break;
	}
	case PACKET_TILE_EDIT:
		ApplyTiles(Reader, std::span<const uint8_t>(pData, Size));
		break;
	case PACKET_ERROR:
	{
		uint8_t Code = Reader.ReadU8();
		// Bad map rejection is non-fatal: the server refused to relay a
		// transfer that didn't look like a real map. Keep the session alive.
		if(Code == ERROR_BAD_MAP)
		{
			PushLog("Map transfer rejected (not a valid map)");
			break;
		}
		switch(Code)
		{
		case ERROR_ROOM_FULL: str_copy(m_aErrorMsg, "Room is full"); break;
		case ERROR_ROOM_NOT_FOUND: str_copy(m_aErrorMsg, "Room not found"); break;
		case ERROR_AUTH_FAILED: str_copy(m_aErrorMsg, "Auth failed"); break;
		case ERROR_RATE_LIMITED: str_copy(m_aErrorMsg, "Rate limited"); break;
		default: str_copy(m_aErrorMsg, "Unknown error"); break;
		}
		PushLog(m_aErrorMsg);
		m_State = STATE_ERROR;
		CloseSocket();
		break;
	}
	case PACKET_ENVELOPE_DELETE:
	case PACKET_ENVELOPE_MOVE:
	{
		auto *pMap = Editor()->Map();
		const int Index = Reader.ReadS32();
		const int Other = Type == PACKET_ENVELOPE_MOVE ? Reader.ReadS32() : Index;
		const int Count = (int)pMap->m_vpEnvelopes.size();
		if(Index < 0 || Index >= Count || Other < 0 || Other >= Count)
		{
			Fail("Invalid envelope index");
			return;
		}
		int &Selected = pMap->m_SelectedEnvelope;
		m_ApplyingRemote = true;
		if(Type == PACKET_ENVELOPE_DELETE)
		{
			pMap->DeleteEnvelope(Index);
			if(Selected > Index || Selected == Count - 1)
				--Selected;
		}
		else
		{
			pMap->MoveEnvelope(Index, Other);
			if(Selected == Index)
				Selected = Other;
			else if(Index < Other && Selected > Index && Selected <= Other)
				--Selected;
			else if(Other < Index && Selected < Index && Selected >= Other)
				++Selected;
		}
		m_ApplyingRemote = false;
		pMap->DeselectEnvPoints();
		pMap->m_SelectedQuadEnvelope = -1;
		if(!m_Replaying)
			UpdateEnvelopeCache(Index, Other, Type == PACKET_ENVELOPE_MOVE);
		break;
	}
	case PACKET_ENVELOPE_INSERT:
	case PACKET_ENVELOPE:
	{
		const int Index = Reader.ReadS32();
		const int Channels = Reader.ReadU8();
		const bool Synchronized = Reader.ReadU8() != 0;
		const int Count = Reader.ReadS32();
		const int NameLength = Reader.ReadU16();
		auto &vpEnvelopes = Editor()->Map()->m_vpEnvelopes;
		char aName[32] = {};
		if(Index < 0 || Index > (int)vpEnvelopes.size() || (Channels != 1 && Channels != 3 && Channels != 4) ||
			NameLength >= (int)sizeof(aName) || !Reader.ReadBytes((uint8_t *)aName, NameLength) || Count < 0 || (int64_t)Count * 88 != Reader.Remaining())
			break;
		if(Type == PACKET_ENVELOPE_INSERT)
		{
			auto pNew = std::make_shared<CEnvelope>(Channels);
			auto *pMap = Editor()->Map();
			const int Selected = pMap->m_SelectedEnvelope;
			pMap->InsertEnvelope(Index, pNew);
			pMap->m_SelectedEnvelope = Selected >= Index ? Selected + 1 : Selected;
			pMap->m_SelectedQuadEnvelope = -1;
		}
		else if(Index == (int)vpEnvelopes.size())
		{
			Fail("Missing envelope");
			return;
		}
		auto &Envelope = *vpEnvelopes[Index];
		if(Envelope.GetChannels() != Channels)
			break;
		str_copy(Envelope.m_aName, aName);
		Envelope.m_Synchronized = Synchronized;
		Envelope.m_vPoints.resize(Count);
		for(auto &Point : Envelope.m_vPoints)
		{
			Point.m_Time = CFixedTime(Reader.ReadS32());
			Point.m_Curvetype = Reader.ReadS32();
			for(int i = 0; i < CEnvPoint::MAX_CHANNELS; ++i)
			{
				Point.m_aValues[i] = Reader.ReadS32();
				Point.m_Bezier.m_aInTangentDeltaX[i] = CFixedTime(Reader.ReadS32());
				Point.m_Bezier.m_aInTangentDeltaY[i] = Reader.ReadS32();
				Point.m_Bezier.m_aOutTangentDeltaX[i] = CFixedTime(Reader.ReadS32());
				Point.m_Bezier.m_aOutTangentDeltaY[i] = Reader.ReadS32();
			}
		}
		if(Index == Editor()->Map()->m_SelectedEnvelope)
			Editor()->Map()->DeselectEnvPoints();
		Editor()->Map()->OnModify();
		if(!m_Replaying)
		{
			if(Type == PACKET_ENVELOPE_INSERT && Index <= (int)m_vEnvelopes.size())
			{
				std::vector<uint8_t> v(pData, pData + Size);
				v[4] = PACKET_ENVELOPE;
				m_vEnvelopes.insert(m_vEnvelopes.begin() + Index, std::move(v));
				m_vEnvelopeOrder.insert(m_vEnvelopeOrder.begin() + Index, &Envelope);
				for(int i = Index; i < (int)m_vEnvelopes.size(); ++i)
					SetIndex(m_vEnvelopes[i].data() + 6, i);
			}
			else if(Type == PACKET_ENVELOPE_INSERT || Index >= (int)m_vEnvelopes.size())
				RememberEnvelopes();
			else
			{
				m_vEnvelopeOrder[Index] = &Envelope;
				m_vEnvelopes[Index].assign(pData, pData + Size);
			}
		}
		break;
	}
	case PACKET_SHIFT:
	{
		const int Group = Reader.ReadS32();
		const int Layer = Reader.ReadS32();
		const int Direction = Reader.ReadU8();
		const int Amount = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(Group < 0 || Group >= (int)vGroups.size() || Layer < 0 || Layer >= (int)vGroups[Group]->m_vpLayers.size())
			break;
		auto *pLayer = dynamic_cast<CLayerTiles *>(vGroups[Group]->m_vpLayers[Layer].get());
		if(!pLayer || Direction > 3 || Amount < 1 || Amount > 100000)
			break;
		const int OldAmount = Editor()->Map()->m_ShiftBy;
		Editor()->Map()->m_ShiftBy = Amount;
		pLayer->Shift((EShiftDirection)Direction);
		Editor()->Map()->m_ShiftBy = OldAmount;
		Editor()->Map()->OnModify();
		break;
	}
	case PACKET_LAYER_MOVE:
	{
		const int From = Reader.ReadS32();
		const int To = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(From < 0 || From >= (int)vGroups.size() || To < 0 || To >= (int)vGroups.size())
			break;
		auto &vSource = vGroups[From]->m_vpLayers;
		auto &vDestination = vGroups[To]->m_vpLayers;
		const int Count = Reader.Remaining() / 8;
		if(!Count || Count > (int)vSource.size())
			break;
		std::vector<int> vIndices, vTargets;
		std::vector<std::shared_ptr<CLayer>> vpMoved;
		const int Base = (int)vDestination.size() - (From == To ? Count : 0);
		for(int i = 0; i < Count; ++i)
		{
			const int Layer = Reader.ReadS32();
			const int Target = Reader.ReadS32();
			if(Layer < 0 || Layer >= (int)vSource.size() || Target < 0 || Target > Base + i ||
				(i && (Layer <= vIndices.back() || Target <= vTargets.back())))
				return;
			vIndices.push_back(Layer);
			vTargets.push_back(Target);
			vpMoved.push_back(vSource[Layer]);
		}
		auto pSelected = Editor()->Map()->SelectedLayer(0);
		for(int i = Count - 1; i >= 0; --i)
			vSource.erase(vSource.begin() + vIndices[i]);
		for(int i = 0; i < Count; ++i)
			vDestination.insert(vDestination.begin() + vTargets[i], vpMoved[i]);
		InvalidateLayerCache();
		int Group, Layer;
		if(pSelected && FindGroupAndLayer(pSelected.get(), Group, Layer))
			Editor()->Map()->SelectLayer(Layer, Group);
		Editor()->Map()->m_EditorHistory.Clear();
		Editor()->Map()->OnModify();
		break;
	}
	case PACKET_STRUCT_ADD_GROUP:
	{
		if(!Reader.HasBytes(4))
			break;
		int InsertIdx = Reader.ReadS32();
		m_ApplyingRemote = true;
		Editor()->Map()->NewGroup();
		int NewIdx = (int)Editor()->Map()->m_vpGroups.size() - 1;
		if(InsertIdx >= 0 && InsertIdx < NewIdx)
		{
			Editor()->Map()->m_EditorHistory.Clear();
			Editor()->Map()->MoveGroup(NewIdx, InsertIdx);
		}
		else if(InsertIdx > NewIdx)
			PushLog("MultiMapping: group index mismatch (map drifted out of sync)");
		Editor()->Map()->m_SelectedGroup = InsertIdx >= 0 && InsertIdx <= NewIdx ? InsertIdx : NewIdx;
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_DEL_GROUP:
	{
		if(!Reader.HasBytes(4))
			break;
		int GroupIdx = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		if(vGroups[GroupIdx] == Editor()->Map()->m_pGameGroup)
			break;
		m_ApplyingRemote = true;
		// Null any special-layer map pointers owned by layers in this group,
		// otherwise DeleteGroup leaves dangling references (DeleteGroup does no
		// such cleanup, unlike the DEL_LAYER path).
		for(auto &pLayer : vGroups[GroupIdx]->m_vpLayers)
		{
			if(pLayer->m_Type != LAYERTYPE_TILES)
				continue;
			auto pTiles = std::static_pointer_cast<CLayerTiles>(pLayer);
			if(pTiles->m_HasFront)
				Editor()->Map()->m_pFrontLayer = nullptr;
			else if(pTiles->m_HasTele)
				Editor()->Map()->m_pTeleLayer = nullptr;
			else if(pTiles->m_HasSpeedup)
				Editor()->Map()->m_pSpeedupLayer = nullptr;
			else if(pTiles->m_HasSwitch)
				Editor()->Map()->m_pSwitchLayer = nullptr;
			else if(pTiles->m_HasTune)
				Editor()->Map()->m_pTuneLayer = nullptr;
		}
		// NOTE: do NOT record into the undo history (see DEL_LAYER above) РІР‚вЂќ
		// a joiner-side undo of a remote delete would echo back to the owner.
		Editor()->Map()->m_EditorHistory.Clear();
		Editor()->Map()->DeleteGroup(GroupIdx);
		Editor()->Map()->SelectGameLayer();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_ADD_LAYER:
	{
		if(!Reader.HasBytes(12))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int LayerType = Reader.ReadU8();
		int SubType = Reader.ReadU8();
		const int NameLen = Reader.ReadU16();
		char aName[128] = {};
		if(NameLen >= (int)sizeof(aName) || !Reader.ReadBytes((uint8_t *)aName, NameLen))
			break;
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size() || (LayerType != LAYERTYPE_TILES && LayerType != LAYERTYPE_QUADS && LayerType != LAYERTYPE_SOUNDS))
			break;
		m_ApplyingRemote = true;
		Editor()->Map()->m_SelectedGroup = GroupIdx;
		if(LayerType == LAYERTYPE_TILES)
		{
			switch(SubType)
			{
			case 1: Editor()->AddFrontLayer(); break;
			case 2: Editor()->AddTeleLayer(); break;
			case 3: Editor()->AddSpeedupLayer(); break;
			case 4: Editor()->AddSwitchLayer(); break;
			case 5: Editor()->AddTuneLayer(); break;
			default: Editor()->AddTileLayer(); break;
			}
		}
		else if(LayerType == LAYERTYPE_QUADS)
			Editor()->AddQuadsLayer();
		else if(LayerType == LAYERTYPE_SOUNDS)
			Editor()->AddSoundLayer();
		// The Add*Layer helpers always append; move the new layer to the index
		// the sender used, mirroring the ADD_GROUP handler. Without this, every
		// subsequent index-addressed packet hits the wrong layer on the receiver.
		{
			int NewIdx = (int)vGroups[GroupIdx]->m_vpLayers.size() - 1;
			if(NewIdx >= 0)
				str_copy(vGroups[GroupIdx]->m_vpLayers[NewIdx]->m_aName, aName);
			if(LayerIdx >= 0 && LayerIdx < NewIdx)
			{
				Editor()->Map()->m_EditorHistory.Clear();
				vGroups[GroupIdx]->MoveLayer(NewIdx, LayerIdx);
			}
		}
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_DEL_LAYER:
	{
		if(!Reader.HasBytes(8))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
			break;
		if(vLayers[LayerIdx] == Editor()->Map()->m_pGameLayer)
			break;
		m_ApplyingRemote = true;
		Editor()->Map()->m_SelectedGroup = GroupIdx;
		Editor()->Map()->SelectLayer(LayerIdx);
		// Reset special layer pointers before deletion to avoid dangling references
		auto pLayer = vLayers[LayerIdx];
		if(pLayer->m_Type == LAYERTYPE_TILES)
		{
			auto pTiles = std::static_pointer_cast<CLayerTiles>(pLayer);
			if(pTiles->m_HasFront)
				Editor()->Map()->m_pFrontLayer = nullptr;
			else if(pTiles->m_HasTele)
				Editor()->Map()->m_pTeleLayer = nullptr;
			else if(pTiles->m_HasSpeedup)
				Editor()->Map()->m_pSpeedupLayer = nullptr;
			else if(pTiles->m_HasSwitch)
				Editor()->Map()->m_pSwitchLayer = nullptr;
			else if(pTiles->m_HasTune)
				Editor()->Map()->m_pTuneLayer = nullptr;
		}
		// NOTE: do NOT record this into the undo history. A remote structural
		// delete is owned by the initiator; if the joiner could undo it, the
		// action's Undo()/Redo() would fire NotifyAddLayer/NotifyDelLayer back
		// to the owner (m_ApplyingRemote is false at undo time), creating a
		// duplicate layer and then an out-of-bounds delete on the owner РІР‚вЂќ a crash.
		Editor()->Map()->m_EditorHistory.Clear();
		vGroups[GroupIdx]->DeleteLayer(LayerIdx);
		Editor()->Map()->SelectPreviousLayer();
		if(!Editor()->Map()->SelectedLayer(0))
			Editor()->Map()->SelectGameLayer();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_SET_IMAGE:
	{
		if(!Reader.HasBytes(12))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int ImageIdx = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
			break;
		if(ImageIdx < -1 || ImageIdx >= (int)Editor()->Map()->m_vpImages.size())
			break;
		m_ApplyingRemote = true;
		if(vLayers[LayerIdx]->m_Type == LAYERTYPE_TILES)
			std::static_pointer_cast<CLayerTiles>(vLayers[LayerIdx])->m_Image = ImageIdx;
		else if(vLayers[LayerIdx]->m_Type == LAYERTYPE_QUADS)
			std::static_pointer_cast<CLayerQuads>(vLayers[LayerIdx])->m_Image = ImageIdx;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_RENAME_GROUP:
	{
		if(!Reader.HasBytes(6))
			break;
		int GroupIdx = Reader.ReadS32();
		uint16_t NameLen = Reader.ReadU16();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		if(!Reader.HasBytes(NameLen))
			break;
		char aName[128] = {};
		int CopyLen = minimum((int)NameLen, (int)sizeof(aName) - 1);
		Reader.ReadBytes(reinterpret_cast<uint8_t *>(aName), CopyLen);
		m_ApplyingRemote = true;
		str_copy(vGroups[GroupIdx]->m_aName, aName, sizeof(vGroups[GroupIdx]->m_aName));
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_RENAME_LAYER:
	{
		if(!Reader.HasBytes(10))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		uint16_t NameLen = Reader.ReadU16();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
			break;
		if(!Reader.HasBytes(NameLen))
			break;
		char aName[128] = {};
		int CopyLen = minimum((int)NameLen, (int)sizeof(aName) - 1);
		Reader.ReadBytes(reinterpret_cast<uint8_t *>(aName), CopyLen);
		m_ApplyingRemote = true;
		str_copy(vLayers[LayerIdx]->m_aName, aName, sizeof(vLayers[LayerIdx]->m_aName));
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_LAYER_PROP:
	{
		if(!Reader.HasBytes(13))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int PropId = Reader.ReadU8();
		int Value = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
			break;
		if(vLayers[LayerIdx]->m_Type != LAYERTYPE_TILES)
			break;
		auto pTiles = std::static_pointer_cast<CLayerTiles>(vLayers[LayerIdx]);
		m_ApplyingRemote = true;
		ETilesProp Prop = static_cast<ETilesProp>(PropId);
		if(Prop == ETilesProp::WIDTH)
		{
			if(Value <= 0 || Value > 100000 || (int64_t)Value * pTiles->m_Height > 100000000)
			{
				m_ApplyingRemote = false;
				break;
			}
			if(Value != pTiles->m_Width)
			{
				Editor()->Map()->m_EditorHistory.Clear();
				pTiles->Resize(Value, pTiles->m_Height);
			}
		}
		else if(Prop == ETilesProp::HEIGHT)
		{
			if(Value <= 0 || Value > 100000 || (int64_t)Value * pTiles->m_Width > 100000000)
			{
				m_ApplyingRemote = false;
				break;
			}
			if(Value != pTiles->m_Height)
			{
				Editor()->Map()->m_EditorHistory.Clear();
				pTiles->Resize(pTiles->m_Width, Value);
			}
		}
		else if(Prop == ETilesProp::COLOR)
			pTiles->m_Color = UnpackColor(Value);
		else if(Prop == ETilesProp::AUTOMAPPER)
		{
			if(pTiles->m_Image >= 0 && (int)Editor()->Map()->m_vpImages.size() > pTiles->m_Image &&
				Editor()->Map()->m_vpImages[pTiles->m_Image]->m_Automapper.ConfigNamesNum() > 0 && Value >= 0)
				pTiles->m_AutomapperConfig = Value % Editor()->Map()->m_vpImages[pTiles->m_Image]->m_Automapper.ConfigNamesNum();
			else
				pTiles->m_AutomapperConfig = -1;
		}
		else if(Prop == ETilesProp::SEED)
			pTiles->m_Seed = Value;
		else if(Prop == ETilesProp::COLOR_ENV)
			pTiles->m_ColorEnv = Value;
		else if(Prop == ETilesProp::COLOR_ENV_OFFSET)
			pTiles->m_ColorEnvOffset = Value;
		else if(Prop == ETilesProp::LIVE_GAMETILES)
			pTiles->m_LiveGameTiles = Value != 0;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_ADD_IMAGE:
	{
		if(!Reader.HasBytes(4))
			break;
		uint8_t External = Reader.ReadU8();
		uint16_t NameLen = Reader.ReadU16();
		if(!Reader.HasBytes(NameLen))
			break;
		char aName[128] = {};
		int CopyLen = minimum((int)NameLen, (int)sizeof(aName) - 1);
		Reader.ReadBytes(reinterpret_cast<uint8_t *>(aName), CopyLen);
		// skip remaining name bytes if truncated
		if((int)NameLen > CopyLen)
		{
			uint8_t aDummy[1];
			for(int i = CopyLen; i < (int)NameLen; i++)
				Reader.ReadBytes(aDummy, 1);
		}
		if(!Reader.HasBytes(4))
			break;
		int DataSize = Reader.ReadS32();
		// check if image with this name already exists
		if(std::ranges::any_of(Editor()->Map()->m_vpImages, [&aName](const auto &pImage) {
			   return str_comp(pImage->m_aName, aName) == 0;
		   }))
			break;
		if(External)
		{
			// external image РІР‚вЂќ load from local mapres/
			auto pImg = std::make_shared<CEditorImage>(Editor()->Map());
			str_copy(pImg->m_aName, aName, sizeof(pImg->m_aName));
			pImg->m_External = 1;
			char aBuf[IO_MAX_PATH_LENGTH];
			str_format(aBuf, sizeof(aBuf), "mapres/%s.png", aName);
			CImageInfo ImgInfo;
			if(Editor()->Graphics()->LoadPng(ImgInfo, aBuf, IStorage::TYPE_ALL))
			{
				pImg->m_Width = ImgInfo.m_Width;
				pImg->m_Height = ImgInfo.m_Height;
				pImg->m_Format = ImgInfo.m_Format;
				pImg->m_pData = ImgInfo.m_pData;
				ConvertToRgba(*pImg);
				int TexFlag = Editor()->Graphics()->Uses2DTextureArrays() ? IGraphics::TEXLOAD_TO_2D_ARRAY_TEXTURE : IGraphics::TEXLOAD_TO_3D_TEXTURE;
				if(pImg->m_Width % 16 != 0 || pImg->m_Height % 16 != 0)
					TexFlag = 0;
				pImg->m_Texture = Editor()->Graphics()->LoadTextureRaw(*pImg, TexFlag, aBuf);
			}
			pImg->m_Automapper.Load(pImg->m_aName);
			m_ApplyingRemote = true;
			Editor()->Map()->m_vpImages.push_back(pImg);
			Editor()->Map()->SortImages();
			m_ApplyingRemote = false;
		}
		else if(DataSize > 0 && Reader.HasBytes(DataSize))
		{
			std::vector<uint8_t> vData(DataSize);
			Reader.ReadBytes(vData.data(), DataSize);
			// decode PNG from memory
			CImageInfo ImgInfo;
			if(Editor()->Graphics()->LoadPng(ImgInfo, vData.data(), (size_t)DataSize, aName))
			{
				auto pImg = std::make_shared<CEditorImage>(Editor()->Map());
				pImg->m_Width = ImgInfo.m_Width;
				pImg->m_Height = ImgInfo.m_Height;
				pImg->m_Format = ImgInfo.m_Format;
				pImg->m_pData = ImgInfo.m_pData;
				pImg->m_External = 0;
				str_copy(pImg->m_aName, aName, sizeof(pImg->m_aName));
				ConvertToRgba(*pImg);
				DilateImage(*pImg);
				int TexFlag = Editor()->Graphics()->Uses2DTextureArrays() ? IGraphics::TEXLOAD_TO_2D_ARRAY_TEXTURE : IGraphics::TEXLOAD_TO_3D_TEXTURE;
				if(pImg->m_Width % 16 != 0 || pImg->m_Height % 16 != 0)
					TexFlag = 0;
				pImg->m_Texture = Editor()->Graphics()->LoadTextureRaw(*pImg, TexFlag, aName);
				pImg->m_Automapper.Load(pImg->m_aName);
				m_ApplyingRemote = true;
				Editor()->Map()->m_vpImages.push_back(pImg);
				Editor()->Map()->SortImages();
				m_ApplyingRemote = false;
			}
		}
		break;
	}
	case PACKET_STRUCT_DEL_IMAGE:
	{
		if(!Reader.HasBytes(4))
			break;
		int ImageIdx = Reader.ReadS32();
		if(ImageIdx < 0 || ImageIdx >= (int)Editor()->Map()->m_vpImages.size())
			break;
		m_ApplyingRemote = true;
		Editor()->Map()->m_EditorHistory.Clear();
		Editor()->Map()->m_SelectedImage = -1;
		Editor()->Map()->m_vpImages.erase(Editor()->Map()->m_vpImages.begin() + ImageIdx);
		Editor()->Map()->ModifyImageIndex([ImageIdx](int *pIndex) {
			if(*pIndex == ImageIdx)
				*pIndex = -1;
			else if(*pIndex > ImageIdx)
				*pIndex = *pIndex - 1;
		});
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_EMBED_IMAGE:
	{
		if(!Reader.HasBytes(8))
			break;
		int ImageIdx = Reader.ReadS32();
		int DataSize = Reader.ReadS32();
		if(ImageIdx < 0 || ImageIdx >= (int)Editor()->Map()->m_vpImages.size())
			break;
		if(DataSize <= 0 || !Reader.HasBytes(DataSize))
			break;
		std::vector<uint8_t> vData(DataSize);
		Reader.ReadBytes(vData.data(), DataSize);
		auto pImg = Editor()->Map()->m_vpImages[ImageIdx];
		CImageInfo ImgInfo;
		if(Editor()->Graphics()->LoadPng(ImgInfo, vData.data(), (size_t)DataSize, pImg->m_aName))
		{
			pImg->CEditorImage::Free();
			pImg->m_Width = ImgInfo.m_Width;
			pImg->m_Height = ImgInfo.m_Height;
			pImg->m_Format = ImgInfo.m_Format;
			pImg->m_pData = ImgInfo.m_pData;
			ConvertToRgba(*pImg);
			DilateImage(*pImg);
			int TexFlag = Editor()->Graphics()->Uses2DTextureArrays() ? IGraphics::TEXLOAD_TO_2D_ARRAY_TEXTURE : IGraphics::TEXLOAD_TO_3D_TEXTURE;
			if(pImg->m_Width % 16 != 0 || pImg->m_Height % 16 != 0)
				TexFlag = 0;
			pImg->m_Texture = Editor()->Graphics()->LoadTextureRaw(*pImg, TexFlag, pImg->m_aName);
			m_ApplyingRemote = true;
			pImg->m_External = 0;
			Editor()->Map()->OnModify();
			m_ApplyingRemote = false;
		}
		break;
	}
	case PACKET_STRUCT_EXTERN_IMAGE:
	{
		if(!Reader.HasBytes(4))
			break;
		int ImageIdx = Reader.ReadS32();
		if(ImageIdx < 0 || ImageIdx >= (int)Editor()->Map()->m_vpImages.size())
			break;
		m_ApplyingRemote = true;
		Editor()->Map()->m_vpImages[ImageIdx]->m_External = 1;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_ADD_SOUND:
	{
		if(!Reader.HasBytes(2))
			break;
		uint16_t NameLen = Reader.ReadU16();
		if(!Reader.HasBytes(NameLen))
			break;
		char aName[128] = {};
		int CopyLen = minimum((int)NameLen, (int)sizeof(aName) - 1);
		Reader.ReadBytes(reinterpret_cast<uint8_t *>(aName), CopyLen);
		if((int)NameLen > CopyLen)
		{
			uint8_t aDummy[1];
			for(int i = CopyLen; i < (int)NameLen; i++)
				Reader.ReadBytes(aDummy, 1);
		}
		if(!Reader.HasBytes(4))
			break;
		int DataSize = Reader.ReadS32();
		if(DataSize <= 0 || !Reader.HasBytes(DataSize))
			break;
		// skip if sound with this name already exists
		if(std::ranges::any_of(Editor()->Map()->m_vpSounds, [&aName](const auto &pSound) {
			   return str_comp(pSound->m_aName, aName) == 0;
		   }))
			break;
		{
			void *pSoundData = malloc(DataSize);
			if(!pSoundData)
				break;
			Reader.ReadBytes(reinterpret_cast<uint8_t *>(pSoundData), DataSize);
			const int SoundId = Editor()->Sound()->LoadOpusFromMem(pSoundData, (unsigned)DataSize, true, aName);
			if(SoundId == -1)
			{
				free(pSoundData);
				break;
			}
			auto pSound = std::make_shared<CEditorSound>(Editor()->Map());
			pSound->m_SoundId = SoundId;
			pSound->m_pData = pSoundData;
			pSound->m_DataSize = (unsigned)DataSize;
			str_copy(pSound->m_aName, aName, sizeof(pSound->m_aName));
			m_ApplyingRemote = true;
			Editor()->Map()->m_vpSounds.push_back(pSound);
			Editor()->Map()->OnModify();
			m_ApplyingRemote = false;
		}
		break;
	}
	case PACKET_STRUCT_DEL_SOUND:
	{
		if(!Reader.HasBytes(4))
			break;
		int SoundIdx = Reader.ReadS32();
		if(SoundIdx < 0 || SoundIdx >= (int)Editor()->Map()->m_vpSounds.size())
			break;
		m_ApplyingRemote = true;
		Editor()->Map()->m_EditorHistory.Clear();
		Editor()->Map()->m_SelectedSound = -1;
		Editor()->Map()->m_vpSounds.erase(Editor()->Map()->m_vpSounds.begin() + SoundIdx);
		Editor()->Map()->ModifySoundIndex([SoundIdx](int *pIndex) {
			if(*pIndex == SoundIdx)
				*pIndex = -1;
			else if(*pIndex > SoundIdx)
				*pIndex = *pIndex - 1;
		});
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_SET_SOUND:
	{
		if(!Reader.HasBytes(12))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int SoundIdx = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
			break;
		if(vLayers[LayerIdx]->m_Type != LAYERTYPE_SOUNDS)
			break;
		if(SoundIdx < -1 || SoundIdx >= (int)Editor()->Map()->m_vpSounds.size())
			break;
		m_ApplyingRemote = true;
		std::static_pointer_cast<CLayerSounds>(vLayers[LayerIdx])->m_Sound = SoundIdx;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_ADD_SOUND_SOURCE:
	{
		if(!Reader.HasBytes(12))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		const int SourceIdx = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
			break;
		if(vLayers[LayerIdx]->m_Type != LAYERTYPE_SOUNDS)
			break;
		CSoundSource Src = {};
		if(!ReadSoundSource(Reader, Src))
			break;
		m_ApplyingRemote = true;
		Editor()->Map()->m_EditorHistory.Clear();
		auto &vSources = std::static_pointer_cast<CLayerSounds>(vLayers[LayerIdx])->m_vSources;
		if(SourceIdx >= 0 && SourceIdx <= (int)vSources.size())
			vSources.insert(vSources.begin() + SourceIdx, Src);
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_DEL_SOUND_SOURCE:
	{
		if(!Reader.HasBytes(12))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int SourceIdx = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
			break;
		if(vLayers[LayerIdx]->m_Type != LAYERTYPE_SOUNDS)
			break;
		auto pSounds = std::static_pointer_cast<CLayerSounds>(vLayers[LayerIdx]);
		if(SourceIdx < 0 || SourceIdx >= (int)pSounds->m_vSources.size())
			break;
		m_ApplyingRemote = true;
		Editor()->Map()->m_EditorHistory.Clear();
		Editor()->Map()->m_SelectedSoundSource = -1;
		pSounds->m_vSources.erase(pSounds->m_vSources.begin() + SourceIdx);
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_STRUCT_EDIT_SOUND_SOURCE:
	{
		if(!Reader.HasBytes(13))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int SourceIdx = Reader.ReadS32();
		int PropId = Reader.ReadU8();
		int Value = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
			break;
		if(vLayers[LayerIdx]->m_Type != LAYERTYPE_SOUNDS)
			break;
		auto pSounds = std::static_pointer_cast<CLayerSounds>(vLayers[LayerIdx]);
		if(SourceIdx < 0 || SourceIdx >= (int)pSounds->m_vSources.size())
			break;
		CSoundSource &Src = pSounds->m_vSources[SourceIdx];
		m_ApplyingRemote = true;
		ESoundProp Prop = (ESoundProp)PropId;
		if(Prop == ESoundProp::POS_X)
			Src.m_Position.x = Value;
		else if(Prop == ESoundProp::POS_Y)
			Src.m_Position.y = Value;
		else if(Prop == ESoundProp::LOOP)
			Src.m_Loop = Value;
		else if(Prop == ESoundProp::PAN)
			Src.m_Pan = Value;
		else if(Prop == ESoundProp::TIME_DELAY)
			Src.m_TimeDelay = Value;
		else if(Prop == ESoundProp::FALLOFF)
			Src.m_Falloff = Value;
		else if(Prop == ESoundProp::POS_ENV)
			Src.m_PosEnv = Value;
		else if(Prop == ESoundProp::POS_ENV_OFFSET)
			Src.m_PosEnvOffset = Value;
		else if(Prop == ESoundProp::SOUND_ENV)
			Src.m_SoundEnv = Value;
		else if(Prop == ESoundProp::SOUND_ENV_OFFSET)
			Src.m_SoundEnvOffset = Value;
		else if(PropId == 20)
			Src.m_Shape.m_Type = Value; // shape type
		else if(PropId == 21)
			Src.m_Shape.m_Circle.m_Radius = Value; // width/radius
		else if(PropId == 22)
			Src.m_Shape.m_Rectangle.m_Height = Value; // height
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_QUAD_ADD:
	{
		if(!Reader.HasBytes(164))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int QuadIdx = Reader.ReadS32();
		CQuad Quad = {};
		if(!ReadQuad(Reader, Quad))
			break;
		if(GroupIdx < 0 || GroupIdx >= (int)Editor()->Map()->m_vpGroups.size())
			break;
		auto &vpLayers = Editor()->Map()->m_vpGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vpLayers.size() || vpLayers[LayerIdx]->m_Type != LAYERTYPE_QUADS)
			break;
		auto pLayerQuads = std::static_pointer_cast<CLayerQuads>(vpLayers[LayerIdx]);
		m_ApplyingRemote = true;
		int InsertIdx = maximum(0, minimum(QuadIdx, (int)pLayerQuads->m_vQuads.size()));
		if(InsertIdx != QuadIdx)
			PushLog("MultiMapping: quad index mismatch (map drifted out of sync)");
		Editor()->Map()->m_EditorHistory.Clear();
		pLayerQuads->m_vQuads.insert(pLayerQuads->m_vQuads.begin() + InsertIdx, Quad);
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_QUAD_DEL:
	{
		if(!Reader.HasBytes(12))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int QuadIdx = Reader.ReadS32();
		if(GroupIdx < 0 || GroupIdx >= (int)Editor()->Map()->m_vpGroups.size())
			break;
		auto &vpLayers = Editor()->Map()->m_vpGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vpLayers.size() || vpLayers[LayerIdx]->m_Type != LAYERTYPE_QUADS)
			break;
		auto pLayerQuads = std::static_pointer_cast<CLayerQuads>(vpLayers[LayerIdx]);
		if(QuadIdx < 0 || QuadIdx >= (int)pLayerQuads->m_vQuads.size())
			break;
		m_ApplyingRemote = true;
		Editor()->Map()->m_EditorHistory.Clear();
		Editor()->Map()->DeselectQuads();
		Editor()->Map()->DeselectQuadPoints();
		pLayerQuads->m_vQuads.erase(pLayerQuads->m_vQuads.begin() + QuadIdx);
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_QUAD_POINTS:
	{
		if(!Reader.HasBytes(12 + 5 * 8))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int QuadIdx = Reader.ReadS32();
		CPoint aPoints[5];
		for(auto &Point : aPoints)
		{
			Point.x = Reader.ReadS32();
			Point.y = Reader.ReadS32();
		}
		if(GroupIdx < 0 || GroupIdx >= (int)Editor()->Map()->m_vpGroups.size())
			break;
		auto &vpLayers = Editor()->Map()->m_vpGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vpLayers.size() || vpLayers[LayerIdx]->m_Type != LAYERTYPE_QUADS)
			break;
		auto pLayerQuads = std::static_pointer_cast<CLayerQuads>(vpLayers[LayerIdx]);
		if(QuadIdx < 0 || QuadIdx >= (int)pLayerQuads->m_vQuads.size())
			break;
		m_ApplyingRemote = true;
		std::copy_n(aPoints, 5, pLayerQuads->m_vQuads[QuadIdx].m_aPoints);
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_QUAD_COLORS:
	{
		if(!Reader.HasBytes(12 + 4 * 16))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int QuadIdx = Reader.ReadS32();
		CColor aColors[4];
		for(auto &Color : aColors)
		{
			Color.r = Reader.ReadS32();
			Color.g = Reader.ReadS32();
			Color.b = Reader.ReadS32();
			Color.a = Reader.ReadS32();
		}
		if(GroupIdx < 0 || GroupIdx >= (int)Editor()->Map()->m_vpGroups.size())
			break;
		auto &vpLayers = Editor()->Map()->m_vpGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vpLayers.size() || vpLayers[LayerIdx]->m_Type != LAYERTYPE_QUADS)
			break;
		auto pLayerQuads = std::static_pointer_cast<CLayerQuads>(vpLayers[LayerIdx]);
		if(QuadIdx < 0 || QuadIdx >= (int)pLayerQuads->m_vQuads.size())
			break;
		m_ApplyingRemote = true;
		std::copy_n(aColors, 4, pLayerQuads->m_vQuads[QuadIdx].m_aColors);
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_QUAD_PROP:
	{
		if(!Reader.HasBytes(13 + 4))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int QuadIdx = Reader.ReadS32();
		int Prop = Reader.ReadU8();
		int Value = Reader.ReadS32();
		if(GroupIdx < 0 || GroupIdx >= (int)Editor()->Map()->m_vpGroups.size())
			break;
		auto &vpLayers = Editor()->Map()->m_vpGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vpLayers.size() || vpLayers[LayerIdx]->m_Type != LAYERTYPE_QUADS)
			break;
		auto pLayerQuads = std::static_pointer_cast<CLayerQuads>(vpLayers[LayerIdx]);
		if(QuadIdx < 0 || QuadIdx >= (int)pLayerQuads->m_vQuads.size())
			break;
		m_ApplyingRemote = true;
		if(Prop == (int)EQuadProp::ORDER)
		{
			Editor()->Map()->m_EditorHistory.Clear();
			pLayerQuads->SwapQuads(QuadIdx, Value);
		}
		else
		{
			CQuad &q = pLayerQuads->m_vQuads[QuadIdx];
			if(Prop == (int)EQuadProp::POS_ENV)
				q.m_PosEnv = Value;
			else if(Prop == (int)EQuadProp::POS_ENV_OFFSET)
				q.m_PosEnvOffset = Value;
			else if(Prop == (int)EQuadProp::COLOR_ENV)
				q.m_ColorEnv = Value;
			else if(Prop == (int)EQuadProp::COLOR_ENV_OFFSET)
				q.m_ColorEnvOffset = Value;
		}
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_QUAD_POINT_PROP:
	{
		if(!Reader.HasBytes(12 + 2 + 4))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int QuadIdx = Reader.ReadS32();
		int PointIdx = Reader.ReadU8();
		int Prop = Reader.ReadU8();
		int Value = Reader.ReadS32();
		if(GroupIdx < 0 || GroupIdx >= (int)Editor()->Map()->m_vpGroups.size())
			break;
		auto &vpLayers = Editor()->Map()->m_vpGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vpLayers.size() || vpLayers[LayerIdx]->m_Type != LAYERTYPE_QUADS)
			break;
		auto pLayerQuads = std::static_pointer_cast<CLayerQuads>(vpLayers[LayerIdx]);
		if(QuadIdx < 0 || QuadIdx >= (int)pLayerQuads->m_vQuads.size())
			break;
		if(PointIdx < 0 || PointIdx > 3)
			break;
		m_ApplyingRemote = true;
		CQuad &q = pLayerQuads->m_vQuads[QuadIdx];
		if(Prop == (int)EQuadPointProp::COLOR)
		{
			const ColorRGBA ColorPick = ColorRGBA::UnpackAlphaLast<ColorRGBA>(Value);
			q.m_aColors[PointIdx].r = (int)(ColorPick.r * 255.0f);
			q.m_aColors[PointIdx].g = (int)(ColorPick.g * 255.0f);
			q.m_aColors[PointIdx].b = (int)(ColorPick.b * 255.0f);
			q.m_aColors[PointIdx].a = (int)(ColorPick.a * 255.0f);
		}
		else if(Prop == (int)EQuadPointProp::TEX_U)
			q.m_aTexcoords[PointIdx].x = Value;
		else if(Prop == (int)EQuadPointProp::TEX_V)
			q.m_aTexcoords[PointIdx].y = Value;
		else if(Prop == (int)EQuadPointProp::POS_X)
			q.m_aPoints[PointIdx].x = Value;
		else if(Prop == (int)EQuadPointProp::POS_Y)
			q.m_aPoints[PointIdx].y = Value;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_LAYER_FLAGS:
	{
		if(!Reader.HasBytes(12))
			break;
		int GroupIdx = Reader.ReadS32();
		int LayerIdx = Reader.ReadS32();
		int Flags = Reader.ReadS32();
		if(GroupIdx < 0 || GroupIdx >= (int)Editor()->Map()->m_vpGroups.size())
			break;
		auto &vpLayers = Editor()->Map()->m_vpGroups[GroupIdx]->m_vpLayers;
		if(LayerIdx < 0 || LayerIdx >= (int)vpLayers.size())
			break;
		m_ApplyingRemote = true;
		vpLayers[LayerIdx]->m_Flags = Flags;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_GROUP_PROP:
	{
		if(!Reader.HasBytes(9))
			break;
		int GroupIdx = Reader.ReadS32();
		int PropId = Reader.ReadU8();
		int Value = Reader.ReadS32();
		auto &vGroups = Editor()->Map()->m_vpGroups;
		if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
			break;
		auto pGroup = vGroups[GroupIdx];
		m_ApplyingRemote = true;
		EGroupProp Prop = static_cast<EGroupProp>(PropId);
		if(Prop == EGroupProp::ORDER)
		{
			Editor()->Map()->m_EditorHistory.Clear();
			if(Value >= 0 && Value < (int)vGroups.size())
				Editor()->Map()->m_SelectedGroup = Editor()->Map()->MoveGroup(GroupIdx, Value);
			InvalidateLayerCache();
		}
		else if(Prop == EGroupProp::POS_X)
			pGroup->m_OffsetX = Value;
		else if(Prop == EGroupProp::POS_Y)
			pGroup->m_OffsetY = Value;
		else if(Prop == EGroupProp::PARA_X)
			pGroup->m_ParallaxX = Value;
		else if(Prop == EGroupProp::PARA_Y)
			pGroup->m_ParallaxY = Value;
		else if(Prop == EGroupProp::USE_CLIPPING)
			pGroup->m_UseClipping = Value;
		else if(Prop == EGroupProp::CLIP_X)
			pGroup->m_ClipX = Value;
		else if(Prop == EGroupProp::CLIP_Y)
			pGroup->m_ClipY = Value;
		else if(Prop == EGroupProp::CLIP_W)
			pGroup->m_ClipW = Value;
		else if(Prop == EGroupProp::CLIP_H)
			pGroup->m_ClipH = Value;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_SETTING_ADD:
	{
		if(!Reader.HasBytes(6))
			break;
		const int CmdIdx = Reader.ReadS32();
		auto &vSettings = Editor()->Map()->m_vSettings;
		if(CmdIdx < 0 || CmdIdx > (int)vSettings.size())
		{
			Fail("Invalid setting insertion index");
			return;
		}
		int Len = Reader.ReadU16();
		if(!Reader.HasBytes(Len))
			break;
		char aCmd[256] = {};
		int CopyLen = minimum(Len, (int)sizeof(aCmd) - 1);
		Reader.ReadBytes(reinterpret_cast<uint8_t *>(aCmd), CopyLen);
		m_ApplyingRemote = true;
		vSettings.emplace(vSettings.begin() + CmdIdx, aCmd);
		auto &Selected = Editor()->Map()->m_MapSettingsCommandContext.m_CommandSelectedIndex;
		if(Selected >= CmdIdx)
			++Selected;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_SETTING_DEL:
	{
		if(!Reader.HasBytes(4))
			break;
		int CmdIdx = Reader.ReadS32();
		auto &vSettings = Editor()->Map()->m_vSettings;
		if(CmdIdx < 0 || CmdIdx >= (int)vSettings.size())
			break;
		m_ApplyingRemote = true;
		vSettings.erase(vSettings.begin() + CmdIdx);
		auto &Selected = Editor()->Map()->m_MapSettingsCommandContext.m_CommandSelectedIndex;
		if(Selected == CmdIdx)
			Selected = -1;
		else if(Selected > CmdIdx)
			--Selected;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_SETTING_EDIT:
	{
		if(!Reader.HasBytes(6))
			break;
		int CmdIdx = Reader.ReadS32();
		int Len = Reader.ReadU16();
		if(!Reader.HasBytes(Len))
			break;
		auto &vSettings = Editor()->Map()->m_vSettings;
		if(CmdIdx < 0 || CmdIdx >= (int)vSettings.size())
			break;
		char aCmd[256] = {};
		int CopyLen = minimum(Len, (int)sizeof(aCmd) - 1);
		Reader.ReadBytes(reinterpret_cast<uint8_t *>(aCmd), CopyLen);
		m_ApplyingRemote = true;
		str_copy(vSettings[CmdIdx].m_aCommand, aCmd);
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_SETTING_MOVE:
	{
		if(!Reader.HasBytes(8))
			break;
		int CmdIdx = Reader.ReadS32();
		const int Other = Reader.ReadS32();
		auto &vSettings = Editor()->Map()->m_vSettings;
		if(CmdIdx < 0 || CmdIdx >= (int)vSettings.size())
			break;
		if(Other < 0 || Other >= (int)vSettings.size())
			break;
		m_ApplyingRemote = true;
		std::swap(vSettings[CmdIdx], vSettings[Other]);
		auto &Selected = Editor()->Map()->m_MapSettingsCommandContext.m_CommandSelectedIndex;
		if(Selected == CmdIdx || Selected == Other)
			Selected = Selected == CmdIdx ? Other : CmdIdx;
		Editor()->Map()->OnModify();
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_MAP_START:
	{
		if(!Reader.HasBytes(7))
			break;
		Reader.ReadU8(); // TargetSlot РІР‚вЂќ routing already handled server-side, irrelevant to the receiver
		int TotalSize = Reader.ReadS32();
		int NameLen = Reader.ReadU16();
		if(!Reader.HasBytes(NameLen))
			break;
		if(TotalSize <= 0 || TotalSize > 50 * 1024 * 1024)
			break;
		char aName[256] = {};
		int CopyLen = minimum(NameLen, (int)sizeof(aName) - 1);
		Reader.ReadBytes(reinterpret_cast<uint8_t *>(aName), CopyLen);
		m_MapTransferActive = true;
		m_MapTransferTotal = TotalSize;
		m_MapTransferReceived = 0;
		SanitizeMapName(aName, m_aMapTransferName, sizeof(m_aMapTransferName));
		m_vMapTransferBuf.clear();
		m_vMapTransferBuf.resize(TotalSize, 0);
		log_debug("multimapping", "MAP_START: '%s' -> '%s' %d bytes", aName, m_aMapTransferName, TotalSize);
		break;
	}
	case PACKET_MAP_CHUNK:
	{
		if(!m_MapTransferActive)
			break;
		if(!Reader.HasBytes(6))
			break;
		int Offset = Reader.ReadS32();
		int DataLen = Reader.ReadU16();
		if(!Reader.HasBytes(DataLen))
			break;
		if(Offset != m_MapTransferReceived || (size_t)Offset + (size_t)DataLen > m_vMapTransferBuf.size())
			break;
		Reader.ReadBytes(m_vMapTransferBuf.data() + Offset, DataLen);
		m_MapTransferReceived = minimum(m_MapTransferReceived + DataLen, m_MapTransferTotal);
		break;
	}
	case PACKET_MAP_END:
	{
		if(!m_MapTransferActive)
			break;
		m_MapTransferActive = false;
		log_log(m_MapTransferReceived != m_MapTransferTotal ? LEVEL_WARN : LEVEL_DEBUG, "multimapping", "MAP_END: received %d / %d bytes", m_MapTransferReceived, m_MapTransferTotal);
		if(m_MapTransferReceived != m_MapTransferTotal)
		{
			Fail("Incomplete map");
			return;
		}

		// Save to temp file and load
		char aTmpPath[512];
		str_format(aTmpPath, sizeof(aTmpPath), "maps/multimapping_recv_%s", m_aMapTransferName);
		IOHANDLE File = Editor()->Storage()->OpenFile(aTmpPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
		{
			Fail("Map write failed");
			return;
		}
		const auto Written = io_write(File, m_vMapTransferBuf.data(), (unsigned)m_vMapTransferBuf.size());
		const int CloseResult = io_close(File);
		std::vector<uint8_t>().swap(m_vMapTransferBuf);
		if(Written != (unsigned)m_MapTransferTotal || CloseResult != 0)
		{
			Fail("Map write failed");
			return;
		}
		m_ApplyingRemote = true;
		const bool Loaded = Editor()->Load(aTmpPath, IStorage::TYPE_SAVE);
		m_ApplyingRemote = false;
		if(!Loaded)
		{
			Fail("Map load failed");
			return;
		}
		InvalidateLayerCache();
		m_Replaying = true;
		m_MapReady = false;
		m_State = STATE_LIVE;
		m_EnvDirty = false;
		{
			char aBuf[64];
			str_format(aBuf, sizeof(aBuf), "Map loaded: %s", m_aMapTransferName);
			PushLog(aBuf);
		}
		log_debug("multimapping", "MAP_END: loaded '%s'", aTmpPath);
		break;
	}
	case PACKET_MAP_NEW:
	{
		m_ApplyingRemote = true;
		Editor()->Reset();
		m_ApplyingRemote = false;
		InvalidateLayerCache();
		break;
	}
	case PACKET_EDITOR_SETTINGS:
	{
		if(Reader.Remaining() < 9)
			break;
		uint8_t BrushColor = Reader.ReadU8();
		uint8_t AllowUnused = Reader.ReadU8();
		uint8_t ShowInfo = Reader.ReadU8();
		uint8_t EnvPreview = Reader.ReadU8();
		uint8_t AlignQuads = Reader.ReadU8();
		uint8_t ShowQuadsRect = Reader.ReadU8();
		uint8_t AutoReload = Reader.ReadU8();
		uint8_t LayerSelector = Reader.ReadU8();
		uint8_t ShowIngame = Reader.ReadU8();

		m_ApplyingRemote = true;
		Editor()->m_BrushColorEnabled = BrushColor != 0;
		if(AllowUnused == 1)
			Editor()->m_AllowPlaceUnusedTiles = CEditor::EUnusedEntities::ALLOWED_EXPLICIT;
		else if(AllowUnused == 2)
			Editor()->m_AllowPlaceUnusedTiles = CEditor::EUnusedEntities::ALLOWED_IMPLICIT;
		else
			Editor()->m_AllowPlaceUnusedTiles = CEditor::EUnusedEntities::NOT_ALLOWED;
		Editor()->m_ShowTileInfo = static_cast<CEditor::EShowTile>(ShowInfo % 3);
		Editor()->m_ShowEnvelopePreview = EnvPreview != 0;
		g_Config.m_EdAlignQuads = AlignQuads != 0;
		g_Config.m_EdShowQuadsRect = ShowQuadsRect != 0;
		g_Config.m_EdAutoMapReload = AutoReload != 0;
		g_Config.m_EdLayerSelector = LayerSelector != 0;
		g_Config.m_EdShowIngameEntities = ShowIngame != 0;
		m_ApplyingRemote = false;
		break;
	}
	case PACKET_ACTIVITY:
	{
		if(Reader.Remaining() < 2)
			break;
		uint8_t Slot = Reader.ReadU8();
		uint8_t Act = Reader.ReadU8();
		if(Slot >= MAX_MULTIMAPPING_PLAYERS)
			break;
		if(Act <= ACTIVITY_PICKER)
		{
			EActivity Prev = m_aPeers[Slot].m_Activity;
			m_aPeers[Slot].m_Activity = static_cast<EActivity>(Act);
			if(m_aPeers[Slot].m_Activity != Prev)
			{
				const char *pMsg = nullptr;
				switch(m_aPeers[Slot].m_Activity)
				{
				case ACTIVITY_DIALOG: pMsg = "Partner: selecting file..."; break;
				case ACTIVITY_ENVELOPES: pMsg = "Partner: editing envelopes"; break;
				case ACTIVITY_SETTINGS: pMsg = "Partner: server settings"; break;
				case ACTIVITY_TESTING: pMsg = "Partner: local testing"; break;
				case ACTIVITY_AWAY: pMsg = "Partner: left editor"; break;
				case ACTIVITY_PICKER: pMsg = "Partner: selecting tileset"; break;
				case ACTIVITY_MAPPING: pMsg = "Partner: back to mapping"; break;
				default: break;
				}
				if(pMsg)
					PushLog(pMsg);
			}
		}
		if(m_aPeers[Slot].m_Activity != ACTIVITY_MAPPING)
			m_aPeers[Slot].m_HasCursor = false;
		break;
	}
	case PACKET_PING:
	{
		if(!Reader.HasBytes(9))
			break;
		std::vector<uint8_t> vPong;
		WriteHeader(vPong, PACKET_PONG);
		WriteBytes(vPong, pData + MULTIMAPPING_HEADER_SIZE, 9);
		SendFramePrio(vPong);
		break;
	}
	case PACKET_PONG:
	{
		if(m_LastPingSentTime && Reader.ReadU64() == (uint64_t)m_LastPingSentTime)
		{
			m_PingMs = (int)((time_get() - m_LastPingSentTime) * 1000 / time_freq());
			m_LastPingSentTime = 0;
		}
		break;
	}
	default:
		break;
	}
}

bool CMultiMappingSession::FindGroupAndLayer(const void *pLayerPtr, int &GroupIdx, int &LayerIdx) const
{
	if(!m_LayerCacheValid)
	{
		m_LayerIndexCache.clear();
		const auto &vGroups = Editor()->Map()->m_vpGroups;
		for(int g = 0; g < (int)vGroups.size(); g++)
		{
			auto &vLayers = vGroups[g]->m_vpLayers;
			for(int l = 0; l < (int)vLayers.size(); l++)
				m_LayerIndexCache[vLayers[l].get()] = {g, l};
		}
		m_LayerCacheValid = true;
	}
	auto It = m_LayerIndexCache.find(pLayerPtr);
	if(It != m_LayerIndexCache.end())
	{
		GroupIdx = It->second.first;
		LayerIdx = It->second.second;
		return true;
	}
	GroupIdx = -1;
	LayerIdx = -1;
	return false;
}

static int TileKind(const CLayerTiles *pLayer)
{
	return pLayer->m_HasTele ? 1 : pLayer->m_HasSpeedup ? 2 :
			       pLayer->m_HasSwitch          ? 3 :
			       pLayer->m_HasTune            ? 4 :
							      0;
}

void CMultiMappingSession::NotifyTileChange(const CLayerTiles *pLayer, int X, int Y)
{
	if(!IsLive() || m_ApplyingRemote || X < 0 || Y < 0 || X >= pLayer->m_Width || Y >= pLayer->m_Height)
		return;
	int Group, Layer;
	if(!FindGroupAndLayer(pLayer, Group, Layer))
		return;
	const int Kind = TileKind(pLayer);
	if(!m_vQuadBatch.empty())
		FlushEdits();
	auto &Batch = m_TileBatches[{Group, Layer}];
	if(!Batch.Accepts(Group, Layer, Kind))
	{
		QueueFrame(Batch.Data());
		if(!m_Socket)
			return;
		Batch.Clear();
	}
	const int I = Y * pLayer->m_Width + X;
	const auto &Tile = pLayer->m_pTiles[I];
	uint8_t aData[7] = {Tile.m_Index, Tile.m_Flags};
	if(Kind == 1)
	{
		const auto &Extra = static_cast<const CLayerTele *>(pLayer)->m_pTeleTile[I];
		aData[2] = Extra.m_Number;
		aData[3] = Extra.m_Type;
	}
	else if(Kind == 2)
	{
		const auto &Extra = static_cast<const CLayerSpeedup *>(pLayer)->m_pSpeedupTile[I];
		aData[2] = Extra.m_Force;
		aData[3] = Extra.m_MaxSpeed;
		aData[4] = Extra.m_Type;
		aData[5] = (uint16_t)Extra.m_Angle >> 8;
		aData[6] = Extra.m_Angle & 255;
	}
	else if(Kind == 3)
	{
		const auto &Extra = static_cast<const CLayerSwitch *>(pLayer)->m_pSwitchTile[I];
		aData[2] = Extra.m_Number;
		aData[3] = Extra.m_Type;
		aData[4] = Extra.m_Flags;
		aData[5] = Extra.m_Delay;
	}
	else if(Kind == 4)
	{
		const auto &Extra = static_cast<const CLayerTune *>(pLayer)->m_pTuneTile[I];
		aData[2] = Extra.m_Number;
		aData[3] = Extra.m_Type;
	}
	Batch.Append(Group, Layer, X, Y, Kind, aData, TILE_STRIDES[Kind]);
}

void CMultiMappingSession::ApplyTiles(CPacketReader &Reader, std::span<const uint8_t> Edit)
{
	const int Group = Reader.ReadS32();
	const int Layer = Reader.ReadS32();
	const int Kind = Reader.ReadU8();
	auto &vGroups = Editor()->Map()->m_vpGroups;
	if(Group < 0 || Group >= (int)vGroups.size())
		return;
	auto &vLayers = vGroups[Group]->m_vpLayers;
	if(Layer < 0 || Layer >= (int)vLayers.size())
		return;
	auto *pLayer = dynamic_cast<CLayerTiles *>(vLayers[Layer].get());
	if(!pLayer || Kind != TileKind(pLayer) || !ValidateTileRuns(Edit.subspan(MULTIMAPPING_HEADER_SIZE), pLayer->m_Width, pLayer->m_Height))
		return;
	if(m_RemoteEvent)
		InvalidateHistory(Edit);
	auto *pTele = dynamic_cast<CLayerTele *>(pLayer);
	auto *pSpeedup = dynamic_cast<CLayerSpeedup *>(pLayer);
	auto *pSwitch = dynamic_cast<CLayerSwitch *>(pLayer);
	auto *pTune = dynamic_cast<CLayerTune *>(pLayer);
	while(Reader.HasBytes(10))
	{
		const int X = Reader.ReadS32();
		const int Y = Reader.ReadS32();
		const int Length = Reader.ReadU16();
		const int Count = Length & 32767;
		const bool Repeat = Length & 32768;
		if(m_RemoteEvent)
			ExcludeTiles(pLayer, X, Y, Count);
		uint8_t aData[7] = {};
		for(int j = 0; j < Count; ++j)
		{
			if(!Repeat || !j)
				Reader.ReadBytes(aData, TILE_STRIDES[Kind]);
			const int I = Y * pLayer->m_Width + X + j;
			pLayer->m_pTiles[I] = CTile{aData[0], (uint8_t)(aData[1] & 15)};
			if(pTele)
				pTele->m_pTeleTile[I] = {aData[2], aData[3]};
			else if(pSpeedup)
			{
				auto &Extra = pSpeedup->m_pSpeedupTile[I];
				Extra.m_Force = aData[2];
				Extra.m_MaxSpeed = aData[3];
				Extra.m_Type = aData[4];
				Extra.m_Angle = (int16_t)((aData[5] << 8) | aData[6]);
			}
			else if(pSwitch)
				pSwitch->m_pSwitchTile[I] = {aData[2], aData[3], aData[4], aData[5]};
			else if(pTune)
				pTune->m_pTuneTile[I] = {aData[2], aData[3]};
		}
	}
	Editor()->Map()->OnModify();
}

void CMultiMappingSession::SyncTiles(int Group, int Layer, int X, int Y, int Width, int Height)
{
	if(!IsLive() || m_ApplyingRemote)
		return;
	const auto &vGroups = Editor()->Map()->m_vpGroups;
	if(Group < 0 || Group >= (int)vGroups.size() || Layer < 0 || Layer >= (int)vGroups[Group]->m_vpLayers.size())
		return;
	auto *pTiles = dynamic_cast<CLayerTiles *>(vGroups[Group]->m_vpLayers[Layer].get());
	if(!pTiles)
		return;
	const int EndX = Width < 0 ? pTiles->m_Width : minimum(X + Width, pTiles->m_Width);
	const int EndY = Height < 0 ? pTiles->m_Height : minimum(Y + Height, pTiles->m_Height);
	for(int y = maximum(0, Y); y < EndY && m_Socket; ++y)
		for(int x = maximum(0, X); x < EndX; ++x)
			NotifyTileChange(pTiles, x, y);
	FlushEdits();
}

void CMultiMappingSession::NotifyShift(int Group, int Layer, int Direction, int Amount, bool Undo)
{
	if(!IsLive() || m_ApplyingRemote)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_SHIFT);
	WriteS32(v, Group);
	WriteS32(v, Layer);
	WriteU8(v, Undo ? Direction ^ 1 : Direction);
	WriteS32(v, Amount);
	SendFrame(v);
	if(!Undo)
		return;
	auto pTiles = std::static_pointer_cast<CLayerTiles>(Editor()->Map()->m_vpGroups[Group]->m_vpLayers[Layer]);
	const int StartX = Direction == 1 ? pTiles->m_Width - Amount : 0;
	const int StartY = Direction == 3 ? pTiles->m_Height - Amount : 0;
	SyncTiles(Group, Layer, StartX, StartY, Direction <= 1 ? Amount : -1, Direction >= 2 ? Amount : -1);
}

void CMultiMappingSession::NotifyLayerMove(int Group, int Layer, int Target)
{
	if(IsLive())
		NotifyLayersMove(Group, {Layer}, Group, {Target});
}

void CMultiMappingSession::NotifyLayersMove(int From, std::vector<int> vLayers, int To, std::vector<int> vTargets)
{
	if(!IsLive() || m_ApplyingRemote || vLayers.empty() || vLayers.size() != vTargets.size())
		return;
	InvalidateLayerCache();
	std::sort(vLayers.begin(), vLayers.end());
	std::sort(vTargets.begin(), vTargets.end());
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_LAYER_MOVE);
	WriteS32(v, From);
	WriteS32(v, To);
	for(size_t i = 0; i < vLayers.size(); ++i)
	{
		WriteS32(v, vLayers[i]);
		WriteS32(v, vTargets[i]);
	}
	SendFrame(v);
}

void CMultiMappingSession::NotifyAddGroup(int InsertIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	InvalidateLayerCache();
	SendStructAddGroup(InsertIdx < 0 ? (int)Editor()->Map()->m_vpGroups.size() - 1 : InsertIdx);
}

void CMultiMappingSession::NotifyDelGroup(int GroupIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	InvalidateLayerCache();
	SendStructDelGroup(GroupIdx);
}

void CMultiMappingSession::SyncGroupProperties(int GroupIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	const auto &vGroups = Editor()->Map()->m_vpGroups;
	if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
		return;
	const auto &pGroup = vGroups[GroupIdx];
	NotifyRenameGroup(GroupIdx, pGroup->m_aName);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::POS_X, pGroup->m_OffsetX);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::POS_Y, pGroup->m_OffsetY);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::PARA_X, pGroup->m_ParallaxX);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::PARA_Y, pGroup->m_ParallaxY);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::USE_CLIPPING, pGroup->m_UseClipping);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::CLIP_X, pGroup->m_ClipX);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::CLIP_Y, pGroup->m_ClipY);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::CLIP_W, pGroup->m_ClipW);
	NotifyGroupProp(GroupIdx, (int)EGroupProp::CLIP_H, pGroup->m_ClipH);
}

void CMultiMappingSession::NotifyAddLayer(int GroupIdx, int LayerIdx, int LayerType, const char *pName, int SubType)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	InvalidateLayerCache();
	SendStructAddLayer(GroupIdx, LayerIdx, LayerType, pName, SubType);
}

void CMultiMappingSession::NotifyDelLayer(int GroupIdx, int LayerIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	InvalidateLayerCache();
	SendStructDelLayer(GroupIdx, LayerIdx);
}

void CMultiMappingSession::SyncLayerContents(int GroupIdx, int LayerIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	auto &vGroups = Editor()->Map()->m_vpGroups;
	if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
		return;
	auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
	if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
		return;
	auto &pLayer = vLayers[LayerIdx];

	if(pLayer->m_Type == LAYERTYPE_TILES)
	{
		auto pTiles = std::static_pointer_cast<CLayerTiles>(pLayer);
		// Resend dimensions/props first so the receiver's recreated layer matches
		// before relying on the CRC/row-sync path below, which refuses to repair
		// a size mismatch.
		SendStructLayerProp(GroupIdx, LayerIdx, (int)ETilesProp::WIDTH, pTiles->m_Width);
		SendStructLayerProp(GroupIdx, LayerIdx, (int)ETilesProp::HEIGHT, pTiles->m_Height);
		SendStructLayerProp(GroupIdx, LayerIdx, (int)ETilesProp::COLOR, PackColor(pTiles->m_Color));
		SendStructLayerProp(GroupIdx, LayerIdx, (int)ETilesProp::SEED, pTiles->m_Seed);
		SendStructLayerProp(GroupIdx, LayerIdx, (int)ETilesProp::COLOR_ENV, pTiles->m_ColorEnv);
		SendStructLayerProp(GroupIdx, LayerIdx, (int)ETilesProp::COLOR_ENV_OFFSET, pTiles->m_ColorEnvOffset);
		SendStructLayerProp(GroupIdx, LayerIdx, (int)ETilesProp::LIVE_GAMETILES, pTiles->m_LiveGameTiles ? 1 : 0);
		if(pTiles->m_Image >= 0)
			SendStructSetImage(GroupIdx, LayerIdx, pTiles->m_Image);
		SendStructLayerProp(GroupIdx, LayerIdx, (int)ETilesProp::AUTOMAPPER, pTiles->m_AutomapperConfig);
		SyncTiles(GroupIdx, LayerIdx);
	}
	else if(pLayer->m_Type == LAYERTYPE_QUADS)
	{
		auto pQuads = std::static_pointer_cast<CLayerQuads>(pLayer);
		if(pQuads->m_Image >= 0)
			SendStructSetImage(GroupIdx, LayerIdx, pQuads->m_Image);
		for(int i = 0; i < (int)pQuads->m_vQuads.size(); i++)
			SendQuadAdd(GroupIdx, LayerIdx, i, pQuads->m_vQuads[i]);
	}
	else if(pLayer->m_Type == LAYERTYPE_SOUNDS)
	{
		auto pSounds = std::static_pointer_cast<CLayerSounds>(pLayer);
		if(pSounds->m_Sound >= 0)
			SendStructSetSound(GroupIdx, LayerIdx, pSounds->m_Sound);
		for(int i = 0; i < (int)pSounds->m_vSources.size(); i++)
			SendStructAddSoundSource(GroupIdx, LayerIdx, i);
	}
}

void CMultiMappingSession::NotifySetImage(int GroupIdx, int LayerIdx, int ImageIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructSetImage(GroupIdx, LayerIdx, ImageIdx);
}

void CMultiMappingSession::NotifyRenameGroup(int GroupIdx, const char *pName)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructRenameGroup(GroupIdx, pName);
}

void CMultiMappingSession::NotifyRenameLayer(int GroupIdx, int LayerIdx, const char *pName)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructRenameLayer(GroupIdx, LayerIdx, pName);
}

void CMultiMappingSession::SendStructAddGroup(int InsertIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_ADD_GROUP);
	WriteS32(vPacket, InsertIdx);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructDelGroup(int GroupIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_DEL_GROUP);
	WriteS32(vPacket, GroupIdx);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructAddLayer(int GroupIdx, int LayerIdx, int LayerType, const char *pName, int SubType)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_ADD_LAYER);
	WriteS32(vPacket, GroupIdx);
	WriteS32(vPacket, LayerIdx);
	WriteU8(vPacket, (uint8_t)LayerType);
	WriteU8(vPacket, (uint8_t)SubType);
	int NameLen = str_length(pName);
	WriteString(vPacket, pName, NameLen);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructDelLayer(int GroupIdx, int LayerIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_DEL_LAYER);
	WriteS32(vPacket, GroupIdx);
	WriteS32(vPacket, LayerIdx);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructSetImage(int GroupIdx, int LayerIdx, int ImageIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_SET_IMAGE);
	WriteS32(vPacket, GroupIdx);
	WriteS32(vPacket, LayerIdx);
	WriteS32(vPacket, ImageIdx);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructRenameGroup(int GroupIdx, const char *pName)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_RENAME_GROUP);
	WriteS32(vPacket, GroupIdx);
	int NameLen = str_length(pName);
	WriteString(vPacket, pName, NameLen);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructRenameLayer(int GroupIdx, int LayerIdx, const char *pName)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_RENAME_LAYER);
	WriteS32(vPacket, GroupIdx);
	WriteS32(vPacket, LayerIdx);
	int NameLen = str_length(pName);
	WriteString(vPacket, pName, NameLen);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructLayerProp(int GroupIdx, int LayerIdx, int PropId, int Value)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_LAYER_PROP);
	WriteS32(vPacket, GroupIdx);
	WriteS32(vPacket, LayerIdx);
	WriteU8(vPacket, (uint8_t)PropId);
	WriteS32(vPacket, Value);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructAddImage(const char *pName, bool External, const uint8_t *pData, int DataSize)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_ADD_IMAGE);
	WriteU8(vPacket, External ? 1 : 0);
	int NameLen = str_length(pName);
	WriteString(vPacket, pName, NameLen);
	WriteS32(vPacket, DataSize);
	if(DataSize > 0 && pData)
		WriteBytes(vPacket, pData, DataSize);
	SendFrame(vPacket);
}

void CMultiMappingSession::NotifyLayerProp(int GroupIdx, int LayerIdx, int PropId, int Value)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructLayerProp(GroupIdx, LayerIdx, PropId, Value);
}

void CMultiMappingSession::NotifyAddImage(const char *pName, bool External, const uint8_t *pData, int DataSize)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructAddImage(pName, External, pData, DataSize);
}

void CMultiMappingSession::SendStructDelImage(int ImageIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_DEL_IMAGE);
	WriteS32(vPacket, ImageIdx);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructEmbedImage(int ImageIdx, const uint8_t *pData, int DataSize)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_EMBED_IMAGE);
	WriteS32(vPacket, ImageIdx);
	WriteS32(vPacket, DataSize);
	if(DataSize > 0 && pData)
		WriteBytes(vPacket, pData, DataSize);
	SendFrame(vPacket);
}

void CMultiMappingSession::SendStructExternImage(int ImageIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> vPacket;
	WriteHeader(vPacket, PACKET_STRUCT_EXTERN_IMAGE);
	WriteS32(vPacket, ImageIdx);
	SendFrame(vPacket);
}

void CMultiMappingSession::NotifyDelImage(int ImageIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructDelImage(ImageIdx);
}

void CMultiMappingSession::NotifyEmbedImage(int ImageIdx, const uint8_t *pData, int DataSize)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructEmbedImage(ImageIdx, pData, DataSize);
}

void CMultiMappingSession::NotifyExternImage(int ImageIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructExternImage(ImageIdx);
}

void CMultiMappingSession::SendStructAddSound(const char *pName, const uint8_t *pData, int DataSize)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_STRUCT_ADD_SOUND);
	int NameLen = str_length(pName);
	WriteString(v, pName, NameLen);
	WriteS32(v, DataSize);
	if(DataSize > 0 && pData)
		WriteBytes(v, pData, DataSize);
	SendFrame(v);
}

void CMultiMappingSession::SendStructDelSound(int SoundIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_STRUCT_DEL_SOUND);
	WriteS32(v, SoundIdx);
	SendFrame(v);
}

void CMultiMappingSession::NotifyAddSound(const char *pName, const uint8_t *pData, int DataSize)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructAddSound(pName, pData, DataSize);
}

void CMultiMappingSession::NotifyDelSound(int SoundIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructDelSound(SoundIdx);
}

void CMultiMappingSession::SendStructSetSound(int GroupIdx, int LayerIdx, int SoundIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_STRUCT_SET_SOUND);
	WriteS32(v, GroupIdx);
	WriteS32(v, LayerIdx);
	WriteS32(v, SoundIdx);
	SendFrame(v);
}

void CMultiMappingSession::NotifySetSound(int GroupIdx, int LayerIdx, int SoundIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructSetSound(GroupIdx, LayerIdx, SoundIdx);
}

void CMultiMappingSession::SendStructAddSoundSource(int GroupIdx, int LayerIdx, int SourceIdx)
{
	if(m_Socket == nullptr)
		return;
	auto &vGroups = Editor()->Map()->m_vpGroups;
	if(GroupIdx < 0 || GroupIdx >= (int)vGroups.size())
		return;
	auto &vLayers = vGroups[GroupIdx]->m_vpLayers;
	if(LayerIdx < 0 || LayerIdx >= (int)vLayers.size())
		return;
	if(vLayers[LayerIdx]->m_Type != LAYERTYPE_SOUNDS)
		return;
	auto pSounds = std::static_pointer_cast<CLayerSounds>(vLayers[LayerIdx]);
	if(SourceIdx < 0 || SourceIdx >= (int)pSounds->m_vSources.size())
		return;

	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_STRUCT_ADD_SOUND_SOURCE);
	WriteS32(v, GroupIdx);
	WriteS32(v, LayerIdx);
	WriteS32(v, SourceIdx);
	WriteSoundSource(v, pSounds->m_vSources[SourceIdx]);
	SendFrame(v);
}

void CMultiMappingSession::NotifyAddSoundSource(int GroupIdx, int LayerIdx, int SourceIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructAddSoundSource(GroupIdx, LayerIdx, SourceIdx);
}

void CMultiMappingSession::SendStructDelSoundSource(int GroupIdx, int LayerIdx, int SourceIdx)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_STRUCT_DEL_SOUND_SOURCE);
	WriteS32(v, GroupIdx);
	WriteS32(v, LayerIdx);
	WriteS32(v, SourceIdx);
	SendFrame(v);
}

void CMultiMappingSession::NotifyDelSoundSource(int GroupIdx, int LayerIdx, int SourceIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructDelSoundSource(GroupIdx, LayerIdx, SourceIdx);
}

void CMultiMappingSession::SendStructEditSoundSource(int GroupIdx, int LayerIdx, int SourceIdx, int PropId, int Value)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_STRUCT_EDIT_SOUND_SOURCE);
	WriteS32(v, GroupIdx);
	WriteS32(v, LayerIdx);
	WriteS32(v, SourceIdx);
	WriteU8(v, (uint8_t)PropId);
	WriteS32(v, Value);
	SendFrame(v);
}

void CMultiMappingSession::NotifyEditSoundSource(int GroupIdx, int LayerIdx, int SourceIdx, int PropId, int Value)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendStructEditSoundSource(GroupIdx, LayerIdx, SourceIdx, PropId, Value);
}

void CMultiMappingSession::SendQuadAdd(int GroupIdx, int LayerIdx, int QuadIdx, const CQuad &Quad)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_QUAD_ADD);
	MultiMappingProtocol::WriteS32(v, GroupIdx);
	MultiMappingProtocol::WriteS32(v, LayerIdx);
	MultiMappingProtocol::WriteS32(v, QuadIdx);
	WriteQuad(v, Quad);
	SendFrame(v);
}

void CMultiMappingSession::SendQuadDel(int GroupIdx, int LayerIdx, int QuadIdx)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_QUAD_DEL);
	MultiMappingProtocol::WriteS32(v, GroupIdx);
	MultiMappingProtocol::WriteS32(v, LayerIdx);
	MultiMappingProtocol::WriteS32(v, QuadIdx);
	SendFrame(v);
}

void CMultiMappingSession::SendQuadPoints(int GroupIdx, int LayerIdx, int QuadIdx, const CPoint *pPoints)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_QUAD_POINTS);
	MultiMappingProtocol::WriteS32(v, GroupIdx);
	MultiMappingProtocol::WriteS32(v, LayerIdx);
	MultiMappingProtocol::WriteS32(v, QuadIdx);
	for(int i = 0; i < 5; i++)
	{
		MultiMappingProtocol::WriteS32(v, pPoints[i].x);
		MultiMappingProtocol::WriteS32(v, pPoints[i].y);
	}
	SendFrame(v);
}

void CMultiMappingSession::SendQuadColors(int GroupIdx, int LayerIdx, int QuadIdx, const CColor *pColors)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_QUAD_COLORS);
	MultiMappingProtocol::WriteS32(v, GroupIdx);
	MultiMappingProtocol::WriteS32(v, LayerIdx);
	MultiMappingProtocol::WriteS32(v, QuadIdx);
	for(int i = 0; i < 4; i++)
	{
		MultiMappingProtocol::WriteS32(v, pColors[i].r);
		MultiMappingProtocol::WriteS32(v, pColors[i].g);
		MultiMappingProtocol::WriteS32(v, pColors[i].b);
		MultiMappingProtocol::WriteS32(v, pColors[i].a);
	}
	SendFrame(v);
}

void CMultiMappingSession::SendQuadProp(int GroupIdx, int LayerIdx, int QuadIdx, int Prop, int Value)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_QUAD_PROP);
	MultiMappingProtocol::WriteS32(v, GroupIdx);
	MultiMappingProtocol::WriteS32(v, LayerIdx);
	MultiMappingProtocol::WriteS32(v, QuadIdx);
	MultiMappingProtocol::WriteU8(v, (uint8_t)Prop);
	MultiMappingProtocol::WriteS32(v, Value);
	SendFrame(v);
}

void CMultiMappingSession::SendQuadPointProp(int GroupIdx, int LayerIdx, int QuadIdx, int PointIdx, int Prop, int Value)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_QUAD_POINT_PROP);
	MultiMappingProtocol::WriteS32(v, GroupIdx);
	MultiMappingProtocol::WriteS32(v, LayerIdx);
	MultiMappingProtocol::WriteS32(v, QuadIdx);
	MultiMappingProtocol::WriteU8(v, (uint8_t)PointIdx);
	MultiMappingProtocol::WriteU8(v, (uint8_t)Prop);
	MultiMappingProtocol::WriteS32(v, Value);
	SendFrame(v);
}

void CMultiMappingSession::NotifyAddQuad(int GroupIdx, int LayerIdx, int QuadIdx, const CQuad &Quad)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	m_DbgQuadSent++;
	SendQuadAdd(GroupIdx, LayerIdx, QuadIdx, Quad);
}

void CMultiMappingSession::NotifyDelQuad(int GroupIdx, int LayerIdx, int QuadIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	m_DbgQuadSent++;
	SendQuadDel(GroupIdx, LayerIdx, QuadIdx);
}

void CMultiMappingSession::NotifyQuadPoints(int GroupIdx, int LayerIdx, int QuadIdx, const CPoint *pPoints)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	m_DbgQuadSent++;
	SendQuadPoints(GroupIdx, LayerIdx, QuadIdx, pPoints);
}

void CMultiMappingSession::NotifyQuadColors(int GroupIdx, int LayerIdx, int QuadIdx, const CColor *pColors)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	m_DbgQuadSent++;
	SendQuadColors(GroupIdx, LayerIdx, QuadIdx, pColors);
}

void CMultiMappingSession::NotifyQuadProp(int GroupIdx, int LayerIdx, int QuadIdx, int Prop, int Value)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	m_DbgQuadSent++;
	SendQuadProp(GroupIdx, LayerIdx, QuadIdx, Prop, Value);
}

void CMultiMappingSession::NotifyQuadPointProp(int GroupIdx, int LayerIdx, int QuadIdx, int PointIdx, int Prop, int Value)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	m_DbgQuadSent++;
	SendQuadPointProp(GroupIdx, LayerIdx, QuadIdx, PointIdx, Prop, Value);
}

void CMultiMappingSession::SendLayerFlags(int GroupIdx, int LayerIdx, int Flags)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_LAYER_FLAGS);
	MultiMappingProtocol::WriteS32(v, GroupIdx);
	MultiMappingProtocol::WriteS32(v, LayerIdx);
	MultiMappingProtocol::WriteS32(v, Flags);
	SendFrame(v);
}

void CMultiMappingSession::NotifyLayerFlags(int GroupIdx, int LayerIdx, int Flags)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendLayerFlags(GroupIdx, LayerIdx, Flags);
}

void CMultiMappingSession::SendGroupProp(int GroupIdx, int PropId, int Value)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_GROUP_PROP);
	MultiMappingProtocol::WriteS32(v, GroupIdx);
	MultiMappingProtocol::WriteU8(v, (uint8_t)PropId);
	MultiMappingProtocol::WriteS32(v, Value);
	SendFrame(v);
}

void CMultiMappingSession::NotifyGroupProp(int GroupIdx, int PropId, int Value)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	if(PropId == (int)EGroupProp::ORDER)
		InvalidateLayerCache();
	SendGroupProp(GroupIdx, PropId, Value);
}

void CMultiMappingSession::SendSettingAdd(int CmdIdx, const char *pCmd)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_SETTING_ADD);
	MultiMappingProtocol::WriteS32(v, CmdIdx);
	MultiMappingProtocol::WriteString(v, pCmd, str_length(pCmd));
	SendFrame(v);
}

void CMultiMappingSession::SendSettingDel(int CmdIdx)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_SETTING_DEL);
	MultiMappingProtocol::WriteS32(v, CmdIdx);
	SendFrame(v);
}

void CMultiMappingSession::SendSettingEdit(int CmdIdx, const char *pCmd)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_SETTING_EDIT);
	MultiMappingProtocol::WriteS32(v, CmdIdx);
	MultiMappingProtocol::WriteString(v, pCmd, str_length(pCmd));
	SendFrame(v);
}

void CMultiMappingSession::SendSettingMove(int CmdIdx, int Direction)
{
	std::vector<uint8_t> v;
	MultiMappingProtocol::WriteHeader(v, MultiMappingProtocol::PACKET_SETTING_MOVE);
	MultiMappingProtocol::WriteS32(v, CmdIdx);
	MultiMappingProtocol::WriteS32(v, CmdIdx + Direction);
	SendFrame(v);
}

void CMultiMappingSession::NotifySettingAdd(int CmdIdx, const char *pCmd)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendSettingAdd(CmdIdx, pCmd);
}

void CMultiMappingSession::NotifySettingDel(int CmdIdx)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendSettingDel(CmdIdx);
}

void CMultiMappingSession::NotifySettingEdit(int CmdIdx, const char *pCmd)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendSettingEdit(CmdIdx, pCmd);
}

void CMultiMappingSession::NotifySettingMove(int CmdIdx, int Direction)
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendSettingMove(CmdIdx, Direction);
}

void CMultiMappingSession::NotifyEditorSettings()
{
	if(m_State != STATE_LIVE || m_ApplyingRemote)
		return;
	SendEditorSettings();
}

void CMultiMappingSession::SendMapStart(const char *pName, int TotalSize, uint8_t TargetSlot)
{
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_MAP_START);
	WriteU8(v, TargetSlot);
	WriteS32(v, TotalSize);
	WriteString(v, pName, str_length(pName));
	SendFrame(v);
}

void CMultiMappingSession::SendMapChunk(int Offset, const uint8_t *pData, int DataLen)
{
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_MAP_CHUNK);
	WriteS32(v, Offset);
	WriteU16(v, (uint16_t)DataLen);
	v.insert(v.end(), pData, pData + DataLen);
	SendFrame(v);
}

void CMultiMappingSession::SendMapEnd()
{
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_MAP_END);
	SendFrame(v);
}

void CMultiMappingSession::SendMapNew()
{
	if(m_State != STATE_LIVE || !m_IsCreator)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_MAP_NEW);
	SendFrame(v);
}

void CMultiMappingSession::SendEditorSettings()
{
	if(m_State != STATE_LIVE)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_EDITOR_SETTINGS);
	WriteU8(v, Editor()->m_BrushColorEnabled ? 1 : 0);
	int AllowUnused = 0;
	if(Editor()->m_AllowPlaceUnusedTiles == CEditor::EUnusedEntities::ALLOWED_EXPLICIT)
		AllowUnused = 1;
	else if(Editor()->m_AllowPlaceUnusedTiles == CEditor::EUnusedEntities::ALLOWED_IMPLICIT)
		AllowUnused = 2;
	WriteU8(v, static_cast<uint8_t>(AllowUnused));
	WriteU8(v, static_cast<uint8_t>(Editor()->m_ShowTileInfo));
	WriteU8(v, Editor()->m_ShowEnvelopePreview ? 1 : 0);
	WriteU8(v, g_Config.m_EdAlignQuads ? 1 : 0);
	WriteU8(v, g_Config.m_EdShowQuadsRect ? 1 : 0);
	WriteU8(v, g_Config.m_EdAutoMapReload ? 1 : 0);
	WriteU8(v, g_Config.m_EdLayerSelector ? 1 : 0);
	WriteU8(v, g_Config.m_EdShowIngameEntities ? 1 : 0);
	SendFrame(v);
}

void CMultiMappingSession::SendActivity(EActivity Activity)
{
	if(m_Socket == nullptr)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_ACTIVITY);
	WriteU8(v, static_cast<uint8_t>(Activity));
	SendFrame(v);
}

void CMultiMappingSession::UpdateTransfers()
{
	// Deferred map transfer: wait for the save job to finish AND for any transfer
	// already being fed into the send queue to drain — starting a second one
	// would overwrite m_vMapSendBuf mid-flight, so the receiver would get the
	// tail of a different map than the size its MAP_START announced.
	if(m_PendingMapTransfer && !m_MapSendActive && Editor()->m_WriterFinishJobs.empty())
	{
		m_PendingMapTransfer = false;
		static const char *s_pTmpPath = "multimapping_transfer_tmp.map";
		IOHANDLE File = Editor()->Storage()->OpenFile(s_pTmpPath, IOFLAG_READ, IStorage::TYPE_SAVE);
		if(!File)
		{
			Fail("Map save failed");
			return;
		}
		const int64_t Size = io_length(File);
		if(Size < 8 || Size > 50 * 1024 * 1024)
		{
			io_close(File);
			Editor()->Storage()->RemoveFile(s_pTmpPath, IStorage::TYPE_SAVE);
			Fail("Invalid map size");
			return;
		}
		std::vector<uint8_t> vData(Size);
		const auto Read = io_read(File, vData.data(), (unsigned)Size);
		io_close(File);
		Editor()->Storage()->RemoveFile(s_pTmpPath, IStorage::TYPE_SAVE);
		if(Read != Size)
		{
			Fail("Map read failed");
			return;
		}
		const char *pFilename = Editor()->Map()->m_aFilename;
		const char *pBaseName = pFilename[0] ? pFilename : "untitled.map";
		for(const char *p = pBaseName; *p; p++)
			if(*p == '/' || *p == '\\')
				pBaseName = p + 1;
		log_debug("multimapping", "MapTransfer: sending '%s' (%d bytes) target=%d", pBaseName, (int)vData.size(), m_PendingMapTransferTarget);
		SendMapStart(pBaseName, (int)vData.size(), m_PendingMapTransferTarget);
		m_vMapSendBuf = std::move(vData);
		m_MapSendOffset = 0;
		m_MapSendActive = true;
	}

	if(m_ResendMap && m_PendingEdits.empty() && !m_MapSendActive && !m_PendingMapTransfer && Editor()->m_WriterFinishJobs.empty())
	{
		m_ResendMap = false;
		StartMapTransfer();
	}

	// Late-join map push (authority only): send queued new joiners their
	// initial full map, one at a time, once any in-flight save/transfer is done.
	if(m_State == STATE_LIVE && !m_ApplyingRemote && m_IsCreator && !m_PendingMapTransfer && !m_MapSendActive &&
		m_PendingEdits.empty() && !m_vPendingLateJoinTargets.empty() && Editor()->m_WriterFinishJobs.empty())
	{
		uint8_t TargetSlot = m_vPendingLateJoinTargets.front();
		m_vPendingLateJoinTargets.erase(m_vPendingLateJoinTargets.begin());
		StartMapTransfer(TargetSlot);
	}
}

void CMultiMappingSession::OnBackgroundUpdate()
{
	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcMultiMappingEnabled)
	{
		if(m_Socket)
			Disconnect();
		return;
	}
	if(m_State < STATE_CONNECTING || m_Socket == nullptr)
		return;
	if(m_State == STATE_CONNECTING && m_ConnectStartTime != 0)
		return;

	if(IsLive() && m_EnvDirty && !Editor()->Input()->KeyIsPressed(KEY_MOUSE_1))
	{
		m_EnvDirty = false;
		TriggerEnvelopeResync();
	}
	FlushEdits();
	if(!m_Socket)
		return;
	ProcessNetwork();
	if(m_Socket && IsLive())
	{
		FeedEdits();
		UpdateTransfers();
	}
	if(m_Socket == nullptr)
		return;

	int64_t Now = time_get();
	int64_t Freq = time_freq();

	// Stale server detection
	if(Now - m_LastServerPacketTime > Freq * 30)
	{
		str_copy(m_aErrorMsg, "Connection lost");
		PushLog("Connection lost");
		m_State = STATE_ERROR;
		CloseSocket();
		return;
	}

	// Heartbeat every 5 seconds
	if(m_State >= STATE_WAITING && Now - m_LastHeartbeatTime > Freq * 5)
	{
		SendHeartbeat();
		m_LastHeartbeatTime = Now;
	}

	// Ping every 2 seconds to measure RTT
	if(m_State == STATE_LIVE && Now - m_LastPingTime > Freq * (m_LastPingSentTime ? 10 : 2))
	{
		SendPing();
		m_LastPingTime = Now;
	}

	// Determine current activity and send if changed
	EActivity Current = ACTIVITY_AWAY;
	if(g_Config.m_ClEditor)
	{
		if(Editor()->m_ShowPicker)
			Current = ACTIVITY_PICKER;
		else if(Editor()->m_Dialog != DIALOG_NONE)
			Current = ACTIVITY_DIALOG;
		else if(Editor()->m_ActiveExtraEditor == CEditor::EXTRAEDITOR_SERVER_SETTINGS)
			Current = ACTIVITY_SETTINGS;
		else if(Editor()->m_ActiveExtraEditor == CEditor::EXTRAEDITOR_ENVELOPES)
			Current = ACTIVITY_ENVELOPES;
		else
			Current = ACTIVITY_MAPPING;
	}
	else
	{
		Current = m_LocalTestingActive ? ACTIVITY_TESTING : ACTIVITY_AWAY;
	}

	if(Current != m_LastLocalActivity)
	{
		m_LastLocalActivity = Current;
		SendActivity(Current);
	}

	// Feed the in-flight map transfer, bounded per tick and only while the send
	// queue has drained — this is what keeps a big map from overflowing the
	// outbound buffer or starving the heartbeat.
	if(m_MapSendActive)
	{
		const int QueueSoftLimit = 512 * 1024;
		const int ChunkSize = 32768;
		int Budget = 4;
		while(m_MapSendActive && Budget-- > 0 &&
			(int)(m_vSendBuf.size() - m_SendBufOffset) < QueueSoftLimit)
		{
			int Len = minimum(ChunkSize, (int)m_vMapSendBuf.size() - m_MapSendOffset);
			SendMapChunk(m_MapSendOffset, m_vMapSendBuf.data() + m_MapSendOffset, Len);
			m_MapSendOffset += Len;
			if(m_MapSendOffset >= (int)m_vMapSendBuf.size())
			{
				SendMapEnd();
				m_MapSendActive = false;
				m_MapSendOffset = 0;
				m_vMapSendBuf.clear();
				m_vMapSendBuf.shrink_to_fit();
			}
			if(m_Socket == nullptr)
				return;
		}
	}

	// Drain outbound TCP buffer even while the editor isn't the active view
	// (e.g. while test-playing the map) РІР‚вЂќ otherwise queued heartbeats/pings/
	// sync data just pile up until the editor regains focus.
	DrainSendBuf();
}

void CMultiMappingSession::StartMapTransfer(uint8_t TargetSlot)
{
	if(!IsLive() || m_ApplyingRemote)
		return;
	InvalidateLayerCache();
	FlushEdits();
	if(!m_PendingEdits.empty() || m_EnvDirty || m_PendingMapTransfer || m_MapSendActive || !Editor()->m_WriterFinishJobs.empty())
	{
		if(TargetSlot == 0xff)
			m_ResendMap = true;
		else
			m_vPendingLateJoinTargets.push_back(TargetSlot);
		return;
	}
	static const char *s_pTmpPath = "multimapping_transfer_tmp.map";
	Editor()->Storage()->RemoveFile(s_pTmpPath, IStorage::TYPE_SAVE);
	if(TargetSlot == 0xff)
		RememberEnvelopes();
	if(!Editor()->Save(s_pTmpPath))
	{
		Fail("Map save failed");
		return;
	}
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_SNAPSHOT);
	WriteU8(v, TargetSlot);
	WriteU64(v, m_Revision);
	SendFrame(v);
	m_PendingMapTransfer = true;
	m_PendingMapTransferTarget = TargetSlot;
}

static std::vector<uint8_t> EncodeEnvelope(const CEnvelope &Envelope, int Index)
{
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_ENVELOPE);
	WriteS32(v, Index);
	WriteU8(v, Envelope.GetChannels());
	WriteU8(v, Envelope.m_Synchronized);
	WriteU32(v, (uint32_t)Envelope.m_vPoints.size());
	WriteString(v, Envelope.m_aName, str_length(Envelope.m_aName));
	for(const auto &Point : Envelope.m_vPoints)
	{
		WriteS32(v, Point.m_Time.GetInternal());
		WriteS32(v, Point.m_Curvetype);
		for(int i = 0; i < CEnvPoint::MAX_CHANNELS; ++i)
		{
			WriteS32(v, Point.m_aValues[i]);
			WriteS32(v, Point.m_Bezier.m_aInTangentDeltaX[i].GetInternal());
			WriteS32(v, Point.m_Bezier.m_aInTangentDeltaY[i]);
			WriteS32(v, Point.m_Bezier.m_aOutTangentDeltaX[i].GetInternal());
			WriteS32(v, Point.m_Bezier.m_aOutTangentDeltaY[i]);
		}
	}
	return v;
}

void CMultiMappingSession::RememberEnvelopes()
{
	m_vEnvelopeOrder.clear();
	m_vEnvelopes.clear();
	for(const auto &pEnvelope : Editor()->Map()->m_vpEnvelopes)
	{
		m_vEnvelopeOrder.push_back(pEnvelope.get());
		m_vEnvelopes.push_back(EncodeEnvelope(*pEnvelope, (int)m_vEnvelopes.size()));
	}
}

void CMultiMappingSession::NotifyEnvelopeDelete(int Index)
{
	if(!IsLive() || m_ApplyingRemote)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_ENVELOPE_DELETE);
	WriteS32(v, Index);
	SendFrame(v);
	UpdateEnvelopeCache(Index, Index, false);
}

void CMultiMappingSession::NotifyEnvelopeMove(int From, int To)
{
	if(!IsLive() || m_ApplyingRemote || From == To)
		return;
	std::vector<uint8_t> v;
	WriteHeader(v, PACKET_ENVELOPE_MOVE);
	WriteS32(v, From);
	WriteS32(v, To);
	SendFrame(v);
	UpdateEnvelopeCache(From, To, true);
}

void CMultiMappingSession::UpdateEnvelopeCache(int Index, int Other, bool Move)
{
	if(Index < 0 || Index >= (int)m_vEnvelopes.size() || (Move && (Other < 0 || Other >= (int)m_vEnvelopes.size())))
	{
		RememberEnvelopes();
		return;
	}
	if(Move)
	{
		auto v = std::move(m_vEnvelopes[Index]);
		m_vEnvelopes.erase(m_vEnvelopes.begin() + Index);
		m_vEnvelopes.insert(m_vEnvelopes.begin() + Other, std::move(v));
		const auto *pOrder = m_vEnvelopeOrder[Index];
		m_vEnvelopeOrder.erase(m_vEnvelopeOrder.begin() + Index);
		m_vEnvelopeOrder.insert(m_vEnvelopeOrder.begin() + Other, pOrder);
	}
	else
	{
		m_vEnvelopes.erase(m_vEnvelopes.begin() + Index);
		m_vEnvelopeOrder.erase(m_vEnvelopeOrder.begin() + Index);
	}
	for(int i = minimum(Index, Other); i < (int)m_vEnvelopes.size(); ++i)
		SetIndex(m_vEnvelopes[i].data() + 6, i);
}

void CMultiMappingSession::NotifyEnvelopeInsert(int Index, bool Restore)
{
	if(!IsLive() || m_ApplyingRemote)
		return;
	auto *pMap = Editor()->Map();
	const auto &pEnvelope = pMap->m_vpEnvelopes[Index];
	auto v = EncodeEnvelope(*pEnvelope, Index);
	v[4] = PACKET_ENVELOPE_INSERT;
	SendFrame(v);
	if(Index <= (int)m_vEnvelopes.size())
	{
		v[4] = PACKET_ENVELOPE;
		m_vEnvelopes.insert(m_vEnvelopes.begin() + Index, std::move(v));
		m_vEnvelopeOrder.insert(m_vEnvelopeOrder.begin() + Index, pEnvelope.get());
		for(int i = Index; i < (int)m_vEnvelopes.size(); ++i)
			SetIndex(m_vEnvelopes[i].data() + 6, i);
	}
	if(!Restore)
		return;
	for(int g = 0; g < (int)pMap->m_vpGroups.size(); ++g)
	{
		const auto &vpLayers = pMap->m_vpGroups[g]->m_vpLayers;
		for(int l = 0; l < (int)vpLayers.size(); ++l)
		{
			const auto *pLayer = vpLayers[l].get();
			if(const auto *pTiles = dynamic_cast<const CLayerTiles *>(pLayer))
			{
				if(pTiles->m_ColorEnv == Index)
					NotifyLayerProp(g, l, (int)ETilesProp::COLOR_ENV, Index);
			}
			else if(const auto *pQuads = dynamic_cast<const CLayerQuads *>(pLayer))
			{
				for(int i = 0; i < (int)pQuads->m_vQuads.size(); ++i)
				{
					const auto &Quad = pQuads->m_vQuads[i];
					if(Quad.m_PosEnv == Index || Quad.m_ColorEnv == Index)
						NotifyQuadProp(g, l, i, (int)(Quad.m_PosEnv == Index ? EQuadProp::POS_ENV : EQuadProp::COLOR_ENV), Index);
				}
			}
			else if(const auto *pSounds = dynamic_cast<const CLayerSounds *>(pLayer))
			{
				for(int i = 0; i < (int)pSounds->m_vSources.size(); ++i)
				{
					const auto &Source = pSounds->m_vSources[i];
					if(Source.m_PosEnv == Index || Source.m_SoundEnv == Index)
						NotifyEditSoundSource(g, l, i, (int)(Source.m_PosEnv == Index ? ESoundProp::POS_ENV : ESoundProp::SOUND_ENV), Index);
				}
			}
		}
	}
}

void CMultiMappingSession::TriggerEnvelopeResync()
{
	const auto &vpEnvelopes = Editor()->Map()->m_vpEnvelopes;
	if(vpEnvelopes.size() < m_vEnvelopeOrder.size() ||
		!std::equal(m_vEnvelopeOrder.begin(), m_vEnvelopeOrder.end(), vpEnvelopes.begin(), [](const void *pOld, const auto &pNew) { return pOld == pNew.get(); }))
	{
		Fail("Unexpected envelope order");
		return;
	}
	for(size_t i = 0; i < vpEnvelopes.size(); ++i)
	{
		auto vData = EncodeEnvelope(*vpEnvelopes[i], (int)i);
		if(i == m_vEnvelopes.size())
		{
			NotifyEnvelopeInsert((int)i, false);
			if(!m_Socket)
				return;
			continue;
		}
		SetIndex(m_vEnvelopes[i].data() + 6, (int)i);
		if(vData != m_vEnvelopes[i])
		{
			m_vEnvelopes[i] = std::move(vData);
			SendFrame(m_vEnvelopes[i]);
			if(!m_Socket)
				return;
		}
	}
}

CUi::EPopupMenuFunctionResult CMultiMappingSession::PopupMultiMappingMain(void *pContext, CUIRect View, bool Active)
{
	CEditor *pEditor = static_cast<CEditor *>(pContext);
	CMultiMappingSession *pSession = &pEditor->m_MultiMappingSession;
	CUIRect Slot;

	if(pSession->m_State == STATE_ERROR && pSession->m_aErrorMsg[0])
	{
		View.HSplitTop(12.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, pSession->m_aErrorMsg, 10.0f, TEXTALIGN_MC);
		View.HSplitTop(4.0f, nullptr, &View);
	}

	if(pSession->m_State == STATE_IDLE || pSession->m_State == STATE_ERROR)
	{
		static int s_CreateButton = 0;
		View.HSplitTop(14.0f, &Slot, &View);
		if(pEditor->DoButton_MenuItem(&s_CreateButton, "Create room", 0, &Slot, BUTTONFLAG_LEFT, "Create a new MultiMapping room."))
		{
			pSession->Connect(nullptr, true);
			static SPopupMenuId s_PopupCreateId;
			pEditor->Ui()->DoPopupMenu(&s_PopupCreateId, View.x + View.w, View.y - 14.0f, 220.0f, 110.0f, pEditor, PopupMultiMappingCreate);
			return CUi::POPUP_CLOSE_CURRENT;
		}

		View.HSplitTop(4.0f, nullptr, &View);
		static int s_JoinButton = 0;
		View.HSplitTop(14.0f, &Slot, &View);
		if(pEditor->DoButton_MenuItem(&s_JoinButton, "Join room", 0, &Slot, BUTTONFLAG_LEFT, "Join an existing MultiMapping room."))
		{
			pSession->m_aErrorMsg[0] = '\0';
			static SPopupMenuId s_PopupJoinId;
			pEditor->Ui()->DoPopupMenu(&s_PopupJoinId, View.x + View.w, View.y - 14.0f, 220.0f, 110.0f, pEditor, PopupMultiMappingJoin);
			return CUi::POPUP_CLOSE_CURRENT;
		}
	}
	else if(pSession->m_State == STATE_WAITING || pSession->m_State == STATE_LIVE)
	{
		View.HSplitTop(12.0f, &Slot, &View);
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Room: %s", pSession->m_aRoomCode);
		pEditor->Ui()->DoLabel(&Slot, aBuf, 10.0f, TEXTALIGN_ML);

		View.HSplitTop(12.0f, &Slot, &View);
		str_format(aBuf, sizeof(aBuf), "Players: %d / %d", pSession->m_ParticipantCount, MAX_MULTIMAPPING_PLAYERS);
		pEditor->Ui()->DoLabel(&Slot, aBuf, 10.0f, TEXTALIGN_ML);

		if(pSession->m_State == STATE_LIVE)
		{
			View.HSplitTop(12.0f, &Slot, &View);
			str_format(aBuf, sizeof(aBuf), "Q tx:%d rx:%d", pSession->m_DbgQuadSent, pSession->m_DbgQuadRecv);
			pEditor->Ui()->DoLabel(&Slot, aBuf, 10.0f, TEXTALIGN_ML);
		}
	}

	if(pSession->m_State == STATE_CONNECTING || pSession->m_State == STATE_WAITING || pSession->m_State == STATE_LIVE)
	{
		View.HSplitTop(4.0f, nullptr, &View);
		static int s_DisconnectButton = 0;
		View.HSplitTop(14.0f, &Slot, &View);
		if(pEditor->DoButton_MenuItem(&s_DisconnectButton, "Disconnect", 0, &Slot, BUTTONFLAG_LEFT, "Leave the MultiMapping session."))
		{
			pSession->Disconnect();
			return CUi::POPUP_CLOSE_CURRENT;
		}
	}

	return CUi::POPUP_KEEP_OPEN;
}

CUi::EPopupMenuFunctionResult CMultiMappingSession::PopupMultiMappingCreate(void *pContext, CUIRect View, bool Active)
{
	CEditor *pEditor = static_cast<CEditor *>(pContext);
	CMultiMappingSession *pSession = &pEditor->m_MultiMappingSession;
	CUIRect Slot;

	View.HSplitTop(14.0f, &Slot, &View);
	char aBuf[64];
	if(pSession->m_aRoomCode[0])
		str_format(aBuf, sizeof(aBuf), "Code: %s", pSession->m_aRoomCode);
	else
		str_copy(aBuf, "Connecting...");
	pEditor->Ui()->DoLabel(&Slot, aBuf, 10.0f, TEXTALIGN_MC);

	View.HSplitTop(14.0f, &Slot, &View);
	str_format(aBuf, sizeof(aBuf), "Players: %d / %d", pSession->m_ParticipantCount, MAX_MULTIMAPPING_PLAYERS);
	pEditor->Ui()->DoLabel(&Slot, aBuf, 10.0f, TEXTALIGN_MC);

	if(pSession->m_aRoomCode[0])
	{
		View.HSplitTop(4.0f, nullptr, &View);
		static int s_CopyButton = 0;
		View.HSplitTop(14.0f, &Slot, &View);
		if(pEditor->DoButton_MenuItem(&s_CopyButton, "Copy Code", 0, &Slot, BUTTONFLAG_LEFT, "Copy room code to clipboard."))
			pEditor->Input()->SetClipboardText(pSession->m_aRoomCode);
	}

	if(pSession->m_ParticipantCount >= 2)
	{
		// The session goes live automatically once the server reports both
		// participants present (see PACKET_ROOM_STATE) РІР‚вЂќ there is no client-sent
		// "start" request in this protocol, so this button only closes the popup.
		View.HSplitTop(4.0f, nullptr, &View);
		static int s_CloseButton = 0;
		View.HSplitTop(14.0f, &Slot, &View);
		if(pEditor->DoButton_MenuItem(&s_CloseButton, "Close", 0, &Slot, BUTTONFLAG_LEFT, "Close this window and keep mapping."))
		{
			return CUi::POPUP_CLOSE_CURRENT;
		}
	}
	else
	{
		View.HSplitTop(14.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, "Waiting for partner...", 9.0f, TEXTALIGN_MC);
	}

	return CUi::POPUP_KEEP_OPEN;
}

CUi::EPopupMenuFunctionResult CMultiMappingSession::PopupMultiMappingJoin(void *pContext, CUIRect View, bool Active)
{
	CEditor *pEditor = static_cast<CEditor *>(pContext);
	CMultiMappingSession *pSession = &pEditor->m_MultiMappingSession;
	CUIRect Slot;

	// Р С—Р С•Р Т‘Р С”Р В»РЎР‹РЎвЂЎР С‘Р В»Р С‘РЎРѓРЎРЉ РІР‚вЂќ Р С•Р С”Р Р…Р С• Р С•РЎРѓРЎвЂљР В°РЎвЂРЎвЂљРЎРѓРЎРЏ Р С•РЎвЂљР С”РЎР‚РЎвЂ№РЎвЂљРЎвЂ№Р С РЎРѓ Р С‘Р Р…РЎвЂћР С•Р в„– Р С• РЎРѓР ВµРЎРѓРЎРѓР С‘Р С‘,
	// Р Т‘Р В¶Р С•Р в„–Р Р…Р ВµРЎР‚ Р В·Р В°Р С”РЎР‚РЎвЂ№Р Р†Р В°Р ВµРЎвЂљ Р ВµР С–Р С• Р Р†РЎР‚РЎС“РЎвЂЎР Р…РЎС“РЎР‹ (Р С”Р В°Р С” РЎС“ РЎРѓР С•Р В·Р Т‘Р В°РЎвЂљР ВµР В»РЎРЏ)
	if(pSession->m_State == STATE_WAITING || pSession->m_State == STATE_LIVE)
	{
		char aBuf[64];
		View.HSplitTop(14.0f, &Slot, &View);
		str_format(aBuf, sizeof(aBuf), "Room: %s", pSession->m_aRoomCode);
		pEditor->Ui()->DoLabel(&Slot, aBuf, 10.0f, TEXTALIGN_MC);

		View.HSplitTop(14.0f, &Slot, &View);
		str_format(aBuf, sizeof(aBuf), "Players: %d / %d", pSession->m_ParticipantCount, MAX_MULTIMAPPING_PLAYERS);
		pEditor->Ui()->DoLabel(&Slot, aBuf, 10.0f, TEXTALIGN_MC);

		View.HSplitTop(14.0f, &Slot, &View);
		const char *pStatus = pSession->IsLive() ? "Connected!" : "Waiting for host...";
		pEditor->Ui()->DoLabel(&Slot, pStatus, 9.0f, TEXTALIGN_MC);

		View.HSplitTop(4.0f, nullptr, &View);
		static int s_CloseButton = 0;
		View.HSplitTop(14.0f, &Slot, &View);
		if(pEditor->DoButton_MenuItem(&s_CloseButton, "Close", 0, &Slot, BUTTONFLAG_LEFT, "Close this window and keep mapping."))
			return CUi::POPUP_CLOSE_CURRENT;

		return CUi::POPUP_KEEP_OPEN;
	}

	View.HSplitTop(14.0f, &Slot, &View);
	pEditor->Ui()->DoLabel(&Slot, "Enter room code:", 10.0f, TEXTALIGN_ML);

	View.HSplitTop(14.0f, &Slot, &View);
	static CLineInput s_CodeInput;
	s_CodeInput.SetBuffer(pSession->m_aJoinCodeInput, sizeof(pSession->m_aJoinCodeInput));

	const bool Connecting = pSession->m_State == STATE_CONNECTING;
	if(Connecting)
		pEditor->Ui()->DoLabel(&Slot, pSession->m_aJoinCodeInput, 10.0f, TEXTALIGN_ML);
	else
		pEditor->DoEditBox(&s_CodeInput, &Slot, 10.0f);

	View.HSplitTop(4.0f, nullptr, &View);
	static int s_ConnectButton = 0;
	View.HSplitTop(14.0f, &Slot, &View);

	if(Connecting)
	{
		pEditor->Ui()->DoLabel(&Slot, "Connecting...", 10.0f, TEXTALIGN_MC);
	}
	else
	{
		if(pEditor->DoButton_MenuItem(&s_ConnectButton, "Connect", 0, &Slot, BUTTONFLAG_LEFT, "Connect to the room."))
		{
			if(str_length(pSession->m_aJoinCodeInput) == ROOM_CODE_LEN)
				pSession->Connect(pSession->m_aJoinCodeInput, false);
		}
	}

	// Р С•РЎв‚¬Р С‘Р В±Р С”Р В° (Р Р…Р ВµР Р†Р ВµРЎР‚Р Р…РЎвЂ№Р в„– Р С”Р С•Р Т‘, Р С”Р С•Р СР Р…Р В°РЎвЂљР В° Р Р…Р Вµ Р Р…Р В°Р в„–Р Т‘Р ВµР Р…Р В°, Р С—Р С•Р В»Р Р…Р В°РЎРЏ)
	if(pSession->m_State == STATE_ERROR && pSession->m_aErrorMsg[0])
	{
		View.HSplitTop(6.0f, nullptr, &View);
		View.HSplitTop(14.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, pSession->m_aErrorMsg, 9.0f, TEXTALIGN_MC);
		View.HSplitTop(4.0f, nullptr, &View);
		static int s_RetryButton = 0;
		View.HSplitTop(14.0f, &Slot, &View);
		if(pEditor->DoButton_MenuItem(&s_RetryButton, "Try again", 0, &Slot, BUTTONFLAG_LEFT, "Clear error and try again."))
		{
			pSession->m_State = STATE_IDLE;
			pSession->m_aErrorMsg[0] = '\0';
		}
	}

	return CUi::POPUP_KEEP_OPEN;
}

static constexpr float s_PopupWidth = 240.0f;
static constexpr float s_PopupMargin = 6.0f;
static constexpr float s_PopupInset = 1.0f + 4.0f + s_PopupMargin;
static constexpr float s_PopupRosterRowHeight = 13.0f;
static constexpr float s_PopupProgressRowHeight = 13.0f;
static constexpr float s_PopupProgressBarHeight = 8.0f;
static constexpr float s_PopupErrorFontSize = 9.0f;

bool CMultiMappingSession::ShowsPopupRosterSlot(int Slot) const
{
	return Slot == m_LocalSlot || m_aPeers[Slot].m_Connected;
}

bool CMultiMappingSession::ShowsPopupTransfer() const
{
	return m_MapTransferActive && m_MapTransferTotal > 0;
}

float CMultiMappingSession::PopupErrorHeight() const
{
	if(m_State != STATE_ERROR || !m_aErrorMsg[0])
		return 0.0f;

	float TextHeight = 0.0f;
	Editor()->TextRender()->TextWidth(s_PopupErrorFontSize, m_aErrorMsg, -1, s_PopupWidth - 2.0f * s_PopupInset, 0, {.m_pHeight = &TextHeight});
	return maximum(12.0f, TextHeight + 3.0f);
}

float CMultiMappingSession::PopupHeight() const
{
	const float Insets = 2.0f * s_PopupInset;
	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcMultiMappingEnabled)
		return Insets + 54.0f;
	if(m_State == STATE_CONNECTING)
		return Insets + 58.0f;

	if(m_State == STATE_WAITING || m_State == STATE_LIVE)
	{
		float Height = Insets + 109.0f;
		for(int Slot = 0; Slot < MAX_MULTIMAPPING_PLAYERS; ++Slot)
		{
			if(ShowsPopupRosterSlot(Slot))
				Height += s_PopupRosterRowHeight;
		}
		if(ShowsPopupTransfer())
			Height += 4.0f + s_PopupProgressRowHeight + 3.0f + s_PopupProgressBarHeight;
		return Height;
	}

	const float ErrorHeight = PopupErrorHeight();
	return Insets + 89.0f + (ErrorHeight > 0.0f ? 5.0f + ErrorHeight + 3.0f + 16.0f : 0.0f);
}

void CMultiMappingSession::OpenPopup(const CUIRect &Button)
{
	if(Ui()->IsPopupOpen(&m_PopupId))
		return;

	const float Height = PopupHeight();
	Ui()->DoPopupMenu(&m_PopupId, Button.x, maximum(0.0f, Button.y - Height - 2.0f), s_PopupWidth, Height, Editor(), PopupMultiMapping);
}

void CMultiMappingSession::UpdatePopup()
{
	if(Ui()->IsPopupOpen(&m_PopupId))
		Ui()->SetPopupMenuHeight(&m_PopupId, PopupHeight());
}

CUi::EPopupMenuFunctionResult CMultiMappingSession::PopupMultiMapping(void *pContext, CUIRect View, bool Active)
{
	CEditor *pEditor = static_cast<CEditor *>(pContext);
	CMultiMappingSession *pSession = &pEditor->m_MultiMappingSession;
	CUIRect Slot;
	static int64_t s_CopiedTime = 0;

	View.Margin(s_PopupMargin, &View);

	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcMultiMappingEnabled)
	{
		View.HSplitTop(14.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, BcLocalize("MultiMapping"), 11.0f, TEXTALIGN_MC);
		View.HSplitTop(5.0f, nullptr, &View);
		pEditor->Ui()->DoLabel(&View, BcLocalize("Enable MultiMapping in BestClient privacy settings."), 10.0f, TEXTALIGN_MC, {.m_MaxWidth = View.w});
		return CUi::POPUP_KEEP_OPEN;
	}

	if(pSession->m_State == STATE_IDLE || pSession->m_State == STATE_ERROR)
	{
		const float ErrorHeight = pSession->PopupErrorHeight();

		// title
		View.HSplitTop(14.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, "MultiMapping", 11.0f, TEXTALIGN_MC);
		View.HSplitTop(5.0f, nullptr, &View);

		// create room
		static int s_CreateButton = 0;
		View.HSplitTop(16.0f, &Slot, &View);
		if(pEditor->DoButton_Editor(&s_CreateButton, "Create room", 0, &Slot, BUTTONFLAG_LEFT, "Create a new collaboration room."))
			pSession->Connect(nullptr, true);

		View.HSplitTop(5.0f, nullptr, &View);

		// join room label
		View.HSplitTop(12.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, "Join room:", 10.0f, TEXTALIGN_ML);
		View.HSplitTop(2.0f, nullptr, &View);

		// code input
		View.HSplitTop(16.0f, &Slot, &View);
		static CLineInput s_CodeInput;
		s_CodeInput.SetBuffer(pSession->m_aJoinCodeInput, sizeof(pSession->m_aJoinCodeInput));
		pEditor->DoEditBox(&s_CodeInput, &Slot, 10.0f);

		View.HSplitTop(3.0f, nullptr, &View);

		// connect
		static int s_ConnectButton = 0;
		View.HSplitTop(16.0f, &Slot, &View);
		if(pEditor->DoButton_Editor(&s_ConnectButton, "Connect", 0, &Slot, BUTTONFLAG_LEFT, "Connect to the room."))
		{
			if(str_length(pSession->m_aJoinCodeInput) == ROOM_CODE_LEN)
				pSession->Connect(pSession->m_aJoinCodeInput, false);
		}

		if(ErrorHeight > 0.0f && pSession->m_State == STATE_ERROR && pSession->m_aErrorMsg[0])
		{
			View.HSplitTop(5.0f, nullptr, &View);
			View.HSplitTop(ErrorHeight, &Slot, &View);
			pEditor->Ui()->DoLabel(&Slot, pSession->m_aErrorMsg, s_PopupErrorFontSize, TEXTALIGN_MC, {.m_MaxWidth = Slot.w, .m_EnableWidthCheck = false});
			View.HSplitTop(3.0f, nullptr, &View);
			static int s_RetryButton2 = 0;
			View.HSplitTop(16.0f, &Slot, &View);
			if(pEditor->DoButton_Editor(&s_RetryButton2, "Try again", 0, &Slot, BUTTONFLAG_LEFT, "Clear error and try again."))
			{
				pSession->m_State = STATE_IDLE;
				pSession->m_aErrorMsg[0] = '\0';
			}
		}
	}
	else if(pSession->m_State == STATE_CONNECTING)
	{
		View.HSplitTop(14.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, "MultiMapping", 11.0f, TEXTALIGN_MC);
		View.HSplitTop(8.0f, nullptr, &View);
		View.HSplitTop(14.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, "Connecting...", 10.0f, TEXTALIGN_MC);
		View.HSplitTop(6.0f, nullptr, &View);
		static int s_CancelButton = 0;
		View.HSplitTop(16.0f, &Slot, &View);
		if(pEditor->DoButton_Editor(&s_CancelButton, "Cancel", 0, &Slot, BUTTONFLAG_LEFT, "Cancel connection."))
			pSession->Disconnect();
	}
	else if(pSession->m_State == STATE_WAITING || pSession->m_State == STATE_LIVE)
	{
		View.HSplitTop(14.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, "MultiMapping", 11.0f, TEXTALIGN_MC);
		View.HSplitTop(5.0f, nullptr, &View);

		// room code row: label left, copy button right, same height
		View.HSplitTop(16.0f, &Slot, &View);
		CUIRect CodeRect, CopyRect;
		Slot.VSplitRight(58.0f, &CodeRect, &CopyRect);
		char aCodeLabel[32];
		str_format(aCodeLabel, sizeof(aCodeLabel), "Room: %s", pSession->m_aRoomCode);
		pEditor->Ui()->DoLabel(&CodeRect, aCodeLabel, 10.0f, TEXTALIGN_ML);

		static int s_CopyButton = 0;
		const bool JustCopied = (time_get() - s_CopiedTime) < time_freq();
		if(pEditor->DoButton_Editor(&s_CopyButton, JustCopied ? "Copied!" : "Copy", JustCopied ? 1 : 0, &CopyRect, BUTTONFLAG_LEFT, "Copy room code to clipboard."))
		{
			pEditor->Input()->SetClipboardText(pSession->m_aRoomCode);
			s_CopiedTime = time_get();
		}

		View.HSplitTop(4.0f, nullptr, &View);
		char aPlayers[32];
		str_format(aPlayers, sizeof(aPlayers), "Players: %d/%d", pSession->m_ParticipantCount, MAX_MULTIMAPPING_PLAYERS);
		View.HSplitTop(13.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, aPlayers, 10.0f, TEXTALIGN_ML);

		View.HSplitTop(2.0f, nullptr, &View);
		View.HSplitTop(13.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, pSession->m_IsCreator ? "Role: Owner" : "Role: Joiner", 10.0f, TEXTALIGN_ML);

		// roster: colored swatch (matches the in-world cursor color) + nickname
		View.HSplitTop(4.0f, nullptr, &View);
		for(int RosterSlot = 0; RosterSlot < MultiMappingProtocol::MAX_MULTIMAPPING_PLAYERS; RosterSlot++)
		{
			if(!pSession->ShowsPopupRosterSlot(RosterSlot))
				continue;

			View.HSplitTop(s_PopupRosterRowHeight, &Slot, &View);
			CUIRect SwatchRect, NameRect;
			Slot.VSplitLeft(12.0f, &SwatchRect, &NameRect);
			NameRect.VSplitLeft(4.0f, nullptr, &NameRect);

			const ColorRGBA &SwatchColor = s_aMultiMappingSlotColors[RosterSlot];
			pEditor->Graphics()->TextureClear();
			pEditor->Graphics()->QuadsBegin();
			pEditor->Graphics()->SetColor(SwatchColor.r, SwatchColor.g, SwatchColor.b, SwatchColor.a);
			IGraphics::CQuadItem SwatchItem(SwatchRect.x, SwatchRect.y + 1.0f, 10.0f, 10.0f);
			pEditor->Graphics()->QuadsDrawTL(&SwatchItem, 1);
			pEditor->Graphics()->QuadsEnd();

			const bool IsLocal = RosterSlot == pSession->m_LocalSlot;
			const CMultiMappingSession::SPeer &Peer = pSession->m_aPeers[RosterSlot];
			const char *pNick = IsLocal ? pSession->m_aLocalNickname : Peer.m_aNickname;
			bool RosterIsCreator = IsLocal ? pSession->m_IsCreator : Peer.m_IsCreator;
			char aRosterName[80];
			str_format(aRosterName, sizeof(aRosterName), "%s%s%s", pNick[0] ? pNick : "Player",
				RosterIsCreator ? " (Owner)" : "", IsLocal ? " (You)" : "");
			str_sanitize_cc(aRosterName);
			pEditor->Ui()->DoLabel(&NameRect, aRosterName, 9.0f, TEXTALIGN_ML, {.m_MaxWidth = NameRect.w, .m_EllipsisAtEnd = true});
		}

		View.HSplitTop(4.0f, nullptr, &View);
		View.HSplitTop(13.0f, &Slot, &View);
		pEditor->Ui()->DoLabel(&Slot, pSession->WaitingForMap() ? "Receiving map..." : pSession->m_State == STATE_WAITING ? "Waiting for partner..." :
																    "Connected!",
			10.0f, TEXTALIGN_MC);

		if(pSession->ShowsPopupTransfer())
		{
			View.HSplitTop(4.0f, nullptr, &View);
			View.HSplitTop(s_PopupProgressRowHeight, &Slot, &View);
			char aProgress[64];
			int Pct = (int)(100.0f * pSession->m_MapTransferReceived / pSession->m_MapTransferTotal);
			str_format(aProgress, sizeof(aProgress), "Receiving map... %d%%", Pct);
			pEditor->Ui()->DoLabel(&Slot, aProgress, 9.0f, TEXTALIGN_MC);

			View.HSplitTop(3.0f, nullptr, &View);
			View.HSplitTop(s_PopupProgressBarHeight, &Slot, &View);
			CUIRect BarBg = Slot;
			CUIRect BarFill = Slot;
			BarFill.w = Slot.w * (float)pSession->m_MapTransferReceived / pSession->m_MapTransferTotal;
			pEditor->Graphics()->TextureClear();
			pEditor->Graphics()->QuadsBegin();
			pEditor->Graphics()->SetColor(0.2f, 0.2f, 0.2f, 0.8f);
			IGraphics::CQuadItem BgItem(BarBg.x, BarBg.y, BarBg.w, BarBg.h);
			pEditor->Graphics()->QuadsDrawTL(&BgItem, 1);
			pEditor->Graphics()->SetColor(0.2f, 0.7f, 0.3f, 0.9f);
			if(BarFill.w > 0.0f)
			{
				IGraphics::CQuadItem FillItem(BarFill.x, BarFill.y, BarFill.w, BarFill.h);
				pEditor->Graphics()->QuadsDrawTL(&FillItem, 1);
			}
			pEditor->Graphics()->QuadsEnd();
		}

		View.HSplitTop(5.0f, nullptr, &View);
		static int s_DisconnectButton = 0;
		View.HSplitTop(16.0f, &Slot, &View);
		if(pEditor->DoButton_Editor(&s_DisconnectButton, "Disconnect", 0, &Slot, BUTTONFLAG_LEFT, "Disconnect from the room."))
			pSession->Disconnect();
	}

	return CUi::POPUP_KEEP_OPEN;
}
