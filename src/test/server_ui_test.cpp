#include <engine/shared/packer.h>

#include <game/server/gamecontext.h>
#include <game/server_ui.h>

#include <gtest/gtest.h>

#include <climits>
#include <string>
#include <vector>

namespace
{
	using namespace ServerUi;
	using namespace std::chrono_literals;
	using TBytes = std::vector<unsigned char>;
	constexpr std::chrono::steady_clock::time_point START{};

	TBytes Packet(std::initializer_list<int> Fields, std::span<const unsigned char> Body = {})
	{
		CPacker Packer;
		Packer.Reset();
		for(int Field : Fields)
			Packer.AddInt(Field);
		TBytes Result(Packer.Data(), Packer.Data() + Packer.Size());
		if(!Body.empty())
			Result.insert(Result.end(), Body.begin(), Body.end());
		return Result;
	}

	const TBytes DEMO = {1, 2, 1, 'A', 1, 'B', 1, 1, 0, 5, 1, 1, 1, 2, 2, 1, 3, 3, 1, 1, 4, 4, 1, 0xa4, 1, 5, 5};

	TEST(ServerUi, GoldenDocument)
	{
		CDocument Doc;
		ASSERT_TRUE(Doc.AddPage(1, "A"));
		ASSERT_TRUE(Doc.AddItem(1, EKind::LABEL, "B"));
		ASSERT_TRUE(Doc.AddItem(2, EKind::BUTTON, "B"));
		ASSERT_TRUE(Doc.AddItem(3, EKind::CHECKBOX, "B", 1));
		ASSERT_TRUE(Doc.AddItem(4, EKind::PROGRESS, "B", 100));
		ASSERT_TRUE(Doc.AddItem(5, EKind::SEPARATOR));
		TBytes Buffer(DEMO.size());
		EXPECT_EQ(Doc.Encode(Buffer), (int)DEMO.size());
		EXPECT_EQ(Buffer, DEMO);
		for(size_t i = 0; i < DEMO.size(); ++i)
		{
			EXPECT_EQ(Doc.Encode(std::span(Buffer).first(i)), 0);
			EXPECT_FALSE(Doc.Decode(std::span(DEMO).first(i)));
		}
		ASSERT_TRUE(Doc.Decode(DEMO));
		ASSERT_EQ(Doc.Items().size(), 5u);
		EXPECT_STREQ(Doc.Text(Doc.Items()[2].m_Caption), "B");
		EXPECT_EQ(Doc.Items()[3].m_Value, 100);
	}

	TEST(ServerUi, InvalidWire)
	{
		CDocument Doc;
		for(const auto &[Index, Byte] : std::vector<std::pair<int, unsigned char>>{
			    {0, 2}, {1, 35}, {3, 0}, {5, 'A'}, {6, 3}, {7, 0}, {8, 2}, {9, 33}, {11, 6}, {13, 1}, {19, 2}, {23, 0xa5}})
		{
			auto Bad = DEMO;
			Bad[Index] = Byte;
			EXPECT_FALSE(Doc.Decode(Bad)) << Index;
		}
		auto Bad = DEMO;
		Bad.push_back(0);
		EXPECT_FALSE(Doc.Decode(Bad));
		for(const auto &BadInt : std::vector<TBytes>{{0x41}, {0x81, 0}, {0x81, 0x80, 0x80, 0x80, 0x10}, {0x81, 0x80, 0x80, 0x80, 0x80}})
		{
			Bad = BadInt;
			Bad.insert(Bad.end(), DEMO.begin() + 1, DEMO.end());
			EXPECT_FALSE(Doc.Decode(Bad));
		}
		EXPECT_FALSE(Doc.Decode(TBytes(MAX_DOCUMENT + 1)));
	}

