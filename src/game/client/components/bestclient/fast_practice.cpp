/* Copyright © 2026 BestProject Team */
#include "fast_practice.h"

#include <base/math.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/time.h>
#include <base/vmath.h>

#include <engine/shared/config.h>

#include <game/client/animstate.h>
#include <game/client/components/bestclient/bestclient.h>
#include <game/client/components/bestclient/inputs.h>
#include <game/client/components/items.h>
#include <game/client/gameclient.h>
#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/door.h>
#include <game/client/prediction/entities/dragger.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/gamecore.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <limits>
#include <tuple>

namespace
{
	int ReleasedCounter(int FireState)
	{
		FireState &= INPUT_STATE_MASK;
		if((FireState & 1) != 0)
			FireState = (FireState + 1) & INPUT_STATE_MASK;
		return FireState;
	}

	bool IsFrozenState(const CCharacter *pChar)
	{
		if(!pChar)
			return false;
		const CCharacterCore &Core = *pChar->Core();
		return pChar->m_FreezeTime > 0 || Core.m_DeepFrozen || Core.m_LiveFrozen || Core.m_FreezeEnd != 0;
	}

	int ClampWeaponId(int WeaponId)
	{
		return std::clamp(WeaponId, -1, NUM_WEAPONS - 1);
	}

