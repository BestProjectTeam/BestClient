#include "training_server.h"

#include <base/log.h>
#include <base/secure.h>
#include <base/str.h>

#include <engine/shared/config.h>
#include <engine/shared/uuid_manager.h>
#include <engine/storage.h>

#include <game/client/components/bestclient/training/training_pipe.h>
#include <game/server/entities/character.h>
#include <game/server/entities/door.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>

#include <algorithm>
#include <cmath>

CTrainingServer &TrainingServer()
{
	static CTrainingServer s_Training;
	return s_Training;
}

bool CTrainingServer::LoadScene(IStorage *pStorage, const char *pMap)
{
	CUuid MapUuid;
	if(ParseUuid(&MapUuid, pMap))
		return false;
	char aMap[UUID_MAXSTRSIZE];
	FormatUuid(MapUuid, aMap, sizeof(aMap));
	if(str_comp(aMap, pMap) != 0)
		return false;
	char aPath[128];
	str_format(aPath, sizeof(aPath), "maps/traning/tmp/%s.map", aMap);
	if(!pStorage->FileExists(aPath, IStorage::TYPE_SAVE))
		return false;
	char aPart[128];
	str_format(aPart, sizeof(aPart), "maps/traning/tmp/%s.tmap", aMap);
	CTrainingMap Source;
	const char *pError = Source.Open(pStorage, aPart, IStorage::TYPE_SAVE, m_Scene);
	if(!pError)
		pError = Source.Validate(m_Scene, &m_vNumbers);
	if(pError)
	{
		log_error("training", "%s", pError);
		return false;
	}
	m_Bugs = Source.OriginalBugs();
	m_MapPath = aPath;
	str_format(g_Config.m_SvName, sizeof(g_Config.m_SvName), "BestClient Training · %s", Source.Name());
	m_Active = true;
	return true;
}

bool CTrainingServer::Configure(IStorage *pStorage, const char *pMap, const char *pPipe)
{
	if(!str_toint(pPipe, &m_Pipe) || m_Pipe <= 0 || !LoadScene(pStorage, pMap))
		return false;
	str_format(g_Config.m_SvMap, sizeof(g_Config.m_SvMap), "traning/tmp/%s", pMap);
	str_copy(g_Config.m_Bindaddr, "127.0.0.1");
	str_copy(g_Config.m_SvRegister, "0");
	secure_random_password(g_Config.m_Password, sizeof(g_Config.m_Password), 24);
	secure_random_password(g_Config.m_SvRconPassword, sizeof(g_Config.m_SvRconPassword), 24);
	g_Config.m_SvPort = 20000 + secure_rand_below(40000);
	g_Config.m_SvSqliteFile[0] = 0;
	g_Config.m_SvIpv4Only = 1;
	g_Config.m_SvSixup = 0;
	g_Config.m_SvMaxClients = 2;
	g_Config.m_SvMaxClientsPerIp = 2;
	return true;
}

bool CTrainingServer::SendConnection(unsigned short Port) const
{
	STrainingConnection Connection{};
	Connection.m_Port = Port;
	str_copy(Connection.m_aPassword, g_Config.m_Password);
	str_copy(Connection.m_aRconPassword, g_Config.m_SvRconPassword);
	return CTrainingPipe::Send(m_Pipe, Connection);
}

bool CTrainingServer::HandleChat(CGameContext &Game, int Id, const char *pMessage)
{
	if(Id != m_Player)
		return false;
	if(str_comp_nocase(pMessage, "/spec") == 0 || str_comp_nocase(pMessage, "/pause") == 0)
	{
		SetTeam(Game, Id, Game.m_apPlayers[Id]->GetTeam() == TEAM_SPECTATORS ? int(TEAM_GAME) : int(TEAM_SPECTATORS));
		return true;
	}
	const char *pMap = str_startswith(pMessage, "BCR1 ");
	if(!pMap)
		return false;
	CTrainingServer Next;
	if(str_length(pMap) != UUID_MAXSTRSIZE - 1 || !Next.LoadScene(Game.Storage(), pMap))
	{
		CNetMsg_Sv_Broadcast Msg;
		Msg.m_pMessage = "BCR1 failed";
		Game.Server()->SendPackMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_NORECORD, Id);
		return true;
	}
	char aPath[128];
	str_format(aPath, sizeof(aPath), "traning/tmp/%s", pMap);
	if(Game.m_apPlayers[Id]->GetTeam() == TEAM_SPECTATORS)
		Game.m_apPlayers[Id]->SetTeam(TEAM_GAME, false);
	Next.m_Attempt = m_Attempt;
	*this = std::move(Next);
	Game.Server()->ChangeMap(aPath);
	return true;
}

bool CTrainingServer::AllowsMap(const char *pPath) const
{
	return m_MapPath == pPath;
}

void CTrainingServer::ResetPlayers()
{
	m_Player = m_Dummy = -1;
	m_Reset = m_Spawning = false;
}

