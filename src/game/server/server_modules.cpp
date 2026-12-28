#include "entities/character.h"
#include "gamecontext.h"
#include "player.h"

#include <base/log.h>

#include <engine/message.h>

#include <climits>

using namespace ServerUi;

namespace
{
	constexpr int FLAGS = MSGFLAG_VITAL | MSGFLAG_NORECORD;

	int Generation(const CPlayer *pPlayer)
	{
		return 1 + pPlayer->GetUniqueCid() % INT_MAX;
	}
}

void CGameContext::SendServerModules(int ClientId)
{
	auto &State = m_aServerUi[ClientId];
	if(State.m_Caps == CAP_MENU)
		return;
	CMsgPacker Msg(NETMSGTYPE_SV_SERVERUIMODULES);
	for(int Field : {MODULE_VERSION, State.m_Nonce, State.m_Revision, State.m_Caps, State.m_Score, int(State.m_Claimed && (State.m_Caps & CAP_INTERACT)), (int)State.m_Event, State.m_Value})
		Msg.AddInt(Field);
	Server()->SendMsg(&Msg, FLAGS, ClientId);
	log_info("server_ui", "modules client=%d caps=%d revision=%d score=%d event=%d value=%d bytes=%d", ClientId, State.m_Caps, State.m_Revision, State.m_Score, (int)State.m_Event, State.m_Value, Msg.Size());
	SendServerWorld(ClientId);
}

void CGameContext::SendServerWorld(int ClientId)
{
	auto &State = m_aServerUi[ClientId];
	auto *pPlayer = m_apPlayers[ClientId];
	if(!pPlayer || !State.m_Revision || !(State.m_Caps & (CAP_WORLD | CAP_CONTEXT | CAP_INTERACT)))
		return;
	auto *pChr = pPlayer->GetCharacter();
	bool Visible = false;
	if(pChr && !pPlayer->IsPaused() && (State.m_Caps & (CAP_WORLD | CAP_INTERACT)))
	{
		if(!State.m_Generation)
		{
			State.m_Beacon = pChr->GetPos() + vec2(105.0f, -25.0f);
			State.m_Generation = Generation(pPlayer);
		}
		Visible = distance(pChr->GetPos(), State.m_Beacon) < 650.0f && State.m_Beacon.x >= 0 && State.m_Beacon.y >= 0;
	}
	// Offer at most one visible consenting player's demo profile, falling back to self.
	int Target = -1;
	State.m_Target = -1;
	State.m_TargetGeneration = 0;
	if(State.m_Caps & CAP_CONTEXT)
	{
		for(int i = 1; i <= MAX_CLIENTS; ++i)
		{
			const int Id = (ClientId + i) % MAX_CLIENTS;
			auto *pOther = m_apPlayers[Id];
			if(!pOther || !m_aServerUi[Id].m_Nonce || !(m_aServerUi[Id].m_Caps & CAP_CONTEXT))
				continue;
			auto *pOtherChr = pOther->GetCharacter();
			if(!pOtherChr || !pOtherChr->CanSnapCharacter(ClientId) || pOtherChr->NetworkClipped(ClientId))
				continue;
			int Translated = Id;
			if(!Server()->Translate(Translated, ClientId))
				continue;
			Target = Translated;
			State.m_Target = Id;
			State.m_TargetGeneration = Generation(pOther);
			break;
		}
	}
	CMsgPacker Msg(NETMSGTYPE_SV_SERVERUIWORLD);
	for(int Field : {MODULE_VERSION, State.m_Nonce, State.m_Revision, Visible ? State.m_Generation : 0, Visible ? round_to_int(State.m_Beacon.x) : 0, Visible ? round_to_int(State.m_Beacon.y) : 0, Target + 1, State.m_TargetGeneration})
		Msg.AddInt(Field);
	Server()->SendMsg(&Msg, FLAGS, ClientId);
}

void CGameContext::HandleServerInteraction(int ClientId, std::span<const unsigned char> Payload)
{
	int aFields[7];
	if(!ReadFields(Payload, aFields))
		return;
	const auto &[Version, Nonce, Rev, Seq, Cap, Target, Gen] = aFields;
	auto &State = m_aServerUi[ClientId];
	auto *pPlayer = m_apPlayers[ClientId];
	const auto Now = TClock::now();
	if(!pPlayer || Version != MODULE_VERSION || Nonce != State.m_Nonce || !Nonce || Rev != State.m_Revision || !Rev || Rev == INT_MAX || Seq <= State.m_Seq || !(State.m_Caps & Cap) || !State.m_Traffic.m_Clicks.Take(Now))
		return;
	EEvent Event;
	int Value = 0;
	if(Cap == CAP_INTERACT)
	{
		const auto *pChr = pPlayer->GetCharacter();
		if(!pChr || pPlayer->IsPaused() || Target != 1 || !Gen || Gen != State.m_Generation || State.m_Claimed || distance(pChr->GetPos(), State.m_Beacon) > BEACON_RADIUS)
			return;
		Event = EEvent::CLAIM;
	}
	else if(Cap == CAP_CONTEXT)
	{
		int Id = Target;
		if(Id >= MAX_CLIENTS || !Server()->ReverseTranslate(Id, ClientId) || Id < 0 || Id >= MAX_CLIENTS || Id != State.m_Target || !Gen || Gen != State.m_TargetGeneration)
			return;
		auto *pOther = m_apPlayers[Id];
		if(!pOther || Generation(pOther) != Gen || !m_aServerUi[Id].m_Nonce || !(m_aServerUi[Id].m_Caps & CAP_CONTEXT))
			return;
		auto *pChr = pOther->GetCharacter();
		if(!pChr || !pChr->CanSnapCharacter(ClientId) || pChr->NetworkClipped(ClientId))
			return;
		Event = EEvent::PROFILE;
		Value = m_aServerUi[Id].m_Score;
	}
	else if(Cap == CAP_CAMERA && !Target && !Gen && (pPlayer->GetTeam() == TEAM_SPECTATORS || pPlayer->IsPaused()))
		Event = EEvent::CAMERA;
	else
		return;
	if(!State.m_Traffic.m_Updates.Take(Now))
		return;
	State.m_Seq = Seq;
	State.m_Event = Event;
	State.m_Value = Value;
	if(Event == EEvent::CLAIM)
	{
		State.m_Claimed = true;
		State.m_Score = std::min(State.m_Score + 30, 100);
	}
	SendServerUi(ClientId);
}
