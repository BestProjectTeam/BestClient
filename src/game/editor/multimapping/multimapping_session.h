#ifndef GAME_EDITOR_MULTIMAPPING_MULTIMAPPING_SESSION_H
#define GAME_EDITOR_MULTIMAPPING_MULTIMAPPING_SESSION_H

#include <base/net.h>
#include <base/system.h>

#include <game/client/ui.h>
#include <game/editor/component.h>
#include <game/editor/multimapping/multimapping_protocol.h>
#include <game/mapitems.h>

#include <deque>
#include <map>
#include <memory>
#include <utility>
#include <vector>

class CLayerTiles;
class CEditorHistory;
class IEditorAction;

class CMultiMappingSession : public CEditorComponent
{
public:
	void OnInit(CEditor *pEditor) override;
	void OnReset() override;
	void OnUpdate() override;
	void OnRender(CUIRect View) override;

	void NotifyTileChange(const CLayerTiles *pLayer, int X, int Y);
	void SyncTiles(int Group, int Layer, int X = 0, int Y = 0, int Width = -1, int Height = -1);
	void NotifyShift(int Group, int Layer, int Direction, int Amount, bool Undo = false);
	void UpdateTransfers();
	void RememberEnvelopes();
	std::vector<const void *> m_vEnvelopeOrder;
	std::vector<std::vector<uint8_t>> m_vEnvelopes;
	bool WaitingForMap() const { return m_State == STATE_LIVE && !m_MapReady; }
	void NotifyLayerMove(int Group, int Layer, int Target);
	void NotifyLayersMove(int From, std::vector<int> vLayers, int To, std::vector<int> vTargets);
	void NotifyAddGroup(int InsertIdx = -1);
	void NotifyDelGroup(int GroupIdx);
	void SyncGroupProperties(int GroupIdx);
	void NotifyAddLayer(int GroupIdx, int LayerIdx, int LayerType, const char *pName, int SubType = 0);
	void NotifyDelLayer(int GroupIdx, int LayerIdx);
	void SyncLayerContents(int GroupIdx, int LayerIdx); // send image + quads/tiles after layer restore
	void NotifySetImage(int GroupIdx, int LayerIdx, int ImageIdx);
	void NotifyRenameGroup(int GroupIdx, const char *pName);
	void NotifyRenameLayer(int GroupIdx, int LayerIdx, const char *pName);
	void NotifyLayerProp(int GroupIdx, int LayerIdx, int PropId, int Value);
	void NotifyAddImage(const char *pName, bool External, const uint8_t *pData, int DataSize);
	void NotifyDelImage(int ImageIdx);
	void NotifyEmbedImage(int ImageIdx, const uint8_t *pData, int DataSize);
	void NotifyExternImage(int ImageIdx);
	void NotifyAddSound(const char *pName, const uint8_t *pData, int DataSize);
	void NotifyDelSound(int SoundIdx);
	void NotifySetSound(int GroupIdx, int LayerIdx, int SoundIdx);
	void NotifyAddSoundSource(int GroupIdx, int LayerIdx, int SourceIdx);
	void NotifyDelSoundSource(int GroupIdx, int LayerIdx, int SourceIdx);
	void NotifyEditSoundSource(int GroupIdx, int LayerIdx, int SourceIdx, int PropId, int Value);
	void NotifyAddQuad(int GroupIdx, int LayerIdx, int QuadIdx, const CQuad &Quad);
	void NotifyDelQuad(int GroupIdx, int LayerIdx, int QuadIdx);
	void NotifyQuadPoints(int GroupIdx, int LayerIdx, int QuadIdx, const CPoint *pPoints);
	void NotifyQuadColors(int GroupIdx, int LayerIdx, int QuadIdx, const CColor *pColors);
	void NotifyQuadProp(int GroupIdx, int LayerIdx, int QuadIdx, int Prop, int Value);
	void NotifyQuadPointProp(int GroupIdx, int LayerIdx, int QuadIdx, int PointIdx, int Prop, int Value);
	void NotifyLayerFlags(int GroupIdx, int LayerIdx, int Flags);
	void NotifyGroupProp(int GroupIdx, int PropId, int Value);
	void NotifySettingAdd(int CmdIdx, const char *pCmd);
	bool RequestHistory(CEditorHistory *pHistory, bool Undo);
	void NotifyEnvelopeDelete(int Index);
	void NotifyEnvelopeInsert(int Index, bool Restore);
	void NotifyEnvelopeMove(int From, int To);
	void NotifySettingDel(int CmdIdx);
	void NotifySettingEdit(int CmdIdx, const char *pCmd);
	void NotifySettingMove(int CmdIdx, int Direction);
	void NotifyEditorSettings();
	void StartMapTransfer(uint8_t TargetSlot = 0xFF); // called when STATE_LIVE and we are authority; TargetSlot 0xFF = broadcast to all others
	bool IsLive() const { return m_State == STATE_LIVE && m_MapReady; }
	bool FindGroupAndLayer(const void *pLayerPtr, int &GroupIdx, int &LayerIdx) const;