	TEST(ServerUi, TextAndIds)
	{
		CDocument Doc;
		EXPECT_FALSE(Doc.AddItem(1, EKind::SEPARATOR));
		for(std::string_view Text : {"", "\n", "\x7f", "\xc2\x80", "\xc0\x80", "\xed\xa0\x80", "\xe2\x80\xae", "\xf0\x90"})
			EXPECT_FALSE(Doc.AddPage(1, Text));
		EXPECT_FALSE(Doc.AddPage(1, std::string_view("a\0b", 3)));
		EXPECT_FALSE(Doc.AddPage(1, std::string(MAX_TITLE + 1, 'a')));
		ASSERT_TRUE(Doc.AddPage(1, std::string(MAX_TITLE, 'a')));
		EXPECT_FALSE(Doc.AddPage(1, "duplicate"));
		EXPECT_FALSE(Doc.AddItem(1, EKind::LABEL, std::string(MAX_CAPTION + 1, 'b')));
		EXPECT_FALSE(Doc.AddItem(1, EKind::BUTTON, "x", 1));
		EXPECT_FALSE(Doc.AddItem(1, EKind::SEPARATOR, "x"));
		EXPECT_FALSE(Doc.AddItem(1, EKind::PROGRESS, "x", -1));
		ASSERT_TRUE(Doc.AddItem(INT_MAX, EKind::BUTTON, "Привет"));
		ASSERT_TRUE(Doc.AddPage(INT_MAX, "Вторая"));
		EXPECT_FALSE(Doc.AddItem(INT_MAX, EKind::LABEL, "x"));
		EXPECT_FALSE(Doc.AddPage(3, "x"));
		unsigned char aData[MAX_DOCUMENT];
		const int Size = Doc.Encode(aData);
		ASSERT_GT(Size, 0);
		ASSERT_TRUE(Doc.Decode({aData, static_cast<size_t>(Size)}));
		EXPECT_STREQ(Doc.Text(Doc.Items()[0].m_Caption), "Привет");
	}

	TEST(ServerUi, FullPoolAndChunkBoundaries)
	{
		CDocument Doc;
		ASSERT_TRUE(Doc.AddPage(1, std::string(64, 'x')));
		for(int i = 1; i <= 31; ++i)
			ASSERT_TRUE(Doc.AddItem(i, EKind::LABEL, std::string(128, 'A' + i)));
		EXPECT_FALSE(Doc.AddItem(32, EKind::LABEL, std::string(65, 'z')));
		ASSERT_TRUE(Doc.AddItem(32, EKind::BUTTON, std::string(64, 'z')));
		EXPECT_FALSE(Doc.AddItem(33, EKind::SEPARATOR));
		TBytes Buffer(MAX_DOCUMENT);
		const int Size = Doc.Encode(Buffer);
		ASSERT_GT(Size, MAX_TEXT);
		CSession Session;
		Session.Reset(1);
		ASSERT_TRUE(Session.Receive(EMessage::BEGIN, Packet({1, 1, Size}), START));
		for(int Offset = 0; Offset < Size;)
		{
			auto Payload = Packet({1, 1, Offset});
			const int Length = std::min(Size - Offset, MAX_PAYLOAD - (int)Payload.size());
			Payload.insert(Payload.end(), Buffer.begin() + Offset, Buffer.begin() + Offset + Length);
			ASSERT_TRUE(Session.Receive(EMessage::CHUNK, Payload, START));
			Offset += Length;
		}
		ASSERT_TRUE(Session.Receive(EMessage::COMMIT, Packet({1, 1}), START));
		EXPECT_EQ(Session.Active().Items().size(), 32u);
	}