	std::string LowercaseCopy(std::string Text)
	{
		std::transform(Text.begin(), Text.end(), Text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
		return Text;
	}

} // namespace

void CFastPractice::ConFastPracticeToggle(IConsole::IResult *pResult, void *pUserData)
{
	(void)pResult;
	auto *pSelf = static_cast<CFastPractice *>(pUserData);
	pSelf->Toggle();
}

void CFastPractice::ResetPracticeState()
{
	if(m_LocalSpectating)
		GameClient()->m_Camera.RestorePracticeCursor(m_SpectatorConn);
	if(m_Enabled)
	{
		g_Config.m_ClDummyCopyMoves &= m_DummyCopyMoves;
		g_Config.m_ClDummyHammer &= m_DummyHammer;
		g_Config.m_ClDummyControl &= m_DummyControl;
		g_Config.m_ClDummyFire &= m_DummyFire;
		g_Config.m_ClDummyHook &= m_DummyHook;
		g_Config.m_ClDummyJump &= m_DummyJump;
	}
	m_Enabled = false;
	m_LocalSpectating = false;
	m_SpectatorStartId = -1;
	m_WantSpec = m_SpecCharacter = false;
	m_SpectatorId = SPEC_FREEVIEW;
	m_SpectatorWaitTick = -1;
	m_aPracticeIds.fill(-1);
	m_aFastRenderValid.fill(false);
	m_aPublishedValid.fill(false);
	m_aLastEventTick.fill(-1);
	m_aFreezeSkinTicks.fill(0);
	m_LastFreezeSkinDebounceTick = -1;
	m_MainGhost = {};
	m_DummyGhost = {};
	m_PreviewWorld.Clear();
	m_PracticeWorld.Clear();
	m_PracticePrevWorld.Clear();
	ClearMapEntities();
	ResetStoredInputs();
	ResetCommandState();
	ResetPracticeRaceStates();
}

void CFastPractice::ResetCommandState()
{
	for(auto &State : m_aPracticeCommandState)
		State = {};
}

void CFastPractice::ResetPracticeRaceStates()
{
	for(auto &State : m_aPracticeRaceState)
		State = {};
}

void CFastPractice::OnReset()
{
	ResetPracticeState();
}

void CFastPractice::OnMapLoad()
{
	ResetPracticeState();
}

void CFastPractice::OnStateChange(int NewState, int OldState)
{
	(void)OldState;
	if(NewState == IClient::STATE_OFFLINE || NewState == IClient::STATE_CONNECTING || NewState == IClient::STATE_LOADING)
	{
		InvalidateBufferedInputState();
		ResetPracticeState();
	}
}

bool CFastPractice::CanEnable() const
{
	if(Client()->State() != IClient::STATE_ONLINE || GameClient()->m_Training.Active())
		return false;

	const auto &Snap = GameClient()->m_Snap;
	if(!Snap.m_pLocalInfo)
		return false;

	if(Snap.m_pGameInfoObj && (Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
		return false;

	const int Id = Snap.m_LocalClientId;
	if(!in_range(Id, MAX_CLIENTS - 1) || GameClient()->m_aLocalIds[g_Config.m_ClDummy] != Id)
		return false;

	return Snap.m_SpecInfo.m_Active || (Snap.m_pLocalCharacter && Snap.m_aCharacters[Id].m_Active && !GameClient()->m_aClients[Id].m_Paused);
}

int CFastPractice::ControlledPracticeId() const
{
	return m_aPracticeIds[g_Config.m_ClDummy];
}

int CFastPractice::PartnerPracticeId() const
{
	return m_aPracticeIds[!g_Config.m_ClDummy];
}

bool CFastPractice::IsPracticeParticipant(int ClientId) const
{
	if(!m_Enabled || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	return ClientId == ControlledPracticeId() || ClientId == PartnerPracticeId();
}

bool CFastPractice::IsOtherTeamForRender(int ClientId) const
{
	if(Playing() && ClientId == ControlledPracticeId())
		return false;
	return GameClient()->IsOtherTeam(ClientId);
}

bool CFastPractice::ShouldShowPracticeFrozenSkin(int ClientId) const
{
	if(!IsPracticeParticipant(ClientId))
		return false;
	return m_aFreezeSkinTicks[ClientId] >= FREEZE_SKIN_DEBOUNCE_TICKS;
}

void CFastPractice::UpdateFreezeSkinDebounce()
{
	if(!Active())
		return;

	const int Tick = m_PracticeWorld.GameTick();
	if(Tick == m_LastFreezeSkinDebounceTick)
		return;
	m_LastFreezeSkinDebounceTick = Tick;

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(!IsPracticeParticipant(ClientId))
		{
			m_aFreezeSkinTicks[ClientId] = 0;
			continue;
		}

		const bool FrozenNow = m_aPublishedValid[ClientId] && m_aPublishedPredicted[ClientId].m_FreezeEnd != 0;
		if(FrozenNow)
			m_aFreezeSkinTicks[ClientId] = std::min(m_aFreezeSkinTicks[ClientId] + 1, FREEZE_SKIN_DEBOUNCE_TICKS);
		else
			m_aFreezeSkinTicks[ClientId] = 0;
	}
}

bool CFastPractice::Spectating() const
{
	if(m_SpectatorStartId >= 0 && ControlledPracticeId() == m_SpectatorStartId)
		return LocalSpectating();
	return LocalSpectating() || GameClient()->m_Snap.m_SpecInfo.m_Active ||
	       (GameClient()->m_Snap.m_pLocalInfo && GameClient()->m_Snap.m_pLocalInfo->m_Team == TEAM_SPECTATORS);
}

bool CFastPractice::Playing() const
{
	return Active() && ControlledPracticeId() >= 0 && !Spectating();
}

int CFastPractice::CurrentPracticeDummyId() const
{
	return Playing() ? PartnerPracticeId() : -1;
}

bool CFastPractice::GetRaceState(int ClientId, SLocalRaceState &State) const
{
	State = {};
	if(!IsPracticeParticipant(ClientId))
		return false;

	const CCharacter *pChar = m_PracticeWorld.GetCharacterById(ClientId);
	if(!pChar)
		return false;

	const SPracticeRaceState &RaceState = m_aPracticeRaceState[ClientId];
	State.m_Position = pChar->Core()->m_Pos;
	State.m_CurrentTick = RaceState.m_FinishTick >= 0 ? RaceState.m_FinishTick : m_PracticeWorld.GameTick();
	State.m_StartTick = RaceState.m_StartTick;
	State.m_Finished = RaceState.m_FinishTick >= 0;
	return true;
}

void CFastPractice::ApplyRaceTime(int &Seconds) const
{
	if(!Active())
		return;
	const int Target = GameClient()->ViewSpecInfo().m_Active ? GameClient()->ViewSpecInfo().m_SpectatorId : SPEC_FREEVIEW;
	SLocalRaceState State;
	if(GetRaceState(Target >= 0 ? Target : ControlledPracticeId(), State))
		Seconds = State.m_StartTick < 0 ? 0 : std::max(0, State.m_CurrentTick - State.m_StartTick) / Client()->GameTickSpeed();
}

void CFastPractice::UpdatePracticeRaceState(int ClientId, const CCharacter *pChar, int Tick)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pChar || !Collision())
		return;

	SPracticeRaceState &RaceState = m_aPracticeRaceState[ClientId];
	const auto HasTile = [&](int Index, int WantedTile) {
		return Index >= 0 && (Collision()->GetTileIndex(Index) == WantedTile || Collision()->GetFrontTileIndex(Index) == WantedTile);
	};

	const vec2 Pos = pChar->GetPos();
	bool CornerOnStart = false;
	bool CornerOnFinish = false;
	const float Offset = pChar->GetProximityRadius() / 3.0f;
	static constexpr vec2 s_aCornerOffsets[] = {
		{1.0f, -1.0f},
		{1.0f, 1.0f},
		{-1.0f, -1.0f},
		{-1.0f, 1.0f},
	};
	for(const vec2 CornerOffset : s_aCornerOffsets)
	{
		const int Index = Collision()->GetPureMapIndex(Pos + CornerOffset * Offset);
		CornerOnStart |= HasTile(Index, TILE_START);
		CornerOnFinish |= HasTile(Index, TILE_FINISH);
	}

	const auto HandleMapIndex = [&](int Index) {
		const bool WasStarted = RaceState.m_StartTick >= 0 && RaceState.m_FinishTick < 0;
		if(CornerOnStart || HasTile(Index, TILE_START))
		{
			RaceState.m_StartTick = Tick;
			RaceState.m_FinishTick = -1;
		}
		if((CornerOnFinish || HasTile(Index, TILE_FINISH)) && WasStarted)
			RaceState.m_FinishTick = Tick;
	};

	const std::vector<int> vIndices = Collision()->GetMapIndices(pChar->m_PrevPos, Pos);
	if(vIndices.empty())
		HandleMapIndex(Collision()->GetMapIndex(Pos));
	else
	{
		for(const int Index : vIndices)
			HandleMapIndex(Index);
	}
}

bool CFastPractice::HasMapDoor(const CLaserData &Data) const
{
	return std::any_of(m_vMapDoors.begin(), m_vMapDoors.end(), [&](const SMapDoor &Door) {
		if(Door.m_Number != Data.m_SwitchNumber || distance(Data.m_To, Door.m_From) >= 1.0f)
			return false;
		return Data.m_From == Data.m_To || distance(Data.m_From, Door.m_To) < 2.0f ||
		       dot(normalize(Data.m_From - Data.m_To), normalize(Door.m_To - Door.m_From)) > 0.999f;
	});
}

bool CFastPractice::HasPracticePickup(int Id, const CPickupData &Data)
{
	if(!Active())
		return false;
	CGameWorld::CEntityIterator Pickups(&m_PracticePrevWorld, CGameWorld::ENTTYPE_PICKUP);
	while(auto *pPickup = static_cast<CPickup *>(Pickups.Next()))
	{
		if(pPickup->m_Number == Data.m_SwitchNumber && pPickup->Type() == Data.m_Type && pPickup->Subtype() == Data.m_Subtype && (pPickup->GetId() == Id || distance(pPickup->GetPos(), Data.m_Pos) < 17.0f))
			return true;
	}
	return std::any_of(m_vMapPickups.begin(), m_vMapPickups.end(), [&](const CPickupData &Entry) {
		return Entry.m_SwitchNumber == Data.m_SwitchNumber && Entry.m_Type == Data.m_Type && Entry.m_Subtype == Data.m_Subtype && MatchesOrigin(Entry.m_Pos, Data.m_Pos);
	});
}

bool CFastPractice::HasDragger(int Id, const CLaserData &Data)
{
	CGameWorld::CEntityIterator DraggersIt(&m_PracticeWorld, CGameWorld::ENTTYPE_DRAGGER);
	while(auto *pEnt = DraggersIt.Next())
		if(pEnt->m_Number == Data.m_SwitchNumber && static_cast<CDragger *>(pEnt)->Subtype() == Data.m_Subtype && (pEnt->GetId() == Id || distance(pEnt->GetPos(), Data.m_From) < 17.0f))
			return true;
	return std::any_of(m_vDraggers.begin(), m_vDraggers.end(), [&](const CLaserData &Entry) {
		return Entry.m_SwitchNumber == Data.m_SwitchNumber && Entry.m_Subtype == Data.m_Subtype && MatchesOrigin(Entry.m_From, Data.m_From);
	});
}

void CFastPractice::IndexMover(vec2 Origin)
{
	vec2 Speed;
	if(!m_Collision.MoverSpeed(Origin.x, Origin.y, &Speed))
		return;

	auto &Path = m_MoverPaths[{(int)Origin.x, (int)Origin.y}];
	for(vec2 Pos = Origin; Pos.x >= 0 && Pos.y >= 0 && Pos.x < m_Collision.GetWidth() * 32 && Pos.y < m_Collision.GetHeight() * 32; Pos += Speed)
	{
		const bool Mover = m_Collision.MoverSpeed(Pos.x, Pos.y, &Speed) != 0;
		if(!Path.emplace((int)Pos.x, (int)Pos.y).second && Mover)
			break;
	}
}

bool CFastPractice::MatchesOrigin(vec2 Origin, vec2 Pos) const
{
	if(Origin == Pos)
		return true;
	const auto It = m_MoverPaths.find({(int)Origin.x, (int)Origin.y});
	return It != m_MoverPaths.end() && It->second.contains({(int)Pos.x, (int)Pos.y});
}

void CFastPractice::ClearMapEntities()
{
	m_MoverPaths.clear();
	m_Collision.Unload();
	m_MapEntitiesReady = false;
	m_vMapPickups.clear();
	m_vMapDoors.clear();
	m_vSpawns.clear();
	m_vDraggers.clear();
}

void CFastPractice::BuildMapEntities()
{
	if(m_MapEntitiesReady)
		return;
	m_Collision.Init(Layers());

	static const int s_aSideX[8] = {0, 1, 1, 1, 0, -1, -1, -1};
	static const int s_aSideY[8] = {1, 1, 0, -1, -1, -1, 0, 1};

	auto AddEntity = [&](int Index, int x, int y, int Number, int TileFlags) {
		const vec2 Pos(x * 32.0f + 16.0f, y * 32.0f + 16.0f);
		if(Index == ENTITY_SPAWN)
		{
			m_vSpawns.push_back(Pos);
			return;
		}
		if(Index >= ENTITY_DRAGGER_WEAK && Index <= ENTITY_DRAGGER_STRONG_NW)
		{
			CLaserData Data{};
			Data.m_From = Pos;
			Data.m_To = Pos;
			Data.m_Owner = -1;
			Data.m_Type = LASERTYPE_DRAGGER;
			Data.m_Subtype = (Index - ENTITY_DRAGGER_WEAK) % 3 * 2 + (Index >= ENTITY_DRAGGER_WEAK_NW);
			Data.m_SwitchNumber = Number;
			m_vDraggers.push_back(Data);
			return;
		}
		int Type = -1;
		int Subtype = 0;
		if(Index == ENTITY_ARMOR_1)
			Type = POWERUP_ARMOR;
		else if(Index == ENTITY_ARMOR_SHOTGUN)
			Type = POWERUP_ARMOR_SHOTGUN;
		else if(Index == ENTITY_ARMOR_GRENADE)
			Type = POWERUP_ARMOR_GRENADE;
		else if(Index == ENTITY_ARMOR_NINJA)
			Type = POWERUP_ARMOR_NINJA;
		else if(Index == ENTITY_ARMOR_LASER)
			Type = POWERUP_ARMOR_LASER;
		else if(Index == ENTITY_HEALTH_1)
			Type = POWERUP_FREEZE;
		else if(Index == ENTITY_WEAPON_SHOTGUN)
		{
			Type = POWERUP_WEAPON;
			Subtype = WEAPON_SHOTGUN;
		}
		else if(Index == ENTITY_WEAPON_GRENADE)
		{
			Type = POWERUP_WEAPON;
			Subtype = WEAPON_GRENADE;
		}
		else if(Index == ENTITY_WEAPON_LASER)
		{
			Type = POWERUP_WEAPON;
			Subtype = WEAPON_LASER;
		}
		else if(Index == ENTITY_POWERUP_NINJA)
		{
			Type = POWERUP_NINJA;
			Subtype = WEAPON_NINJA;
		}
		else
			return;

		int Flags = 0;
		if(TileFlags & TILEFLAG_XFLIP)
			Flags |= PICKUPFLAG_XFLIP;
		if(TileFlags & TILEFLAG_YFLIP)
			Flags |= PICKUPFLAG_YFLIP;
		if(TileFlags & TILEFLAG_ROTATE)
			Flags |= PICKUPFLAG_ROTATE;

		CPickupData Pickup{};
		Pickup.m_Pos = Pos;
		Pickup.m_Type = Type;
		Pickup.m_Subtype = Subtype;
		Pickup.m_SwitchNumber = Number;
		Pickup.m_Flags = Flags;
		m_vMapPickups.push_back(Pickup);
	};

	auto AddDoor = [&](int x, int y, int Layer, int Number) {
		const vec2 Pos(x * 32.0f + 16.0f, y * 32.0f + 16.0f);
		for(int Side = 0; Side < 8; Side++)
		{
			const int Neighbor = Collision()->Entity(x + s_aSideX[Side], y + s_aSideY[Side], Layer);
			if(Neighbor < ENTITY_LASER_SHORT || Neighbor > ENTITY_LASER_LONG)
				continue;
			const int Length = 32 * 3 + 32 * (Neighbor - ENTITY_LASER_SHORT) * 3;
			const vec2 Dir(std::sin(pi / 4 * Side), std::cos(pi / 4 * Side));
			vec2 To = Pos + Dir * Length;
			Collision()->IntersectNoLaser(Pos, To, &To, nullptr);

			SMapDoor Door;
			Door.m_From = Pos;
			Door.m_To = To;
			Door.m_Number = Number;
			m_vMapDoors.push_back(Door);
			CLaserData Data{};
			Data.m_To = Pos;
			Data.m_From = Pos + Dir * Length;
			Data.m_SwitchNumber = Number;
			CDoor PracticeDoor(&m_PracticeWorld, -1, &Data);
			PracticeDoor.ResetCollision();
		}
	};

	const int Width = Collision()->GetWidth();
	const int Height = Collision()->GetHeight();
	for(int y = 0; y < Height; y++)
	{
		for(int x = 0; x < Width; x++)
		{
			const int GameIndex = Collision()->Entity(x, y, LAYER_GAME);
			if(GameIndex > 0)
			{
				AddEntity(GameIndex, x, y, 0, Collision()->GetTileFlags(y * Width + x));
				if(GameIndex == ENTITY_DOOR)
					AddDoor(x, y, LAYER_GAME, 0);
			}
			if(Collision()->FrontLayer())
			{
				const int FrontIndex = Collision()->Entity(x, y, LAYER_FRONT);
				if(FrontIndex > 0)
				{
					AddEntity(FrontIndex, x, y, 0, Collision()->GetFrontTileFlags(y * Width + x));
					if(FrontIndex == ENTITY_DOOR)
						AddDoor(x, y, LAYER_FRONT, 0);
				}
			}
			if(Collision()->SwitchLayer())
			{
				const int SwitchIndex = Collision()->Entity(x, y, LAYER_SWITCH);
				if(SwitchIndex > 0)
				{
					const CSwitchTile &Switch = Collision()->SwitchLayer()[y * Width + x];
					AddEntity(SwitchIndex, x, y, Switch.m_Number, Switch.m_Flags);
					if(SwitchIndex == ENTITY_DOOR)
						AddDoor(x, y, LAYER_SWITCH, Switch.m_Number);
				}
			}
		}
	}

	for(const auto &Ent : GameClient()->SnapEntities())
	{
		const auto &Item = Ent.m_Item;
		if(Item.m_Type != NETOBJTYPE_DDNETLASER && Item.m_Type != NETOBJTYPE_LASER)
			continue;
		const auto Data = ExtractLaserInfo(Item.m_Type, Item.m_pData, &m_PracticeWorld, Ent.m_pDataEx);
		if(Data.m_Type != LASERTYPE_DOOR || HasMapDoor(Data))
			continue;
		m_vMapDoors.push_back({Data.m_To, Data.m_From, Data.m_SwitchNumber});
		CDoor Door(&m_PracticeWorld, Item.m_Id, &Data);
		Door.ResetCollision();
	}
	for(const auto &Entry : m_vDraggers)
		IndexMover(Entry.m_From);
	for(const auto &Entry : m_vMapPickups)
		IndexMover(Entry.m_Pos);
	m_MapEntitiesReady = true;
}

void CFastPractice::SpawnMapEntities(CGameWorld &World) const
{
	std::map<std::tuple<int, int, float, float>, CDragger *> Draggers;
	CGameWorld::CEntityIterator DraggersIt(&World, CGameWorld::ENTTYPE_DRAGGER);
	DraggersIt.AllowEntityRemoval();
	while(auto *pEnt = DraggersIt.Next())
	{
		auto *pDragger = static_cast<CDragger *>(pEnt);
		auto &pSource = Draggers[{pDragger->m_Number, pDragger->Subtype(), pEnt->GetPos().x, pEnt->GetPos().y}];
		if(!pSource)
			pSource = pDragger;
		else
		{
			if(!IsPracticeParticipant(pSource->TargetId()) && IsPracticeParticipant(pDragger->TargetId()))
				std::swap(pSource, pDragger);
			pDragger->Destroy();
		}
	}
	int NextId = -2;
	auto AddMissing = [&](int Type, const auto &vEntries, auto Position, auto Matches, auto Spawn) {
		std::vector<bool> vMatched(vEntries.size());
		CGameWorld::CEntityIterator Entities(&World, Type);
		while(auto *pEnt = Entities.Next())
		{
			size_t Best = vEntries.size();
			float BestDistance = std::numeric_limits<float>::max();
			for(size_t i = 0; i < vEntries.size(); ++i)
			{
				if(vMatched[i] || !Matches(pEnt, vEntries[i]))
					continue;
				const float Dist = distance(pEnt->GetPos(), Position(vEntries[i]));
				if(Dist < 1.0f)
				{
					Best = i;
					break;
				}
				if(Dist < BestDistance && MatchesOrigin(Position(vEntries[i]), pEnt->GetPos()))
				{
					Best = i;
					BestDistance = Dist;
				}
			}
			if(Best < vEntries.size())
				vMatched[Best] = true;
		}
		for(size_t i = 0; i < vEntries.size(); ++i)
			if(!vMatched[i])
				World.InsertEntity(Spawn(NextId--, vEntries[i]));
	};
	AddMissing(CGameWorld::ENTTYPE_DRAGGER, m_vDraggers, [](const CLaserData &Data) { return Data.m_From; }, [](CEntity *pEnt, const CLaserData &Data) { return pEnt->m_Number == Data.m_SwitchNumber && static_cast<CDragger *>(pEnt)->Subtype() == Data.m_Subtype; }, [&](int Id, const CLaserData &Data) { return new CDragger(&World, Id, &Data); });
	AddMissing(CGameWorld::ENTTYPE_PICKUP, m_vMapPickups, [](const CPickupData &Data) { return Data.m_Pos; }, [](CEntity *pEnt, const CPickupData &Data) {
			auto *pPickup = static_cast<CPickup *>(pEnt);
			return pPickup->m_Number == Data.m_SwitchNumber && pPickup->Type() == Data.m_Type && pPickup->Subtype() == Data.m_Subtype; }, [&](int Id, const CPickupData &Data) { return new CPickup(&World, Id, &Data); });
}

void CFastPractice::RenderMapDoors()
{
	if(!Active())
		return;
	const int ClientId = LocalSpectating() && IsPracticeParticipant(m_SpectatorId) ? m_SpectatorId : ControlledPracticeId();
	CCharacter *pChar = m_PracticeWorld.GetCharacterById(ClientId);
	if(!pChar)
		return;

	const bool Super = pChar->IsSuper();
	const int Team = LocalSpectating() && m_SpectatorId >= 0 ? m_PracticeWorld.m_Teams.Team(m_SpectatorId) : pChar->Team();
	if(!Super && (Team < 0 || Team >= NUM_DDRACE_TEAMS))
		return;

	const std::vector<SSwitchers> &vSwitchers = m_PracticeWorld.Switchers();
	CGameWorld::CEntityIterator DraggersIt(&m_PracticeWorld, CGameWorld::ENTTYPE_DRAGGER);
	while(auto *pEnt = DraggersIt.Next())
	{
		const auto *pDragger = static_cast<CDragger *>(pEnt);
		CLaserData Data{};
		Data.m_From = pEnt->GetPos();
		Data.m_To = Data.m_From;
		Data.m_Owner = pDragger->TargetId();
		if(IsPracticeParticipant(Data.m_Owner))
			Data.m_To = GameClient()->m_aClients[Data.m_Owner].m_RenderPos;
		Data.m_StartTick = Client()->GameTick(g_Config.m_ClDummy);
		Data.m_Type = LASERTYPE_DRAGGER;
		Data.m_Subtype = pDragger->Subtype();
		GameClient()->m_Items.RenderLaserData(&Data);
	}
	for(const SMapDoor &Door : m_vMapDoors)
	{
		const bool Inactive = !Super && Door.m_Number > 0 && Door.m_Number < (int)vSwitchers.size() && !vSwitchers[Door.m_Number].m_aStatus[Team];
		CLaserData Data{};
		Data.m_To = Door.m_From;
		Data.m_From = (Inactive || Super) ? Door.m_From : Door.m_To;
		Data.m_StartTick = -1;
		Data.m_ExtraInfo = true;
		Data.m_Owner = -1;
		Data.m_Type = LASERTYPE_DOOR;
		Data.m_SwitchNumber = Door.m_Number;
		Data.m_Subtype = 0;
		Data.m_Predict = true;
		GameClient()->m_Items.RenderLaserData(&Data);
	}
}

void CFastPractice::PrunePracticeWorld(CGameWorld &World) const
{
	CGameWorld::CEntityIterator Characters(&World, CGameWorld::ENTTYPE_CHARACTER);
	Characters.AllowEntityRemoval();
	while(auto *pChar = static_cast<CCharacter *>(Characters.Next()))
	{
		const int ClientId = pChar->GetCid();
		if(!IsPracticeParticipant(ClientId))
		{
			pChar->ResetHook();
			pChar->Destroy();
			continue;
		}
		if(pChar->Core()->HookedPlayer() >= 0 && !IsPracticeParticipant(pChar->Core()->HookedPlayer()))
			pChar->ResetHook();
		auto Core = pChar->GetCore();
		std::erase_if(Core.m_AttachedPlayers, [this](int Other) { return !IsPracticeParticipant(Other); });
		pChar->SetCore(Core);
	}

	CGameWorld::CEntityIterator Projectiles(&World, CGameWorld::ENTTYPE_PROJECTILE);
	Projectiles.AllowEntityRemoval();
	while(auto *pProj = static_cast<CProjectile *>(Projectiles.Next()))
	{
		const int Owner = pProj->GetOwner();
		if(Owner >= 0 && !IsPracticeParticipant(Owner))
			pProj->Destroy();
	}

	CGameWorld::CEntityIterator Lasers(&World, CGameWorld::ENTTYPE_LASER);
	Lasers.AllowEntityRemoval();
	while(auto *pLaser = static_cast<CLaser *>(Lasers.Next()))
	{
		const int Owner = pLaser->GetOwner();
		if(Owner >= 0 && !IsPracticeParticipant(Owner))
			pLaser->Destroy();
	}
}

void CFastPractice::SyncPracticeWorldConfig(CGameWorld &World)
{
	World.m_WorldConfig.m_PredictWeapons = true;
	World.m_WorldConfig.m_PredictFreeze = true;
	World.m_WorldConfig.m_PredictTiles = true;
	World.m_WorldConfig.m_PredictDDRace = true;
	World.m_WorldConfig.m_PredictEvents = true;
	World.m_PredictedEvents.clear();
	World.m_Core.m_pPrng = &m_Random;
	World.m_LocalClientId = ControlledPracticeId();
	World.m_pFastPractice = this;
}

void CFastPractice::Rebuild()
{
	auto &World = m_PracticeWorld;
	World.CopyWorldClean(&GameClient()->m_GameWorld);
	std::copy_n(GameClient()->TuningList(), m_aTuning.size(), m_aTuning.begin());
	World.Init(&m_Collision, m_aTuning.data(), &GameClient()->m_MapBugs);
	BuildMapEntities();
	SpawnMapEntities(World);
	SyncPracticeWorldConfig(World);
	m_aPublishedValid.fill(false);
	m_aLastEventTick.fill(-1);
	m_aFreezeSkinTicks.fill(0);
	m_LastFreezeSkinDebounceTick = -1;
	World.m_GameTick = Client()->PredGameTick(g_Config.m_ClDummy);
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		auto &Id = m_aPracticeIds[Conn];
		if(Id >= 0 && !InitParticipant(Id, Conn))
			Id = -1;
	}
	PrunePracticeWorld(World);
	InvalidateBufferedInputState();
}

