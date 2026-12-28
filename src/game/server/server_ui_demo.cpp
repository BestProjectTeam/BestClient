#include "gamecontext.h"

#include <base/log.h>

#include <engine/message.h>
#include <engine/shared/config.h>

#include <climits>

using namespace ServerUi;

namespace
{
	constexpr int FLAGS = MSGFLAG_VITAL | MSGFLAG_NORECORD;
	enum
	{
		ADD = 3,
		RESET,
		HINT,
	};
}

void CGameContext::HandleServerUi(int ClientId, int Msg, CUnpacker &Unpacker)
{
	auto &State = m_aServerUi[ClientId];
	const auto Now = TClock::now();
	const auto *pData = Unpacker.GetRaw(0);
	const int Size = Unpacker.CompleteSize() - (pData - Unpacker.CompleteData());
	if(!State.m_Traffic.Accept(Now, Size))
		return;
	const std::span<const unsigned char> Payload(pData, Size);
	if(Msg == NETMSGTYPE_CL_SERVERUIPROBE)
	{
		int aProbe[2];
		if(State.m_Offered || !ReadFields(Payload, aProbe) || aProbe[0] != VERSION || !(aProbe[1] & CAP_MENU))
			return;
		State.m_Offered = true;
		State.m_Available = aProbe[1] & ALL_CAPS;
		CMsgPacker Offer(NETMSGTYPE_SV_SERVERUIOFFER);
		Offer.AddInt(VERSION);
		Offer.AddInt(State.m_Available);
		Server()->SendMsg(&Offer, FLAGS, ClientId);
		return;
	}
	if(!State.m_Offered)
		return;
	if(Msg == NETMSGTYPE_CL_SERVERUIENABLE)
	{
		int aEnable[3];
		if(State.m_Nonce || !ReadFields(Payload, aEnable) || aEnable[0] != VERSION || aEnable[1] <= 0 || !(aEnable[2] & CAP_MENU) || (aEnable[2] & ~State.m_Available) || !State.m_Traffic.m_Updates.Take(Now))
			return;
		State.m_Nonce = aEnable[1];
		State.m_Caps = aEnable[2];
		State.m_Generation = 0;
		State.m_Target = -1;
		State.m_Event = EEvent::INITIAL;
		State.m_Value = 0;
		State.m_Seq = 0;
		State.m_Revision = 0;
		SendServerUi(ClientId);
		return;
	}
	if(!State.m_Nonce)
		return;
	if(Msg == NETMSGTYPE_CL_SERVERUIDISABLE)
	{
		int aDisable[1];
		if(ReadFields(Payload, aDisable) && aDisable[0] == State.m_Nonce)
			State.m_Nonce = 0;
		return;
	}
	if(Msg == NETMSGTYPE_CL_SERVERUIINTERACT)
	{
		HandleServerInteraction(ClientId, Payload);
		return;
	}
	if(Msg == NETMSGTYPE_CL_SERVERUIRESYNC)
	{
		int aFields[1];
		if(ReadFields(Payload, aFields) && aFields[0] == State.m_Nonce && State.m_Revision < INT_MAX && State.m_Refresh.Take(Now) && State.m_Traffic.m_Updates.Take(Now))
		{
			State.m_Event = EEvent::INITIAL;
			State.m_Value = 0;
			SendServerUi(ClientId);
		}
		return;
	}
	const int OldScore = State.m_Score;
	if(Msg != NETMSGTYPE_CL_SERVERUIACTION || !State.ApplyAction(Payload, Now))
		return;
	State.m_Event = State.m_Score != OldScore ? EEvent::SCORE : EEvent::INITIAL;
	State.m_Value = 0;
	if(State.m_Event == EEvent::SCORE && State.m_Caps != CAP_MENU)
	{
		CMsgPacker Delta(NETMSGTYPE_SV_SERVERUIDELTA);
		for(int Field : {State.m_Nonce, State.m_Revision, State.m_Revision + 1, 2, State.m_Score, 9, State.m_Score})
			Delta.AddInt(Field);
		++State.m_Revision;
		Server()->SendMsg(&Delta, FLAGS, ClientId);
		SendServerModules(ClientId);
		log_info("server_ui", "delta client=%d revision=%d score=%d bytes=%d", ClientId, State.m_Revision, State.m_Score, Delta.Size());
	}
	else
		SendServerUi(ClientId);
}

