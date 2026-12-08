/* Copyright © 2026 BestProject Team */
/**
 * Project: MeowClient Next
 * Author: hoshiro(local)
 * Copyright (c) 2026
 * Adapted for BestClient
 */
#include "meow_input.h"

#include "inputs.h"

#include <engine/shared/config.h>

#include <game/client/components/controls.h>
#include <game/client/gameclient.h>

#include <cmath>

namespace BcInputs
{
	bool CMeowInput::IsActive() const
	{
		return g_Config.m_BcInputs == BC_INPUTS_MEOW && Amount() > 0.0f;
	}

	float CMeowInput::Amount() const
	{
		return g_Config.m_BcMeowInputAmount / 1000000.0f;
	}

	int CMeowInput::SelfTickOffset() const
	{
		return (int)std::ceil(Amount());
	}

	bool CMeowInput::Others() const
	{
		return IsActive() && g_Config.m_BcMeowInputOthers != 0;
	}

	int CMeowInput::OthersTickOffset() const
	{
		return Others() ? 1 : 0;
	}

	const CNetObj_PlayerInput &CMeowInput::Input(int Dummy) const
	{
		return m_aInput[Dummy];
	}

	bool CMeowInput::CheckNewInput(const CControls &Controls)
	{
		bool NewInput = false;
		for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
		{
			CNetObj_PlayerInput NextInput = Controls.FastInputSnapshot(Dummy);
			NewInput |= HasInputChange(m_aInput[Dummy], NextInput);

			if(Dummy == g_Config.m_ClDummy && g_Config.m_ClSubTickAiming)
			{
				NextInput.m_TargetX = (int)Controls.m_aMousePos[Dummy].x;
				NextInput.m_TargetY = (int)Controls.m_aMousePos[Dummy].y;
			}

			m_aInput[Dummy] = NextInput;
		}

		return NewInput;
	}

	void CMeowInput::ApplyOffset(const CGameClient &GameClient, int ClientId, int &Tick, float &Intra) const
	{
		if(!IsActive())
			return;
		if(!GameClient.IsFastInputLocalClient(ClientId) && !g_Config.m_BcMeowInputOthers)
			return;

		BcInputs::ApplyOffset(Amount(), Tick, Intra);
	}

	bool CMeowInput::TryGetPredPos(const CGameClient &GameClient, int ClientId, int Tick, float Intra, vec2 &OutPos) const
	{
		const int MaxTick = GameClient.Client()->PredGameTick(g_Config.m_ClDummy) + SelfTickOffset();
		return BcInputs::TryGetPredPos(GameClient, ClientId, Tick, Intra, MaxTick, OutPos);
	}

}