bool CTrainingServer::MovementLocked(const CGameContext &Game, int Id) const
{
	return OwnsPlayer(Id) && (m_Start < 0 || m_End >= 0 || m_Reset || m_Spawning || !Ready(Game));
}

void CTrainingServer::StartMoving(CGameContext &Game, int Id)
{
	if(Id == m_Player && Ready(Game) && m_Attempt && !m_Reset && !m_Spawning && m_Start < 0 && !Game.m_World.m_Paused)
		m_Start = Game.Server()->Tick() + 1;
}

void CTrainingServer::Enter(CGameContext &Game, int Id)
{
	if(m_Player < 0)
		m_Player = Id;
	else if(m_Scene.m_Dummy && Id != m_Player)
		m_Dummy = Id;
	m_Reset = Ready(Game);
}

void CTrainingServer::Drop(CGameContext &Game, int Id)
{
	if(Id != m_Player && Id != m_Dummy)
		return;
	if(Id == m_Player)
		m_Player = -1;
	else
		m_Dummy = -1;
	g_Config.m_SvShutdownWhenEmpty = 1;
}

bool CTrainingServer::Ready(const CGameContext &Game) const
{
	return m_Player >= 0 && Game.m_apPlayers[m_Player] && Game.m_apPlayers[m_Player]->GetTeam() != TEAM_SPECTATORS &&
	       (!m_Scene.m_Dummy || (m_Dummy >= 0 && Game.m_apPlayers[m_Dummy]));
}

void CTrainingServer::Retry(const CGameContext &Game, int Id)
{
	if(Id == m_Player && Ready(Game))
		m_Reset = true;
}

void CTrainingServer::SetTeam(CGameContext &Game, int Id, int Team)
{
	if(Id != m_Player || (Team != TEAM_SPECTATORS && Team != TEAM_GAME))
		return;
	CPlayer *pPlayer = Game.m_apPlayers[Id];
	if(Team == pPlayer->GetTeam())
		return;
	if(const CCharacter *pCharacter = pPlayer->GetCharacter())
		pPlayer->m_ViewPos = pCharacter->GetPos();
	pPlayer->KillCharacter(WEAPON_GAME, false);
	pPlayer->SetTeam(Team, false);
	m_Reset = Ready(Game);
}

void CTrainingServer::Freeze(int Id, int Tick)
{
	if(Id == m_Player && m_Start >= 0 && m_End < 0 && m_Scene.m_RetryOnFreeze && m_Freeze < 0)
		m_Freeze = Tick;
}

static bool Touches(STrainingRect Area, vec2 From, vec2 To)
{
	const float Radius = CCharacterCore::PhysicalSize() / 3.0f;
	float First = 0, Last = 1;
	auto Axis = [&](float Start, float End, int Min, int Size) {
		const float Low = Min * 32.0f - Radius;
		const float High = (Min + Size) * 32.0f + Radius;
		if(Start == End)
			return Start >= Low && Start < High;
		const float A = (Low - Start) / (End - Start);
		const float B = (High - Start) / (End - Start);
		First = std::max(First, std::min(A, B));
		Last = std::min(Last, std::max(A, B));
		return First <= Last;
	};
	return Axis(From.x, To.x, Area.m_X, Area.m_Width) && Axis(From.y, To.y, Area.m_Y, Area.m_Height);
}

void CTrainingServer::Travel(int Id, vec2 From, vec2 To)
{
	if(!m_Attempt || m_End >= 0 || (Id != m_Player && Id != m_Dummy))
		return;
	if(Touches(m_Scene.m_Finish, From, To))
		m_Finish |= Id == m_Player ? 1 : 2;
	for(size_t Index = 0; Index < m_vNumbers.size(); ++Index)
		if(Touches(m_Scene.m_vDoors[Index].m_Zone, From, To))
			m_vOccupied[Index] = true;
}

void CTrainingServer::UpdateDoors(CGameContext &Game)
{
	for(size_t Index = 0; Index < m_vNumbers.size(); ++Index)
	{
		const size_t Number = m_vNumbers[Index];
		if(Number >= Game.Switchers().size())
		{
			Game.Server()->SetErrorShutdown("Invalid training switch");
			return;
		}
		if(m_vOccupied[Index] && !m_vOpened[Index])
		{
			m_vOpened[Index] = true;
			++m_Opened;
		}
		const bool Closed = !m_vOccupied[Index] && (m_Scene.m_vDoors[Index].m_Close || !m_vOpened[Index]);
		auto &Switch = Game.Switchers()[Number];
		if(Switch.m_aStatus[0] != Closed)
		{
			Switch.m_aStatus[0] = Closed;
			Switch.m_aLastUpdateTick[0] = Game.Server()->Tick();
			Switch.m_aType[0] = Closed ? TILE_SWITCHOPEN : TILE_SWITCHCLOSE;
			Switch.m_aEndTick[0] = 0;
		}
		m_vOccupied[Index] = false;
	}
}

