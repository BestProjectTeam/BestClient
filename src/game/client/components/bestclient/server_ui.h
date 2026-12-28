#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_SERVER_UI_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_SERVER_UI_H

#include <game/server_ui.h>

class IClient;
class CUnpacker;

class CServerUiClient
{
	std::array<ServerUi::SClientSession, 2> m_aSessions{};
	std::array<ServerUi::SQuota, 2> m_aResync{};
	ServerUi::SQuota m_GlobalPackets{}, m_GlobalBytes{};
	bool ConnUsable(const IClient &Client, int Conn) const;
	void RequestResync(IClient &Client, int Conn, uint64_t Now);

public:
	const ServerUi::SClientSession &Session(int Conn) const { return m_aSessions[Conn]; }
	void Reset();
	void ResetConn(int Conn);
	void Receive(IClient &Client, int Conn, CUnpacker &Unpacker);
	void Expire(IClient &Client, int Conn);
	bool Enable(IClient &Client, int Conn, uint64_t Epoch);
	void Disable(IClient &Client, int Conn, uint64_t Epoch);
	bool Action(IClient &Client, int Conn, uint64_t Epoch, uint32_t Revision, uint16_t Page, uint16_t Item, uint8_t Value);
};
#endif