bool CGameContext::CServerUiDemo::ApplyAction(std::span<const unsigned char> Payload, TClock::time_point Now)
{
	int aAction[6];
	if(!m_Nonce || !m_Revision || !ReadFields(Payload, aAction))
		return false;
	const auto &[Nonce, Revision, Page, Item, Seq, Value] = aAction;
	if(Nonce != m_Nonce || Revision != m_Revision || Revision == INT_MAX || Page != 1 || Seq <= m_Seq)
		return false;
	if(Item == HINT ? Value > 1 : ((Item != ADD && Item != RESET) || Value != 0))
		return false;
	if(!m_Traffic.m_Clicks.Take(Now) || !m_Traffic.m_Updates.Take(Now))
		return false;
	m_Seq = Seq;
	if(Item == HINT)
		m_Hint = Value != 0;
	else
		m_Score = Item == ADD ? std::min(100, m_Score + 10) : 0;
	return true;
}

void CGameContext::SendServerUi(int ClientId)
{
	auto &State = m_aServerUi[ClientId];
	CDocument Doc;
	if(!Doc.AddPage(1, "Server UI demo") ||
		!Doc.AddItem(1, EKind::LABEL, "Наберите 100 очков с помощью кнопки «+10».") ||
		!Doc.AddItem(2, EKind::PROGRESS, "Счёт", State.m_Score) ||
		!Doc.AddItem(ADD, EKind::BUTTON, "+10") ||
		!Doc.AddItem(RESET, EKind::BUTTON, "Сброс") ||
		!Doc.AddItem(HINT, EKind::CHECKBOX, "Показать подсказку", State.m_Hint) ||
		(State.m_Hint && !Doc.AddItem(6, EKind::LABEL, "У основного игрока и дамми отдельные счётчики.")) ||
		!Doc.AddPage(2, "О подключении") ||
		!Doc.AddItem(7, EKind::LABEL, "При отключении от сервера счёт этого игрока обнулится.") ||
		!Doc.AddItem(8, EKind::SEPARATOR) ||
		!Doc.AddItem(9, EKind::PROGRESS, "Текущий счёт", State.m_Score))
		return;
	unsigned char aData[MAX_DOCUMENT];
	const int Size = Doc.Encode(aData);
	if(!Size)
		return;
	++State.m_Revision;
	auto Header = [&](CMsgPacker &Msg) {
		Msg.AddInt(State.m_Nonce);
		Msg.AddInt(State.m_Revision);
	};
	CMsgPacker Begin(NETMSGTYPE_SV_SERVERUIBEGIN);
	Header(Begin);
	Begin.AddInt(Size);
	Server()->SendMsg(&Begin, FLAGS, ClientId);
	int Bytes = Begin.Size();
	for(int Offset = 0; Offset < Size;)
	{
		CMsgPacker Chunk(NETMSGTYPE_SV_SERVERUICHUNK);
		Header(Chunk);
		Chunk.AddInt(Offset);
		const int Length = std::min(MAX_PAYLOAD - Chunk.Size(), Size - Offset);
		Chunk.AddRaw(aData + Offset, Length);
		Server()->SendMsg(&Chunk, FLAGS, ClientId);
		Bytes += Chunk.Size();
		Offset += Length;
	}
	CMsgPacker Commit(NETMSGTYPE_SV_SERVERUICOMMIT);
	Header(Commit);
	Server()->SendMsg(&Commit, FLAGS, ClientId);
	SendServerModules(ClientId);
	log_info("server_ui", "client=%d revision=%d score=%d hint=%d payload=%d", ClientId, State.m_Revision, State.m_Score, State.m_Hint, Bytes + Commit.Size());
}
