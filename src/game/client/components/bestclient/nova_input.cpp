#include "nova_input.h"

#include <engine/shared/config.h>

#include <algorithm>
#include <cmath>

namespace NovaInput
{
	bool PredictionSystemEnabled()
	{
		return g_Config.m_BcInputs == BC_INPUTS_NOVA && g_Config.m_BcNovaInputPredictionSystem != 0;
	}

	bool Others()
	{
		return g_Config.m_BcInputs == BC_INPUTS_NOVA && g_Config.m_BcNovaInputOthers != 0;
	}

	float OffsetTicks()
	{
		return std::clamp(g_Config.m_BcNovaInputAmount, 0, 500) / 100.0f;
	}

	static float Fraction(float T)
	{
		if(!std::isfinite(T))
			return 0.0f;
		T = std::clamp(T, 0.0f, 1.0f);
		if(!PredictionSystemEnabled())
			return T;
		return std::clamp(T + 0.15f * std::sin(3.14159265358979323846f * T), 0.0f, 1.0f);
	}

	void ApplyOffset(float OffsetTicks, int &Tick, float &Intra)
	{
		if(OffsetTicks > 0.0f && std::isfinite(Intra))
		{
			const float Combined = Intra + OffsetTicks;
			const int WholeTicks = static_cast<int>(Combined);
			Tick += WholeTicks;
			Intra = Combined - WholeTicks;
		}
		Intra = Fraction(Intra);
	}
}
