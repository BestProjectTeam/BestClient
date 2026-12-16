#include <base/lock.h>
#include <base/sphore.h>
#include <base/thread.h>

#include <engine/external/readerwriterqueue/ReaderWriterQueue.h>

#include <game/client/components/bestclient/visualizer/types.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

static void Nothing(void *pUser)
{
	(void)pUser;
}

TEST(Thread, Detach)
{
	void *pThread = thread_init(Nothing, nullptr, "detach");
	thread_detach(pThread);
}

static void SetToOne(void *pUser)
{
	*(int *)pUser = 1;
}

TEST(Thread, Wait)
{
	int Integer = 0;
	void *pThread = thread_init(SetToOne, &Integer, "wait");
	thread_wait(pThread);
	EXPECT_EQ(Integer, 1);
}

TEST(Thread, Yield)
{
	thread_yield();
}

TEST(Thread, Semaphore)
{
	SEMAPHORE Semaphore;
	sphore_init(&Semaphore);
	sphore_destroy(&Semaphore);
}

TEST(Thread, SemaphoreSingleThreaded)
{
	SEMAPHORE Semaphore;
	sphore_init(&Semaphore);
	sphore_signal(&Semaphore);
	sphore_signal(&Semaphore);
	sphore_wait(&Semaphore);
	sphore_wait(&Semaphore);
	sphore_destroy(&Semaphore);
}

TEST(Thread, SemaphoreWrapperSingleThreaded)
{
	CSemaphore Semaphore;
	EXPECT_EQ(Semaphore.GetApproximateValue(), 0);
	Semaphore.Signal();
	EXPECT_EQ(Semaphore.GetApproximateValue(), 1);
	Semaphore.Signal();
	EXPECT_EQ(Semaphore.GetApproximateValue(), 2);
	Semaphore.Wait();
	EXPECT_EQ(Semaphore.GetApproximateValue(), 1);
	Semaphore.Wait();
	EXPECT_EQ(Semaphore.GetApproximateValue(), 0);
}

static void SemaphoreThread(void *pUser)
{
	SEMAPHORE *pSemaphore = (SEMAPHORE *)pUser;
	sphore_wait(pSemaphore);
}

TEST(Thread, SemaphoreMultiThreaded)
{
	SEMAPHORE Semaphore;
	sphore_init(&Semaphore);
	sphore_signal(&Semaphore);
	void *pThread = thread_init(SemaphoreThread, &Semaphore, "semaphore");
	thread_wait(pThread);
	sphore_destroy(&Semaphore);
}

static void LockThread(void *pUser)
{
	CLock *pLock = (CLock *)pUser;
	pLock->lock();
	pLock->unlock();
}

TEST(Thread, Lock)
{
	CLock Lock;
	Lock.lock();
	void *pThread = thread_init(LockThread, &Lock, "lock");
	Lock.unlock();
	thread_wait(pThread);
}

static void RequestPreciseWakeupsThread(void *pUser)
{
	(void)pUser;
	thread_request_precise_wakeups();
}

TEST(Thread, RequestPreciseWakeups)
{
	void *pThread = thread_init(RequestPreciseWakeupsThread, nullptr, "wakeups");
	thread_wait(pThread);
}

TEST(Thread, ReaderWriterQueueSingleThreaded)
{
	moodycamel::ReaderWriterQueue<std::unique_ptr<int>> Queue(16);
	EXPECT_TRUE(Queue.try_enqueue(std::make_unique<int>(42)));
	std::unique_ptr<int> Val;
	EXPECT_TRUE(Queue.try_dequeue(Val));
	ASSERT_NE(Val, nullptr);
	EXPECT_EQ(*Val, 42);
	EXPECT_FALSE(Queue.try_dequeue(Val));
}

TEST(Thread, ReaderWriterQueueMultiThreadedSPSC)
{
	constexpr int Count = 50000;
	moodycamel::ReaderWriterQueue<int> Queue(1024);
	std::thread Producer([&]() {
		for(int i = 0; i < Count; ++i)
		{
			while(!Queue.try_enqueue(i))
			{
				std::this_thread::yield();
			}
		}
	});

	int Received = 0;
	while(Received < Count)
	{
		int Val = -1;
		if(Queue.try_dequeue(Val))
		{
			EXPECT_EQ(Val, Received);
			++Received;
		}
		else
		{
			std::this_thread::yield();
		}
	}
	Producer.join();
	EXPECT_EQ(Received, Count);
}

TEST(Thread, VisualizerFrameQueueConcurrentReadWrite)
{
	using namespace BestClientVisualizer;
	constexpr int Count = 20000;
	moodycamel::ReaderWriterQueue<SVisualizerFrame> Queue(8);
	std::atomic<bool> Stop{false};

	std::thread Producer([&]() {
		for(int Index = 0; Index < Count; ++Index)
		{
			SVisualizerFrame Frame;
			Frame.m_Peak = static_cast<float>(Index);
			Frame.m_Rms = static_cast<float>(Index * 2);
			Frame.m_SampleRate = Index % 2 == 0 ? 44100 : 48000;
			for(int Band = 0; Band < MAX_VISUALIZER_BANDS; ++Band)
				Frame.m_aBands[Band] = static_cast<float>(Index + Band);
			while(!Queue.try_enqueue(Frame))
			{
				if(Stop.load(std::memory_order_relaxed))
					return;
				std::this_thread::yield();
			}
		}
	});

	const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	int Received = 0;
	while(Received < Count && std::chrono::steady_clock::now() < Deadline)
	{
		SVisualizerFrame Frame;
		if(!Queue.try_dequeue(Frame))
		{
			std::this_thread::yield();
			continue;
		}
		EXPECT_EQ(Frame.m_Peak, static_cast<float>(Received));
		EXPECT_EQ(Frame.m_Rms, static_cast<float>(Received * 2));
		EXPECT_EQ(Frame.m_SampleRate, Received % 2 == 0 ? 44100 : 48000);
		for(int Band = 0; Band < MAX_VISUALIZER_BANDS; ++Band)
			EXPECT_EQ(Frame.m_aBands[Band], static_cast<float>(Received + Band));
		++Received;
	}

	Stop.store(true, std::memory_order_relaxed);
	Producer.join();
	EXPECT_EQ(Received, Count);
	SVisualizerFrame Frame;
	EXPECT_FALSE(Queue.try_dequeue(Frame));
}
