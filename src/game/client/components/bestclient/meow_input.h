/* Copyright © 2026 BestProject Team */
/**
 * Project: MeowClient Next
 * Author: hoshiro(local)
 * Copyright (c) 2026
 * Adapted for BestClient
 */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_MEOW_INPUT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_MEOW_INPUT_H

#include <base/vmath.h>

#include <engine/client/enums.h>

#include <generated/protocol.h>

class CControls;
class CGameClient;

namespace BcInputs
{
	class CMeowInput
	{
	public:
		bool IsActive() const;
		float Amount() const;
		int SelfTickOffset() const;
		bool Others() const;
		int OthersTickOffset() const;
		const CNetObj_PlayerInput &Input(int Dummy) const;
		bool CheckNewInput(const CControls &Controls);
		void ApplyOffset(const CGameClient &GameClient, int ClientId, int &Tick, float &Intra) const;
		bool TryGetPredPos(const CGameClient &GameClient, int ClientId, int Tick, float Intra, vec2 &OutPos) const;

	private:
		CNetObj_PlayerInput m_aInput[NUM_DUMMIES] = {};
	};

}

#endif
