/* Copyright © 2026 BestProject Team */
#include "inputs.h"

#include "nova_input.h"

#include <base/math.h>
#include <base/time.h>

#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace
{
	float FastModeOffsetTicks()
	{
		if(g_Config.m_BcInputs != BC_INPUTS_FAST || g_Config.m_TcFastInputAmount <= 0)
			return 0.0f;
		return g_Config.m_TcFastInputAmount / 20.0f;
	}

	float BestModeOffsetTicks()
	{
		if(g_Config.m_BcInputs != BC_INPUTS_BEST || g_Config.m_BcBestInputAmount <= 0)
			return 0.0f;

		float Offset = g_Config.m_BcBestInputAmount / 100.0f;

		if(g_Config.m_BcBestInputSmoothing > 0)
			Offset *= 1.0f - (g_Config.m_BcBestInputSmoothing / 200.0f);

		if(g_Config.m_BcBestInputLatencyComp > 0)
			Offset *= 1.0f + (g_Config.m_BcBestInputLatencyComp / 100.0f);

		return Offset;
	}

	float SaikoModeOffsetTicks()
	{
		if(g_Config.m_BcInputs != BC_INPUTS_SAIKO || g_Config.m_BcSaikoInputAmount <= 0)
			return 0.0f;
		return g_Config.m_BcSaikoInputAmount / 100.0f;
	}

	float DeltaModeOffsetTicks()
	{
		if(g_Config.m_BcInputs != BC_INPUTS_DELTA || g_Config.m_BcDeltaInputAmount <= 0)
			return 0.0f;
		return g_Config.m_BcDeltaInputAmount / 100.0f;
	}

	float FModeOffsetTicks()
	{
		if(g_Config.m_BcInputs != BC_INPUTS_F || g_Config.m_BcFInputAmount <= 0)
			return 0.0f;
		return g_Config.m_BcFInputAmount / 1000.0f;
	}
} // namespace

float BcInputs::EffectiveOffsetTicks()
{
	switch(g_Config.m_BcInputs)
	{
	case BC_INPUTS_FAST: return FastModeOffsetTicks();
	case BC_INPUTS_BEST: return BestModeOffsetTicks();
	case BC_INPUTS_SAIKO: return SaikoModeOffsetTicks();
	case BC_INPUTS_DELTA: return DeltaModeOffsetTicks();
	case BC_INPUTS_F: return FModeOffsetTicks();
	case BC_INPUTS_NOVA: return NovaInput::OffsetTicks();
	default: return 0.0f;
	}
}

int BcInputs::PredictionTicks(float OffsetTicks)
{
	if(OffsetTicks <= 0.0f)
		return 0;
	return (int)std::ceil(OffsetTicks);
}

int BcInputs::PredictionTicksOthers(float OffsetTicks)
{
	return PredictionTicks(OffsetTicks);
}

void BcInputs::ApplyOffset(float OffsetTicks, int &Tick, float &Intra)
{
	if(g_Config.m_BcInputs == BC_INPUTS_NOVA)
	{
		NovaInput::ApplyOffset(OffsetTicks, Tick, Intra);
		return;
	}

	if(OffsetTicks <= 0.0f)
		return;

	const int WholeTicks = (int)OffsetTicks;
	const float OffsetIntra = OffsetTicks - WholeTicks;

	const float CombinedIntra = Intra + OffsetIntra;
	const int CarryOverTicks = (int)CombinedIntra;

	Tick += WholeTicks + CarryOverTicks;
	Intra = CombinedIntra - CarryOverTicks;
}

bool BcInputs::HasInputChange(const CNetObj_PlayerInput &Previous, const CNetObj_PlayerInput &Current)
{
	return Previous.m_Direction != Current.m_Direction ||
	       Previous.m_Hook != Current.m_Hook ||
	       Previous.m_Fire != Current.m_Fire ||
	       Previous.m_Jump != Current.m_Jump ||
	       Previous.m_NextWeapon != Current.m_NextWeapon ||
	       Previous.m_PrevWeapon != Current.m_PrevWeapon ||
	       Previous.m_WantedWeapon != Current.m_WantedWeapon;
}

bool BcInputs::TryGetPredPos(const CGameClient &GameClient, int ClientId, int Tick, float Intra, int MaxTick, vec2 &OutPos)
{
	if(Tick <= 0 || Tick > MaxTick)
		return false;

	const auto &Data = GameClient.m_aClients[ClientId];
	const int PrevIndex = (Tick - 1) % std::size(Data.m_aPredTick);
	const int Index = Tick % std::size(Data.m_aPredTick);
	if(Data.m_aPredTick[PrevIndex] != Tick - 1 || Data.m_aPredTick[Index] != Tick)
		return false;

	OutPos = mix(Data.m_aPredPos[PrevIndex], Data.m_aPredPos[Index], Intra);
	return true;
}

