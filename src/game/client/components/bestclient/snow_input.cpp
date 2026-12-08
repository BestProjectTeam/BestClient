/* Copyright © 2026 BestProject Team */
/**
 * Project: MeowClient Next
 * Author: hoshiro(local)
 * Copyright (c) 2026
 * Adapted for BestClient
 */
#include "snow_input.h"

#include "inputs.h"

#include <engine/shared/config.h>

#include <game/client/components/controls.h>
#include <game/client/gameclient.h>
#include <game/gamecore.h>

#include <algorithm>

namespace BcInputs
{
	bool CSnowInput::IsActive() const
	{
		return g_Config.m_BcInputs == BC_INPUTS_SNOW && Amount() > 0.0f;
	}

	float CSnowInput::Amount() const
	{
		return g_Config.m_BcSnowInputAmount / 100.0f;
	}

	bool CSnowInput::Others() const
	{
		return IsActive() && g_Config.m_BcSnowInputOthers != 0;
	}

	const CNetObj_PlayerInput &CSnowInput::Input(int Dummy) const
	{
		return m_aInput[Dummy];
	}

	bool CSnowInput::CheckNewInput(const CControls &Controls)
	{
		bool NewInput = false;
		for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
		{
			CNetObj_PlayerInput NextInput = Controls.FastInputSnapshot(Dummy);
			NewInput |= HasInputChange(m_aInput[Dummy], NextInput);

			bool SetMousePos = false;
			if(Dummy == g_Config.m_ClDummy)
			{
				if(g_Config.m_ClSubTickAiming)
					SetMousePos = true;
				if(m_aInput[Dummy].m_Hook == 0 && NextInput.m_Hook == 1)
				{
					m_HookAction = true;
					SetMousePos = true;
				}
				if(m_aInput[Dummy].m_Fire != NextInput.m_Fire && NextInput.m_Fire % 2 == 1)
				{
					m_FireAction = true;
					SetMousePos = true;
				}
				if(!m_HookAction && !m_FireAction)
					SetMousePos = true;
			}

			if(SetMousePos)
			{
				NextInput.m_TargetX = (int)Controls.m_aMousePos[Dummy].x;
				NextInput.m_TargetY = (int)Controls.m_aMousePos[Dummy].y;
			}
			else
			{
				NextInput.m_TargetX = m_aInput[Dummy].m_TargetX;
				NextInput.m_TargetY = m_aInput[Dummy].m_TargetY;
			}

			m_aInput[Dummy] = NextInput;
		}

		return NewInput;
	}

	void CSnowInput::ResetActions()
	{
		m_HookAction = false;
		m_FireAction = false;
	}

	int CSnowInput::PredictionTickOffset() const
	{
		return BcInputs::PredictionTicks(Amount());
	}

	bool CSnowInput::IsHookClient(const CGameClient &GameClient, int ClientId) const
	{
		if(!IsActive() || ClientId < 0 || ClientId >= MAX_CLIENTS || !GameClient.m_Snap.m_aCharacters[ClientId].m_Active)
			return false;

		const auto HasCoreHookInteraction = [](const CCharacterCore &Core) {
			return Core.m_HookState != HOOK_IDLE && Core.m_HookState != HOOK_RETRACTED;
		};
		const auto HasSnapHookInteraction = [](const CNetObj_Character &Char) {
			return Char.m_HookState != HOOK_IDLE && Char.m_HookState != HOOK_RETRACTED;
		};

		if(HasCoreHookInteraction(GameClient.m_aClients[ClientId].m_Predicted) ||
			HasCoreHookInteraction(GameClient.m_aClients[ClientId].m_PrevPredicted) ||
			HasSnapHookInteraction(GameClient.m_Snap.m_aCharacters[ClientId].m_Cur) ||
			HasSnapHookInteraction(GameClient.m_Snap.m_aCharacters[ClientId].m_Prev) ||
			GameClient.m_aClients[ClientId].m_Predicted.HookedPlayer() >= 0 ||
			GameClient.m_aClients[ClientId].m_PrevPredicted.HookedPlayer() >= 0 ||
			GameClient.m_Snap.m_aCharacters[ClientId].m_Cur.m_HookedPlayer >= 0 ||
			GameClient.m_Snap.m_aCharacters[ClientId].m_Prev.m_HookedPlayer >= 0)
			return true;

		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(i == ClientId || !GameClient.m_Snap.m_aCharacters[i].m_Active)
				continue;

			if(GameClient.m_aClients[i].m_Predicted.HookedPlayer() == ClientId ||
				GameClient.m_aClients[i].m_PrevPredicted.HookedPlayer() == ClientId ||
				GameClient.m_Snap.m_aCharacters[i].m_Cur.m_HookedPlayer == ClientId ||
				GameClient.m_Snap.m_aCharacters[i].m_Prev.m_HookedPlayer == ClientId)
				return true;
		}

		return false;
	}

	bool CSnowInput::UseHookLogic(const CGameClient &GameClient) const
	{
		if(!IsActive())
			return false;
		if(IsHookClient(GameClient, GameClient.m_Snap.m_LocalClientId))
			return true;
		if(GameClient.PredictDummy())
			return IsHookClient(GameClient, GameClient.m_aLocalIds[!g_Config.m_ClDummy]);
		return false;
	}

	bool CSnowInput::UpdateRenderHookLogic(const CGameClient &GameClient)
	{
		m_RenderHookLogic = UseHookLogic(GameClient);
		return m_RenderHookLogic;
	}

	bool CSnowInput::IsHookLinkedClient(const CGameClient &GameClient, int ClientId) const
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || !GameClient.m_Snap.m_aCharacters[ClientId].m_Active)
			return false;
		if(GameClient.IsFastInputLocalClient(ClientId))
			return true;

		const auto HooksPlayer = [&](int From, int To) {
			if(From < 0 || From >= MAX_CLIENTS || To < 0 || To >= MAX_CLIENTS || !GameClient.m_Snap.m_aCharacters[From].m_Active)
				return false;

			return GameClient.m_aClients[From].m_Predicted.HookedPlayer() == To ||
			       GameClient.m_aClients[From].m_PrevPredicted.HookedPlayer() == To ||
			       GameClient.m_Snap.m_aCharacters[From].m_Cur.m_HookedPlayer == To ||
			       GameClient.m_Snap.m_aCharacters[From].m_Prev.m_HookedPlayer == To;
		};

		const int aLocalIds[] = {GameClient.m_Snap.m_LocalClientId, GameClient.PredictDummy() ? GameClient.m_aLocalIds[!g_Config.m_ClDummy] : -1};
		return std::ranges::any_of(aLocalIds, [&](int LocalId) {
			return LocalId >= 0 && LocalId < MAX_CLIENTS && GameClient.m_Snap.m_aCharacters[LocalId].m_Active &&
			       (HooksPlayer(LocalId, ClientId) || HooksPlayer(ClientId, LocalId));
		});
	}

	float CSnowInput::HookAmount() const
	{
		if(g_Config.m_BcSnowInputHookAmountEnabled)
			return g_Config.m_BcSnowInputHookAmount / 20.0f;
		return Amount();
	}

	int CSnowInput::HookTickOffset() const
	{
		return BcInputs::PredictionTicks(HookAmount());
	}

	void CSnowInput::ApplyHookOffset(int &Tick, float &Intra) const
	{
		BcInputs::ApplyOffset(HookAmount(), Tick, Intra);
	}

}
