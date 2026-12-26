/* Copyright © 2026 BestProject Team */
#include <game/client/components/bestclient/local_kill_protection.h>

#include <gtest/gtest.h>

TEST(LocalKillProtection, KnownRaceSurvivesMissingTimer)
{
	CLocalKillProtectionState State;
	State.Observe(7, 3999, 1000, false);
	EXPECT_FALSE(State.Protected(3999, 3000));
	State.Observe(7, 4000, std::nullopt, false);
	EXPECT_TRUE(State.Protected(4000, 3000));
	State.Observe(7, 5000, std::nullopt, false);
	EXPECT_TRUE(State.Protected(5000, 3000));
	State.Observe(7, 5500, 5000, false);
	EXPECT_FALSE(State.Protected(5500, 3000));
}

TEST(LocalKillProtection, UnknownTimerUsesLifeAge)
{
	CLocalKillProtectionState State;
	State.Observe(7, 1000, std::nullopt, false);
	State.Observe(7, 3999, std::nullopt, false);
	EXPECT_FALSE(State.Protected(3999, 3000));
	EXPECT_TRUE(State.Protected(4000, 3000));
	State.Observe(7, 5000, 4500, false);
	EXPECT_FALSE(State.Protected(5000, 3000));
}

TEST(LocalKillProtection, EnabledDuringUnknownRunIsConservative)
{
	CLocalKillProtectionState State;
	State.Observe(7, 5000, std::nullopt, true);
	EXPECT_TRUE(State.Protected(5000, 3000));
	State.Observe(7, 5200, 5000, false);
	EXPECT_FALSE(State.Protected(5200, 3000));
}

TEST(LocalKillProtection, DeathAndNewLifeReset)
{
	CLocalKillProtectionState State;
	State.Observe(7, 5000, 1000, false);
	State.EndLife(7);
	State.Observe(7, 5010, std::nullopt, false);
	EXPECT_FALSE(State.Protected(5010, 3000));
	EXPECT_TRUE(State.Protected(8010, 3000));
}

TEST(LocalKillProtection, FinishIgnoresStaleRaceStart)
{
	CLocalKillProtectionState State;
	State.Observe(7, 5000, 1000, false);
	State.Finish(5000);
	State.Finish(5001);
	State.Observe(7, 5002, 1000, false);
	EXPECT_FALSE(State.Protected(5002, 3000));
	State.Observe(7, 5100, std::nullopt, false);
	EXPECT_FALSE(State.Protected(5100, 3000));
	State.Observe(7, 6000, 5990, false);
	EXPECT_FALSE(State.Protected(6000, 3000));
	EXPECT_TRUE(State.Protected(8990, 3000));
}

TEST(LocalKillProtection, MainAndDummyIndependent)
{
	CLocalKillProtectionState aStates[2];
	aStates[0].Observe(7, 5000, 1000, false);
	aStates[1].Observe(8, 5000, 4900, false);
	EXPECT_TRUE(aStates[0].Protected(5000, 3000));
	EXPECT_FALSE(aStates[1].Protected(5000, 3000));
	aStates[1].EndLife(8);
	EXPECT_TRUE(aStates[0].Protected(5000, 3000));
	aStates[1] = {};
	EXPECT_FALSE(aStates[1].Tracks(8));
}

TEST(LocalKillProtection, FreshDummyConnectionUsesKnownAge)
{
	CLocalKillProtectionState Main;
	Main.Observe(7, 5000, 1000, false);
	CLocalKillProtectionState Dummy;
	Dummy.Observe(8, 5000, std::nullopt, false);
	EXPECT_TRUE(Main.Protected(5001, 3000));
	EXPECT_FALSE(Dummy.Protected(5001, 3000));
	EXPECT_FALSE(Dummy.Protected(7999, 3000));
	EXPECT_TRUE(Dummy.Protected(8000, 3000));
}

TEST(LocalKillProtection, IdChangeAndTickReset)
{
	CLocalKillProtectionState State;
	State.Observe(7, 5000, 1000, false);
	State.Observe(8, 5001, 5000, false);
	EXPECT_FALSE(State.Protected(5001, 3000));
	State.Observe(8, 100, std::nullopt, false);
	EXPECT_TRUE(State.Protected(100, 3000));
	State.Observe(8, 101, 100, false);
	EXPECT_FALSE(State.Protected(101, 3000));
}

TEST(LocalKillProtection, SignedRaceStart)
{
	CLocalKillProtectionState State;
	State.Observe(7, 1000, -2500, false);
	EXPECT_TRUE(State.Protected(1000, 3000));
	State.Observe(7, 1001, std::nullopt, false);
	EXPECT_TRUE(State.Protected(1001, 3000));
}

TEST(LocalKillProtection, CopyMovesChecksEachTeeAgainstItsOwnRace)
{
	CLocalKillProtectionState aStates[2];
	aStates[0].Observe(7, 5000, 1000, false);
	aStates[1].Observe(8, 5000, 4900, false);
	EXPECT_FALSE(aStates[1].ProtectedForTarget(8, 5000, 3000, 4900, true, true));
	EXPECT_TRUE(aStates[0].ProtectedForTarget(7, 5000, 3000, std::nullopt, true, true));
	aStates[0].Observe(7, 8000, 7900, false);
	aStates[1].Observe(8, 8000, 4900, false);
	EXPECT_FALSE(aStates[0].ProtectedForTarget(7, 8000, 3000, 7900, true, true));
	EXPECT_TRUE(aStates[1].ProtectedForTarget(8, 8000, 3000, std::nullopt, true, true));
}

TEST(LocalKillProtection, InactiveTargetWithoutTimerUsesIndependentLifeAge)
{
	CLocalKillProtectionState State;
	State.Observe(7, 1000, std::nullopt, false);
	EXPECT_FALSE(State.ProtectedForTarget(7, 3999, 3000, std::nullopt, true, true));
	EXPECT_TRUE(State.ProtectedForTarget(7, 4000, 3000, std::nullopt, true, true));
	EXPECT_TRUE(State.ProtectedForTarget(8, 1000, 3000, std::nullopt, true, true));
	EXPECT_TRUE(State.ProtectedForTarget(7, 1000, 3000, std::nullopt, true, false));
	EXPECT_FALSE(State.ProtectedForTarget(7, 4000, 3000, std::nullopt, false, true));
}

TEST(LocalKillProtection, TargetKeepsKnownRaceWhenRaceInfoIsTemporarilyMissing)
{
	CLocalKillProtectionState State;
	State.Observe(7, 4000, 1000, false);
	EXPECT_TRUE(State.ProtectedForTarget(7, 4000, 3000, std::nullopt, false, true));
	EXPECT_FALSE(State.ProtectedForTarget(8, 4000, 3000, std::nullopt, false, true));
}