float BcInputs::BestInterpolationAmount(float Fraction, float DeltaLength, bool Enable)
{
	if(!Enable)
		return Fraction;

	const float T = std::clamp(Fraction, 0.0f, 1.0f);
	const float T2 = T * T;
	const float CubicT = 3.0f * T2 - 2.0f * T2 * T;
	switch(std::clamp(g_Config.m_BcBestInputInterpolation, 1, 3))
	{
	case 2:
		return CubicT;
	case 3:
		return mix(T, CubicT, std::clamp(DeltaLength / 1000.0f, 0.0f, 1.0f));
	default:
		return T;
	}
}

vec2 BcInputs::BestInterpolate(vec2 PrevPos, vec2 CurPos, float Fraction, bool Enable)
{
	return mix(PrevPos, CurPos, BestInterpolationAmount(Fraction, length(CurPos - PrevPos), Enable));
}

float BcInputs::BestInterpolate(float PrevPos, float CurPos, float Fraction, bool Enable)
{
	return mix(PrevPos, CurPos, BestInterpolationAmount(Fraction, absolute(CurPos - PrevPos), Enable));
}

bool BcInputs::FastOthers()
{
	return g_Config.m_BcInputs == BC_INPUTS_FAST && g_Config.m_TcFastInputOthers != 0;
}

bool BcInputs::BestOthers()
{
	return g_Config.m_BcInputs == BC_INPUTS_BEST && g_Config.m_BcBestInputOthers != 0;
}

bool BcInputs::SaikoOthers()
{
	return g_Config.m_BcInputs == BC_INPUTS_SAIKO && g_Config.m_BcSaikoInputOthers != 0;
}

bool BcInputs::DeltaOthers()
{
	return g_Config.m_BcInputs == BC_INPUTS_DELTA && g_Config.m_BcDeltaInputOthers != 0;
}

bool BcInputs::FOthers()
{
	return g_Config.m_BcInputs == BC_INPUTS_F && g_Config.m_BcFInputOthers != 0;
}

bool BcInputs::CloudOthers()
{
	return g_Config.m_BcInputs == BC_INPUTS_CLOUD && g_Config.m_BcCloudInputOthers != 0;
}

bool BcInputs::AnyOthers()
{
	return FastOthers() || BestOthers() || SaikoOthers() || DeltaOthers() || FOthers() || CloudOthers() || NovaInput::Others();
}

bool BcInputs::ImmediateOthers()
{
	return BestOthers() || SaikoOthers() || DeltaOthers() || NovaInput::Others();
}

void CGameClient::ApplySnowRenderOffset(bool Local, bool HookLogic, bool HookLinked, int &Tick, float &Intra) const
{
	if(HookLogic && (Local || HookLinked || m_SnowInput.Others()))
		m_SnowInput.ApplyHookOffset(Tick, Intra);
	else if(Local)
		BcInputs::ApplyOffset(m_SnowInput.Amount(), Tick, Intra);
	else if(m_SnowInput.Others())
		Tick += m_SnowInput.PredictionTickOffset();
}

vec2 CGameClient::GetMeowClientFastPos(int ClientId)
{
	if(m_MeowInput.IsActive())
		return GetMeowClientSmoothPos(ClientId);

	const int BaseTick = Client()->PredGameTick(g_Config.m_ClDummy);
	int Tick = BaseTick;
	float Intra = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	vec2 Pos = mix(m_aClients[ClientId].m_PrevPredicted.m_Pos, m_aClients[ClientId].m_Predicted.m_Pos, Intra);
	const bool Local = IsFastInputLocalClient(ClientId);
	if(m_NextInput.IsActive())
	{
		const int ExtraTicks = Local ? m_NextInput.SelfTickOffset() : m_NextInput.OthersTickOffset();
		if(Local || ExtraTicks > 0)
		{
			BcInputs::ApplyOffset(m_NextInput.Amount(), Tick, Intra);
			BcInputs::TryGetPredPos(*this, ClientId, Tick, Intra, BaseTick + ExtraTicks, Pos);
		}
	}
	else
	{
		const bool HookLogic = m_SnowInput.RenderHookLogic();
		const bool HookLinked = !Local && HookLogic && m_SnowInput.IsHookLinkedClient(*this, ClientId);
		if(Local || HookLinked || m_SnowInput.Others())
		{
			ApplySnowRenderOffset(Local, HookLogic, HookLinked, Tick, Intra);
			BcInputs::TryGetPredPos(*this, ClientId, Tick, Intra, BaseTick + MeowClientSelfTicks(HookLogic), Pos);
		}
	}
	return Pos;
}

