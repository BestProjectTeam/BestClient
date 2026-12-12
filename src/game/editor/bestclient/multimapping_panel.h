#ifndef GAME_EDITOR_BESTCLIENT_MULTIMAPPING_PANEL_H
#define GAME_EDITOR_BESTCLIENT_MULTIMAPPING_PANEL_H

#include "multimapping_room.h"

#include <base/vmath.h>

#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/mapitems.h>

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>

class CEditor;
class CEditorMap;
class CIntRect;
class CLayer;
class CLayerGroup;
class CLayerTiles;
class CMapObject;
class IHttpRequest;
class IMap;

namespace Multimapping
{
	class CCheckpointPreparation;
	class CStructuralUpload;
	class CPanel
	{
		enum class EConnect
		{
			CREATE,
			JOIN,
			RESUME,
			CANCELLED,
		};

		struct SNativeLayer
		{
			int m_Group;
			int m_Layer;
			int m_Kind;
			bool m_Added;
			int m_Nonempty = 0;
			CLayerTiles *m_pTiles;
		};

		struct SBrushWork
		{
			int m_Layer, m_Revision, m_Gesture;
			ivec2 m_Origin, m_Start, m_End, m_Cursor;
			bool m_Destructive;
			std::shared_ptr<const CLayerTiles> m_pBrush;
			std::function<STileValue(STileValue)> m_FillSettings;
			std::shared_ptr<const CLayerTiles> m_pExpected, m_pExpectedFront;
		};

		struct SPeer
		{
			std::string m_Id, m_Name;
			int m_Activity, m_Slot;
			std::optional<ivec2> m_Cursor;
		};
		std::vector<SPeer> m_vPeers;
		std::shared_ptr<IHttpRequest> m_pPresencePoll, m_pPresencePost, m_pPing;
		int m_VisualVersion = -1, m_VisualMask = 0, m_VisualValue = 0;
		int m_VisualPendingMask = 0, m_VisualPendingValue = 0;
		int m_VisualPostedMask = 0, m_VisualPostedValue = 0;
		int m_VisualOffline = 0, m_VisualFrame = 0;
		bool m_VisualApplied = false;
		std::optional<ivec2> m_LocalCursor, m_SentCursor;
		int m_ActivitySerial = 0;
		int m_PresenceVersion = -1, m_PingMs = -1, m_LastActivity = -1;
		int64_t m_NextPresence = 0, m_NextPresencePost = 0, m_NextPresencePoll = 0, m_NextPing = 0, m_LastPresence = 0;
		SPopupMenuId m_Menu;
		bool m_Creator = false;
		bool m_Open = false;
		bool m_Online = false;
		bool m_Accepted = false;
		bool m_Rendering = false;
		bool m_ConfirmForget = false;
		bool m_Picker = false;
		bool m_PickerToggle = false;
		EConnect m_Connect = EConnect::JOIN;
		std::shared_ptr<IHttpRequest> m_pConnect, m_pMapRequest, m_pPoll, m_pSubmit, m_pCheckpoint;
		std::optional<SRecord> m_CheckpointEvent;
		std::shared_ptr<CCheckpointPreparation> m_pCheckpointPreparation;
		int m_PollRetries = 0, m_CheckpointRetries = 0, m_OpRetries = 0;
		int64_t m_NextPollRetry = 0, m_NextCheckpointRetry = 0, m_NextOpRetry = 0;
		std::unique_ptr<CEditorMap> m_pMap;
		std::shared_ptr<CLayerGroup> m_pBrush;
		std::array<std::shared_ptr<CLayerGroup>, 10> m_aSavedBrushes;
		std::vector<SNativeLayer> m_vLayers;
		std::string m_RoomCode, m_JoinCode, m_InviteCode, m_Secret, m_Member, m_MapHash, m_Manifest;
		std::string m_Status, m_StageFile, m_RecoveryDraft;
		std::shared_ptr<const std::string> m_pStructuralBasis;
		std::string m_StructuralBasisMeta, m_JoinObjectsHash;
		std::map<const CMapObject *, std::pair<std::weak_ptr<const CMapObject>, std::string>> m_ObjectIds;
		bool m_ExtendedObjectIds = false;
		int m_StructuralBasisRevision = 0;
		int m_StructuralBasisSequence = 1;
		int m_JoinCheckpoint = 0;
		std::string m_JoinCheckpointHash;
		std::string m_StructuralStageFile, m_StructuralManifest, m_StructuralUploadHash;
		std::shared_ptr<CStructuralUpload> m_pStructuralUpload, m_pConflictingUpload;
		std::shared_ptr<IHttpRequest> m_pStructuralPost;
		bool m_StructuralDirty = false;
		bool m_StructuralAccepted = false;
		bool m_ReplacingMap = false;
		bool m_ModifiedDuringStructure = false;
		bool m_StructuralRebasing = false;
		int m_StructuralRebaseCount = 0;
		int m_NativeHistoryRevision = -1;
		int m_StructuralAttempts = 0;
		int64_t m_StructuralRetryAt = 0;
		int m_RoomMode = 0;
		bool m_ForgetAfterRender = false;
		int m_RoomExtraEditor = -1;
		CLineInputBuffered<33> m_CodeInput;
		std::deque<SOperation> m_Pending;
		std::deque<SBrushWork> m_BrushWork;
		std::map<int, ivec2> m_LastStamp;
		std::map<const CLayerTiles *, std::shared_ptr<const CLayerTiles>> m_StampSources;
		size_t m_QueuedBrushCells = 0;
		SOperation m_Stroke;
		std::map<std::tuple<int, int, int>, STileValue> m_Preview;
		struct SHistoryStep
		{
			int m_Revision, m_Gesture;
		};
		std::vector<SHistoryStep> m_vUndo, m_vRedo;
		bool m_History2 = false;
		int m_ActiveGesture = 0, m_LastGesture = 0;
		int m_GameId = 0, m_FrontId = 0;
		int m_Revision = 0;
		int m_Catchup = 0;
		int m_NextSequence = 1;
		int m_SubmitSequence = 0;
		int64_t m_LastFlush = 0;
		std::array<int, 12> m_aButtons{};
		std::array<unsigned char, 7> m_aRoomTileSettings{1, 1, 50, 0, 1, 0, 1};
		short m_RoomSpeedupAngle = 0;