bool CFastPractice::InitParticipant(int Id, int Conn)
{
	const auto &Snap = GameClient()->m_Snap.m_aCharacters[Id];
	CNetObj_Character Character{};
	CNetObj_DDNetCharacter Extended{};
	bool HasExtended = Snap.m_HasExtendedData;
	if(Id == m_SpectatorStartId)
	{
		Character.m_X = Character.m_HookX = round_to_int(m_aSpawnPos[Id].x);
		Character.m_Y = Character.m_HookY = round_to_int(m_aSpawnPos[Id].y);
		Character.m_HookedPlayer = -1;
		Character.m_HookState = HOOK_IDLE;
		Character.m_Health = 10;
		Character.m_Weapon = WEAPON_GUN;
		Character.m_AmmoCount = 10;
		HasExtended = true;
		Extended.m_Flags = CHARACTERFLAG_WEAPON_HAMMER | CHARACTERFLAG_WEAPON_GUN;
		Extended.m_Jumps = 2;
		Extended.m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;
	}
	else if(Snap.m_Active)
	{
		Character = Snap.m_Cur;
		if(HasExtended)
			Extended = Snap.m_ExtendedData;
	}
	else
	{
		const auto *pInfo = static_cast<const CNetObj_PlayerInfo *>(Client()->SnapFindCurrentItem(Conn, NETOBJTYPE_PLAYERINFO, Id));
		const auto *pChar = static_cast<const CNetObj_Character *>(Client()->SnapFindCurrentItem(Conn, NETOBJTYPE_CHARACTER, Id));
		if(!pInfo || !pInfo->m_Local || !pChar || pInfo->m_Team == TEAM_SPECTATORS)
			return false;
		Character = *pChar;
		const int Tick = Client()->GameTick(Conn);
		if(Character.m_Tick > 0 && Tick - Character.m_Tick <= 3 * Client()->GameTickSpeed())
			GameClient()->EvolveCharacter(&Character, Tick);
		const auto *pExtended = static_cast<const CNetObj_DDNetCharacter *>(Client()->SnapFindCurrentItem(Conn, NETOBJTYPE_DDNETCHARACTER, Id));
		HasExtended = pExtended != nullptr;
		if(HasExtended)
			Extended = *pExtended;
	}

	auto &World = m_PracticeWorld;
	auto *pChar = World.GetCharacterById(Id);
	if(!pChar)
	{
		pChar = new CCharacter(&World, Id, &Character, HasExtended ? &Extended : nullptr);
		World.InsertEntity(pChar);
		pChar->m_GameTeam = GameClient()->IsTeamPlay() ? GameClient()->m_aClients[Id].m_Team : Id;
	}
	pChar->SetCoreWorld(&World);
	pChar->Read(&Character, HasExtended ? &Extended : nullptr, true);
	const auto &Core = *pChar->Core();
	pChar->SetSolo(Core.m_Solo);
	pChar->m_CanMoveInFreeze = false;
	m_aPracticeCommandState[Id].m_InvincibleAddedEndlessJump = false;
	m_aHealth[Conn] = Character.m_Health;
	m_aArmor[Conn] = Character.m_Armor;
	m_aPracticeRaceState[Id] = {};
	if(Conn == g_Config.m_ClDummy && Id != m_SpectatorStartId)
		m_aPracticeRaceState[Id].m_StartTick = GameClient()->LastRaceTick();
	m_aSpawnPos[Id] = Core.m_Pos;
	TrackSafeRescuePosition(Id, pChar);
	return true;
}

void CFastPractice::CaptureServerInputs()
{
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		const auto *pLast = reinterpret_cast<const CNetObj_PlayerInput *>(Client()->GetInput(Client()->PredGameTick(g_Config.m_ClDummy), Conn ^ g_Config.m_ClDummy));
		const auto &Source = pLast ? *pLast : GameClient()->m_Controls.m_aLastData[Conn];
		auto &Input = m_aServerInputs[Conn];
		Input = {};
		Input.m_PlayerFlags = PLAYERFLAG_PLAYING;
		Input.m_TargetX = Source.m_TargetX;
		Input.m_TargetY = Source.m_TargetY;
		if(!Input.m_TargetX && !Input.m_TargetY)
			Input.m_TargetY = -1;
		Input.m_Fire = ReleasedCounter(Source.m_Fire);
		Input.m_NextWeapon = ReleasedCounter(Source.m_NextWeapon);
		Input.m_PrevWeapon = ReleasedCounter(Source.m_PrevWeapon);
	}
}

void CFastPractice::ReleaseBufferedInputState()
{
	auto &Controls = GameClient()->m_Controls;
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		Controls.ResetInput(Conn);
		Controls.m_aMousePosOnAction[Conn] = vec2(0, 0);
		Controls.m_aInputData[Conn] = Controls.m_aLastData[Conn] = Controls.m_aFastInput[Conn] = m_aServerInputs[Conn];
	}
	Controls.m_FastInputHookAction = false;
	Controls.m_FastInputFireAction = false;
	GameClient()->m_DummyInput = GameClient()->m_HammerInput = m_aServerInputs[!g_Config.m_ClDummy];
	GameClient()->m_DummyFire = 0;
	RefreshFastInputs();
}

void CFastPractice::OnWeaponPickup(CCharacter *pChar, int Weapon)
{
	if(pChar->GameWorld() == &m_PracticeWorld && pChar->GetCid() == ControlledPracticeId() && Playing() && g_Config.m_ClAutoswitchWeapons)
		GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = Weapon + 1;
}

void CFastPractice::RefreshFastInputs()
{
	auto &Game = *GameClient();
	Game.m_SnowInput.ResetActions();
	Game.m_CloudInput.CheckNewInput(Game.m_Controls);
	Game.m_MeowInput.CheckNewInput(Game.m_Controls);
	Game.m_NextInput.CheckNewInput(Game.m_Controls);
	Game.m_SnowInput.CheckNewInput(Game.m_Controls);
	Game.m_SnowInput.ResetActions();
}

void CFastPractice::OnDummySwap()
{
	if(!Active())
		return;
	SetSpectating(false, SPEC_FREEVIEW);
	RefreshFastInputs();
	const int Tick = m_PracticeWorld.GameTick() + 1;
	auto &Game = *GameClient();
	StoreInput(Game.m_Controls.m_aInputData[g_Config.m_ClDummy], g_Config.m_ClDummy, Tick);
	StoreInput(Game.m_DummyInput, !g_Config.m_ClDummy, Tick);
}

void CFastPractice::OnDummyDisconnect()
{
	if(!Active())
		return;
	const int Id = m_aPracticeIds[IClient::CONN_DUMMY];
	if(Id >= 0)
	{
		if(Id == m_SpectatorStartId)
			m_SpectatorStartId = -1;
		m_aPracticeCommandState[Id] = {};
		m_aPracticeRaceState[Id] = {};
		m_aPublishedValid[Id] = false;
		m_aFastRenderValid[Id] = false;
		m_aPracticeIds[IClient::CONN_DUMMY] = -1;
		PrunePracticeWorld(m_PracticeWorld);
	}
	SetSpectating(false, SPEC_FREEVIEW);
	InvalidateBufferedInputState();
	FinishMutation();
	UpdateGhostData();
}

void CFastPractice::InvalidateBufferedInputState()
{
	if(!m_Enabled)
		return;
	ReleaseBufferedInputState();
	ResetStoredInputs();
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		const auto &Input = LocalSpectating() ? m_aSpectatorInputs[Conn] : m_aServerInputs[Conn];
		StoreInput(Input, Conn, m_PracticeWorld.GameTick());
		if(auto *pChar = m_PracticeWorld.GetCharacterById(GameClient()->m_aLocalIds[Conn]))
		{
			pChar->SetInput(&Input);
			pChar->ResetInput();
		}
	}
}

void CFastPractice::Enable()
{
	if(m_Enabled || !CanEnable())
		return;

	const int Conn = g_Config.m_ClDummy;
	const int Id = GameClient()->m_aLocalIds[Conn];
	if(GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		m_SpectatorStartId = Id;
		m_aSpawnPos[Id] = GameClient()->m_Camera.m_Center;
		GameClient()->m_Camera.RestorePracticeCursor(Conn);
	}
	m_aPracticeIds[Conn] = Id;
	const int Partner = Client()->DummyConnected() ? GameClient()->m_aLocalIds[!Conn] : -1;
	if(Partner >= 0 && Partner < MAX_CLIENTS && Partner != Id && !GameClient()->m_aClients[Partner].m_Paused)
		m_aPracticeIds[!Conn] = Partner;

	m_DummyCopyMoves = g_Config.m_ClDummyCopyMoves;
	m_DummyHammer = g_Config.m_ClDummyHammer;
	m_DummyControl = g_Config.m_ClDummyControl;
	m_DummyFire = g_Config.m_ClDummyFire;
	m_DummyHook = g_Config.m_ClDummyHook;
	m_DummyJump = g_Config.m_ClDummyJump;
	CaptureServerInputs();
	uint64_t aSeed[] = {static_cast<uint64_t>(time_get()), static_cast<uint64_t>(Id)};
	m_Random.Seed(aSeed);
	m_Enabled = true;
	Rebuild();
	FinishMutation();
	UpdateGhostData();
	GameClient()->m_PredictedDummyId = CurrentPracticeDummyId();
}

