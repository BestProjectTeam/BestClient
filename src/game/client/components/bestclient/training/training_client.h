/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_CLIENT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_CLIENT_H

#include "training_map.h"
#include "training_pipe.h"

#include <game/client/components/bestclient/server_map_preview.h>
#include <game/client/components/local_server.h>

class CGameWorld;
class CMenus;
class CUIRect;

class CTrainingClient : public CComponent
{
	friend class CMenus;
	CLocalServer m_Host;
	CTrainingMap m_Map;
	std::optional<CTrainingMap> m_OldMap;
	CTrainingFile m_NextFile;
	std::vector<int> m_vNextNumbers;
	bool m_Reloading = false;
	STrainingScene m_Scene;
	STrainingScene m_Prepared;
	CTrainingFile m_File;
	CTrainingFile m_PreviewFile;
	CServerMapPreview m_Preview;
	std::optional<SHA256_DIGEST> m_PreviewHash;
	bool m_HasDesign = false;
	std::vector<int> m_vNumbers;
	CTrainingPipe m_Pipe;
	std::string m_ConnectAddress;
	std::string m_RconPassword;
	std::string m_Error;
	bool m_Starting = false;
	bool m_Connecting = false;
	bool m_Online = false;
	bool m_WasConnected = false;
	bool m_Return = false;
	bool m_Summary = false;
	bool m_SpaceDown = false;
	int m_Copy = 0;
	int m_Hammer = 0;
	int64_t m_Deadline = 0;
	int64_t m_NextRead = 0;
	int m_Attempt = 0;
	int m_Start = -1;
	int m_Contact = -1;
	int m_Freeze = -1;
	int m_End = -1;
	int m_Finish = 0;
	int m_Dummy = -1;
	int m_TimeoutAttempt = -1;
	int64_t m_NoticeUntil = 0;
	int m_Step = 0;
	bool m_Dirty = false;
	bool m_Saved = false;
	std::string m_Title;
	void Stop();
	bool ConnectingToTraining() const;
	void Fail(const char *pReason);
	void Start();
	void ClearMap();
	void RenderPreview(const CTrainingMap &Map, const STrainingScene &Scene, const CUIRect &View, vec2 Origin, float Scale);
	void RenderTiles(const CTrainingMap &Map, const STrainingScene &Scene, CUIRect View, vec2 Origin, float Scale, bool Preview, float Alpha = 1.0f);
	void RenderSummary();

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnUpdate() override;
	void OnMapLoad() override;
	void OnRender() override;
	void OnShutdown() override;
	bool OnInput(const IInput::CEvent &Event) override;
	bool Active() const;
	bool MovementLocked() const { return Active() && (m_Start < 0 || m_End >= 0 || m_Reloading); }
	bool Waiting() const { return m_Starting || m_Connecting || m_Reloading || (m_Online && !m_Attempt); }
	bool Busy() const { return m_Starting || m_Connecting || m_Online; }
	bool Receive(const char *pText);
	void Leave();
	void Predict(CGameWorld &World) const;
	int SecondsLeft(int Id) const;
	int Elapsed() const;
	void FormatTimer(char *pBuffer, int Size) const;
	void RenderTimer();
	void RenderWorld();
	bool DoorColor(int Number, vec2 From, vec2 To, ColorRGBA &Color) const;
	CMapBugs OriginalBugs() const { return m_Map.OriginalBugs(); }
};

#endif
