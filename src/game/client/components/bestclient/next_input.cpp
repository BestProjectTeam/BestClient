/* Copyright © 2026 BestProject Team */
/**
 * Project: MeowClient Next
 * Author: hoshiro(local)
 * Copyright (c) 2026
 * Adapted for BestClient
 */
#include "next_input.h"

#include "inputs.h"

#include <engine/shared/config.h>

#include <game/client/components/controls.h>

#include <cmath>

namespace BcInputs
{
	bool CNextInput::IsActive() const
	{
		return g_Config.m_BcInputs == BC_INPUTS_NEXT && Amount() > 0.0f;
	}

	float CNextInput::Amount() const
	{
		return g_Config.m_BcNextInputAmount / 100.0f;
	}

	bool CNextInput::Others() const
	{
		return IsActive() && g_Config.m_BcNextInputOthers != 0;
	}

	int CNextInput::SelfTickOffset() const
	{
		if(Amount() <= 0.0f)
			return 0;
		return (int)std::ceil(Amount() + 1.0f);
	}

	int CNextInput::OthersTickOffset() const
	{
		if(!Others())
			return 0;
		return (int)std::ceil(Amount());
	}

	const CNetObj_PlayerInput &CNextInput::Input(int Dummy) const
	{
		return m_aInput[Dummy];
	}

	bool CNextInput::CheckNewInput(const CControls &Controls)
	{
		const int Dummy = g_Config.m_ClDummy;
		CNetObj_PlayerInput NextInput = Controls.FastInputSnapshot(Dummy);
		const bool NewInput = HasInputChange(m_aInput[Dummy], NextInput);

		if(g_Config.m_ClSubTickAiming)
		{
			NextInput.m_TargetX = (int)Controls.m_aMousePos[Dummy].x;
			NextInput.m_TargetY = (int)Controls.m_aMousePos[Dummy].y;
		}

		m_aInput[Dummy] = NextInput;
		return NewInput;
	}

}
