/* Copyright © 2026 BestProject Team */
std::vector<SFrameBlendImage> m_vFrameBlendImages;
std::vector<VkCommandBuffer> m_vFrameBlendCommandBuffers;
bool m_FrameBlendEnabledLastFrame = false;
int64_t m_FrameBlendLastTime = 0;
bool m_InlineFrameEffect = false;
bool m_FrameCaptured = false;
bool m_SaveLoadingFrame = false;
uint32_t m_SavedFrameIndex = UINT32_MAX;
int64_t m_SavedFrameTime = 0;
struct SLoadingReadback
{
	VkBuffer m_Buffer = VK_NULL_HANDLE;
	VkDeviceMemory m_Memory = VK_NULL_HANDLE;
	VkCommandBuffer m_Command = VK_NULL_HANDLE;
	VkFence m_Fence = VK_NULL_HANDLE;
	bool m_Pending = false;
} m_LoadingReadback;