void CTrainingServer::SendState(CGameContext &Game)
{
	char aState[192];
	str_format(aState, sizeof(aState), "BCT1 %d %d %d %d %d %d %d %d %d", m_Attempt, m_Start, m_Contact, m_Freeze, m_End, m_Finish,
		m_Opened, m_Dummy, (int)m_Timeout);
	if(m_LastState == aState)
		return;
	m_LastState = aState;
	CNetMsg_Sv_Broadcast Msg;
	Msg.m_pMessage = aState;
	Game.Server()->SendPackMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_NORECORD, m_Player);
}

void CTrainingServer::BeforeTick(CGameContext &Game)
{
	if(!Ready(Game) || !m_Reset || Game.m_World.m_Paused)
		return;
	m_Reset = false;
	m_Spawning = true;
	for(int Id : {m_Player, m_Dummy})
		if(Id >= 0)
			Game.m_apPlayers[Id]->KillCharacter(WEAPON_GAME, false);
	Game.m_World.m_ResetRequested = true;
}

void CTrainingServer::AfterTick(CGameContext &Game)
{
	if(!Ready(Game) || Game.m_World.m_Paused)
		return;
	const int Tick = Game.Server()->Tick();
	const int Speed = Game.Server()->TickSpeed();
	if(m_Spawning)
	{
		m_Spawning = false;
		++m_Attempt;
		m_Finish = 0;
		m_Start = m_Freeze = m_End = m_Contact = -1;
		m_Opened = 0;
		m_vOpened.assign(m_vNumbers.size(), false);
		m_vOccupied.assign(m_vNumbers.size(), false);
		for(auto &Switch : Game.Switchers())
		{
			Switch.m_aStatus[0] = Switch.m_Initial;
			Switch.m_aEndTick[0] = Switch.m_aType[0] = 0;
			Switch.m_aLastUpdateTick[0] = Tick;
		}
		for(int Id : {m_Player, m_Dummy})
		{
			if(Id < 0)
				continue;
			const auto Point = Id == m_Player ? m_Scene.m_Player : m_Scene.m_Dummy->m_Position;
			const vec2 Pos(Point.m_X * 32 + 16, Point.m_Y * 32 + 16);
			auto *pChr = Game.m_apPlayers[Id]->ForceSpawn(Pos);
			pChr->m_PrevPos = Pos;
			pChr->ResetInput();
			if(Id == m_Dummy)
			{
				auto Core = pChr->GetCore();
				Core.m_TrainingOwner = m_Player;
				Core.m_TrainingHeld = m_Scene.m_Dummy->m_Hold;
				pChr->SetCore(Core);
			}
			Travel(Id, Pos, Pos);
		}
		for(size_t Index = 0; Index < m_vNumbers.size(); ++Index)
		{
			const auto &Door = m_Scene.m_vDoors[Index];
			const vec2 Pos(Door.m_Start.m_X * 32 + 16, Door.m_Start.m_Y * 32 + 16);
			CDoor::Create(&Game.m_World, Pos, pi / 4 * Door.m_Direction, Door.m_Length * 32, m_vNumbers[Index]);
		}
		UpdateDoors(Game);
		SendState(Game);
		m_Timeout = false;
		return;
	}

	auto *pPlayer = Game.GetPlayerChar(m_Player);
	auto *pDummy = m_Dummy < 0 ? nullptr : Game.GetPlayerChar(m_Dummy);
	if(!pPlayer || (m_Dummy >= 0 && !pDummy))
	{
		m_Reset = true;
		return;
	}
	if(m_Start < 0 || m_End >= 0)
		return;
	const auto &Core = *pPlayer->Core();
	if(pPlayer->m_FreezeTime || Core.m_DeepFrozen || Core.m_LiveFrozen)
		Freeze(m_Player, Tick);
	if(pDummy && pDummy->Core()->m_TrainingContact && m_Contact < 0)
		m_Contact = Tick;
	Travel(m_Player, pPlayer->m_PrevPos, Core.m_Pos);
	if(pDummy)
		Travel(m_Dummy, pDummy->m_PrevPos, pDummy->Core()->m_Pos);
	UpdateDoors(Game);

	const bool NeedsContact = m_Scene.m_Dummy && m_Scene.m_Dummy->m_Timed && m_Contact < 0;
	m_Timeout = NeedsContact && m_Start >= 0 && Tick - m_Start >= m_Scene.m_Dummy->m_Seconds * Speed;
	if(m_Timeout || (m_Freeze >= 0 && Tick - m_Freeze >= m_Scene.m_RetrySeconds * Speed))
	{
		m_Reset = true;
		return;
	}
	if(!m_Reset && m_Start >= 0 && m_Freeze < 0 && !NeedsContact && (m_Finish & 1) && (!m_Scene.m_FinishBoth || (m_Finish & 2)))
	{
		m_End = Tick;
	}
	SendState(Game);
}
