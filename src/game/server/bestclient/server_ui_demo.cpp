#include "server_ui_demo.h"

#include <base/secure.h>

#include <engine/message.h>
#include <engine/server.h>
#include <engine/shared/network.h>

#include <generated/protocol.h>

#include <algorithm>

namespace ServerUi
{
	namespace
	{
		static_assert(MAX_PAYLOAD <= NET_MAX_CHUNK_SIZE);
		TNonce FreshNonce()
		{
			TNonce Nonce{};
			do
			{
				secure_random_fill(Nonce.data(), Nonce.size());
			} while(!ValidNonce(Nonce));
			return Nonce;
		}
		void Send(IServer &Server, int ClientId, const CWriter &W, bool Flush)
		{
			if(W.Error() || W.Data().empty() || W.Data().size() > MAX_PAYLOAD - 17)
				return;
			CMsgPacker Msg(NETMSGTYPE_SV_SERVERUI, false, true);
			Msg.AddRaw(W.Data().data(), static_cast<int>(W.Data().size()));
			if(!Msg.Error())
				Server.SendMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_NORECORD | (Flush ? MSGFLAG_FLUSH : 0), ClientId);
		}
		bool SendDocument(IServer &Server, int ClientId, SDemoSession &Session, const SDocument *pBase, const SDocument &Next)
		{
			if(Session.m_Revision >= MAX_REVISION)
				return false;
			std::array<uint8_t, MAX_DOCUMENT> aEncoded{};
			CWriter Delta(aEncoded);
			const bool IsDelta = pBase && Session.m_Revision && EncodeDelta(*pBase, Next, Delta);
			CWriter Full(aEncoded);
			if(!IsDelta && !EncodeFull(Next, Full))
				return false;
			const TBytes Encoded = IsDelta ? Delta.Data() : Full.Data();
			if(Encoded.empty())
				return false;
			const uint32_t Base = IsDelta ? Session.m_Revision : 0;
			const uint32_t Revision = Session.m_Revision + 1;
			std::array<uint8_t, MAX_PAYLOAD> aPacket{};
			{
				CWriter W(aPacket);
				W.Var(static_cast<uint32_t>(EServerOp::BEGIN));
				W.Nonce(Session.m_Nonce);
				W.Var(Revision);
				W.Var(Base);
				W.Var(static_cast<uint32_t>(Encoded.size()));
				Send(Server, ClientId, W, false);
			}
			for(size_t Offset = 0; Offset < Encoded.size();)
			{
				// 16-byte nonce + max-width varints + opcode always fit the remaining 50 bytes.
				const size_t Length = std::min(MAX_PAYLOAD - 50, Encoded.size() - Offset);
				CWriter W(aPacket);
				W.Var(static_cast<uint32_t>(EServerOp::PART));
				W.Nonce(Session.m_Nonce);
				W.Var(Revision);
				W.Var(static_cast<uint32_t>(Offset));
				W.Var(static_cast<uint32_t>(Length));
				W.Bytes(Encoded.subspan(Offset, Length));
				Send(Server, ClientId, W, false);
				Offset += Length;
			}
			{
				CWriter W(aPacket);
				W.Var(static_cast<uint32_t>(EServerOp::COMMIT));
				W.Nonce(Session.m_Nonce);
				W.Var(Revision);
				Send(Server, ClientId, W, true);
			}
			Session.m_Revision = Revision;
			return true;
		}
	}
	SDocument DemoDocument(uint8_t Counter, bool Hint)
	{
		SDocument Doc{};
		Doc.m_aPages[Doc.m_NumPages++] = {1, Doc.AddText("Counter")};
		Doc.m_aPages[Doc.m_NumPages++] = {2, Doc.AddText("About")};
		const auto Add = [&](uint16_t Page, uint16_t Id, EKind Kind, std::string_view Text, uint8_t Flags = 0, uint8_t Value = 0) {
			Doc.m_aItems[Doc.m_NumItems++] = {Id, Page, Text.empty() ? uint16_t(0) : Doc.AddText(Text), Kind, Flags, Value};
		};
		Add(1, 1, EKind::LABEL, "Server UI demo", EMPHASIS);
		Add(1, 2, EKind::SECTION, "Your counter");
		Add(1, 3, EKind::PROGRESS, "Counter", INDENT, Counter);
		Add(1, 4, EKind::BUTTON, "+10", static_cast<uint8_t>(INDENT | EMPHASIS | (Counter >= 100 ? DISABLED : 0)));
		Add(1, 5, EKind::BUTTON, "Reset", INDENT);
		Add(1, 6, EKind::SEPARATOR, "");
		Add(1, 7, EKind::CHECKBOX, "Show hint", 0, Hint ? 1 : 0);
		if(Hint)
			Add(1, 8, EKind::LABEL, "Each connection has its own counter.");
		Add(2, 9, EKind::LABEL, "About this demo", EMPHASIS);
		Add(2, 10, EKind::LABEL, "This page has no account, game or economy actions.");
		Add(2, 11, EKind::SEPARATOR, "");
		Add(2, 12, EKind::BUTTON, "Reset counter");
		return Doc;
	}
	void SDemoSession::Reset(bool PreserveCapability)
	{
		const bool Capable = PreserveCapability && m_Capable;
		*this = {};
		m_Capable = Capable;
	}
	void SDemoSession::Offer(IServer &Server, int ClientId)
	{
		if(!m_Capable || !Server.ClientIngame(ClientId) || ValidNonce(m_Offer))
			return;
		m_Offer = FreshNonce();
		std::array<uint8_t, MAX_PAYLOAD> aPacket{};
		CWriter W(aPacket);
		W.Var(static_cast<uint32_t>(EServerOp::OFFER));
		W.Var(VERSION);
		W.Var(CAPABILITIES);
		W.Nonce(m_Offer);
		Send(Server, ClientId, W, true);
	}
	void SDemoSession::Remove(IServer &Server, int ClientId)
	{
		if(ValidNonce(m_Offer) && Server.ClientIngame(ClientId))
		{
			std::array<uint8_t, MAX_PAYLOAD> aPacket{};
			CWriter W(aPacket);
			W.Var(static_cast<uint32_t>(EServerOp::CLEAR));
			W.Nonce(ValidNonce(m_Nonce) ? m_Nonce : m_Offer);
			W.Var(ValidNonce(m_Nonce) ? std::min(MAX_REVISION, m_Revision + 1) : 0);
			Send(Server, ClientId, W, true);
		}
		Reset(true);
	}
	void SDemoSession::Receive(IServer &Server, int ClientId, TBytes Data, uint64_t Now)
	{
		if(!m_Capable || !Server.ClientIngame(ClientId) || !ValidNonce(m_Offer) || Data.empty() || Data.size() > MAX_PAYLOAD - 17 ||
			!m_Packets.Take(Now, 64, 16) || !m_Bytes.Take(Now, 64 * MAX_PAYLOAD, 16 * MAX_PAYLOAD, static_cast<uint32_t>(Data.size() + 17)))
			return;
		CReader R(Data);
		const uint32_t Op = R.Var();
		if(Op == static_cast<uint32_t>(EClientOp::ENABLE))
		{
			const uint32_t Version = R.Var(), Caps = R.Var();
			const auto OfferNonce = R.Nonce(), Nonce = R.Nonce();
			if(!R.Done() || Version != VERSION || Caps != CAPABILITIES || OfferNonce != m_Offer || !ValidNonce(Nonce) || ValidNonce(m_Nonce) || !m_Revisions.Take(Now, 4, 2))
				return;
			m_Nonce = Nonce;
			m_Revision = m_LastSequence = 0;
			SendDocument(Server, ClientId, *this, nullptr, DemoDocument(m_Counter, m_Hint));
		}
		else if(Op == static_cast<uint32_t>(EClientOp::DISABLE))
		{
			const auto Nonce = R.Nonce();
			if(!R.Done() || !ValidNonce(m_Nonce) || Nonce != m_Nonce)
				return;
			m_Nonce = {};
			m_Offer = {};
			m_Revision = m_LastSequence = 0;
			Offer(Server, ClientId);
		}
		else if(Op == static_cast<uint32_t>(EClientOp::RESYNC))
		{
			const auto Nonce = R.Nonce();
			const uint32_t Base = R.Var();
			if(!R.Done() || !ValidNonce(m_Nonce) || Nonce != m_Nonce || Base > m_Revision || !m_Revisions.Take(Now, 4, 2))
				return;
			SendDocument(Server, ClientId, *this, nullptr, DemoDocument(m_Counter, m_Hint));
		}
		else if(Op == static_cast<uint32_t>(EClientOp::ACTION))
		{
			SAction A{};
			if(!DecodeAction(R, A))
				return;
			uint8_t Counter = m_Counter;
			bool Hint = m_Hint;
			if(!PrepareAction(A, Now, Counter, Hint))
				return;
			const SDocument Base = DemoDocument(m_Counter, m_Hint);
			if(SendDocument(Server, ClientId, *this, &Base, DemoDocument(Counter, Hint)))
			{
				m_Counter = Counter;
				m_Hint = Hint;
			}
		}
	}
	bool SDemoSession::PrepareAction(const SAction &A, uint64_t Now, uint8_t &Counter, bool &Hint)
	{
		if(!ValidNonce(m_Nonce) || A.m_Nonce != m_Nonce || A.m_Revision != m_Revision || A.m_Sequence <= m_LastSequence)
			return false;
		m_LastSequence = A.m_Sequence;
		if(!m_Actions.Take(Now, 5, 2))
			return false;
		const SDocument Base = DemoDocument(m_Counter, m_Hint);
		if(!AllowedAction(Base, A) || !m_Revisions.Take(Now, 4, 2) || m_Revision >= MAX_REVISION)
			return false;
		Counter = m_Counter;
		Hint = m_Hint;
		if(A.m_Item == 4)
			Counter = static_cast<uint8_t>(std::min(100, Counter + 10));
		else if(A.m_Item == 5 || A.m_Item == 12)
			Counter = 0;
		else if(A.m_Item == 7)
			Hint = A.m_Value != 0;
		else
			return false;
		return true;
	}

}