void CFastPractice::Disable()
{
	if(!m_Enabled)
		return;
	const auto &Spec = GameClient()->m_Snap.m_SpecInfo;
	if(m_SpectatorStartId >= 0 && ControlledPracticeId() == m_SpectatorStartId && Spec.m_Active && Spec.m_SpectatorId == SPEC_FREEVIEW)
		GameClient()->m_Camera.RestorePracticeFreeview(m_aSpawnPos[m_SpectatorStartId]);
	ReleaseBufferedInputState();
	for(const int Id : m_aPracticeIds)
	{
		if(Id < 0)
			continue;
		auto &Data = GameClient()->m_aClients[Id];
		std::fill(std::begin(Data.m_aPredTick), std::end(Data.m_aPredTick), -1);
		CCharacter *pReal = GameClient()->m_PredictedWorld.GetCharacterById(Id);
		if(!pReal)
			pReal = GameClient()->m_GameWorld.GetCharacterById(Id);
		Data.m_Predicted = Data.m_PrevPredicted = Data.m_RegularPredicted = pReal ? pReal->GetCore() : CCharacterCore{};
		if(Id == ControlledPracticeId())
		{
			GameClient()->m_PredictedChar = GameClient()->m_PredictedPrevChar = Data.m_Predicted;
			GameClient()->m_LocalCharacterPos = Data.m_Predicted.m_Pos;
		}
	}
	ResetPracticeState();
	GameClient()->m_PredictedDummyId = Client()->DummyConnected() ? GameClient()->m_aLocalIds[!g_Config.m_ClDummy] : -1;
}

void CFastPractice::Toggle()
{
	if(m_Enabled)
		Disable();
	else
		Enable();
}

bool CFastPractice::ConsumeKillCommand()
{
	if(!m_Enabled)
		return false;
	ResetPracticeToAnchor();
	return true;
}

void CFastPractice::ResetPracticeToAnchor()
{
	if(!m_Enabled)
		return;
	SetSpectating(false, SPEC_FREEVIEW);
	Rebuild();
	for(const int Id : m_aPracticeIds)
		if(auto *pChar = m_PracticeWorld.GetCharacterById(Id))
			NormalizeCharacterAfterReset(pChar, pChar->GetPos());
	FinishMutation();
}

void CFastPractice::PrepareInputForSend(int *pData, int Size, bool Dummy)
{
	if(!m_Enabled || !pData || Size < (int)sizeof(CNetObj_PlayerInput))
		return;

	const int Conn = g_Config.m_ClDummy ^ (int)Dummy;
	CNetObj_PlayerInput Source{};
	mem_copy(&Source, pData, sizeof(Source));
	if(!Playing())
		Source = LocalSpectating() ? m_aSpectatorInputs[Conn] : m_aServerInputs[Conn];
	StoreInput(Source, Conn, Client()->PredGameTick(g_Config.m_ClDummy));
	mem_copy(pData, &m_aServerInputs[Conn], sizeof(Source));
}

void CFastPractice::ResetStoredInputs()
{
	for(auto &aHistory : m_aaStoredInputs)
		for(auto &Slot : aHistory)
			Slot = {};
}

void CFastPractice::StoreInput(const CNetObj_PlayerInput &Input, int Conn, int Tick)
{
	if(Tick >= 0)
		m_aaStoredInputs[Conn][Tick % INPUT_HISTORY_SIZE] = {Input, Tick};
}

CNetObj_PlayerInput CFastPractice::StoredInput(int Tick, int Conn) const
{
	for(int Offset = 0; Offset < INPUT_HISTORY_SIZE && Offset <= Tick; ++Offset)
	{
		const auto &Slot = m_aaStoredInputs[Conn][(Tick - Offset) % INPUT_HISTORY_SIZE];
		if(Slot.m_Tick == Tick - Offset)
			return Slot.m_Input;
	}
	return m_aServerInputs[Conn];
}

void CFastPractice::BuildNeutralInput(CNetObj_PlayerInput &OutInput, bool Dummy) const
{
	OutInput = m_aServerInputs[g_Config.m_ClDummy ^ (int)Dummy];
}

void CFastPractice::FillRenderCharacter(CCharacter *pChar, CNetObj_Character &Out) const
{
	Out = {};
	pChar->Core()->Write(&Out);
	Out.m_Tick = pChar->GameWorld()->GameTick();
	Out.m_Weapon = pChar->GetActiveWeapon();
	Out.m_AttackTick = pChar->GetAttackTick();
	Out.m_PlayerFlags = pChar->LatestInput()->m_PlayerFlags;
	const int Conn = pChar->GetCid() == ControlledPracticeId() ? g_Config.m_ClDummy : !g_Config.m_ClDummy;
	Out.m_AmmoCount = in_range(Out.m_Weapon, NUM_WEAPONS - 1) ? std::max(0, pChar->GetWeaponAmmo(Out.m_Weapon)) : 0;
	Out.m_Health = m_aHealth[Conn];
	Out.m_Armor = m_aArmor[Conn];
	const auto &Core = *pChar->Core();
	if(IsPaused(pChar->GetCid()))
		Out.m_Emote = Core.m_DeepFrozen || pChar->m_FreezeTime > 0 ? EMOTE_NORMAL : EMOTE_BLINK;
	else if(pChar->m_PracticePainEnd >= Out.m_Tick || Core.m_DeepFrozen || Core.m_LiveFrozen)
		Out.m_Emote = EMOTE_PAIN;
	else if(pChar->m_FreezeTime > 0 || Core.m_FreezeEnd != 0)
		Out.m_Emote = EMOTE_BLINK;
	else
		Out.m_Emote = EMOTE_NORMAL;
}

void CFastPractice::SeedPredictionHistory()
{
	const int BaseTick = m_PracticeWorld.GameTick();
	for(const int ClientId : m_aPracticeIds)
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			continue;
		CCharacter *pChar = m_PracticeWorld.GetCharacterById(ClientId);
		if(!pChar)
			continue;
		for(int i = 0; i < 200; i++)
		{
			const int Tick = BaseTick - i;
			if(Tick < 0)
				break;
			GameClient()->m_aClients[ClientId].m_aPredPos[Tick % 200] = pChar->Core()->m_Pos;
			GameClient()->m_aClients[ClientId].m_aPredTick[Tick % 200] = Tick;
		}
	}
}

void CFastPractice::CachePredictedCore(int ClientId, const CCharacterCore &Core)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	m_aPublishedPredicted[ClientId] = Core;
	m_aPublishedValid[ClientId] = true;
}

void CFastPractice::CachePrevPredictedCore(int ClientId, const CCharacterCore &Core)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	m_aPublishedPrevPredicted[ClientId] = Core;
}

void CFastPractice::CacheRegularPredictedCore(int ClientId, const CCharacterCore &Core)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	m_aPublishedRegularPredicted[ClientId] = Core;
}

void CFastPractice::RepublishCachedCores() const
{
	const int ControlledId = ControlledPracticeId();
	for(const int ClientId : m_aPracticeIds)
	{
		if(ClientId < 0 || !m_aPublishedValid[ClientId])
			continue;
		CGameClient::CClientData &ClientData = GameClient()->m_aClients[ClientId];
		ClientData.m_Predicted = m_aPublishedPredicted[ClientId];
		ClientData.m_PrevPredicted = m_aPublishedPrevPredicted[ClientId];
		ClientData.m_RegularPredicted = m_aPublishedRegularPredicted[ClientId];
		if(ClientId == ControlledId)
		{
			GameClient()->m_PredictedChar = m_aPublishedPredicted[ClientId];
			GameClient()->m_PredictedPrevChar = m_aPublishedPrevPredicted[ClientId];
		}
	}
}

void CFastPractice::PublishParticipantCores(int LocalClientId, int DummyClientId)
{
	for(const int ClientId : {LocalClientId, DummyClientId})
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			continue;
		if(CCharacter *pChar = m_PracticeWorld.GetCharacterById(ClientId))
		{
			CachePredictedCore(ClientId, pChar->GetCore());
			CachePrevPredictedCore(ClientId, pChar->GetCore());
			CacheRegularPredictedCore(ClientId, pChar->GetCore());
		}
	}
	RepublishCachedCores();
}

void CFastPractice::StorePredictionState(CGameWorld &World, bool Preview)
{
	const int Tick = World.GameTick();
	for(const int Id : m_aPracticeIds)
	{
		auto *pChar = World.GetCharacterById(Id);
		if(!pChar)
			continue;

		auto &Data = GameClient()->m_aClients[Id];
		Data.m_aPredPos[Tick % 200] = pChar->Core()->m_Pos;
		Data.m_aPredTick[Tick % 200] = Tick;
		CachePredictedCore(Id, pChar->GetCore());
		if(Preview)
		{
			FillRenderCharacter(pChar, m_aFastRenderCur[Id]);
			m_aFastRenderValid[Id] = true;
		}
		else
			CacheRegularPredictedCore(Id, pChar->GetCore());
	}
}

void CFastPractice::UpdateCharacterView(int ClientId)
{
	const int Conn = ClientId == ControlledPracticeId() ? g_Config.m_ClDummy : !g_Config.m_ClDummy;
	auto &View = GameClient()->m_aPracticeViews[Conn];
	auto *pChar = m_PracticeWorld.GetCharacterById(ClientId);
	auto *pPrev = m_PracticePrevWorld.GetCharacterById(ClientId);
	View = {};
	if(!pChar)
		return;
	View.m_Active = !IsSpecCharacter(ClientId);
	if(m_aFastRenderValid[ClientId] && Playing())
	{
		View.m_Prev = m_aFastRenderPrev[ClientId];
		View.m_Cur = m_aFastRenderCur[ClientId];
	}
	else
	{
		FillRenderCharacter(pPrev ? pPrev : pChar, View.m_Prev);
		FillRenderCharacter(pChar, View.m_Cur);
	}
	const auto &Core = GameClient()->m_aClients[ClientId].m_Predicted;
	View.m_HasExtendedData = View.m_HasExtendedDisplayInfo = true;
	auto &Extended = View.m_ExtendedData;
	Extended.m_TargetX = Core.m_Input.m_TargetX;
	Extended.m_TargetY = Core.m_Input.m_TargetY;
	Extended.m_FreezeStart = Core.m_FreezeStart;
	Extended.m_FreezeEnd = Core.m_FreezeEnd;
	Extended.m_Jumps = Core.m_Jumps;
	Extended.m_JumpedTotal = Core.m_JumpedTotal;
	Extended.m_TeleCheckpoint = pChar->m_TeleCheckpoint;
	Extended.m_Flags = CHARACTERFLAG_PRACTICE_MODE;
	Extended.m_StrongWeakId = pChar->IsFirstOfType() ? 0 : 1;
}

bool CFastPractice::GetMeowClientRenderPosition(int ClientId, vec2 &Pos) const
{
	if(!IsPracticeParticipant(ClientId) || !Playing() || !m_aFastRenderValid[ClientId])
		return false;

	const CGameClient &Game = *GameClient();
	int Tick = Client()->PredGameTick(g_Config.m_ClDummy);
	float Intra = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	const int MaxTick = Tick + Game.MeowClientSelfTicks(m_SnowHookLogic);
	if(Game.m_MeowInput.IsActive())
		BcInputs::ApplyOffset(Game.m_MeowInput.Amount(), Tick, Intra);
	else if(Game.m_NextInput.IsActive())
		BcInputs::ApplyOffset(Game.m_NextInput.Amount(), Tick, Intra);
	else if(Game.m_SnowInput.IsActive())
		Game.ApplySnowRenderOffset(true, m_SnowHookLogic, false, Tick, Intra);
	else
		return false;

	return BcInputs::TryGetPredPos(Game, ClientId, Tick, Intra, MaxTick, Pos);
}

bool CFastPractice::IsDeathTile(CCharacter *pChar) const
{
	const vec2 Pos = pChar->GetPos();
	if(pChar->GameLayerClipped(Pos))
		return true;
	if(pChar->IsSuper() || pChar->Core()->m_Invincible || (pChar->Team() && m_aPracticeRaceState[pChar->GetCid()].m_FinishTick >= 0))
		return false;

	const float Radius = pChar->GetProximityRadius() / 3.0f;
	for(float X : {Pos.x - Radius, Pos.x + Radius})
		for(float Y : {Pos.y - Radius, Pos.y + Radius})
			if(m_Collision.GetCollisionAt(X, Y) == TILE_DEATH || m_Collision.GetFrontCollisionAt(X, Y) == TILE_DEATH)
				return true;
	return false;
}

bool CFastPractice::HandleDeath(CCharacter *pChar)
{
	if(!IsDeathTile(pChar))
		return false;
	ResetCharacterToSaved(pChar->GetCid(), pChar, pChar->GameWorld() != &m_PracticeWorld);
	return true;
}

void CFastPractice::ResetCharacterToSaved(int ClientId, CCharacter *pChar, bool Preview)
{
	const auto &State = m_aPracticeCommandState[ClientId];
	const vec2 SavedPos = State.m_HasRescueAuto ? State.m_RescueAutoPos : m_aSpawnPos[ClientId];
	if(!Preview)
	{
		StoreLastDeathPosition(ClientId, pChar->Core()->m_Pos);
		if(!GameClient()->m_SuppressEvents)
			GameClient()->m_Effects.PlayerSpawn(pChar->Core()->m_Pos, 1.0f, 0.6f);
	}
	NormalizeCharacterAfterReset(pChar, SavedPos);
}

