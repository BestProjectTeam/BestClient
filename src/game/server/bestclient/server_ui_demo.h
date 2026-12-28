#ifndef GAME_SERVER_BESTCLIENT_SERVER_UI_DEMO_H
#define GAME_SERVER_BESTCLIENT_SERVER_UI_DEMO_H

#include <game/server_ui.h>

class IServer;
namespace ServerUi
{
	// Only demo values, not accounts, console commands or game state.
	struct SDemoSession
	{
		TNonce m_Offer{}, m_Nonce{};
		SQuota m_Packets{}, m_Bytes{}, m_Actions{}, m_Revisions{};
		uint32_t m_Revision = 0, m_LastSequence = 0;
		uint8_t m_Counter = 0;
		bool m_Capable = false, m_Hint = true;
		void Reset(bool PreserveCapability);
		void Offer(IServer &Server, int ClientId);
		void Remove(IServer &Server, int ClientId);
		void Receive(IServer &Server, int ClientId, TBytes Data, uint64_t Now);
		bool PrepareAction(const SAction &Action, uint64_t Now, uint8_t &Counter, bool &Hint);
	};
	SDocument DemoDocument(uint8_t Counter, bool Hint);
}
#endif