	TEST(ServerUi, AtomicUpdateAndIsolation)
	{
		CSession Main, Dummy;
		auto Begin = Packet({1, 1, (int)DEMO.size()});
		auto Chunk = Packet({1, 1, 0}, DEMO);
		auto Commit = Packet({1, 1});
		EXPECT_FALSE(Main.Receive(EMessage::BEGIN, Begin, START));
		Main.Reset(1);
		Dummy.Reset(2);
		EXPECT_FALSE(Dummy.Receive(EMessage::BEGIN, Begin, START));
		ASSERT_TRUE(Main.Receive(EMessage::BEGIN, Begin, START));
		ASSERT_TRUE(Main.Receive(EMessage::CHUNK, Chunk, START));
		EXPECT_EQ(Main.Revision(), 0);
		ASSERT_TRUE(Main.Receive(EMessage::COMMIT, Commit, START));
		EXPECT_FALSE(Main.Receive(EMessage::BEGIN, Begin, START));
		EXPECT_EQ(Dummy.Revision(), 0);
		Begin[1] = Chunk[1] = Commit[1] = 2;
		ASSERT_TRUE(Main.Receive(EMessage::BEGIN, Begin, START));
		EXPECT_FALSE(Main.Receive(EMessage::COMMIT, Commit, START));
		ASSERT_TRUE(Main.Receive(EMessage::BEGIN, Begin, START));
		Chunk.back() = 9;
		ASSERT_TRUE(Main.Receive(EMessage::CHUNK, Chunk, START));
		EXPECT_FALSE(Main.Receive(EMessage::COMMIT, Commit, START));
		EXPECT_EQ(Main.Revision(), 1);
		ASSERT_EQ(Main.Active().Items().size(), 5u);
		EXPECT_EQ(Main.Active().Items()[3].m_Value, 100);
		Chunk.back() = 5;
		Chunk[6] = 'Z';
		ASSERT_TRUE(Main.Receive(EMessage::BEGIN, Begin, START));
		ASSERT_TRUE(Main.Receive(EMessage::CHUNK, Chunk, START));
		EXPECT_FALSE(Main.Receive(EMessage::COMMIT, Packet({1, 3}), START));
		ASSERT_TRUE(Main.Receive(EMessage::COMMIT, Commit, START));
		EXPECT_EQ(Main.Revision(), 2);
		EXPECT_STREQ(Main.Active().Text(0), "Z");
		Main.Reset(3);
		EXPECT_EQ(Main.Revision(), 0);
		EXPECT_TRUE(Main.Active().Pages().empty());
		EXPECT_FALSE(Main.Receive(EMessage::BEGIN, Begin, START));
	}

	TEST(ServerUi, DeadlineAndFraming)
	{
		CSession Session;
		Session.Reset(1);
		for(int Size : {0, -1, MAX_DOCUMENT + 1, INT_MAX})
			EXPECT_FALSE(Session.Receive(EMessage::BEGIN, Packet({1, 1, Size}), START));
		auto Begin = Packet({1, 1, (int)DEMO.size()});
		auto Chunk = Packet({1, 1, 0}, DEMO);
		ASSERT_TRUE(Session.Receive(EMessage::BEGIN, Begin, START));
		EXPECT_FALSE(Session.Receive(EMessage::BEGIN, Begin, START + 1s));
		ASSERT_TRUE(Session.Receive(EMessage::CHUNK, Chunk, START + 1999ms));
		EXPECT_FALSE(Session.Receive(EMessage::COMMIT, Packet({1, 1}), START + 2s));
		ASSERT_TRUE(Session.Receive(EMessage::BEGIN, Begin, START + 2s));
		EXPECT_FALSE(Session.Receive(EMessage::CHUNK, Packet({1, 1, INT_MAX}, DEMO), START + 2s));
		EXPECT_FALSE(Session.Receive(EMessage::CHUNK, Chunk, START + 2s));
		ASSERT_TRUE(Session.Receive(EMessage::BEGIN, Begin, START + 2s));
		ASSERT_TRUE(Session.Receive(EMessage::CHUNK, Chunk, START + 2s));
		EXPECT_FALSE(Session.Receive(EMessage::COMMIT, Packet({1, 1, 0}), START + 2s));
		EXPECT_FALSE(Session.Receive(EMessage::COMMIT, Packet({1, 1}), START + 2s));
		ASSERT_TRUE(Session.Receive(EMessage::BEGIN, Packet({1, 1, MAX_DOCUMENT}), START + 2s));
		EXPECT_FALSE(Session.Receive(EMessage::CHUNK, TBytes(MAX_PAYLOAD + 1, 1), START + 2s));
	}