void CFastPractice::HandleTeleport(CCharacter *pChar, int Index)
{
	if(pChar->IsSuper() || pChar->Core()->m_Invincible)
		return;

	const bool Legacy = g_Config.m_SvOldTeleportHook || g_Config.m_SvOldTeleportWeapons;
	const int Normal = Legacy ? 0 : m_Collision.IsTeleport(Index);
	const int Evil = m_Collision.IsEvilTeleport(Index);
	const bool CheckEvil = m_Collision.IsCheckEvilTeleport(Index);
	const bool Check = CheckEvil || m_Collision.IsCheckTeleport(Index);
	const std::vector<vec2> *pvExits = nullptr;
	if(Normal || Evil)
		pvExits = &m_Collision.TeleOuts((Normal ? Normal : Evil) - 1);
	else if(Check)
	{
		pvExits = &m_vSpawns;
		for(int k = std::min(pChar->m_TeleCheckpoint, 255) - 1; k >= 0; --k)
		{
			const auto &vExits = m_Collision.TeleCheckOuts(k);
			if(!vExits.empty())
			{
				pvExits = &vExits;
				break;
			}
		}
	}
	if(!pvExits || pvExits->empty())
		return;

	auto *pWorld = pChar->GameWorld();
	CCharacterCore Core = pChar->GetCore();
	Core.m_Pos = (*pvExits)[pWorld->m_Core.RandomOr0((int)pvExits->size())];
	const bool ResetVelocity = CheckEvil || (Evil && !Legacy);
	if(ResetVelocity)
		Core.m_Vel = vec2(0, 0);
	pChar->SetCore(Core);
	if(!g_Config.m_SvTeleportHoldHook && (Check || !Legacy))
	{
		pChar->ResetHook();
		if(ResetVelocity)
			pWorld->ReleaseHooked(pChar->GetCid());
	}
	if(!Check && !Legacy && g_Config.m_SvTeleportLoseWeapons)
	{
		GivePracticeWeapon(pChar, -1, true);
		EnsureActiveWeaponIsValid(pChar);
	}
}

bool CFastPractice::TeleGunTile(vec2 Pos, int Weapon, bool &Blue) const
{
	const int Index = m_Collision.GetPureMapIndex(Pos);
	const int Front = m_Collision.GetFrontTileIndex(Index);
	const int Delay = m_Collision.GetSwitchDelay(Index);
	const int WeaponDelay = Weapon == WEAPON_GUN ? 1 : Weapon == WEAPON_GRENADE ? 2 :
										      3;
	const int Switch = Delay == 0 || Delay == WeaponDelay ? m_Collision.GetSwitchType(Index) : TILE_AIR;
	Blue = Front == TILE_ALLOW_BLUE_TELE_GUN || Switch == TILE_ALLOW_BLUE_TELE_GUN;
	return Blue || Front == TILE_ALLOW_TELE_GUN || Switch == TILE_ALLOW_TELE_GUN;
}

void CFastPractice::QueueTeleGun(CCharacter *pChar, vec2 Pos, vec2 PrevPos, bool PlayerHit, bool Blue) const
{
	const auto TryPosition = [&](vec2 Candidate) {
		if(m_Collision.TestBox(Candidate, CCharacterCore::PhysicalSizeVec2()))
			return false;
		pChar->m_TeleGunPos = Candidate;
		pChar->m_IsBlueTeleGunTeleport = Blue;
		pChar->m_TeleGunTeleport = true;
		return true;
	};
	if(PlayerHit)
	{
		for(int Distance = 5; Distance >= -1; --Distance)
			if(TryPosition(Pos - vec2(0, Distance)))
				return;
		return;
	}
	for(int k = 0; k < 16 && m_Collision.CheckPoint(Pos) && PrevPos != Pos; ++k)
		Pos -= normalize(PrevPos - Pos);
	const vec2 Rounded(round_to_int(Pos.x), round_to_int(Pos.y));
	const vec2 Offset((int)Rounded.x % 32, (int)Rounded.y % 32);
	const vec2 Center = Rounded - Offset + vec2(16, 16);
	const vec2 Safe = Center + vec2(Offset.x < 16 ? -2 : 1, Offset.y < 16 ? -2 : 1);
	if(!TryPosition(vec2(Safe.x, Pos.y)) && !TryPosition(vec2(Pos.x, Safe.y)))
		TryPosition(Safe);
}

void CFastPractice::PlayCoreEvents(CCharacter *pChar, int Tick)
{
	if(!pChar)
		return;
	const int ClientId = pChar->GetCid();
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(Tick <= m_aLastEventTick[ClientId])
		return;
	m_aLastEventTick[ClientId] = Tick;

	const vec2 Pos = pChar->Core()->m_Pos;
	const int Events = pChar->Core()->m_TriggeredEvents;
	if(!GameClient()->m_SuppressEvents && (Events & COREEVENT_AIR_JUMP))
		BestClientPlayAirJump(GameClient(), ClientId, Pos, 1.0f, 1.0f);
	if(g_Config.m_SndGame && !GameClient()->m_SuppressEvents)
	{
		if(Events & COREEVENT_GROUND_JUMP)
			GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_PLAYER_JUMP, 1.0f, Pos);
		if(Events & COREEVENT_HOOK_ATTACH_PLAYER)
			GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_HOOK_ATTACH_PLAYER, 1.0f, Pos);
		if(Events & COREEVENT_HOOK_ATTACH_GROUND)
			GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_HOOK_ATTACH_GROUND, 1.0f, Pos);
		if(Events & COREEVENT_HOOK_HIT_NOHOOK)
			GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_HOOK_NOATTACH, 1.0f, Pos);
	}
}

void CFastPractice::AdvanceWorld(CGameWorld &World, int Tick, bool Preview)
{
	const int Conn = g_Config.m_ClDummy;
	auto *pLocal = World.GetCharacterById(ControlledPracticeId());
	auto *pPartner = World.GetCharacterById(PartnerPracticeId());
	World.m_LocalClientId = pLocal->GetCid();
	CNetObj_PlayerInput Input = StoredInput(Tick, Conn);
	CNetObj_PlayerInput PartnerInput = StoredInput(Tick, !Conn);
	if(Spectating())
	{
		const auto &aInputs = LocalSpectating() ? m_aSpectatorInputs : m_aServerInputs;
		Input = aInputs[Conn];
		PartnerInput = aInputs[!Conn];
	}
	else if(Preview)
	{
		Input = GameClient()->IsCloudInputMode() ? GameClient()->m_CloudInput.Input(Conn) : GameClient()->FastInput(Conn);
		CNetObj_PlayerInput FastPartner{};
		if(g_Config.m_BcInputs != BC_INPUTS_SAIKO && !GameClient()->m_NextInput.IsActive() &&
			GameClient()->GetDummyFastInput(FastPartner, &PartnerInput, pPartner, Conn, !Conn))
			PartnerInput = FastPartner;
	}

	if(pPartner && !Spectating() && g_Config.m_ClDummyHammer)
	{
		const vec2 Dir = pLocal->Core()->m_Pos - pPartner->Core()->m_Pos;
		PartnerInput.m_TargetX = (int)Dir.x;
		PartnerInput.m_TargetY = (int)Dir.y;
	}

	for(auto *pChar : {pLocal, pPartner})
	{
		if(!pChar)
			continue;
		const int Id = pChar->GetCid();
		CachePrevPredictedCore(Id, pChar->GetCore());
		if(Preview)
			FillRenderCharacter(pChar, m_aFastRenderPrev[Id]);
		else if(!IsSpecCharacter(Id))
			UpdatePracticeRaceState(Id, pChar, Tick);
	}

	if(!Preview && m_WantSpec && !m_SpecCharacter && pLocal->IsGrounded() && pLocal->GetPos() == pLocal->m_PrevPos)
	{
		pLocal->ResetHook();
		World.ReleaseHooked(pLocal->GetCid());
		m_SpecCharacter = true;
	}
	const bool Detached = IsSpecCharacter(pLocal->GetCid());
	const bool LocalFirst = pLocal->IsFirstOfType();
	if(Detached)
	{
		World.RemoveEntity(pLocal);
		World.RemoveCharacter(pLocal);
	}
	const bool PartnerFirst = pPartner && pPartner->GetCid() < pLocal->GetCid();
	if(PartnerFirst)
		pPartner->OnDirectInput(&PartnerInput);
	if(!Detached)
		pLocal->OnDirectInput(&Input);
	if(pPartner && !PartnerFirst)
		pPartner->OnDirectInput(&PartnerInput);

	World.m_GameTick = Tick;
	if(!Detached)
		pLocal->OnPredictedInput(&Input);
	if(pPartner)
		pPartner->OnPredictedInput(&PartnerInput);
	World.Tick();
	if(Detached)
		World.InsertEntity(pLocal, !LocalFirst);
	StorePredictionState(World, Preview);
	if(Preview)
		return;

	for(auto *pChar : {pLocal, pPartner})
	{
		if(!pChar || IsSpecCharacter(pChar->GetCid()))
			continue;
		const auto &Before = m_aPublishedPrevPredicted[pChar->GetCid()];
		if(Before.m_FreezeEnd == 0 && pChar->Core()->m_FreezeEnd != 0)
			GameClient()->m_Lightning.OnFreeze(pChar->GetCid(), pChar->GetPos());
		TrackSafeRescuePosition(pChar->GetCid(), pChar);
		PlayCoreEvents(pChar, Tick);
	}
	if(!GameClient()->m_SuppressEvents)
		GameClient()->HandlePredictedEvents(Tick, World);
	World.m_PredictedEvents.clear();
	UpdateFreezeSkinDebounce();
}

void CFastPractice::TickPracticeWorld()
{
	const int Tick = Client()->PredGameTick(g_Config.m_ClDummy);
	if(Tick <= 0)
		return;
	const int Delta = Tick - m_PracticeWorld.GameTick();
	if(GameClient()->IsWorldPaused() || Delta > Client()->GameTickSpeed() * 3 || Delta < -Client()->GameTickSpeed())
	{
		m_PracticeWorld.m_GameTick = Tick;
		InvalidateBufferedInputState();
		FinishMutation();
		return;
	}
	if(Delta < 0)
		return;

	for(int Next = m_PracticeWorld.GameTick() + 1; Next <= Tick; ++Next)
	{
		if(Next == Tick)
			m_PracticePrevWorld.CopyWorldClean(&m_PracticeWorld);
		AdvanceWorld(m_PracticeWorld, Next, false);
	}

	m_aFastRenderValid.fill(false);
	m_SnowHookLogic = false;
	if(Playing() && GameClient()->m_SnowInput.IsActive())
	{
		for(const int Id : m_aPracticeIds)
			for(auto *pWorld : {&m_PracticeWorld, &m_PracticePrevWorld})
				if(auto *pChar = pWorld->GetCharacterById(Id))
				{
					const auto &Core = *pChar->Core();
					m_SnowHookLogic |= (Core.m_HookState != HOOK_IDLE && Core.m_HookState != HOOK_RETRACTED) || Core.HookedPlayer() >= 0;
				}
	}
	int ExtraTicks = 0;
	if(Playing())
	{
		if(GameClient()->IsCloudInputMode())
			ExtraTicks = GameClient()->m_CloudInput.SelfTickOffset();
		else if(GameClient()->IsMeowClientInputMode())
			ExtraTicks = GameClient()->MeowClientSelfTicks(m_SnowHookLogic);
		else
			ExtraTicks = BcInputs::PredictionTicks(BcInputs::EffectiveOffsetTicks());
	}
	if(ExtraTicks > 0)
	{
		m_PreviewWorld.CopyWorldClean(&m_PracticeWorld);
		m_PreviewRandom = m_Random;
		m_PreviewWorld.m_Core.m_pPrng = &m_PreviewRandom;
		m_PreviewWorld.m_pFastPractice = this;
		m_PreviewWorld.m_WorldConfig.m_PredictEvents = false;
		for(int Offset = 1; Offset <= ExtraTicks; ++Offset)
			AdvanceWorld(m_PreviewWorld, Tick + Offset, true);
	}
	else if(Delta == 0)
	{
		for(const int Id : m_aPracticeIds)
			if(auto *pPrev = m_PracticePrevWorld.GetCharacterById(Id))
				CachePrevPredictedCore(Id, pPrev->GetCore());
		StorePredictionState(m_PracticeWorld, false);
	}
	RepublishCachedCores();
	GameClient()->m_PredictedTick = Tick;
}

void CFastPractice::SyncFromPrediction()
{
	if(!m_Enabled)
		return;

	const int Id = ControlledPracticeId();
	if(Client()->State() != IClient::STATE_ONLINE || Id < 0 || GameClient()->m_aLocalIds[g_Config.m_ClDummy] != Id ||
		!m_PracticeWorld.GetCharacterById(Id))
		return;

	GameClient()->m_PredictedDummyId = CurrentPracticeDummyId();
	TickPracticeWorld();
}

