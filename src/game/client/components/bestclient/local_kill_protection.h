/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_LOCAL_KILL_PROTECTION_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_LOCAL_KILL_PROTECTION_H

#include <cstdint>
#include <optional>

class CLocalKillProtectionState
{
	int m_ClientId = -1;
	int64_t m_LastTick = -1;
	std::optional<int64_t> m_AliveSince;
	std::optional<int64_t> m_RaceStart;
	std::optional<int64_t> m_FinishedRaceStart;
	bool m_UnknownAge = false;

public:
	bool Tracks(int ClientId) const { return m_ClientId == ClientId; }
	bool HasRaceStart() const { return m_RaceStart.has_value(); }

	void EndLife(int ClientId)
	{
		*this = {};
		m_ClientId = ClientId;
	}

	void Observe(int ClientId, int64_t Tick, std::optional<int64_t> RaceStart, bool UnknownAge)
	{
		if(!Tracks(ClientId) || Tick < m_LastTick)
		{
			UnknownAge |= Tick < m_LastTick;
			EndLife(ClientId);
		}
		m_LastTick = Tick;
		if(!m_AliveSince)
		{
			m_AliveSince = Tick;
			m_UnknownAge = UnknownAge;
		}
		if(RaceStart && RaceStart != m_FinishedRaceStart && *RaceStart <= Tick)
		{
			m_RaceStart = RaceStart;
			m_FinishedRaceStart.reset();
			m_UnknownAge = false;
		}
	}

	void Finish(int64_t Tick)
	{
		if(m_RaceStart)
			m_FinishedRaceStart = m_RaceStart;
		m_RaceStart.reset();
		m_AliveSince = Tick;
		m_UnknownAge = false;
	}

	bool Protected(int64_t Tick, int64_t Threshold) const
	{
		if(m_RaceStart)
			return Tick - *m_RaceStart >= Threshold;
		return m_UnknownAge || !m_AliveSince || Tick - *m_AliveSince >= Threshold;
	}

	bool ProtectedForTarget(int ClientId, int64_t Tick, int64_t Threshold, std::optional<int64_t> RaceStart, bool RaceServer, bool TrackingEnabled) const
	{
		if(RaceStart)
			return Tick - *RaceStart >= Threshold;
		if(!RaceServer && !(Tracks(ClientId) && HasRaceStart()))
			return false;
		return !TrackingEnabled || !Tracks(ClientId) || Protected(Tick, Threshold);
	}
};

#endif // GAME_CLIENT_COMPONENTS_BESTCLIENT_LOCAL_KILL_PROTECTION_H
