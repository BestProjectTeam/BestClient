#ifndef GAME_EDITOR_BESTCLIENT_MULTIMAPPING_PANEL_H
#define GAME_EDITOR_BESTCLIENT_MULTIMAPPING_PANEL_H

#include "multimapping_room.h"

#include <base/vmath.h>

#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>
#include <game/mapitems.h>

#include <array>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>

class CEditor;
class CEditorMap;
class CLayerGroup;
class CLayerTiles;
class IHttpRequest;

namespace Multimapping
{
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

		struct SPeer
		{
			std::string m_Id, m_Name;
			int m_Activity, m_Slot;
		};
		std::vector<SPeer> m_vPeers;
		std::shared_ptr<IHttpRequest> m_pPresencePoll, m_pPresencePost;
		std::map<std::string, int> m_Echoes, m_LastEcho;
		std::string m_ProbePeer;
		int m_PresenceVersion = -1, m_ProbeNonce = 0, m_PingMs = -1, m_LastActivity = -1;
		int64_t m_ProbeStart = 0, m_NextPresence = 0, m_NextPoll = 0, m_NextProbe = 0, m_LastPresence = 0;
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
		std::unique_ptr<CEditorMap> m_pMap;
		std::shared_ptr<CLayerGroup> m_pBrush;
		std::vector<SNativeLayer> m_vLayers;
		std::string m_RoomCode, m_Secret, m_Member, m_MapHash, m_Manifest;
		std::string m_ServerUrl, m_DeploymentKey;
		std::string m_Status, m_StageFile, m_ExportFile;
		std::string m_DraftUploadFile, m_CheckpointBody;
		std::string m_DraftPath;
		bool m_OpenDraftAfterSave = false;
		int m_DraftBase = -1;
		CLineInputBuffered<33> m_CodeInput;
		CScrollRegion m_Scroll;
		std::deque<SOperation> m_Pending;
		SOperation m_Stroke;
		std::map<std::tuple<int, int, int>, STileValue> m_Preview;
		std::vector<int> m_vUndo;
		int m_GameId = 0, m_FrontId = 0;
		int m_Revision = 0;
		int m_Catchup = 0;
		int m_NextSequence = 1;
		int m_SubmitSequence = 0;
		int m_ActiveLayer = 0;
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
		void UpdatePresence(CEditor &Editor);
		static CUi::EPopupMenuFunctionResult Popup(void *pContext, CUIRect View, bool Active);
		CUi::EPopupMenuFunctionResult RenderPopup(CEditor &Editor, CUIRect View);
		void RenderStatus(CEditor &Editor, CUIRect View);
		bool LoadSeed(CEditor &Editor, std::string_view Data);
		bool ReadRoom(const _json_value &Root);
		bool ApplyEvents(const _json_value &Root);
		void RestorePreview();
		void ClearPreview();
		void PreviewEdit(const SPatchCell &Cell);
		void Undo();
		void FlushStroke();
		void RenderMap(CEditor &Editor, CUIRect View);
		void Export(CEditor &Editor, bool Draft = false);
		void PublishDraft(CEditor &Editor);
		bool ApplyCheckpoint(CEditor &Editor, std::string_view Body);

	public:
		CPanel();
		~CPanel();
		bool IsOpen() const { return m_Open; }
		bool IsRendering() const { return m_Rendering; }
		void Tick(CEditor &Editor);
		void MenuButton(CEditor &Editor, CUIRect View);
		void Pause(CEditor &Editor);
		void Render(CEditor &Editor, CUIRect View);
		bool AllowGrab(int Width, int Height);
		void Paint(CLayerTiles &Layer, const CLayerTiles &Brush, vec2 Pos);
	};
}

#endif