void CFastPractice::UpdateGhostForClientId(int ClientId, SGhostData &Ghost)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
	{
		Ghost = SGhostData{};
		return;
	}

	if(GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
	{
		const CNetObj_Character &Char = GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur;
		Ghost.m_Valid = true;
		Ghost.m_ClientId = ClientId;
		Ghost.m_Pos = vec2(Char.m_X, Char.m_Y);
		Ghost.m_Direction = vec2(Char.m_Direction == 0 ? 1.0f : (float)Char.m_Direction, 0.0f);
		Ghost.m_Angle = Char.m_Angle;
		Ghost.m_Weapon = Char.m_Weapon;
		Ghost.m_HookState = Char.m_HookState;
		Ghost.m_HookPos = vec2(Char.m_HookX, Char.m_HookY);
		return;
	}

	Ghost = SGhostData{};
}

void CFastPractice::UpdateGhostData()
{
	UpdateGhostForClientId(m_aPracticeIds[IClient::CONN_MAIN], m_MainGhost);
	UpdateGhostForClientId(m_aPracticeIds[IClient::CONN_DUMMY], m_DummyGhost);
}

void CFastPractice::OnNewSnapshot()
{
	if(!m_Enabled)
		return;
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		if(m_aPracticeIds[Conn] >= 0 || (Conn == IClient::CONN_DUMMY && !Client()->DummyConnected()))
			continue;
		const int Id = GameClient()->m_aLocalIds[Conn];
		if(Id >= 0 && Id < MAX_CLIENTS && !IsPracticeParticipant(Id) && !GameClient()->m_aClients[Id].m_Paused && InitParticipant(Id, Conn))
		{
			m_aPracticeIds[Conn] = Id;
			PrunePracticeWorld(m_PracticeWorld);
			InvalidateBufferedInputState();
			FinishMutation();
		}
	}
	if(m_SpectatorId >= 0)
	{
		if(!CanSpectate(m_SpectatorId))
			SetSpectating(true, SPEC_FREEVIEW, m_WantSpec);
		else if(HasSpectatorPosition(m_SpectatorId))
			m_SpectatorWaitTick = -1;
		else
		{
			const int Tick = Client()->GameTick(m_SpectatorConn);
			if(m_SpectatorWaitTick < 0)
				m_SpectatorWaitTick = Tick;
			else if(Tick - m_SpectatorWaitTick >= 3 * Client()->GameTickSpeed())
			{
				EchoPractice("player position is not available");
				SetSpectating(true, SPEC_FREEVIEW, m_WantSpec);
			}
		}
	}
	UpdateGhostData();
	GameClient()->m_PredictedDummyId = CurrentPracticeDummyId();
	RepublishCachedCores();
}

void CFastPractice::RenderGhost(const SGhostData &Ghost, float Alpha) const
{
	if(!Ghost.m_Valid || Ghost.m_ClientId < 0 || Ghost.m_ClientId >= MAX_CLIENTS)
		return;
	if(!GameClient()->m_aClients[Ghost.m_ClientId].m_Active)
		return;

	CTeeRenderInfo TeeInfo = GameClient()->m_BestClient.TeeRenderInfoForClient(Ghost.m_ClientId);
	vec2 Dir = Ghost.m_Direction;
	if(length(Dir) < 0.001f)
		Dir = vec2(1.0f, 0.0f);
	else
		Dir = normalize(Dir);

	RenderTools()->RenderTee(CAnimState::GetIdle(), &TeeInfo, EMOTE_NORMAL, Dir, Ghost.m_Pos, Alpha);
}

void CFastPractice::OnRender()
{
	if(!m_Enabled)
		return;

	const auto RenderRealMarker = [&](const SGhostData &Ghost, float Alpha) {
		if(!Ghost.m_Valid)
			return;
		if(CCharacter *pPracticeChar = m_PracticeWorld.GetCharacterById(Ghost.m_ClientId))
		{
			if(distance(pPracticeChar->Core()->m_Pos, Ghost.m_Pos) < 10.0f)
				return;
		}
		RenderGhost(Ghost, Alpha);
	};

	RenderRealMarker(m_MainGhost, 0.28f);
	RenderRealMarker(m_DummyGhost, 0.22f);
}

void CFastPractice::EchoPractice(const char *pFormat, ...) const
{
	char aBody[256];
	va_list Args;
	va_start(Args, pFormat);
	str_format_v(aBody, sizeof(aBody), Localize(pFormat), Args);
	va_end(Args);

	char aMsg[320];
	str_format(aMsg, sizeof(aMsg), Localize("practice local: %s"), aBody);
	GameClient()->Echo(aMsg);
}

bool CFastPractice::ParseCommandArgs(const char *pLine, std::vector<std::string> &vArgs)
{
	vArgs.clear();
	if(!pLine)
		return false;

	const char *p = pLine;
	while(*p)
	{
		while(*p == ' ' || *p == '\t')
			++p;
		if(*p == '\0')
			break;

		std::string Token;
		bool InQuotes = false;
		if(*p == '"')
		{
			InQuotes = true;
			++p;
		}

		while(*p)
		{
			if(InQuotes)
			{
				if(*p == '"')
				{
					++p;
					break;
				}
				if(*p == '\\' && p[1] == '"')
				{
					Token.push_back('"');
					p += 2;
					continue;
				}
				Token.push_back(*p++);
				continue;
			}

			if(*p == ' ' || *p == '\t')
				break;
			Token.push_back(*p++);
		}

		if(!Token.empty())
			vArgs.push_back(Token);

		while(*p == ' ' || *p == '\t')
			++p;
	}

	return !vArgs.empty();
}

bool CFastPractice::ParseCoordinateToken(const char *pToken, float Base, float &Out)
{
	if(!pToken || pToken[0] == '\0')
		return false;

	const bool Relative = pToken[0] == '~';
	const char *pValue = Relative ? pToken + 1 : pToken;
	float Parsed = 0.0f;
	if(pValue[0] != '\0' && !str_tofloat(pValue, &Parsed))
		return false;

	if(std::isnan(Parsed) || std::isinf(Parsed))
		return false;

	Out = (Relative ? Base : 0.0f) + Parsed * 32.0f;
	return std::isfinite(Out);
}

int CFastPractice::FindClientByName(const char *pName) const
{
	if(!pName || pName[0] == '\0')
		return -1;

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(!GameClient()->m_aClients[ClientId].m_Active)
			continue;
		if(str_comp(GameClient()->m_aClients[ClientId].m_aName, pName) == 0)
			return ClientId;
	}

	return -1;
}

void CFastPractice::NormalizeCharacterAfterReset(CCharacter *pChar, vec2 Pos) const
{
	pChar->m_PracticePainEnd = -1;
	pChar->m_TeleGunTeleport = false;
	pChar->GameWorld()->ReleaseHooked(pChar->GetCid());
	pChar->ResetHook();
	CCharacterCore Core = pChar->GetCore();
	Core.m_DeepFrozen = false;
	Core.m_LiveFrozen = false;
	Core.m_IsInFreeze = false;
	Core.m_FreezeStart = 0;
	Core.m_FreezeEnd = 0;
	pChar->SetCore(Core);
	TeleportCharacter(pChar, Pos);
	pChar->m_FrozenLastTick = false;
}

void CFastPractice::TeleportCharacter(CCharacter *pChar, const vec2 &Pos) const
{
	CCharacterCore Core = pChar->GetCore();
	Core.m_Pos = Pos;
	Core.m_Jumped = 0;
	Core.m_JumpedTotal = 0;
	pChar->SetCore(Core);
	pChar->m_Pos = pChar->m_PrevPos = pChar->m_PrevPrevPos = Pos;
	pChar->ResetVelocity();
	pChar->Unfreeze();
}

void CFastPractice::SaveTeleportHistory(int ClientId, const vec2 &CurrentPos, const vec2 &TargetPos)
{
	StoreLastTeleport(ClientId, TargetPos);
	StoreLastDeathPosition(ClientId, CurrentPos);
}

void CFastPractice::ApplyPracticeTeleport(int ClientId, CCharacter *pChar, vec2 TargetPos, bool Rescue)
{
	if(!pChar)
		return;

	SaveTeleportHistory(ClientId, pChar->Core()->m_Pos, TargetPos);
	if(Rescue)
		NormalizeCharacterAfterReset(pChar, TargetPos);
	else
		TeleportCharacter(pChar, TargetPos);
}

void CFastPractice::GivePracticeWeapon(CCharacter *pChar, int Weapon, bool Remove) const
{
	if(!pChar)
		return;

	if(Weapon == -1)
	{
		pChar->GiveWeapon(WEAPON_SHOTGUN, Remove);
		pChar->GiveWeapon(WEAPON_GRENADE, Remove);
		pChar->GiveWeapon(WEAPON_LASER, Remove);
	}
	else
	{
		pChar->GiveWeapon(Weapon, Remove);
	}
}

void CFastPractice::EnsureActiveWeaponIsValid(CCharacter *pChar) const
{
	if(!pChar)
		return;

	const CCharacterCore Core = pChar->GetCore();
	if(Core.m_ActiveWeapon >= WEAPON_HAMMER && Core.m_ActiveWeapon < NUM_WEAPONS && Core.m_aWeapons[Core.m_ActiveWeapon].m_Got)
		return;

	if(Core.m_aWeapons[WEAPON_HAMMER].m_Got)
	{
		pChar->SetActiveWeapon(WEAPON_HAMMER);
		return;
	}
	if(Core.m_aWeapons[WEAPON_GUN].m_Got)
	{
		pChar->SetActiveWeapon(WEAPON_GUN);
		return;
	}
	for(int Weapon = WEAPON_SHOTGUN; Weapon < NUM_WEAPONS; Weapon++)
	{
		if(Core.m_aWeapons[Weapon].m_Got)
		{
			pChar->SetActiveWeapon(Weapon);
			return;
		}
	}
}

void CFastPractice::TogglePracticeHit(CCharacter *pChar, int Weapon) const
{
	if(!pChar)
		return;

	CCharacterCore Core = pChar->GetCore();
	switch(Weapon)
	{
	case WEAPON_HAMMER: Core.m_HammerHitDisabled = !Core.m_HammerHitDisabled; break;
	case WEAPON_SHOTGUN: Core.m_ShotgunHitDisabled = !Core.m_ShotgunHitDisabled; break;
	case WEAPON_GRENADE: Core.m_GrenadeHitDisabled = !Core.m_GrenadeHitDisabled; break;
	case WEAPON_LASER: Core.m_LaserHitDisabled = !Core.m_LaserHitDisabled; break;
	default: return;
	}
	pChar->SetCore(Core);
}

vec2 CFastPractice::ClampToPracticePlayableBounds(const vec2 &Pos) const
{
	float MinX = -std::numeric_limits<float>::max();
	float MinY = -std::numeric_limits<float>::max();
	float MaxX = std::numeric_limits<float>::max();
	float MaxY = std::numeric_limits<float>::max();
	if(CMapItemLayerTilemap *pGameLayer = Layers()->GameLayer())
	{
		constexpr float OuterKillTileBoundaryDistance = 201.0f * 32.0f;
		MinX = (-OuterKillTileBoundaryDistance) + 1.0f;
		MinY = (-OuterKillTileBoundaryDistance) + 1.0f;
		MaxX = (-OuterKillTileBoundaryDistance) + (pGameLayer->m_Width * 32.0f) + (OuterKillTileBoundaryDistance * 2.0f) - 1.0f;
		MaxY = (-OuterKillTileBoundaryDistance) + (pGameLayer->m_Height * 32.0f) + (OuterKillTileBoundaryDistance * 2.0f) - 1.0f;
	}
	return vec2(std::clamp(Pos.x, MinX, MaxX), std::clamp(Pos.y, MinY, MaxY));
}

void CFastPractice::StoreLastTeleport(int ClientId, const vec2 &Pos)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	auto &State = m_aPracticeCommandState[ClientId];
	State.m_HasLastTeleport = true;
	State.m_LastTeleportPos = Pos;
}

void CFastPractice::StoreLastDeathPosition(int ClientId, const vec2 &Pos)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	auto &State = m_aPracticeCommandState[ClientId];
	State.m_HasLastDeath = true;
	State.m_LastDeathPos = Pos;
}

bool CFastPractice::IsSafeRescueTile(int Tile) const
{
	return Tile != TILE_DEATH &&
	       Tile != TILE_FREEZE &&
	       Tile != TILE_DFREEZE &&
	       Tile != TILE_LFREEZE;
}