	TEST(ServerUi, RateLimits)
	{
		CTraffic Traffic;
		EXPECT_FALSE(Traffic.Accept(START, MAX_PAYLOAD + 1));
		for(int i = 0; i < 16; ++i)
			ASSERT_TRUE(Traffic.Accept(START, MAX_PAYLOAD));
		EXPECT_FALSE(Traffic.Accept(START, 1));
		EXPECT_FALSE(Traffic.Accept(START + 16ms, MAX_PAYLOAD));
		EXPECT_TRUE(Traffic.Accept(START + 32ms, MAX_PAYLOAD));
		for(int i = 0; i < 2; ++i)
		{
			ASSERT_TRUE(Traffic.m_Clicks.Take(START));
			ASSERT_TRUE(Traffic.m_Updates.Take(START));
		}
		EXPECT_FALSE(Traffic.m_Clicks.Take(START + 199ms));
		EXPECT_TRUE(Traffic.m_Clicks.Take(START + 200ms));
		EXPECT_FALSE(Traffic.m_Updates.Take(START + 249ms));
		EXPECT_TRUE(Traffic.m_Updates.Take(START + 250ms));
	}

	TEST(ServerUi, ServerActions)
	{
		CGameContext::CServerUiDemo Demo;
		auto Add = Packet({42, 1, 1, 3, 1, 0});
		EXPECT_FALSE(Demo.ApplyAction(Add, START));
		Demo.m_Nonce = 42;
		Demo.m_Revision = 1;
		for(auto Bad : {Packet({41, 1, 1, 3, 1, 0}), Packet({42, 2, 1, 3, 1, 0}), Packet({42, 1, 2, 3, 1, 0}), Packet({42, 1, 1, 1, 1, 0}), Packet({42, 1, 1, 3, 1, 1}), Packet({42, 1, 1, 5, 1, 2}), Packet({42, 1, 1, 3, 1, 0, 0})})
			EXPECT_FALSE(Demo.ApplyAction(Bad, START));
		EXPECT_TRUE(Demo.ApplyAction(Add, START));
		EXPECT_FALSE(Demo.ApplyAction(Add, START));
		EXPECT_EQ(Demo.m_Score, 10);
		++Demo.m_Revision;
		EXPECT_FALSE(Demo.ApplyAction(Packet({42, 1, 1, 3, 2, 0}), START));
		EXPECT_TRUE(Demo.ApplyAction(Packet({42, 2, 1, 5, 2, 1}), START));
		EXPECT_TRUE(Demo.m_Hint);
		EXPECT_FALSE(Demo.ApplyAction(Packet({42, 2, 1, 4, 3, 0}), START));
		EXPECT_TRUE(Demo.ApplyAction(Packet({42, 2, 1, 4, 3, 0}), START + 250ms));
		EXPECT_EQ(Demo.m_Score, 0);
	}

	TEST(ServerUi, ModuleConsentAndRevisions)
	{
		CModules State;
		const int Caps = CAP_MENU | CAP_HUD;
		const auto Good = Packet({1, 32, 1, Caps, 70, 0, 1, 0});
		ASSERT_TRUE(State.Decode(Good, 32, 1, Caps));
		EXPECT_FALSE(State.Decode(Good, 32, 1, Caps));
		EXPECT_FALSE(State.Decode(Packet({1, 32, 2, Caps, 90, 0, 4, 0}), 32, 2, Caps));
		EXPECT_FALSE(State.Decode(Packet({1, 32, 2, Caps, 90, 0, 3, 80}), 32, 2, Caps));
		EXPECT_FALSE(State.Decode(Packet({1, 32, 2, Caps, 90, 1, 2, 0}), 32, 2, Caps));
		EXPECT_FALSE(State.Decode(Packet({1, 32, 2, ALL_CAPS, 90, 0, 0, 0}), 32, 2, Caps));
		EXPECT_FALSE(State.Decode(Packet({2, 32, 2, Caps, 90, 0, 0, 0}), 32, 2, Caps));
		EXPECT_FALSE(State.Decode(Packet({1, 32, 2, Caps, 101, 0, 0, 0}), 32, 2, Caps));
		EXPECT_EQ(State.m_Score, 70);
		EXPECT_EQ(State.m_Revision, 1);
		EXPECT_TRUE(State.Decode(Packet({1, 32, 2, ALL_CAPS, 100, 1, 2, 0}), 32, 2, ALL_CAPS));
	}

