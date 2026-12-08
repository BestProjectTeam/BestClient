/* Copyright © 2026 BestProject Team */
/**
 * Project: MeowClient Next
 * Author: hoshiro(local)
 * Copyright (c) 2026
 * Adapted for BestClient
 */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_SNOW_INPUT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_SNOW_INPUT_H

#include <engine/client/enums.h>

#include <generated/protocol.h>

class CControls;
class CGameClient;

namespace BcInputs
{
	class CSnowInput
	{
	public:
		bool IsActive() const;
		float Amount() const;
		bool Others() const;
		const CNetObj_PlayerInput &Input(int Dummy) const;
		bool CheckNewInput(const CControls &Controls);
		void ResetActions();
		int PredictionTickOffset() const;
		bool UseHookLogic(const CGameClient &GameClient) const;
		bool UpdateRenderHookLogic(const CGameClient &GameClient);
		bool RenderHookLogic() const { return m_RenderHookLogic; }
		bool IsHookLinkedClient(const CGameClient &GameClient, int ClientId) const;
		int HookTickOffset() const;
		void ApplyHookOffset(int &Tick, float &Intra) const;

	private:
		bool IsHookClient(const CGameClient &GameClient, int ClientId) const;
		float HookAmount() const;

		CNetObj_PlayerInput m_aInput[NUM_DUMMIES] = {};
		bool m_HookAction = false;
		bool m_FireAction = false;
		bool m_RenderHookLogic = false;
	};

}

#endif
