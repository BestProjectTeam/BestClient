#ifndef GAME_SERVER_BESTCLIENT_TRAINING_SERVER_H
#define GAME_SERVER_BESTCLIENT_TRAINING_SERVER_H

#include <game/client/components/bestclient/training/training_map.h>

class CGameContext;

class CTrainingServer
{
	STrainingScene m_Scene;
	CMapBugs m_Bugs;
	std::vector<int> m_vNumbers;
	std::vector<bool> m_vOpened;
	int m_Opened = 0;
	std::vector<bool> m_vOccupied;
	int m_Pipe = -1;
	bool m_Active = false;
	int m_Player = -1;
	int m_Dummy = -1;
	int m_Attempt = 0;
	int m_Start = -1;
	int m_Contact = -1;
	int m_Freeze = -1;
	int m_End = -1;
	int m_Finish = 0;
	bool m_Reset = false;
	bool m_Spawning = false;
	bool m_Timeout = false;
	std::string m_LastState;
	std::string m_MapPath;

	bool LoadScene(IStorage *pStorage, const char *pMap);
	void UpdateDoors(CGameContext &Game);
	void SendState(CGameContext &Game);
	bool Ready(const CGameContext &Game) const;

public:
	bool Configure(IStorage *pStorage, const char *pMap, const char *pPipe);
	bool SendConnection(unsigned short Port) const;
	bool Active() const { return m_Active; }
	CMapBugs OriginalBugs() const { return m_Bugs; }
	bool Passive(int Id) const { return m_Active && Id != m_Player; }
	void Enter(CGameContext &Game, int Id);
	void Drop(CGameContext &Game, int Id);
	void Retry(const CGameContext &Game, int Id);
	void SetTeam(CGameContext &Game, int Id, int Team);
	bool OwnsPlayer(int Id) const { return m_Active && (Id == m_Player || Id == m_Dummy); }
	bool MovementLocked(const CGameContext &Game, int Id) const;
	bool AllowsMap(const char *pPath) const;
	void ResetPlayers();
	bool HandleChat(CGameContext &Game, int Id, const char *pMessage);
	void StartMoving(CGameContext &Game, int Id);
	void Freeze(int Id, int Tick);
	void BeforeTick(CGameContext &Game);
	void AfterTick(CGameContext &Game);
	void Travel(int Id, vec2 From, vec2 To);
};

CTrainingServer &TrainingServer();

#endif
