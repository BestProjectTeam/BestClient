#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_NOVA_INPUT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_NOVA_INPUT_H

namespace NovaInput
{
	bool PredictionSystemEnabled();
	bool Others();
	float OffsetTicks();
	void ApplyOffset(float OffsetTicks, int &Tick, float &Intra);
}

#endif