bool CFastPractice::IsSafeRescuePosition(const vec2 &Pos, float ProximityRadius) const
{
	const float HalfSize = std::max(6.0f, ProximityRadius * 0.5f);
	if(Collision()->TestBox(Pos, vec2(HalfSize * 2.0f, HalfSize * 2.0f)))
		return false;

	const vec2 aSamplePoints[] = {
		Pos,
		Pos + vec2(-HalfSize, -HalfSize),
		Pos + vec2(HalfSize, -HalfSize),
		Pos + vec2(-HalfSize, HalfSize),
		Pos + vec2(HalfSize, HalfSize),
	};
	for(const vec2 &SamplePos : aSamplePoints)
	{
		const int Index = m_Collision.GetPureMapIndex(SamplePos);
		if(!IsSafeRescueTile(m_Collision.GetTileIndex(Index)) ||
			!IsSafeRescueTile(m_Collision.GetFrontTileIndex(Index)) ||
			!IsSafeRescueTile(m_Collision.GetSwitchType(Index)))
		{
			return false;
		}
	}

	return m_Collision.IsOnGround(Pos, ProximityRadius) ||
	       (m_Collision.GetMoveRestrictions(Pos + vec2(0, HalfSize + 4), 0.0f) & CANTMOVE_DOWN) != 0;
}

void CFastPractice::TrackSafeRescuePosition(int ClientId, CCharacter *pChar)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pChar)
		return;
	if(IsFrozenState(pChar) || !pChar->IsGrounded())
		return;

	const vec2 Pos = pChar->Core()->m_Pos;
	if(!IsSafeRescuePosition(Pos, pChar->GetProximityRadius()))
		return;

	auto &State = m_aPracticeCommandState[ClientId];
	State.m_HasRescueAuto = true;
	State.m_RescueAutoPos = Pos;
}

void CFastPractice::FinishMutation()
{
	m_aFastRenderValid.fill(false);
	m_PracticePrevWorld.CopyWorldClean(&m_PracticeWorld);
	SeedPredictionHistory();
	PublishParticipantCores(ControlledPracticeId(), PartnerPracticeId());
	for(const int Id : m_aPracticeIds)
		if(Id >= 0)
			UpdateCharacterView(Id);
	GameClient()->m_PredictedTick = m_PracticeWorld.GameTick();
}

bool CFastPractice::ExecutePracticeMetaCommand(const std::string &Cmd)
{
	if(Cmd == "unpractice")
	{
		Disable();
		EchoPractice("practice mode disabled");
		return true;
	}
	if(Cmd == "practice")
	{
		EchoPractice("practice mode already enabled");
		return true;
	}
	if(Cmd == "practicecmdlist")
	{
		EchoPractice("available commands: /practice /unpractice /practicecmdlist /kill /spec /spectate /pause /r /rescue /back /rescuemode");
		EchoPractice("/tp /teleport /tpxy /lasttp /tc /telecursor /totele /totelecp /solo /unsolo /deep /undeep /livefreeze /unlivefreeze");
		EchoPractice("/shotgun /grenade /laser /rifle /unshotgun /ungrenade /unlaser /unrifle /weapons /unweapons /addweapon /removeweapon /ninja /unninja");
		EchoPractice("/jetpack /unjetpack /infjump /uninfjump /setjumps /endless /unendless /invincible /invisbl /invinsbl /collision /hookcollision /hitothers");
		return true;
	}
	if(Cmd == "kill")
	{
		ResetPracticeToAnchor();
		return true;
	}
	return false;
}

bool CFastPractice::ExecutePracticeRescueCommand(int LocalClientId, CCharacter *pChar, const std::string &Cmd, const std::vector<std::string> &vArgs)
{
	auto &State = m_aPracticeCommandState[LocalClientId];
	if(Cmd == "rescuemode")
	{
		if(vArgs.size() <= 1)
		{
			EchoPractice("rescue mode: %s", State.m_RescueManual ? Localize("manual") : Localize("auto"));
			return true;
		}

		const std::string Arg = LowercaseCopy(vArgs[1]);
		if(Arg == "auto")
		{
			State.m_RescueManual = false;
			EchoPractice("rescue mode changed to auto");
		}
		else if(Arg == "manual")
		{
			State.m_RescueManual = true;
			EchoPractice("rescue mode changed to manual");
		}
		else if(Arg == "list")
		{
			EchoPractice("available rescue modes: auto, manual");
		}
		else
		{
			EchoPractice("unknown argument. check '/rescuemode list'");
		}
		return true;
	}

	if(Cmd != "r" && Cmd != "rescue")
		return false;

	const vec2 CurrentPos = pChar->Core()->m_Pos;
	const bool Frozen = IsFrozenState(pChar);
	if(State.m_RescueManual)
	{
		if(pChar->IsGrounded() && !Frozen && IsSafeRescuePosition(CurrentPos, pChar->GetProximityRadius()))
		{
			State.m_HasRescueManual = true;
			State.m_RescueManualPos = CurrentPos;
			EchoPractice("manual rescue point saved");
			TrackSafeRescuePosition(LocalClientId, pChar);
		}
		else if(State.m_HasRescueManual && IsSafeRescuePosition(State.m_RescueManualPos, pChar->GetProximityRadius()))
		{
			ApplyPracticeTeleport(LocalClientId, pChar, State.m_RescueManualPos, true);
		}
		else
		{
			EchoPractice("can't set manual rescue while not grounded");
		}
		return true;
	}

	if(State.m_HasRescueAuto && IsSafeRescuePosition(State.m_RescueAutoPos, pChar->GetProximityRadius()))
	{
		ApplyPracticeTeleport(LocalClientId, pChar, State.m_RescueAutoPos, true);
		return true;
	}
	if(!Frozen && IsSafeRescuePosition(CurrentPos, pChar->GetProximityRadius()))
	{
		TrackSafeRescuePosition(LocalClientId, pChar);
		EchoPractice("safe position updated");
	}
	else
	{
		EchoPractice("no safe rescue position found");
	}
	return true;
}

bool CFastPractice::ExecutePracticeTeleportCommand(int LocalClientId, CCharacter *pChar, const std::string &Cmd, const std::vector<std::string> &vArgs)
{
	const auto &State = m_aPracticeCommandState[LocalClientId];
	if(Cmd == "back")
	{
		if(!State.m_HasLastDeath)
		{
			EchoPractice("there is nowhere to go back to");
			return true;
		}
		ApplyPracticeTeleport(LocalClientId, pChar, State.m_LastDeathPos);
		return true;
	}

	if(Cmd == "lasttp")
	{
		if(!State.m_HasLastTeleport)
		{
			EchoPractice("you haven't previously teleported");
			return true;
		}
		ApplyPracticeTeleport(LocalClientId, pChar, State.m_LastTeleportPos);
		return true;
	}

	if(Cmd == "tp" || Cmd == "teleport" || Cmd == "tc" || Cmd == "telecursor")
	{
		vec2 Target = Spectating() ? GameClient()->m_Camera.m_Center : GameClient()->m_Controls.m_aTargetPos[g_Config.m_ClDummy];
		if(vArgs.size() > 1)
		{
			const int TargetId = FindClientByName(vArgs[1].c_str());
			if(auto *pTarget = m_PracticeWorld.GetCharacterById(TargetId))
				Target = pTarget->GetPos();
			else if(TargetId >= 0 && GameClient()->m_Snap.m_aCharacters[TargetId].m_Active)
			{
				const auto &Snap = GameClient()->m_Snap.m_aCharacters[TargetId].m_Cur;
				Target = vec2(Snap.m_X, Snap.m_Y);
			}
			else
			{
				EchoPractice("no player with this name found");
				return true;
			}
		}
		else if(Cmd == "tc" || Cmd == "telecursor")
			Target = GameClient()->m_Controls.CursorWorldPos();

		ApplyPracticeTeleport(LocalClientId, pChar, ClampToPracticePlayableBounds(Target));
		return true;
	}

	if(Cmd == "tpxy")
	{
		if(vArgs.size() < 3)
		{
			EchoPractice("usage: /tpxy x y");
			return true;
		}

		const vec2 Base = Spectating() ? GameClient()->m_Camera.m_Center : pChar->GetPos();
		float X = 0.0f;
		float Y = 0.0f;
		if(!ParseCoordinateToken(vArgs[1].c_str(), Base.x, X))
		{
			EchoPractice("invalid X coordinate");
			return true;
		}
		if(!ParseCoordinateToken(vArgs[2].c_str(), Base.y, Y))
		{
			EchoPractice("invalid Y coordinate");
			return true;
		}

		ApplyPracticeTeleport(LocalClientId, pChar, ClampToPracticePlayableBounds(vec2(X, Y)));
		return true;
	}

	if(Cmd != "totele" && Cmd != "totelecp")
		return false;

	if(vArgs.size() < 2)
	{
		EchoPractice("usage: /%s <index>", Cmd.c_str());
		return true;
	}

	int TeleIndex = 0;
	if(!str_toint(vArgs[1].c_str(), &TeleIndex) || TeleIndex <= 0 || TeleIndex > 255)
	{
		EchoPractice("invalid teleporter index");
		return true;
	}

	const auto &vTeleOuts = Cmd == "totele" ? m_Collision.TeleOuts(TeleIndex - 1) : m_Collision.TeleCheckOuts(TeleIndex - 1);
	if(vTeleOuts.empty())
	{
		EchoPractice("there is no teleporter with that index on the map");
		return true;
	}

	if(Cmd == "totelecp")
		pChar->m_TeleCheckpoint = TeleIndex;
	ApplyPracticeTeleport(LocalClientId, pChar, vTeleOuts[m_PracticeWorld.m_Core.RandomOr0((int)vTeleOuts.size())]);
	return true;
}

bool CFastPractice::ExecutePracticeStateCommand(CCharacter *pChar, const std::string &Cmd)
{
	if(Cmd == "solo" || Cmd == "unsolo")
	{
		pChar->SetSolo(Cmd == "solo");
		return true;
	}

	if(Cmd == "deep" || Cmd == "undeep")
	{
		CCharacterCore Core = pChar->GetCore();
		if(Cmd == "deep")
		{
			Core.m_DeepFrozen = true;
			pChar->SetCore(Core);
			pChar->Freeze();
		}
		else
		{
			Core.m_DeepFrozen = false;
			pChar->SetCore(Core);
			pChar->Unfreeze();
		}
		return true;
	}

	if(Cmd == "livefreeze" || Cmd == "unlivefreeze")
	{
		CCharacterCore Core = pChar->GetCore();
		Core.m_LiveFrozen = Cmd == "livefreeze";
		pChar->SetCore(Core);
		if(Cmd == "unlivefreeze")
			pChar->Unfreeze();
		return true;
	}

	if(Cmd == "ninja" || Cmd == "unninja")
	{
		if(Cmd == "ninja")
			pChar->GiveNinja();
		else
			pChar->RemoveNinja();
		return true;
	}

	return false;
}

bool CFastPractice::ExecutePracticeWeaponCommand(CCharacter *pChar, const std::string &Cmd, const std::vector<std::string> &vArgs)
{
	if(Cmd == "shotgun" || Cmd == "grenade" || Cmd == "laser" || Cmd == "rifle" || Cmd == "unshotgun" || Cmd == "ungrenade" || Cmd == "unlaser" || Cmd == "unrifle" || Cmd == "weapons" || Cmd == "unweapons")
	{
		if(Cmd == "shotgun")
			GivePracticeWeapon(pChar, WEAPON_SHOTGUN, false);
		else if(Cmd == "grenade")
			GivePracticeWeapon(pChar, WEAPON_GRENADE, false);
		else if(Cmd == "laser" || Cmd == "rifle")
			GivePracticeWeapon(pChar, WEAPON_LASER, false);
		else if(Cmd == "unshotgun")
			GivePracticeWeapon(pChar, WEAPON_SHOTGUN, true);
		else if(Cmd == "ungrenade")
			GivePracticeWeapon(pChar, WEAPON_GRENADE, true);
		else if(Cmd == "unlaser" || Cmd == "unrifle")
			GivePracticeWeapon(pChar, WEAPON_LASER, true);
		else if(Cmd == "weapons")
			GivePracticeWeapon(pChar, -1, false);
		else if(Cmd == "unweapons")
			GivePracticeWeapon(pChar, -1, true);
		EnsureActiveWeaponIsValid(pChar);

		return true;
	}

	if(Cmd != "addweapon" && Cmd != "removeweapon")
		return false;

	if(vArgs.size() < 2)
	{
		EchoPractice("usage: /%s <weapon-id>", Cmd.c_str());
		return true;
	}

	int WeaponId = 0;
	if(!str_toint(vArgs[1].c_str(), &WeaponId) || WeaponId != ClampWeaponId(WeaponId))
	{
		EchoPractice("invalid weapon id");
		return true;
	}

	GivePracticeWeapon(pChar, WeaponId, Cmd == "removeweapon");
	EnsureActiveWeaponIsValid(pChar);

	return true;
}