	void OpenPopup(const CUIRect &Button);
	void UpdatePopup();

	static CUi::EPopupMenuFunctionResult PopupMultiMappingMain(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupMultiMappingCreate(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupMultiMappingJoin(void *pContext, CUIRect View, bool Active);

	enum EState
	{
		STATE_IDLE = 0,
		STATE_CONNECTING,
		STATE_WAITING,
		STATE_LIVE,
		STATE_ERROR,
	};

	EState m_State = STATE_IDLE;
	NETSOCKET m_Socket = nullptr;
	NETADDR m_ServerAddr = {};
	int64_t m_LastHeartbeatTime = 0;
	int64_t m_LastServerPacketTime = 0;
	int64_t m_LastCursorSendTime = 0;
	int64_t m_ConnectStartTime = 0;
	char m_aRoomCode[MultiMappingProtocol::ROOM_CODE_LEN + 1] = {};
	bool m_IsCreator = false;

	struct SPeer
	{
		bool m_Connected = false;
		bool m_IsCreator = false;
		char m_aNickname[MultiMappingProtocol::MAX_NICKNAME_LEN + 1] = {};
		float m_CursorX = 0.0f;
		float m_CursorY = 0.0f;
		bool m_HasCursor = false;
		MultiMappingProtocol::EActivity m_Activity = MultiMappingProtocol::ACTIVITY_MAPPING;
	};
	SPeer m_aPeers[MultiMappingProtocol::MAX_MULTIMAPPING_PLAYERS];
	uint8_t m_LocalSlot = 0;
	char m_aLocalNickname[MultiMappingProtocol::MAX_NICKNAME_LEN + 1] = {};

	// late-join map push queue (authority only): slots that appeared in the
	// roster as newly connected and still need the initial full map transfer
	std::vector<uint8_t> m_vPendingLateJoinTargets;
	uint8_t m_PendingMapTransferTarget = 0xFF; // 0xFF = broadcast to all others

	MultiMappingProtocol::EActivity m_LastLocalActivity = MultiMappingProtocol::ACTIVITY_MAPPING;

	int m_ParticipantCount = 0;
	char m_aJoinCodeInput[MultiMappingProtocol::ROOM_CODE_LEN + 1] = {};
	int m_JoinCodeLen = 0;
	char m_aErrorMsg[128] = {};

	// TCP recv buffer for stream reassembly
	std::vector<uint8_t> m_vRecvBuf;
	int m_RecvBufLen = 0;

	// TCP outbound queue вЂ” SendFrame enqueues, DrainSendBuf drains non-blocking
	// Priority queue for ping/pong/cursor/heartbeat вЂ” drained first, but only
	// ever at a frame boundary: both queues share one TCP stream, so switching
	// mid-frame would splice one queue's bytes into the middle of the other's
	// length-prefixed frame and desync the server's parser.
	// m_*FrameEnd is the offset just past the frame currently being written;
	// m_*Offset == m_*FrameEnd means we're at a boundary and may switch queues.
	std::vector<uint8_t> m_vSendBufPrio;
	int m_SendBufPrioOffset = 0;
	int m_SendBufPrioFrameEnd = 0;
	// Normal queue for tile edits, sync data, etc.
	std::vector<uint8_t> m_vSendBuf;
	int m_SendBufOffset = 0;
	int m_SendBufFrameEnd = 0;

	// set while applying a remote packet вЂ” prevents re-broadcasting back
	bool m_ApplyingRemote = false;
	// set while owner is loading a new map to transfer вЂ” prevents OnReset from disconnecting
	bool m_OwnerLoadingMap = false;
	// set when map transfer should happen after save completes
	bool m_PendingMapTransfer = false;
	bool m_EnvDirty = false;
	// set when no OTHER peer is currently connected while session is LIVE
	// (i.e. we're alone in the room) вЂ” not triggered by any single peer among
	// several leaving, since the room keeps functioning for the rest
	bool m_RemoteDisconnected = false;
	// set by TestMapLocally to distinguish testing from just closing editor
	bool m_LocalTestingActive = false;

	// status log вЂ” up to 4 recent entries shown in menubar
	struct SLogEntry
	{
		char m_aText[128];
	};
	static const int LOG_CAPACITY = 4;
	SLogEntry m_aLog[LOG_CAPACITY] = {};
	int m_LogCount = 0;
	void PushLog(const char *pText);
	static void SanitizeMapName(const char *pIn, char *pOut, int OutSize);

	// debug counters
	int m_DbgQuadSent = 0;
	int m_DbgQuadRecv = 0;

	// ping/pong RTT measurement — sent every ~2s while STATE_LIVE
	int64_t m_LastPingSentTime = 0;
	int64_t m_LastPingTime = 0;
	int m_PingMs = -1; // -1 = no measurement yet

	uint64_t m_Revision = 0;
	uint64_t m_LastRemoteRevision = 0;
	struct SPendingEdit
	{
		uint64_t m_Revision;
		std::vector<uint8_t> m_vPayload;
	};
	std::deque<SPendingEdit> m_PendingEdits;
	size_t m_PendingBytes = 0;
	size_t m_SentEdits = 0;
	size_t m_StructuralEdits = 0;
	void FeedEdits();
	void ReceiveEdit(const uint8_t *pData, int Size, bool Structural);
	bool m_MapReady = false;
	bool m_ResendMap = false;
	bool m_Replaying = false;
	int m_RecvOffset = 0;

	// outgoing map transfer: the file is held here and fed into the send queue
	// a bounded number of chunks per tick, so a 20MB map can't overflow the
	// outbound buffer (nor flood the relay's per-recipient backlog) at once.
	std::vector<uint8_t> m_vMapSendBuf;
	int m_MapSendOffset = 0;
	bool m_MapSendActive = false;

	// layer index cache вЂ” maps CLayer pointer to (GroupIdx, LayerIdx)
	// invalidated by NotifyAddLayer/NotifyDelLayer/NotifyAddGroup/NotifyDelGroup
	mutable std::map<const void *, std::pair<int, int>> m_LayerIndexCache;
	mutable bool m_LayerCacheValid = false;
	void InvalidateLayerCache()
	{
		m_LayerCacheValid = false;
		m_LayerIndexCache.clear();
	}

	// map transfer вЂ” receiver side
	bool m_MapTransferActive = false;
	int m_MapTransferTotal = 0;
	int m_MapTransferReceived = 0;
	char m_aMapTransferName[256] = {};
	std::vector<uint8_t> m_vMapTransferBuf;

	std::map<std::pair<int, int>, MultiMappingProtocol::CTileBatch> m_TileBatches;

	void Connect(const char *pRoomCode, bool Create);
	void Disconnect();
	void OpenSocket();
	void CloseSocket(bool PreserveEdits = false);
	void DrainSendBuf();
	bool DrainQueue(std::vector<uint8_t> &vBuf, int &Offset, int &FrameEnd);
	void SendFrame(const std::vector<uint8_t> &vPayload);
	void SendFramePrio(const std::vector<uint8_t> &vPayload); // ping/pong/cursor вЂ” bypasses normal queue
	void SendHello();
	void SendHeartbeat();
	void SendCursor(float WorldX, float WorldY);
	void FlushEdits();
	void QueueFrame(const std::vector<uint8_t> &vPayload);
	std::vector<uint8_t> m_vQuadBatch;
	void Fail(const char *pReason, bool PreserveEdits = false);
	void ApplyTiles(MultiMappingProtocol::CPacketReader &Reader, std::span<const uint8_t> Edit);
	void SendStructAddGroup(int InsertIdx);
	void SendStructDelGroup(int GroupIdx);
	void SendStructAddLayer(int GroupIdx, int LayerIdx, int LayerType, const char *pName, int SubType = 0);
	void SendStructDelLayer(int GroupIdx, int LayerIdx);
	void SendStructSetImage(int GroupIdx, int LayerIdx, int ImageIdx);
	void SendStructRenameGroup(int GroupIdx, const char *pName);
	void SendStructRenameLayer(int GroupIdx, int LayerIdx, const char *pName);
	void SendStructLayerProp(int GroupIdx, int LayerIdx, int PropId, int Value);
	void SendStructAddImage(const char *pName, bool External, const uint8_t *pData, int DataSize);
	void SendStructDelImage(int ImageIdx);
	void SendStructEmbedImage(int ImageIdx, const uint8_t *pData, int DataSize);
	void SendStructExternImage(int ImageIdx);
	void SendStructAddSound(const char *pName, const uint8_t *pData, int DataSize);
	void SendStructDelSound(int SoundIdx);
	void SendStructSetSound(int GroupIdx, int LayerIdx, int SoundIdx);
	void SendStructAddSoundSource(int GroupIdx, int LayerIdx, int SourceIdx);
	void SendStructDelSoundSource(int GroupIdx, int LayerIdx, int SourceIdx);
	void SendStructEditSoundSource(int GroupIdx, int LayerIdx, int SourceIdx, int PropId, int Value);
	void SendQuadAdd(int GroupIdx, int LayerIdx, int QuadIdx, const CQuad &Quad);
	void SendQuadDel(int GroupIdx, int LayerIdx, int QuadIdx);
	void SendQuadPoints(int GroupIdx, int LayerIdx, int QuadIdx, const CPoint *pPoints);
	void SendQuadColors(int GroupIdx, int LayerIdx, int QuadIdx, const CColor *pColors);
	void SendQuadProp(int GroupIdx, int LayerIdx, int QuadIdx, int Prop, int Value);
	void SendQuadPointProp(int GroupIdx, int LayerIdx, int QuadIdx, int PointIdx, int Prop, int Value);
	void SendLayerFlags(int GroupIdx, int LayerIdx, int Flags);
	void SendGroupProp(int GroupIdx, int PropId, int Value);
	void SendSettingAdd(int CmdIdx, const char *pCmd);
	void SendSettingDel(int CmdIdx);
	void SendSettingEdit(int CmdIdx, const char *pCmd);
	void SendSettingMove(int CmdIdx, int Direction);
	void SendGoodbye();
	void SendPing();
	void SendMapStart(const char *pName, int TotalSize, uint8_t TargetSlot = 0xFF);
	void SendMapChunk(int Offset, const uint8_t *pData, int DataLen);
	void SendMapEnd();
	void SendMapNew();
	void SendEditorSettings();
	void SendActivity(MultiMappingProtocol::EActivity Activity);
	void OnBackgroundUpdate();
	void ProcessNetwork();
	void HandleMessage(const uint8_t *pData, int Size);
	void AppendAuth(std::vector<uint8_t> &vPacket) const;

private:
	SPopupMenuId m_PopupId;
	float PopupHeight() const;
	float PopupErrorHeight() const;
	bool ShowsPopupRosterSlot(int Slot) const;
	bool ShowsPopupTransfer() const;
	static CUi::EPopupMenuFunctionResult PopupMultiMapping(void *pContext, CUIRect View, bool Active);

	CEditorHistory *m_pRequestedHistory = nullptr;
	std::weak_ptr<IEditorAction> m_pRequestedAction;
	int m_HistorySteps = 0;
	bool m_HistoryRequested = false;
	bool m_ExecutingHistory = false;
	bool m_EndHistory = false;
	bool m_RemoteEvent = false;
	void RunHistory();
	void InvalidateHistory(std::span<const uint8_t> Edit);
	void UpdateEnvelopeCache(int Index, int Other, bool Move);
	void ExcludeTiles(CLayerTiles *pLayer, int X, int Y, int Count);
	void TriggerEnvelopeResync();
};

#endif // GAME_EDITOR_MULTIMAPPING_MULTIMAPPING_SESSION_H