		std::shared_ptr<IHttpRequest> Request(CEditor &Editor, const std::string &Path, const char *pJson, int Limit, std::string_view Binary = {});
		std::string Path(const char *pSuffix) const;
		void Connect(CEditor &Editor, EConnect Action);
		void Disconnect(const char *pReason);
		void Forget();
		void Update(CEditor &Editor);
		void UpdatePresence(CEditor &Editor, bool Testing = false);
		std::shared_ptr<IHttpRequest> PostPresence(CEditor &Editor, int Activity, std::optional<ivec2> Cursor, int VisualMask = 0, int VisualValue = 0);
		bool ReadVisual(const _json_value &Visual);
		static int EditorVisual(const CEditor &Editor);
		static void ApplyVisual(CEditor &Editor, int Value);
		static CUi::EPopupMenuFunctionResult Popup(void *pContext, CUIRect View, bool Active);
		CUi::EPopupMenuFunctionResult RenderPopup(CEditor &Editor, CUIRect View);
		float MenuHeight() const;
		void SwapRoomView(CEditor &Editor);
		bool LoadSeed(CEditor &Editor, std::string_view Data, IMap *pPrepared = nullptr);
		bool ReadRoom(const _json_value &Root);
		bool ApplyEvents(const _json_value &Root);
		bool CanRebaseStructure(const _json_value &Events) const;
		void RestorePreview();
		void ClearPreview();
		void FlushStroke();
		int Gesture();
		void MoveHistory(bool Redo);
		void ConfirmHistory(const SRecord &Record);
		void PreviewEdit(const SPatchCell &Cell);
		int PaintLayer(CLayerTiles &Layer) const;
		bool StageTile(int Layer, int Revision, int Gesture, int X, int Y, STileValue Tile, bool Destructive);
		void QueueBrush(const CLayerTiles &Layer, int Id, const CLayerTiles *pBrush, CIntRect Area, bool Fill);
		void ProcessBrush();
		void ClearBrushWork();
		bool ApplyCheckpoint(CEditor &Editor, CCheckpointPreparation &Prepared);
		bool ReindexOwnStructure(std::string_view Manifest);
		bool IsSynthetic(const CLayer &Layer) const;
		std::string_view ObjectId(const CMapObject &Object) const;
		std::string RememberObject(const std::shared_ptr<const CMapObject> &pObject);
		void InitializeObjectIds(std::string_view Digest);
		bool ReadObjectIds(std::string_view Meta, std::string_view Digest);
		std::string AppendObjects(std::string Manifest, const CEditorMap &Map);
		void AdoptStructure(CEditor &Editor, CPanel &Next);
		static void ResetSoundPreview(CEditor &Editor, const CEditorMap *pSource);
		bool SaveStructure(CEditor &Editor, CEditorMap &Map, bool Replace = false);
		bool UpdateStructure(CEditor &Editor);
		void RecoverStructure(CEditor &Editor, const char *pReason);

	public:
		CPanel();
		~CPanel();
		bool IsOpen() const { return m_Open; }
		bool IsRendering() const { return m_Rendering; }
		bool CanEditStructure() const;
		bool CanReplaceMap() const;
		bool ReplaceMap(CEditor &Editor, const char *pFilename = nullptr, int StorageType = 0);
		bool StructuralBusy() const;
		void NativeModified(const CEditorMap &Map);
		void Tick(CEditor &Editor);
		void UpdateTesting(CEditor &Editor);
		void ReturnFromTesting(CEditor &Editor);
		void MenuButton(CEditor &Editor, CUIRect View);
		void Pause(CEditor &Editor, bool Notify = true);
		void BeginFrame(CEditor &Editor);
		void EndFrame(CEditor &Editor);
		void RenderStatus(CEditor &Editor, CUIRect View);
		void RenderCursors(CEditor &Editor, const CUIRect &View);
		bool Save(CEditor &Editor, const char *pFilename);
		bool HideLayer(const CLayer &Layer) const;
		bool NativeHistoryEditable() const;
		bool CanChangeNativeHistory(CEditor &Editor, bool Redo, bool Active) const;
		void ChangeNativeHistory(CEditor &Editor, bool Redo, bool Active);
		void Undo() { MoveHistory(false); }
		void Redo() { MoveHistory(true); }
		bool CanUndo() const { return m_Online && !m_StructuralDirty && !HasQueuedTileWork() && !m_vUndo.empty(); }
		bool CanRedo() const { return m_Online && m_History2 && !m_StructuralDirty && !HasQueuedTileWork() && !m_vRedo.empty(); }
		bool HasQueuedTileWork() const { return !m_BrushWork.empty() || !m_Pending.empty() || !m_Stroke.Empty(); }
		void FillSelection(CLayerTiles &Layer, const CLayer *pBrush, CUIRect Rect);
		void Paint(CLayerTiles &Layer, const CLayerTiles &Brush, vec2 Pos);
	};
}

#endif