bool CFastPractice::ExecutePracticeMovementCommand(int LocalClientId, CCharacter *pChar, const std::string &Cmd, const std::vector<std::string> &vArgs)
{
	if(Cmd != "jetpack" && Cmd != "unjetpack" && Cmd != "infjump" && Cmd != "uninfjump" && Cmd != "endless" && Cmd != "unendless" && Cmd != "setjumps")
		return false;

	auto &State = m_aPracticeCommandState[LocalClientId];
	CCharacterCore Core = pChar->GetCore();
	if(Cmd == "jetpack")
		Core.m_Jetpack = true;
	else if(Cmd == "unjetpack")
		Core.m_Jetpack = false;
	else if(Cmd == "infjump")
	{
		Core.m_EndlessJump = true;
		State.m_InvincibleAddedEndlessJump = false;
	}
	else if(Cmd == "uninfjump")
	{
		Core.m_EndlessJump = false;
		State.m_InvincibleAddedEndlessJump = false;
	}
	else if(Cmd == "endless")
		Core.m_EndlessHook = true;
	else if(Cmd == "unendless")
		Core.m_EndlessHook = false;
	else if(Cmd == "setjumps")
	{
		if(vArgs.size() < 2)
		{
			EchoPractice("usage: /setjumps <count>");
			return true;
		}
		int Jumps = 0;
		if(!str_toint(vArgs[1].c_str(), &Jumps))
		{
			EchoPractice("invalid jumps value");
			return true;
		}
		Core.m_Jumps = Jumps;
		Core.m_Jumped = 0;
		Core.m_JumpedTotal = 0;
	}

	pChar->SetCore(Core);
	return true;
}

bool CFastPractice::ExecutePracticeInvincibleCommand(int LocalClientId, CCharacter *pChar, const std::vector<std::string> &vArgs)
{
	auto &State = m_aPracticeCommandState[LocalClientId];
	bool Invincible = false;
	CCharacterCore Core = pChar->GetCore();
	if(vArgs.size() > 1)
	{
		int Value = 0;
		if(!str_toint(vArgs[1].c_str(), &Value))
		{
			EchoPractice("invalid value, use 0 or 1");
			return true;
		}
		Invincible = Value != 0;
	}
	else
	{
		Invincible = !Core.m_Invincible;
	}

	if(Invincible == Core.m_Invincible)
		return true;

	if(Invincible)
	{
		pChar->SetSuper(false);
		Core = pChar->GetCore();
		Core.m_DeepFrozen = false;
		Core.m_LiveFrozen = false;
		Core.m_IsInFreeze = false;
		Core.m_FreezeEnd = 0;
		State.m_InvincibleAddedEndlessJump = !Core.m_EndlessJump;
		Core.m_EndlessJump = true;
		pChar->SetCore(Core);
		pChar->Unfreeze();
		pChar->m_FreezeTime = 0;
	}

	Core = pChar->GetCore();
	if(!Invincible && State.m_InvincibleAddedEndlessJump)
	{
		Core.m_EndlessJump = false;
		State.m_InvincibleAddedEndlessJump = false;
	}
	Core.m_Invincible = Invincible;
	pChar->SetCore(Core);
	return true;
}

bool CFastPractice::ExecutePracticeCollisionCommand(CCharacter *pChar, const std::string &Cmd)
{
	if(Cmd != "collision" && Cmd != "hookcollision")
		return false;

	CCharacterCore Core = pChar->GetCore();
	if(Cmd == "collision")
		Core.m_CollisionDisabled = !Core.m_CollisionDisabled;
	else
		Core.m_HookHitDisabled = !Core.m_HookHitDisabled;
	pChar->SetCore(Core);
	return true;
}

bool CFastPractice::ExecutePracticeHitOthersCommand(CCharacter *pChar, const std::vector<std::string> &vArgs)
{
	if(vArgs.size() <= 1 || str_comp_nocase(vArgs[1].c_str(), "all") == 0)
	{
		CCharacterCore Core = pChar->GetCore();
		const bool IsDisabled = Core.m_HammerHitDisabled && Core.m_ShotgunHitDisabled && Core.m_GrenadeHitDisabled && Core.m_LaserHitDisabled;
		Core.m_HammerHitDisabled = !IsDisabled;
		Core.m_ShotgunHitDisabled = !IsDisabled;
		Core.m_GrenadeHitDisabled = !IsDisabled;
		Core.m_LaserHitDisabled = !IsDisabled;
		pChar->SetCore(Core);
		return true;
	}

	const std::string Arg = LowercaseCopy(vArgs[1]);
	if(Arg == "hammer")
		TogglePracticeHit(pChar, WEAPON_HAMMER);
	else if(Arg == "shotgun")
		TogglePracticeHit(pChar, WEAPON_SHOTGUN);
	else if(Arg == "grenade")
		TogglePracticeHit(pChar, WEAPON_GRENADE);
	else if(Arg == "laser")
		TogglePracticeHit(pChar, WEAPON_LASER);
	else
		EchoPractice("unknown argument for /hitothers");
	return true;
}

bool CFastPractice::ExecutePracticeCommand(int LocalClientId, CCharacter *pChar, const std::vector<std::string> &vArgs)
{
	const std::string &Cmd = vArgs[0];
	if(ExecutePracticeRescueCommand(LocalClientId, pChar, Cmd, vArgs))
		return true;
	if(ExecutePracticeTeleportCommand(LocalClientId, pChar, Cmd, vArgs))
		return true;
	if(ExecutePracticeStateCommand(pChar, Cmd))
		return true;
	if(ExecutePracticeWeaponCommand(pChar, Cmd, vArgs))
		return true;
	if(ExecutePracticeMovementCommand(LocalClientId, pChar, Cmd, vArgs))
		return true;
	if(Cmd == "invincible" || Cmd == "invisbl" || Cmd == "invinsbl")
		return ExecutePracticeInvincibleCommand(LocalClientId, pChar, vArgs);
	if(ExecutePracticeCollisionCommand(pChar, Cmd))
		return true;
	if(Cmd == "hitothers")
		return ExecutePracticeHitOthersCommand(pChar, vArgs);
	return false;
}

bool CFastPractice::CanSpectate(int Id) const
{
	if(Id < 0 || Id >= MAX_CLIENTS)
		return false;
	const auto *pInfo = GameClient()->m_Snap.m_apPlayerInfos[Id];
	return IsPracticeParticipant(Id) || (pInfo && pInfo->m_Team != TEAM_SPECTATORS);
}

bool CFastPractice::HasSpectatorPosition(int Id) const
{
	return IsPracticeParticipant(Id) || GameClient()->m_Snap.m_aCharacters[Id].m_Active || GameClient()->m_aClients[Id].m_SpecCharPresent;
}

ivec2 CFastPractice::SpectatorViewOffset(int Conn, ivec2 Previous) const
{
	if(!LocalSpectating() || Conn != m_SpectatorConn || !GameClient()->m_GameInfo.m_AllowZoom ||
		!CanSpectate(m_SpectatorId) || IsPracticeParticipant(m_SpectatorId))
		return {};

	const auto &Snap = GameClient()->m_Snap;
	const auto &Target = Snap.m_aCharacters[m_SpectatorId];
	const ivec2 MapSize(Collision()->GetWidth() * 32, Collision()->GetHeight() * 32);
	if(!HasSpectatorPosition(m_SpectatorId))
		return MapSize;
	if(!Snap.m_pLocalCharacter && !Snap.m_pSpectatorInfo)
		return Previous;

	const vec2 Origin = Snap.m_pLocalCharacter ? vec2(Snap.m_pLocalCharacter->m_X, Snap.m_pLocalCharacter->m_Y) : vec2(Snap.m_pSpectatorInfo->m_X, Snap.m_pSpectatorInfo->m_Y);
	const vec2 Pos = Target.m_Active ? vec2(Target.m_Cur.m_X, Target.m_Cur.m_Y) : GameClient()->m_aClients[m_SpectatorId].m_SpecChar;
	constexpr int Step = 16 * 32;
	for(int Axis = 0; Axis < 2; ++Axis)
	{
		const float Distance = std::min(std::abs(Pos[Axis] - Origin[Axis]), (float)MapSize[Axis]);
		if(Distance <= Step / 4)
			Previous[Axis] = 0;
		else if(Distance > Previous[Axis] + Step / 2 || Distance + Step < Previous[Axis])
			Previous[Axis] = std::min((int)std::ceil(Distance / Step) * Step, MapSize[Axis]);
	}
	return Previous;
}

void CFastPractice::SetSpectating(bool Active, int Target, bool WantSpec)
{
	if(Active != m_LocalSpectating)
	{
		if(Active)
		{
			m_SpectatorConn = g_Config.m_ClDummy;
			m_aSpectatorInputs = m_aServerInputs;
			for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
			{
				if(auto *pChar = m_PracticeWorld.GetCharacterById(m_aPracticeIds[Conn]))
				{
					auto &Input = m_aSpectatorInputs[Conn];
					Input.m_TargetX = pChar->LatestInput()->m_TargetX;
					Input.m_TargetY = pChar->LatestInput()->m_TargetY;
					if(Conn == m_SpectatorConn)
					{
						const vec2 Aim = GameClient()->m_Controls.m_aMousePos[Conn];
						if(length(Aim) >= 1.0f)
						{
							Input.m_TargetX = (int)Aim.x;
							Input.m_TargetY = (int)Aim.y;
						}
					}
				}
			}
		}
		else
			GameClient()->m_Camera.RestorePracticeCursor(m_SpectatorConn);
		m_LocalSpectating = Active;
		InvalidateBufferedInputState();
	}
	m_WantSpec = Active && WantSpec;
	if(!m_WantSpec)
		m_SpecCharacter = false;
	m_SpectatorId = Active ? Target : SPEC_FREEVIEW;
	m_SpectatorWaitTick = -1;
	UpdateSpectatorView();
}

bool CFastPractice::SelectSpectator(int ClientId)
{
	if(!Active())
		return false;
	if(!LocalSpectating() && Spectating())
		SetSpectating(true, SPEC_FREEVIEW);
	if(LocalSpectating() && (ClientId == SPEC_FREEVIEW || CanSpectate(ClientId)))
		SetSpectating(true, ClientId, m_WantSpec);
	return true;
}

void CFastPractice::UpdateSpectatorView()
{
	if(!LocalSpectating())
		return;
	auto &View = GameClient()->m_PracticeSpecInfo;
	View = {};
	View.m_Active = true;
	View.m_SpectatorId = SPEC_FREEVIEW;
	View.m_Zoom = 1.0f;
	if(m_SpectatorId < 0 || !HasSpectatorPosition(m_SpectatorId))
		return;
	const auto &Target = GameClient()->m_aClients[m_SpectatorId];
	View.m_SpectatorId = m_SpectatorId;
	View.m_UsePosition = true;
	View.m_Position = !IsPracticeParticipant(m_SpectatorId) && !GameClient()->m_Snap.m_aCharacters[m_SpectatorId].m_Active ? Target.m_SpecChar : Target.m_RenderPos;
}

bool CFastPractice::ConsumeCursorTeleport(int Conn, vec2 Pos)
{
	if(!Active())
		return false;
	const int Id = m_aPracticeIds[Conn];
	if(auto *pChar = m_PracticeWorld.GetCharacterById(Id))
	{
		ApplyPracticeTeleport(Id, pChar, ClampToPracticePlayableBounds(Pos));
		FinishMutation();
	}
	else
		EchoPractice("practice character is not available");
	return true;
}

bool CFastPractice::ConsumePracticeChatCommand(int Team, const char *pLine)
{
	(void)Team;
	if(!Active() || !pLine || pLine[0] != '/')
		return false;

	std::vector<std::string> vArgs;
	const char *pCommand = str_skip_whitespaces_const(pLine + 1);
	if(!ParseCommandArgs(pCommand, vArgs))
		return false;

	vArgs[0] = LowercaseCopy(vArgs[0]);
	const std::string &Cmd = vArgs[0];
	if(ExecutePracticeMetaCommand(Cmd))
		return true;
	const bool Spec = Cmd == "spec" || Cmd == "spectate" || Cmd == "pause";
	if(vArgs.size() > 2 && (Spec || Cmd == "tp" || Cmd == "teleport" || Cmd == "tc" || Cmd == "telecursor"))
	{
		const char *pName = str_skip_whitespaces_const(str_skip_to_whitespace_const(pCommand));
		vArgs[1] = pName;
		vArgs[1].erase(vArgs[1].find_last_not_of(" \t") + 1);
	}
	if(Spec)
	{
		const int Target = vArgs.size() > 1 ? FindClientByName(vArgs[1].c_str()) : SPEC_FREEVIEW;
		if(vArgs.size() > 1 && Target < 0)
			EchoPractice("no player with this name found");
		else if(Target >= 0 && !CanSpectate(Target))
			EchoPractice("cannot spectate this player");
		else
			SetSpectating(!LocalSpectating() || (Target >= 0 && (Target != m_SpectatorId || m_WantSpec != (Cmd != "pause"))), Target, Cmd != "pause");
		return true;
	}

	const int Id = ControlledPracticeId();
	auto *pChar = m_PracticeWorld.GetCharacterById(Id);
	if(!pChar)
	{
		EchoPractice("practice character is not available");
		return true;
	}
	if(!ExecutePracticeCommand(Id, pChar, vArgs))
		return false;
	FinishMutation();
	return true;
}

void CFastPractice::OnConsoleInit()
{
	Console()->Register("fast_practice_toggle", "", CFGFLAG_CLIENT, ConFastPracticeToggle, this, "Toggle fast practice mode");
}
