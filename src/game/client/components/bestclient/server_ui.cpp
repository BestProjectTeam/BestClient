#include "server_ui.h"

#include <base/secure.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/message.h>
#include <engine/shared/network.h>
#include <engine/shared/packer.h>

#include <generated/protocol.h>

#include <chrono>
#include <limits>

using namespace ServerUi;
namespace
{
	static_assert(MAX_PAYLOAD <= NET_MAX_CHUNK_SIZE);
	uint64_t NowMs() { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(time_get_nanoseconds()).count()); }
	void Send(IClient &Client, int Conn, const CWriter &W)
	{
		if(W.Error() || W.Data().empty() || W.Data().size() > MAX_PAYLOAD - 17)
			return;
		CMsgPacker Msg(NETMSGTYPE_CL_SERVERUI, false, true);
		Msg.AddRaw(W.Data().data(), static_cast<int>(W.Data().size()));
		if(!Msg.Error())
			Client.SendMsg(Conn, &Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH);
	}
	bool ConnValid(int Conn) { return Conn == IClient::CONN_MAIN || Conn == IClient::CONN_DUMMY; }
}
bool CServerUiClient::ConnUsable(const IClient &Client, int Conn) const
{
	return ConnValid(Conn) && Client.State() == IClient::STATE_ONLINE && (Conn == IClient::CONN_MAIN || Client.DummyConnected());
}
void CServerUiClient::Reset()
{
	for(int Conn = 0; Conn < 2; ++Conn)
		ResetConn(Conn);
	m_GlobalPackets = {};
	m_GlobalBytes = {};
}
void CServerUiClient::ResetConn(int Conn)
{
	if(!ConnValid(Conn))
		return;
	m_aSessions[Conn].Reset();
	m_aResync[Conn] = {};
}
void CServerUiClient::RequestResync(IClient &Client, int Conn, uint64_t Now)
{
	if(!ConnUsable(Client, Conn))
		return;
	auto &S = m_aSessions[Conn];
	if(!S.Enabled() || !m_aResync[Conn].Take(Now, 1, 1))
		return;
	std::array<uint8_t, MAX_PAYLOAD> aPacket{};
	CWriter W(aPacket);
	W.Var(static_cast<uint32_t>(EClientOp::RESYNC));
	W.Nonce(S.m_Nonce);
	W.Var(S.m_Revision);
	Send(Client, Conn, W);
}
void CServerUiClient::Receive(IClient &Client, int Conn, CUnpacker &Unpacker)
{
	if(!ConnValid(Conn) || (Client.State() != IClient::STATE_ONLINE && Client.State() != IClient::STATE_LOADING) ||
		(Conn == IClient::CONN_DUMMY && !Client.DummyConnected()))
		return;
	const int Size = Unpacker.RemainingSize();
	if(Size <= 0 || Size > static_cast<int>(MAX_PAYLOAD - 17))
		return;
	const uint64_t Now = NowMs();
	auto &S = m_aSessions[Conn];
	// Both physical connections share a global bound as well as independent quotas.
	if(!S.MayReceive(Now, static_cast<size_t>(Size)) || !m_GlobalPackets.Take(Now, 128, 32) || !m_GlobalBytes.Take(Now, 128 * MAX_PAYLOAD, 32 * MAX_PAYLOAD, static_cast<uint32_t>(Size + 17)))
		return;
	const auto *pData = Unpacker.GetRaw(Size);
	if(!pData || Unpacker.Error())
		return;
	CReader R({pData, static_cast<size_t>(Size)});
	const uint32_t Op = R.Var();
	S.Expire(Now);
	if(Op == static_cast<uint32_t>(EServerOp::OFFER))
	{
		const uint32_t Version = R.Var(), Caps = R.Var();
		const auto Offer = R.Nonce();
		if(R.Done() && Version == VERSION && (Caps & CAPABILITIES) == CAPABILITIES && ValidNonce(Offer) && Offer != S.m_Offer)
		{
			S.Disable();
			S.m_Offer = Offer;
		}
		return;
	}
	const auto Nonce = R.Nonce();
	const uint32_t Revision = R.Var();
	if(Op == static_cast<uint32_t>(EServerOp::CLEAR) && R.Done() && !S.Enabled() && S.Offered() && Nonce == S.m_Offer && Revision == 0)
	{
		S.Disable();
		S.m_Offer = {};
		return;
	}
	if(!S.Enabled() || Nonce != S.m_Nonce)
		return;
	if(Op == static_cast<uint32_t>(EServerOp::BEGIN))
	{
		const uint32_t Base = R.Var(), Total = R.Var();
		if(!R.Done())
			return;
		if(!S.Begin(Now, Revision, Base, Total) && Revision > S.m_Revision && Revision <= MAX_REVISION && Base && Base != S.m_Revision && Total > 0 && Total <= MAX_DOCUMENT)
			RequestResync(Client, Conn, Now);
	}
	else if(Op == static_cast<uint32_t>(EServerOp::PART))
	{
		const uint32_t Offset = R.Var(), Length = R.Var();
		if(Length > MAX_PAYLOAD - 50)
			return;
		const auto Bytes = R.Bytes(Length);
		if(R.Done() && !S.Part(Revision, Offset, Bytes) && Revision > S.m_Revision)
			RequestResync(Client, Conn, Now);
	}
	else if(Op == static_cast<uint32_t>(EServerOp::COMMIT))
	{
		if(R.Done() && !S.Commit(Now, Revision) && Revision > S.m_Revision)
			RequestResync(Client, Conn, Now);
	}
	else if(Op == static_cast<uint32_t>(EServerOp::CLEAR) && R.Done())
	{
		if(S.Clear(Now, Revision))
		{
			S.Disable();
			S.m_Offer = {};
		}
	}
}
void CServerUiClient::Expire(IClient &Client, int Conn)
{
	if(!ConnUsable(Client, Conn))
		return;
	auto &S = m_aSessions[Conn];
	const uint64_t Now = NowMs();
	if(S.m_Stage.m_Revision && Now >= S.m_Stage.m_Deadline)
	{
		S.Expire(Now);
		RequestResync(Client, Conn, Now);
	}
}
bool CServerUiClient::Enable(IClient &Client, int Conn, uint64_t Epoch)
{
	if(!ConnUsable(Client, Conn))
		return false;
	auto &S = m_aSessions[Conn];
	if(S.m_Epoch != Epoch || !S.Offered() || S.Enabled() || !S.m_Actions.Take(NowMs(), 5, 2))
		return false;
	TNonce Nonce{};
	do
	{
		secure_random_fill(Nonce.data(), Nonce.size());
	} while(!ValidNonce(Nonce));
	std::array<uint8_t, MAX_PAYLOAD> aPacket{};
	CWriter W(aPacket);
	W.Var(static_cast<uint32_t>(EClientOp::ENABLE));
	W.Var(VERSION);
	W.Var(CAPABILITIES);
	W.Nonce(S.m_Offer);
	W.Nonce(Nonce);
	S.Disable();
	S.m_Nonce = Nonce;
	Send(Client, Conn, W);
	return true;
}
void CServerUiClient::Disable(IClient &Client, int Conn, uint64_t Epoch)
{
	if(!ConnValid(Conn))
		return;
	auto &S = m_aSessions[Conn];
	if(S.m_Epoch != Epoch || !S.Enabled())
		return;
	const auto Nonce = S.m_Nonce;
	S.Disable();
	S.m_Offer = {};
	if(!ConnUsable(Client, Conn))
		return;
	std::array<uint8_t, MAX_PAYLOAD> aPacket{};
	CWriter W(aPacket);
	W.Var(static_cast<uint32_t>(EClientOp::DISABLE));
	W.Nonce(Nonce);
	Send(Client, Conn, W);
}
bool CServerUiClient::Action(IClient &Client, int Conn, uint64_t Epoch, uint32_t Revision, uint16_t Page, uint16_t Item, uint8_t Value)
{
	if(!ConnUsable(Client, Conn))
		return false;
	auto &S = m_aSessions[Conn];
	SAction A{};
	if(!S.BuildAction(NowMs(), Epoch, Revision, Page, Item, Value, A))
		return false;
	std::array<uint8_t, MAX_PAYLOAD> aPacket{};
	CWriter W(aPacket);
	W.Var(static_cast<uint32_t>(EClientOp::ACTION));
	if(!EncodeAction(A, W))
		return false;
	Send(Client, Conn, W);
	return true;
}
