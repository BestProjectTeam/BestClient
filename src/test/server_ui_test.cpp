#include <game/server/bestclient/server_ui_demo.h>
#include <game/server_ui.h>

#include <gtest/gtest.h>

#include <array>
#include <random>
#include <string>

using namespace ServerUi;
namespace
{
	SDocument Example()
	{
		SDocument D{};
		D.m_aPages[D.m_NumPages++] = {1, D.AddText("Café")};
		D.m_aPages[D.m_NumPages++] = {2, D.AddText("Page two")};
		D.m_aItems[D.m_NumItems++] = {1, 1, D.AddText("Section"), EKind::SECTION, 0, 0};
		D.m_aItems[D.m_NumItems++] = {2, 1, D.AddText("Change"), EKind::BUTTON, INDENT, 0};
		D.m_aItems[D.m_NumItems++] = {3, 1, D.AddText("Check"), EKind::CHECKBOX, INDENT, 0};
		D.m_aItems[D.m_NumItems++] = {4, 1, D.AddText("Progress"), EKind::PROGRESS, INDENT, 10};
		D.m_aItems[D.m_NumItems++] = {5, 1, 0, EKind::SEPARATOR, 0, 0};
		D.m_aItems[D.m_NumItems++] = {6, 2, D.AddText("Café"), EKind::LABEL, EMPHASIS, 0};
		return D;
	}
	TNonce Nonce()
	{
		TNonce N{};
		N[0] = 1;
		return N;
	}
}
TEST(ServerUi, CanonicalVarint)
{
	for(uint32_t Value : {0u, 1u, 127u, 128u, 16383u, 16384u, 0x7fffffffu, 0xffffffffu})
	{
		std::array<uint8_t, 5> aBuf{};
		CWriter W(aBuf);
		W.Var(Value);
		ASSERT_FALSE(W.Error());
		CReader R(W.Data());
		EXPECT_EQ(R.Var(), Value);
		EXPECT_TRUE(R.Done());
	}
	for(const auto &Bad : {std::array<uint8_t, 5>{0x80, 0, 0, 0, 0}, std::array<uint8_t, 5>{0xff, 0xff, 0xff, 0xff, 0x10}, std::array<uint8_t, 5>{0x80, 0x80, 0x80, 0x80, 0x80}})
	{
		CReader R(Bad);
		R.Var();
		EXPECT_TRUE(R.Error());
	}
}
TEST(ServerUi, TextAndLimits)
{
	EXPECT_TRUE(ValidText("Русский 中文 ☀", 128));
	EXPECT_FALSE(ValidText("a\n", 128));
	EXPECT_FALSE(ValidText(std::string_view("a\0b", 3), 128));
	EXPECT_FALSE(ValidText("\xc0\x80", 128));
	EXPECT_FALSE(ValidText("\xed\xa0\x80", 128));
	EXPECT_FALSE(ValidText("\xe2\x80\xae", 128));
	EXPECT_FALSE(ValidText("\xf4\x90\x80\x80", 128));
	EXPECT_FALSE(ValidText(std::string(129, 'x'), 128));
	EXPECT_TRUE(ValidText(std::string(128, 'x'), 128));
	SDocument D{};
	for(int i = 0; i < 31; ++i)
	{
		std::string Text(128, 'a');
		Text[0] = static_cast<char>('!' + i);
		ASSERT_NE(D.AddText(Text), 0);
	}
	EXPECT_EQ(D.m_PoolSize, 3999);
	EXPECT_EQ(D.AddText(std::string(97, 'z')), 0);
	EXPECT_NE(D.AddText(std::string(96, 'z')), 0);
	EXPECT_EQ(D.m_PoolSize, MAX_POOL);
	EXPECT_EQ(D.AddText("overflow"), 0);
}
TEST(ServerUi, FullRoundTripAndExactEnd)
{
	const SDocument Original = Example();
	ASSERT_TRUE(Original.Valid());
	std::array<uint8_t, MAX_DOCUMENT> aEncoded{}, aRoundTrip{};
	CWriter W(aEncoded);
	ASSERT_TRUE(EncodeFull(Original, W));
	SDocument Out{};
	ASSERT_TRUE(DecodeFull(W.Data(), Out));
	EXPECT_EQ(Out.m_NumStrings, Original.m_NumStrings);
	EXPECT_STREQ(Out.Text(1), "Café");
	CWriter RoundTrip(aRoundTrip);
	ASSERT_TRUE(EncodeFull(Out, RoundTrip));
	ASSERT_EQ(W.Data().size(), RoundTrip.Data().size());
	EXPECT_TRUE(std::equal(W.Data().begin(), W.Data().end(), RoundTrip.Data().begin()));
	for(size_t Size = 0; Size < W.Data().size(); ++Size)
		EXPECT_FALSE(DecodeFull(W.Data().first(Size), Out));
	EXPECT_FALSE(DecodeFull(TBytes(aEncoded.data(), W.Data().size() + 1), Out));
	EXPECT_EQ(Out.m_NumItems, Original.m_NumItems); // failed decode never replaces active state
	SDocument Bad = Original;
	Bad.m_aItems[1].m_Id = Bad.m_aItems[0].m_Id;
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_aItems[0].m_Flags = INDENT;
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_aItems[3].m_Value = 101;
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_aItems[2].m_Value = 2;
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_aItems[1].m_Kind = static_cast<EKind>(255);
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_aPages[1].m_Id = 1;
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_aItems[1].m_Page = 99;
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_aItems[2].m_Text = 0;
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_NumItems = 33;
	EXPECT_FALSE(Bad.Valid());
	Bad = Original;
	Bad.m_NumPages = 3;
	EXPECT_FALSE(Bad.Valid());
}
TEST(ServerUi, DeltaAndActions)
{
	const SDocument Base = Example();
	auto Next = Base;
	Next.m_aItems[3].m_Value = 30;
	Next.m_aItems[1].m_Flags |= DISABLED;
	Next.m_aItems[2].m_Value = 1;
	std::array<uint8_t, MAX_DOCUMENT> aEncoded{};
	CWriter W(aEncoded);
	ASSERT_TRUE(EncodeDelta(Base, Next, W));
	EXPECT_LE(W.Data().size(), 12u);
	SDocument Out{};
	ASSERT_TRUE(DecodeDelta(W.Data(), Base, Out));
	EXPECT_EQ(Out.m_aItems[3].m_Value, 30);
	EXPECT_TRUE(Out.m_aItems[1].m_Flags & DISABLED);
	EXPECT_EQ(Out.m_aItems[2].m_Value, 1);
	for(size_t Size = 0; Size < W.Data().size(); ++Size)
		EXPECT_FALSE(DecodeDelta(W.Data().first(Size), Base, Out));
	const std::array<uint8_t, 7> aDuplicate{2, 4, 1, 20, 4, 1, 30};
	EXPECT_FALSE(DecodeDelta(aDuplicate, Base, Out));
	const std::array<uint8_t, 4> aWrongKind{1, 2, 1, 1};
	EXPECT_FALSE(DecodeDelta(aWrongKind, Base, Out));
	const std::array<uint8_t, 4> aOverflow{1, 4, 1, 101};
	EXPECT_FALSE(DecodeDelta(aOverflow, Base, Out));
	Next.m_aItems[1].m_Text = 1;
	CWriter Changed(aEncoded);
	EXPECT_FALSE(EncodeDelta(Base, Next, Changed));
	SAction A{Nonce(), 1, 1, 1, 2, 0};
	EXPECT_TRUE(AllowedAction(Base, A));
	EXPECT_FALSE(AllowedAction(Out, A));
	A.m_Item = 3;
	A.m_Value = 1;
	EXPECT_TRUE(AllowedAction(Base, A));
	EXPECT_FALSE(AllowedAction(Out, A));
	A.m_Page = 2;
	EXPECT_FALSE(AllowedAction(Base, A));
	CWriter Action(aEncoded);
	ASSERT_TRUE(EncodeAction(A, Action));
	CReader R(Action.Data());
	SAction Parsed{};
	ASSERT_TRUE(DecodeAction(R, Parsed));
	EXPECT_EQ(Parsed.m_Nonce, A.m_Nonce);
	EXPECT_EQ(Parsed.m_Item, A.m_Item);
	CReader Trailing(TBytes(aEncoded.data(), Action.Data().size() + 1));
	EXPECT_FALSE(DecodeAction(Trailing, Parsed));
}
TEST(ServerUi, AtomicStagingAndEpoch)
{
	SClientSession S{};
	S.m_Nonce = Nonce();
	std::array<uint8_t, MAX_DOCUMENT> aEncoded{};
	CWriter W(aEncoded);
	ASSERT_TRUE(EncodeFull(Example(), W));
	const uint32_t Size = W.Data().size();
	ASSERT_TRUE(S.Begin(1000, 1, 0, Size));
	EXPECT_FALSE(S.Begin(1100, 2, 0, Size));
	EXPECT_EQ(S.m_Stage.m_Deadline, 3000u);
	ASSERT_TRUE(S.Part(1, 0, W.Data().first(Size / 2)));
	EXPECT_FALSE(S.Commit(1200, 1));
	EXPECT_EQ(S.m_Revision, 0u);
	ASSERT_TRUE(S.Begin(1300, 2, 0, Size));
	ASSERT_TRUE(S.Part(2, 0, W.Data()));
	ASSERT_TRUE(S.Commit(1400, 2));
	EXPECT_EQ(S.m_Revision, 2u);
	const uint64_t Epoch = S.m_Epoch;
	EXPECT_FALSE(S.Begin(2000, 3, 1, Size));
	EXPECT_FALSE(S.Begin(2000, 2, 0, Size));
	EXPECT_FALSE(S.Begin(2000, 3, 0, MAX_DOCUMENT + 1));
	ASSERT_TRUE(S.Begin(2000, 3, 0, Size));
	EXPECT_FALSE(S.Part(3, 1, W.Data()));
	EXPECT_FALSE(S.Commit(2001, 3));
	EXPECT_EQ(S.m_Revision, 2u);
	EXPECT_EQ(S.m_Epoch, Epoch);
	ASSERT_TRUE(S.Begin(2300, 4, 0, Size));
	ASSERT_TRUE(S.Part(4, 0, W.Data()));
	EXPECT_FALSE(S.Commit(4300, 4));
	EXPECT_EQ(S.m_Revision, 2u);
	EXPECT_FALSE(S.Begin(4301, 4, 0, Size)); // expired revision cannot be replayed to extend staging
	auto Next = Example();
	Next.m_aItems[3].m_Value = 90;
	std::array<uint8_t, MAX_DOCUMENT> aDelta{};
	CWriter Delta(aDelta);
	ASSERT_TRUE(EncodeDelta(S.m_Active, Next, Delta));
	ASSERT_TRUE(S.Begin(4400, 5, 2, Delta.Data().size()));
	ASSERT_TRUE(S.Part(5, 0, Delta.Data()));
	ASSERT_TRUE(S.Commit(4401, 5));
	EXPECT_EQ(S.m_Active.m_aItems[3].m_Value, 90);
	EXPECT_GT(S.m_Epoch, Epoch);
	ASSERT_TRUE(S.Begin(5000, 6, 0, MAX_DOCUMENT));
	const std::array<uint8_t, MAX_PAYLOAD - 49> aTooLargePart{};
	EXPECT_FALSE(S.Part(6, 0, aTooLargePart));
	EXPECT_EQ(S.m_Revision, 5u);
	S.Disable();
	EXPECT_FALSE(S.Enabled());
	EXPECT_EQ(S.m_Active.m_NumItems, 0);
	EXPECT_FALSE(S.Begin(5000, 6, 0, Size));
	EXPECT_EQ(S.m_Stage.m_Revision, 0u);
	S.Reset();
	EXPECT_FALSE(S.Offered());
	EXPECT_GT(S.m_Epoch, Epoch);
}
TEST(ServerUi, Quotas)
{
	SQuota Q{};
	for(int i = 0; i < 16; ++i)
		EXPECT_TRUE(Q.Take(1000, 64, 16));
	EXPECT_FALSE(Q.Take(1000, 64, 16));
	EXPECT_FALSE(Q.Take(1015, 64, 16));
	EXPECT_TRUE(Q.Take(1016, 64, 16));
	EXPECT_FALSE(Q.Take(1016, 64, 16));
	EXPECT_TRUE(Q.Take(UINT64_MAX, 64, 16));
	SClientSession S{};
	for(int i = 0; i < 16; ++i)
		EXPECT_TRUE(S.MayReceive(1000, MAX_PAYLOAD - 17));
	EXPECT_FALSE(S.MayReceive(1000, 1));
	EXPECT_FALSE(S.MayReceive(2000, MAX_PAYLOAD - 16));
	EXPECT_TRUE(S.MayReceive(2000, MAX_PAYLOAD - 17));
}
TEST(ServerUi, StaleClicksAndPhysicalConnections)
{
	SClientSession Main{}, Dummy{};
	Main.m_Nonce = Nonce();
	Dummy.m_Nonce = Nonce();
	Dummy.m_Nonce[1] = 2;
	Main.m_Active = Example();
	Dummy.m_Active = Example();
	Main.m_Revision = Dummy.m_Revision = 1;
	SAction Action{};
	const uint64_t Epoch = Main.m_Epoch;
	ASSERT_TRUE(Main.BuildAction(1000, Epoch, 1, 1, 2, 0, Action));
	EXPECT_EQ(Action.m_Nonce, Main.m_Nonce);
	EXPECT_EQ(Action.m_Sequence, 1u);
	ASSERT_TRUE(Dummy.BuildAction(1000, Dummy.m_Epoch, 1, 1, 2, 0, Action));
	EXPECT_EQ(Action.m_Nonce, Dummy.m_Nonce);
	EXPECT_EQ(Action.m_Sequence, 1u);
	Main.m_Revision = 2;
	++Main.m_Epoch;
	EXPECT_FALSE(Main.BuildAction(1300, Epoch, 1, 1, 2, 0, Action));
	EXPECT_FALSE(Main.BuildAction(1300, Main.m_Epoch, 1, 1, 2, 0, Action));
	EXPECT_FALSE(Main.BuildAction(1300, Main.m_Epoch, 2, 2, 2, 0, Action));
	Main.Disable();
	EXPECT_FALSE(Main.BuildAction(1400, Main.m_Epoch, 2, 1, 2, 0, Action));
	EXPECT_TRUE(Dummy.Enabled());
}
TEST(ServerUi, ServerActionDedupAndAuthorization)
{
	SDemoSession S{};
	S.m_Nonce = Nonce();
	S.m_Revision = 1;
	S.m_Capable = true;
	uint8_t Counter = 0;
	bool Hint = true;
	SAction A{S.m_Nonce, 1, 1, 1, 4, 0};
	ASSERT_TRUE(S.PrepareAction(A, 1000, Counter, Hint));
	EXPECT_EQ(Counter, 10);
	EXPECT_EQ(S.m_Counter, 0); // publication is separate
	S.m_Counter = Counter;
	S.m_Revision = 2;
	EXPECT_FALSE(S.PrepareAction(A, 1250, Counter, Hint)); // stale rev
	A.m_Revision = 2;
	EXPECT_FALSE(S.PrepareAction(A, 1250, Counter, Hint)); // duplicate seq
	A.m_Sequence = 2;
	A.m_Nonce[2] = 9;
	EXPECT_FALSE(S.PrepareAction(A, 1250, Counter, Hint)); // wrong generation
	A.m_Nonce = S.m_Nonce;
	A.m_Page = 2;
	EXPECT_FALSE(S.PrepareAction(A, 1250, Counter, Hint)); // wrong page
	A.m_Sequence = 3;
	A.m_Page = 1;
	A.m_Item = 3;
	EXPECT_FALSE(S.PrepareAction(A, 1500, Counter, Hint)); // progress isn't a button
	A.m_Sequence = 4;
	A.m_Item = 4;
	ASSERT_TRUE(S.PrepareAction(A, 1750, Counter, Hint));
	EXPECT_EQ(Counter, 20);
	S.m_Counter = 100;
	A.m_Sequence = 5;
	EXPECT_FALSE(S.PrepareAction(A, 2000, Counter, Hint)); // disabled at 100
	S.Reset(true);
	EXPECT_TRUE(S.m_Capable);
	EXPECT_FALSE(ValidNonce(S.m_Nonce));
	EXPECT_FALSE(S.PrepareAction(A, 2500, Counter, Hint));
}
TEST(ServerUi, WorstCaseDocumentAndChunkBudget)
{
	SDocument D{};
	D.m_aPages[D.m_NumPages++] = {65535, D.AddText(std::string(64, 'x'))};
	D.m_aPages[D.m_NumPages++] = {65534, D.AddText(std::string(64, 'y'))};
	for(uint16_t i = 0; i < 32; ++i)
	{
		std::string Text(i < 30 ? 128 : 47, 'z');
		Text[0] = static_cast<char>('!' + i);
		D.m_aItems[D.m_NumItems++] = {static_cast<uint16_t>(65535 - i), static_cast<uint16_t>(i < 16 ? 65535 : 65534), D.AddText(Text), EKind::PROGRESS, 0, 100};
	}
	ASSERT_EQ(D.m_NumStrings, MAX_STRINGS);
	ASSERT_EQ(D.m_PoolSize, MAX_POOL);
	ASSERT_TRUE(D.Valid());
	std::array<uint8_t, MAX_DOCUMENT> aEncoded{};
	CWriter W(aEncoded);
	ASSERT_TRUE(EncodeFull(D, W));
	ASSERT_LT(W.Data().size(), MAX_DOCUMENT);
	SDocument Out{};
	ASSERT_TRUE(DecodeFull(W.Data(), Out));
	EXPECT_EQ(Out.m_NumItems, MAX_ITEMS);
	size_t Packets = 2;
	size_t MaxEncodedMessage = 0;
	for(size_t Offset = 0; Offset < W.Data().size();)
	{
		const size_t Length = std::min(MAX_PAYLOAD - 50, W.Data().size() - Offset);
		std::array<uint8_t, MAX_PAYLOAD> aPacket{};
		CWriter Part(aPacket);
		Part.Var(static_cast<uint32_t>(EServerOp::PART));
		Part.Nonce(Nonce());
		Part.Var(MAX_REVISION);
		Part.Var(Offset);
		Part.Var(Length);
		Part.Bytes(W.Data().subspan(Offset, Length));
		ASSERT_FALSE(Part.Error());
		EXPECT_LE(Part.Data().size() + 17, MAX_PAYLOAD);
		EXPECT_LE(Part.Data().size(), MAX_PAYLOAD - 17);
		MaxEncodedMessage = std::max(MaxEncodedMessage, Part.Data().size() + 17);
		++Packets;
		Offset += Length;
	}
	EXPECT_LE(Packets, 16u); // the full worst-case revision fits the packet burst
	RecordProperty("encoded_body_bytes", static_cast<int>(W.Data().size()));
	RecordProperty("revision_messages", static_cast<int>(Packets));
	RecordProperty("largest_encoded_game_message", static_cast<int>(MaxEncodedMessage));
}
TEST(ServerUi, DemoWireSize)
{
	const auto A = DemoDocument(0, true), B = DemoDocument(10, true), C = DemoDocument(10, false);
	ASSERT_TRUE(A.Valid());
	ASSERT_TRUE(B.Valid());
	ASSERT_TRUE(C.Valid());
	std::array<uint8_t, MAX_DOCUMENT> aBuf{};
	CWriter Full(aBuf);
	ASSERT_TRUE(EncodeFull(A, Full));
	EXPECT_LT(Full.Data().size(), MAX_PAYLOAD - 50);
	CWriter Delta(aBuf);
	ASSERT_TRUE(EncodeDelta(A, B, Delta));
	EXPECT_EQ(Delta.Data().size(), 4u);
	RecordProperty("full_body_bytes", static_cast<int>(Full.Data().size()));
	RecordProperty("counter_delta_body_bytes", static_cast<int>(Delta.Data().size()));
	CWriter Layout(aBuf);
	EXPECT_FALSE(EncodeDelta(B, C, Layout));
}
TEST(ServerUi, RandomInputAndMutations)
{
	std::mt19937 Rng(0x5e7u);
	const auto Base = Example();
	std::array<uint8_t, MAX_DOCUMENT> aBytes{};
	CWriter W(aBytes);
	ASSERT_TRUE(EncodeFull(Base, W));
	const auto ValidBytes = aBytes;
	const size_t ValidSize = W.Data().size();
	SDocument Out = Base;
	for(int i = 0; i < 20000; ++i)
	{
		const size_t Size = Rng() % 1024;
		for(size_t j = 0; j < Size; ++j)
			aBytes[j] = static_cast<uint8_t>(Rng());
		if(DecodeFull(TBytes(aBytes.data(), Size), Out))
		{
			ASSERT_TRUE(Out.Valid());
		}
		if(DecodeDelta(TBytes(aBytes.data(), Size), Base, Out))
		{
			ASSERT_TRUE(Out.Valid());
		}
		aBytes = ValidBytes;
		aBytes[Rng() % ValidSize] ^= static_cast<uint8_t>(1u << (Rng() % 8));
		if(DecodeFull(TBytes(aBytes.data(), ValidSize), Out))
		{
			ASSERT_TRUE(Out.Valid());
		}
	}
}