	TEST(ServerUi, WorldBoundsAndGeneration)
	{
		CWorld World;
		auto Valid = Packet({1, 8, 7, 5, 1000, 250, 2, 21});
		EXPECT_FALSE(World.Decode(Valid, 8, 7, CAP_WORLD));
		EXPECT_FALSE(World.Decode(Valid, 8, 7, CAP_CONTEXT));
		EXPECT_FALSE(World.Decode(Valid, 9, 7, ALL_CAPS));
		EXPECT_FALSE(World.Decode(Valid, 8, 8, ALL_CAPS));
		ASSERT_TRUE(World.Decode(Valid, 8, 7, ALL_CAPS));
		EXPECT_EQ(World.m_Target, 1);
		EXPECT_EQ(World.m_TargetGeneration, 21);
		for(auto Bad : {Packet({1, 8, 7, 5, 1000, 250, 2, 0}), Packet({1, 8, 7, 0, 1000, 250, 0, 0}), Packet({1, 8, 7, 5, INT_MAX, 250, 0, 0}), Packet({1, 8, 7, 5, 10, 250, 129, 1})})
			EXPECT_FALSE(World.Decode(Bad, 8, 7, ALL_CAPS));
		EXPECT_EQ(World.m_X, 1000);
		EXPECT_TRUE(World.Decode(Packet({1, 8, 7, 0, 0, 0, 0, 0}), 8, 7, ALL_CAPS));
		EXPECT_EQ(World.m_Target, -1);
	}

	TEST(ServerUi, ProgressDeltaAtomicity)
	{
		CDocument Doc;
		ASSERT_TRUE(Doc.AddPage(1, "One"));
		ASSERT_TRUE(Doc.AddItem(2, EKind::PROGRESS, "Score", 10));
		ASSERT_TRUE(Doc.AddPage(2, "Two"));
		ASSERT_TRUE(Doc.AddItem(9, EKind::PROGRESS, "Score", 10));
		TBytes Buffer(MAX_DOCUMENT);
		const int Size = Doc.Encode(Buffer);
		ASSERT_GT(Size, 0);
		Buffer.resize(Size);
		CSession Session;
		Session.Reset(1);
		ASSERT_TRUE(Session.Receive(EMessage::BEGIN, Packet({1, 1, Size}), START));
		ASSERT_TRUE(Session.Receive(EMessage::CHUNK, Packet({1, 1, 0}, Buffer), START));
		ASSERT_TRUE(Session.Receive(EMessage::COMMIT, Packet({1, 1}), START));
		for(auto Bad : {Packet({1, 2, 3, 2, 90, 9, 90}), Packet({1, 1, 2, 2, 90, 9, 101}), Packet({1, 1, 2, 2, 90, 2, 80}), Packet({1, 1, 2, 2, 90, 10, 90}), Packet({2, 1, 2, 2, 90, 9, 90})})
			EXPECT_FALSE(Session.ApplyDelta(Bad));
		EXPECT_EQ(Session.Active().Items()[0].m_Value, 10);
		EXPECT_EQ(Session.Revision(), 1);
		const auto Change = Packet({1, 1, 2, 2, 90, 9, 90});
		ASSERT_TRUE(Session.ApplyDelta(Change));
		EXPECT_FALSE(Session.ApplyDelta(Change));
		EXPECT_EQ(Session.Active().Items()[0].m_Value, 90);
		EXPECT_EQ(Session.Active().Items()[1].m_Value, 90);
		EXPECT_EQ(Session.Revision(), 2);
	}
}
