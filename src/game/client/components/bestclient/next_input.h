/* Copyright © 2026 BestProject Team */
/**
 * Project: MeowClient Next
 * Author: hoshiro(local)
 * Copyright (c) 2026
 * Adapted for BestClient
 */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_NEXT_INPUT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_NEXT_INPUT_H

#include <engine/client/enums.h>

#include <generated/protocol.h>

class CControls;

namespace BcInputs
{
	class CNextInput
	{
	public:
		bool IsActive() const;
		float Amount() const;
		bool Others() const;
		int SelfTickOffset() const;
		int OthersTickOffset() const;
		const CNetObj_PlayerInput &Input(int Dummy) const;
		bool CheckNewInput(const CControls &Controls);

	private:
		CNetObj_PlayerInput m_aInput[NUM_DUMMIES] = {};
	};

}

#endif
