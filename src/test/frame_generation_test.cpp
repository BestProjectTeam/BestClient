#include <engine/client/frame_generation.h>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace
{
	class CFrameGenerationTest : public testing::Test
	{
	protected:
		CCommandBuffer m_Source{4096, 0};
		CFrameGenerator m_Generator;
		CFrameGenerator::TClock::time_point m_Now{1s};

		void Capture(float X, int Multiplier = 4, int Target = 0, CCommandBuffer::SVertex *pVertices = nullptr)
		{
			m_Source.Reset();
			CCommandBuffer::SCommand_Clear Clear;
			Clear.m_Color = {};
			Clear.m_ForceClear = false;
			ASSERT_TRUE(m_Source.AddCommandUnsafe(Clear));
			for(float Origin : {X, 0.0f})
			{
				CCommandBuffer::SCommand_Render Draw;
				Draw.m_State = {};
				Draw.m_State.m_ScreenTL = {Origin, 0};
				Draw.m_State.m_ScreenBR = {Origin + 800, 600};
				Draw.m_PrimType = EPrimitiveType::QUADS;
				Draw.m_PrimCount = pVertices ? 1 : 0;
				Draw.m_pVertices = pVertices;
				ASSERT_TRUE(m_Source.AddCommandUnsafe(Draw));
			}
			CCommandBuffer::SCommand_Swap Swap;
			Swap.m_FrameMultiplier = Multiplier;
			Swap.m_FrameTarget = Target;
			ASSERT_TRUE(m_Source.AddCommandUnsafe(Swap));
			m_Now += 20ms;
			m_Generator.Capture(m_Source, m_Now);
		}
	};

	TEST_F(CFrameGenerationTest, PredictsCameraAndPreservesHud)
	{
		Capture(0);
		EXPECT_FALSE(m_Generator.Pending());
		Capture(8);
		EXPECT_EQ(m_Generator.Generate(m_Now + 4ms), nullptr);
		for(int i = 1; i < 4; ++i)
		{
			auto *pFrame = m_Generator.Generate(m_Now + i * 5ms);
			ASSERT_NE(pFrame, nullptr);
			auto *pWorld = static_cast<CCommandBuffer::SCommand_Render *>(pFrame->Head()->m_pNext);
			auto *pHud = static_cast<CCommandBuffer::SCommand_Render *>(pWorld->m_pNext);
			EXPECT_FLOAT_EQ(pWorld->m_State.m_ScreenTL.x, 8 + 2 * i);
			EXPECT_FLOAT_EQ(pWorld->m_State.m_ScreenBR.x, 808 + 2 * i);
			EXPECT_FLOAT_EQ(pHud->m_State.m_ScreenTL.x, 0);
		}
		EXPECT_FALSE(m_Generator.Pending());
	}

	TEST_F(CFrameGenerationTest, TranslatedQuad)
	{
		CCommandBuffer::SVertex aVertices[4]{};
		for(int Step = 0; Step <= 1; ++Step)
		{
			for(auto &Vertex : aVertices)
				Vertex.m_Pos.x = Step * 10.0f;
			Capture(Step * 4.0f, 2, 0, aVertices);
		}
		auto *pFrame = m_Generator.Generate(m_Now + 10ms);
		ASSERT_NE(pFrame, nullptr);
		auto *pDraw = static_cast<CCommandBuffer::SCommand_Render *>(pFrame->Head()->m_pNext);
		EXPECT_FLOAT_EQ(pDraw->m_State.m_ScreenTL.x, 1);
		EXPECT_FLOAT_EQ(aVertices[0].m_Pos.x, 10);
	}

	TEST_F(CFrameGenerationTest, FractionalTarget)
	{
		Capture(0);
		int Generated = 0;
		for(int i = 1; i <= 50; ++i)
		{
			Capture(i, 2, 140);
			for(int j = 0; j < 3 && m_Generator.Pending(); ++j)
			{
				ASSERT_NE(m_Generator.Generate(m_Generator.Deadline()), nullptr);
				++Generated;
			}
		}
		EXPECT_NEAR(50 + Generated, 140, 1);
	}

	TEST_F(CFrameGenerationTest, CancelsStaleAndUnsafeFrames)
	{
		Capture(0);
		Capture(10);
		EXPECT_EQ(m_Generator.Generate(m_Now + 21ms), nullptr);
		EXPECT_FALSE(m_Generator.Pending());
		Capture(700);
		EXPECT_FALSE(m_Generator.Pending());
		Capture(701, 0);
		EXPECT_FALSE(m_Generator.Pending());
		Capture(702);
		EXPECT_FALSE(m_Generator.Pending());
		Capture(703);
		ASSERT_TRUE(m_Generator.Pending());
		m_Source.Reset();
		ASSERT_TRUE(m_Source.AddCommandUnsafe(CCommandBuffer::SCommand_Signal{}));
		m_Generator.Capture(m_Source, m_Now);
		EXPECT_FALSE(m_Generator.Pending());
	}
}
