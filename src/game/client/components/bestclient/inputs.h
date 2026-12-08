/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_INPUTS_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_INPUTS_H

#include <base/vmath.h>

class CGameClient;
struct CNetObj_PlayerInput;

namespace BcInputs
{
	float EffectiveOffsetTicks();

	int PredictionTicks(float OffsetTicks);
	int PredictionTicksOthers(float OffsetTicks);

	void ApplyOffset(float OffsetTicks, int &Tick, float &Intra);
	bool HasInputChange(const CNetObj_PlayerInput &Previous, const CNetObj_PlayerInput &Current);
	bool TryGetPredPos(const CGameClient &GameClient, int ClientId, int Tick, float Intra, int MaxTick, vec2 &OutPos);

	float BestInterpolationAmount(float Fraction, float DeltaLength, bool Enable);
	vec2 BestInterpolate(vec2 PrevPos, vec2 CurPos, float Fraction, bool Enable);
	float BestInterpolate(float PrevPos, float CurPos, float Fraction, bool Enable);

	bool FastOthers();
	bool BestOthers();
	bool SaikoOthers();
	bool DeltaOthers();
	bool FOthers();
	bool CloudOthers();
	bool AnyOthers();
	bool ImmediateOthers();
} // namespace BcInputs

#endif