vec2 CGameClient::GetMeowClientSmoothPos(int ClientId)
{
	const bool Local = IsFastInputLocalClient(ClientId);
	const bool NextMode = m_NextInput.IsActive();
	if(!Local && m_NextInput.Others())
		return GetMeowClientFastPos(ClientId);

	const bool HookLogic = m_SnowInput.RenderHookLogic();
	const bool HookLinked = !Local && HookLogic && m_SnowInput.IsHookLinkedClient(*this, ClientId);
	const int BaseTick = Client()->PredGameTick(g_Config.m_ClDummy);
	const int ExtraTicks = !Local && NextMode ? 0 : MeowClientSelfTicks(HookLogic);
	const int MaxTick = BaseTick + ExtraTicks;

	int Tick = BaseTick;
	float Intra = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	const auto &Data = m_aClients[ClientId];
	vec2 Pos = mix(Data.m_PrevPredicted.m_Pos, Data.m_Predicted.m_Pos, Intra);
	const bool MeowMode = m_MeowInput.IsActive();
	if(MeowMode)
	{
		m_MeowInput.ApplyOffset(*this, ClientId, Tick, Intra);
		m_MeowInput.TryGetPredPos(*this, ClientId, Tick, Intra, Pos);
	}

	const int64_t Now = time_get();
	for(int Axis = 0; Axis < 2; ++Axis)
	{
		const int64_t Length = std::clamp(Data.m_aSmoothLen[Axis], (int64_t)1, time_freq());
		const int64_t TimePassed = Now - Data.m_aSmoothStart[Axis];
		if(!in_range(TimePassed, (int64_t)0, Length - 1))
			continue;

		const float MixAmount = 1.0f - std::pow(1.0f - TimePassed / (float)Length, 1.2f);
		Client()->GetSmoothTick(&Tick, &Intra, MixAmount);

		vec2 SmoothPos;
		if(MeowMode)
		{
			m_MeowInput.ApplyOffset(*this, ClientId, Tick, Intra);
			if(m_MeowInput.TryGetPredPos(*this, ClientId, Tick, Intra, SmoothPos))
				Pos[Axis] = SmoothPos[Axis];
		}
		else
		{
			if(!NextMode)
				ApplySnowRenderOffset(Local, HookLogic, HookLinked, Tick, Intra);
			if(BcInputs::TryGetPredPos(*this, ClientId, Tick, Intra, MaxTick, SmoothPos))
				Pos[Axis] = SmoothPos[Axis];
		}
	}
	return Pos;
}

vec2 CGameClient::GetMeowClientFreezePos(int ClientId)
{
	const bool Local = IsFastInputLocalClient(ClientId);
	if(!Local && m_NextInput.Others())
		return GetMeowClientFastPos(ClientId);

	const CCharacter *pChar = m_PredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
	const CCharacter *pExtraChar = m_ExtraPredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
	float MixAmount = 1.0f;
	if(g_Config.m_TcRemoveAnti && pChar && pExtraChar && pChar->m_FreezeTime > 0)
	{
		const int AdjustTicks = std::clamp(pChar->m_FreezeAccumulation - std::max(pExtraChar->m_AliveAccumulation, 0), 0, pChar->m_FreezeTime);
		if(AdjustTicks > 0)
			MixAmount = 1.0f - AdjustTicks / (float)g_Config.m_TcUnfreezeLagDelayTicks;
	}

	const auto &Data = m_aClients[ClientId];
	const float PredIntra = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	const int PredTick = Client()->PredGameTick(g_Config.m_ClDummy);
	vec2 Pos = mix(Data.m_PrevPredicted.m_Pos, Data.m_Predicted.m_Pos, PredIntra);

	int Tick;
	float Intra;
	Client()->GetSmoothFreezeTick(&Tick, &Intra, MixAmount);
	m_SmoothTick = Tick;
	m_SmoothIntraTick = Intra;
	if(m_NextInput.IsActive())
	{
		if(Local)
			BcInputs::ApplyOffset(m_NextInput.Amount(), Tick, Intra);
		BcInputs::TryGetPredPos(*this, ClientId, Tick, Intra, PredTick + (Local ? m_NextInput.SelfTickOffset() : 0), Pos);
		return Pos;
	}

	if(m_SnowInput.IsActive())
	{
		const bool HookLogic = m_SnowInput.RenderHookLogic();
		const bool HookLinked = !Local && HookLogic && m_SnowInput.IsHookLinkedClient(*this, ClientId);
		ApplySnowRenderOffset(Local, HookLogic, HookLinked, Tick, Intra);
		BcInputs::TryGetPredPos(*this, ClientId, Tick, Intra, PredTick + MeowClientSelfTicks(HookLogic), Pos);
		return Pos;
	}

	m_MeowInput.ApplyOffset(*this, ClientId, Tick, Intra);
	vec2 FreezePos;
	if(!m_MeowInput.TryGetPredPos(*this, ClientId, Tick, Intra, FreezePos))
		return Pos;

	const int64_t Now = time_get();
	for(int Axis = 0; Axis < 2; ++Axis)
	{
		const int64_t Length = std::clamp(Data.m_aSmoothLen[Axis], (int64_t)1, time_freq());
		const int64_t TimePassed = Now - Data.m_aSmoothStart[Axis];
		if(in_range(TimePassed, (int64_t)0, Length - 1))
			Pos[Axis] = FreezePos[Axis];
	}
	return Pos;
}
