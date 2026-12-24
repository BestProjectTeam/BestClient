/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_ANIMATED_SKIN_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_ANIMATED_SKIN_H

#include <engine/graphics.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class CTeeRenderInfo;
class IClient;
class IStorage;

struct SAnimatedSkinMask
{
	static constexpr int SIDE = 128;
	std::array<uint8_t, SIDE * SIDE> m_aAlpha{};
};

std::shared_ptr<const SAnimatedSkinMask> MakeAnimatedSkinMask(const CImageInfo &Image, int X, int Y, int Width, int Height);
void DrawAnimatedSkin(IGraphics &Graphics, IGraphics::CTextureHandle Texture, vec2 Center, vec2 Size, float Angle, float Alpha);

class CAnimatedSkin
{
public:
	struct SPlacement
	{
		int m_X = 0;
		int m_Y = 0;
		int m_Scale = 100;
		int m_Eyes = 1;
		int m_OutlineWidth = 1;
		bool operator==(const SPlacement &) const = default;
	};

	struct SFrame
	{
		CImageInfo m_Image;
		int m_DurationMs = 34;
	};

	static constexpr int MAX_OUTLINE_WIDTH = 8;
	static constexpr char MEDIA_DIR[] = "BestClient/animated_skins";

private:
	enum class EWorkerState
	{
		LOADING,
		ACTIVE,
		STATIC_READY,
		FAILED
	};

	IGraphics *m_pGraphics = nullptr;
	IStorage *m_pStorage = nullptr;
	std::vector<std::string> m_vFiles;
	std::map<std::string, SPlacement> m_Placements;
	std::string m_Request;
	std::string m_WorkerFile;
	std::thread m_Thread;
	std::mutex m_QueueMutex;
	std::condition_variable m_Wake;
	std::deque<SFrame> m_Queue;
	std::atomic<bool> m_Cancel{false};
	std::atomic<bool> m_Exited{true};
	std::atomic<EWorkerState> m_WorkerState{EWorkerState::LOADING};
	std::chrono::steady_clock::time_point m_NextFrame, m_SaveAfter, m_LastUse;
	SFrame m_Frame;
	struct SRenderSlot
	{
		IGraphics::CTextureHandle m_Texture;
		std::shared_ptr<const SAnimatedSkinMask> m_pMask;
		std::chrono::steady_clock::time_point m_LastUpload;
		SPlacement m_Placement;
		SAnimatedSkinMask m_InsetMask;
		bool m_Current = false;
	};
	SRenderSlot m_aRenderSlots[2];
	bool m_CheckPath = false;
	bool m_Dirty = false;

	void Run(std::string Filename);
	bool Queue(SFrame &&Frame);
	void CancelWorker();
	void ResetFrame();
	void LoadPlacements();
	void SavePlacements();

public:
	~CAnimatedSkin();
	void Init(IGraphics *pGraphics, IStorage *pStorage);
	void Shutdown();
	void Update();
	void Attach(CTeeRenderInfo &Info, bool Preview = false);
	bool HasTexture(IGraphics::CTextureHandle Texture) const
	{
		return Texture.IsValid() && (m_aRenderSlots[0].m_Texture.Id() == Texture.Id() || m_aRenderSlots[1].m_Texture.Id() == Texture.Id());
	}
	void RefreshFiles(bool ReloadSelected = true);
	bool OpenFolder(IClient &Client);
	SPlacement Placement() const;
	void SetPlacement(SPlacement Placement);
	const std::vector<std::string> &Files() const { return m_vFiles; }
	const char *Status() const;
	static bool Available(const std::string &Filename);
};

#endif
