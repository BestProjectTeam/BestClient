/* Copyright © 2026 BestProject Team */
void ResetFrameBlendHistory()
{
	for(auto &FrameBlendImage : m_vFrameBlendImages)
		FrameBlendImage.m_Valid = false;
	m_FrameBlendLastTime = 0;
}

[[nodiscard]] bool CreateFrameBlendDescriptorSet(VkImageView View, SDeviceDescriptorSet &Set)
{
	VkDescriptorPool DescriptorPool;
	if(!GetDescriptorPoolForAlloc(DescriptorPool, m_StandardTextureDescrPool, &Set, 1))
		return false;

	VkDescriptorSetAllocateInfo DesAllocInfo{};
	DesAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	DesAllocInfo.descriptorPool = DescriptorPool;
	DesAllocInfo.descriptorSetCount = 1;
	DesAllocInfo.pSetLayouts = &m_StandardTexturedDescriptorSetLayout;
	if(vkAllocateDescriptorSets(m_VKDevice, &DesAllocInfo, &Set.m_Descriptor) != VK_SUCCESS)
	{
		--Set.m_pPools->m_vPools[Set.m_PoolIndex].m_CurSize;
		Set = {};
		return false;
	}

	VkDescriptorImageInfo ImageInfo{};
	ImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	ImageInfo.imageView = View;
	ImageInfo.sampler = GetTextureSampler(SUPPORTED_SAMPLER_TYPE_CLAMP_TO_EDGE);

	std::array<VkWriteDescriptorSet, 1> aDescriptorWrites{};
	aDescriptorWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	aDescriptorWrites[0].dstSet = Set.m_Descriptor;
	aDescriptorWrites[0].dstBinding = 0;
	aDescriptorWrites[0].dstArrayElement = 0;
	aDescriptorWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	aDescriptorWrites[0].descriptorCount = 1;
	aDescriptorWrites[0].pImageInfo = &ImageInfo;

	vkUpdateDescriptorSets(m_VKDevice, static_cast<uint32_t>(aDescriptorWrites.size()), aDescriptorWrites.data(), 0, nullptr);
	return true;
}

[[nodiscard]] bool CreateFrameBlendImages()
{
	m_vFrameBlendImages.resize(m_SwapChainImageCount);

	for(auto &FrameBlendImage : m_vFrameBlendImages)
	{
		if(!CreateImage(m_VKSwapImgAndViewportExtent.m_SwapImageViewport.width, m_VKSwapImgAndViewportExtent.m_SwapImageViewport.height, 1, 1, m_VKSurfFormat.format, VK_IMAGE_TILING_OPTIMAL, FrameBlendImage.m_Image, FrameBlendImage.m_ImgMem, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
			return false;
		FrameBlendImage.m_ImgView = CreateImageView(FrameBlendImage.m_Image, m_VKSurfFormat.format, VK_IMAGE_VIEW_TYPE_2D, 1, 1);
		if(FrameBlendImage.m_ImgView == VK_NULL_HANDLE)
			return false;
		if(!ImageBarrier(FrameBlendImage.m_Image, 0, 1, 0, 1, m_VKSurfFormat.format, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
			return false;
		if(!ImageBarrier(FrameBlendImage.m_Image, 0, 1, 0, 1, m_VKSurfFormat.format, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
			return false;
		if(!CreateFrameBlendDescriptorSet(FrameBlendImage.m_ImgView, FrameBlendImage.m_DescriptorSet))
			return false;
	}

	ResetFrameBlendHistory();
	m_FrameBlendEnabledLastFrame = false;
	return true;
}

void DestroyFrameBlendImages()
{
	DestroyLoadingReadback();
	m_SavedFrameIndex = UINT32_MAX;
	m_SavedFrameTime = 0;
	m_SaveLoadingFrame = false;
	m_FrameCaptured = false;
	for(auto &FrameBlendImage : m_vFrameBlendImages)
	{
		if(FrameBlendImage.m_OpaqueSet.m_Descriptor != VK_NULL_HANDLE)
			FreeDescriptorSetFromPool(FrameBlendImage.m_OpaqueSet);
		if(FrameBlendImage.m_OpaqueView != VK_NULL_HANDLE)
			vkDestroyImageView(m_VKDevice, FrameBlendImage.m_OpaqueView, nullptr);
		if(FrameBlendImage.m_DescriptorSet.m_Descriptor != VK_NULL_HANDLE)
			FreeDescriptorSetFromPool(FrameBlendImage.m_DescriptorSet);
		if(FrameBlendImage.m_ImgView != VK_NULL_HANDLE)
			vkDestroyImageView(m_VKDevice, FrameBlendImage.m_ImgView, nullptr);
		if(FrameBlendImage.m_Image != VK_NULL_HANDLE)
			vkDestroyImage(m_VKDevice, FrameBlendImage.m_Image, nullptr);
		if(FrameBlendImage.m_ImgMem.m_BufferMem.m_Mem != VK_NULL_HANDLE)
			FreeImageMemBlock(FrameBlendImage.m_ImgMem);
	}

	m_vFrameBlendImages.clear();
	m_FrameBlendEnabledLastFrame = false;
	m_FrameBlendLastTime = 0;
}

[[nodiscard]] bool FlushManualVertexBufferRange(const SDeviceMemoryBlock &BufferMem, size_t Offset, size_t DataSize)
{
	VkMappedMemoryRange MemRange{};
	MemRange.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
	MemRange.memory = BufferMem.m_Mem;
	MemRange.offset = Offset;
	auto AlignmentMod = ((VkDeviceSize)DataSize % m_NonCoherentMemAlignment);
	auto AlignmentReq = (m_NonCoherentMemAlignment - AlignmentMod);
	if(AlignmentMod == 0)
		AlignmentReq = 0;
	MemRange.size = DataSize + AlignmentReq;
	if(MemRange.offset + MemRange.size > BufferMem.m_Size)
		MemRange.size = VK_WHOLE_SIZE;
	return vkFlushMappedMemoryRanges(m_VKDevice, 1, &MemRange) == VK_SUCCESS;
}

void FrameBlendImageBarrier(VkCommandBuffer &CommandBuffer, VkImage Image, VkImageLayout OldLayout, VkImageLayout NewLayout)
{
	VkImageMemoryBarrier Barrier{};
	Barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	Barrier.oldLayout = OldLayout;
	Barrier.newLayout = NewLayout;
	Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	Barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	Barrier.image = Image;
	Barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	Barrier.subresourceRange.baseMipLevel = 0;
	Barrier.subresourceRange.levelCount = 1;
	Barrier.subresourceRange.baseArrayLayer = 0;
	Barrier.subresourceRange.layerCount = 1;

	VkPipelineStageFlags SourceStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkPipelineStageFlags DestinationStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;

	if(OldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
	{
		Barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		Barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		SourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
		DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if(OldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		SourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		DestinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	}
	else if(OldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		Barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		Barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		SourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
		DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if(OldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		Barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		SourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		DestinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if(OldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && NewLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		Barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		Barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		SourceStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if(OldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
	{
		Barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		Barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
		SourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		DestinationStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	}
	else if(OldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		SourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		DestinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	}
	else
	{
		dbg_assert_failed("Unsupported frame blend layout transition. OldLayout=%d NewLayout=%d", (int)OldLayout, (int)NewLayout);
	}

	vkCmdPipelineBarrier(CommandBuffer, SourceStage, DestinationStage, 0, 0, nullptr, 0, nullptr, 1, &Barrier);
}

[[nodiscard]] bool RenderFrameBlend(VkCommandBuffer &MainCommandBuffer)
{
	if(m_LastPresentedSwapChainImageIndex >= m_vFrameBlendImages.size())
		return true;

	auto &FrameBlendImage = m_vFrameBlendImages[m_LastPresentedSwapChainImageIndex];
	if(!FrameBlendImage.m_Valid)
		return true;

	const float TotalBlendStrength = (g_Config.m_BcMotionBlurStrength / 95.0f) * 4.0f;
	if(TotalBlendStrength <= 0.0f)
		return true;
	constexpr float MaxBlendAlphaPerPass = 0.85f;
	const int RefPassCount = std::max(1, (int)std::ceil(TotalBlendStrength / MaxBlendAlphaPerPass));
	const float RefAlphaPerPass = TotalBlendStrength / (float)RefPassCount;
	const float RefAlpha60 = 1.0f - std::pow(1.0f - RefAlphaPerPass, RefPassCount);
	const float FrameTime = BcMotionBlurAdvanceFrameTime(m_FrameBlendLastTime);
	const float EffectiveAlpha = BcMotionBlurPersistence(RefAlpha60, FrameTime);
	if(EffectiveAlpha <= 0.0f)
		return true;

	const int BlendPassCount = std::max(1, (int)std::ceil(std::log(1.0f - EffectiveAlpha) / std::log(1.0f - MaxBlendAlphaPerPass)));
	const float BlendAlphaPerPass = 1.0f - std::pow(1.0f - EffectiveAlpha, 1.0f / (float)BlendPassCount);

	const bool UseSecondaryCommandBuffer = m_ThreadCount > 1;
	VkCommandBuffer CommandBuffer = MainCommandBuffer;
	if(UseSecondaryCommandBuffer)
	{
		CommandBuffer = m_vFrameBlendCommandBuffers[m_CurImageIndex];
		vkResetCommandBuffer(CommandBuffer, VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT);

		VkCommandBufferInheritanceInfo InheritanceInfo{};
		InheritanceInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
		InheritanceInfo.framebuffer = m_vFramebufferList[m_CurImageIndex];
		InheritanceInfo.occlusionQueryEnable = VK_FALSE;
		InheritanceInfo.renderPass = m_VKRenderPass;
		InheritanceInfo.subpass = 0;

		VkCommandBufferBeginInfo BeginInfo{};
		BeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		BeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
		BeginInfo.pInheritanceInfo = &InheritanceInfo;

		if(vkBeginCommandBuffer(CommandBuffer, &BeginInfo) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_RECORDING, "Frame blend command buffer cannot be filled anymore.");
			return false;
		}
	}

	if(!DrawFrameTexture(CommandBuffer, FrameBlendImage.m_DescriptorSet.m_Descriptor, {IGraphics::SFrameEffect::EMode::OVERLAY, BlendAlphaPerPass}, BlendPassCount))
		return false;

	if(UseSecondaryCommandBuffer)
	{
		if(vkEndCommandBuffer(CommandBuffer) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_RECORDING, "Frame blend command buffer cannot be ended anymore.");
			return false;
		}
		vkCmdExecuteCommands(MainCommandBuffer, 1, &CommandBuffer);
	}

	return true;
}

void CopyFrameToFrameBlendHistory(VkCommandBuffer &CommandBuffer)
{
	if(m_CurImageIndex >= m_vFrameBlendImages.size() || m_CurImageIndex >= m_vSwapChainImages.size())
		return;

	auto &FrameBlendImage = m_vFrameBlendImages[m_CurImageIndex];
	auto &SwapImage = m_vSwapChainImages[m_CurImageIndex];

	FrameBlendImageBarrier(CommandBuffer, FrameBlendImage.m_Image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	FrameBlendImageBarrier(CommandBuffer, SwapImage, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	VkImageCopy Region{};
	Region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	Region.srcSubresource.mipLevel = 0;
	Region.srcSubresource.baseArrayLayer = 0;
	Region.srcSubresource.layerCount = 1;
	Region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	Region.dstSubresource.mipLevel = 0;
	Region.dstSubresource.baseArrayLayer = 0;
	Region.dstSubresource.layerCount = 1;
	Region.extent.width = m_VKSwapImgAndViewportExtent.m_SwapImageViewport.width;
	Region.extent.height = m_VKSwapImgAndViewportExtent.m_SwapImageViewport.height;
	Region.extent.depth = 1;

	vkCmdCopyImage(CommandBuffer, SwapImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, FrameBlendImage.m_Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &Region);

	FrameBlendImageBarrier(CommandBuffer, FrameBlendImage.m_Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	FrameBlendImageBarrier(CommandBuffer, SwapImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

	FrameBlendImage.m_Valid = true;
}

void DestroyLoadingReadback()
{
	auto &Read = m_LoadingReadback;
	if(Read.m_Command)
		vkFreeCommandBuffers(m_VKDevice, m_vCommandPools[0], 1, &Read.m_Command);
	if(Read.m_Fence)
		vkDestroyFence(m_VKDevice, Read.m_Fence, nullptr);
	if(Read.m_Buffer)
		vkDestroyBuffer(m_VKDevice, Read.m_Buffer, nullptr);
	if(Read.m_Memory)
		vkFreeMemory(m_VKDevice, Read.m_Memory, nullptr);
	Read = {};
}

void SaveFrameHistory(VkCommandBuffer &CommandBuffer, bool MotionBlur)
{
	if(m_LoadingReadback.m_Pending && vkGetFenceStatus(m_VKDevice, m_LoadingReadback.m_Fence) == VK_SUCCESS)
		DestroyLoadingReadback();

	const bool Enabled = g_Config.m_BcAnimations && g_Config.m_BcServerLoading;
	const int64_t Now = Enabled ? time_get() : 0;
	const bool Save = Enabled && (m_SaveLoadingFrame || m_SavedFrameIndex == UINT32_MAX || Now - m_SavedFrameTime >= time_freq() / 30);
	m_SaveLoadingFrame = false;
	if(!Enabled)
		m_SavedFrameIndex = UINT32_MAX;
	if(MotionBlur || Save)
	{
		CopyFrameToFrameBlendHistory(CommandBuffer);
		if(Enabled)
		{
			m_SavedFrameIndex = m_CurImageIndex;
			m_SavedFrameTime = Now;
		}
	}
}

bool SubmitLoadingReadback(VkImage Source, VkExtent2D Extent, size_t Size)
{
	auto &Read = m_LoadingReadback;
	VkBufferCreateInfo BufferInfo{};
	BufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	BufferInfo.size = Size;
	BufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	BufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	VkBuffer Buffer;
	if(vkCreateBuffer(m_VKDevice, &BufferInfo, nullptr, &Buffer) != VK_SUCCESS)
		return false;
	Read.m_Buffer = Buffer;

	VkMemoryRequirements Requirements;
	vkGetBufferMemoryRequirements(m_VKDevice, Read.m_Buffer, &Requirements);
	VkPhysicalDeviceMemoryProperties Properties;
	vkGetPhysicalDeviceMemoryProperties(m_VKGPU, &Properties);
	VkMemoryAllocateInfo Alloc{};
	Alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	Alloc.allocationSize = Requirements.size;
	Alloc.memoryTypeIndex = UINT32_MAX;
	for(uint32_t i = 0; i < Properties.memoryTypeCount; ++i)
	{
		const auto Flags = Properties.memoryTypes[i].propertyFlags;
		if((Requirements.memoryTypeBits & (1u << i)) && (Flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
		{
			Alloc.memoryTypeIndex = i;
			if(Flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
				break;
		}
	}
	VkDeviceMemory Memory;
	if(Alloc.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(m_VKDevice, &Alloc, nullptr, &Memory) != VK_SUCCESS)
		return false;
	Read.m_Memory = Memory;
	if(vkBindBufferMemory(m_VKDevice, Read.m_Buffer, Read.m_Memory, 0) != VK_SUCCESS)
		return false;

	VkCommandBufferAllocateInfo CmdInfo{};
	CmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	CmdInfo.commandPool = m_vCommandPools[0];
	CmdInfo.commandBufferCount = 1;
	CmdInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	if(vkAllocateCommandBuffers(m_VKDevice, &CmdInfo, &Read.m_Command) != VK_SUCCESS)
		return false;

	VkCommandBufferBeginInfo Begin{};
	Begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	Begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if(vkBeginCommandBuffer(Read.m_Command, &Begin) != VK_SUCCESS)
		return false;
	FrameBlendImageBarrier(Read.m_Command, Source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	VkBufferImageCopy Region{};
	Region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	Region.imageSubresource.layerCount = 1;
	Region.imageExtent = {Extent.width, Extent.height, 1};
	vkCmdCopyImageToBuffer(Read.m_Command, Source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, Read.m_Buffer, 1, &Region);
	FrameBlendImageBarrier(Read.m_Command, Source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	VkMemoryBarrier Barrier{};
	Barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	Barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(Read.m_Command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &Barrier, 0, nullptr, 0, nullptr);
	if(vkEndCommandBuffer(Read.m_Command) != VK_SUCCESS)
		return false;

	VkFenceCreateInfo FenceInfo{};
	FenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	VkFence Fence;
	if(vkCreateFence(m_VKDevice, &FenceInfo, nullptr, &Fence) != VK_SUCCESS)
		return false;
	Read.m_Fence = Fence;
	VkSubmitInfo Submit{};
	Submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	Submit.commandBufferCount = 1;
	Submit.pCommandBuffers = &Read.m_Command;
	return vkQueueSubmit(m_VKGraphicsQueue, 1, &Submit, Read.m_Fence) == VK_SUCCESS;
}

void ReadLoadingFrame(CImageInfo &Image)
{
	auto &Read = m_LoadingReadback;
	if(m_RenderingPaused || Read.m_Pending || m_SavedFrameIndex >= m_vFrameBlendImages.size())
		return;
	const auto &Frame = m_vFrameBlendImages[m_SavedFrameIndex];
	const bool Bgra = m_VKSurfFormat.format == VK_FORMAT_B8G8R8A8_UNORM;
	if(!Frame.m_Valid || (!Bgra && m_VKSurfFormat.format != VK_FORMAT_R8G8B8A8_UNORM))
		return;

	const auto Extent = m_VKSwapImgAndViewportExtent.GetPresentedImageViewport();
	const auto Size = m_VKSwapImgAndViewportExtent.m_SwapImageViewport;
	if(!Extent.width || !Extent.height || Extent.width > Size.width || Extent.height > Size.height || Extent.width > SIZE_MAX / 4 / Extent.height)
		return;
	const size_t Bytes = (size_t)Extent.width * Extent.height * 4;
	if(!SubmitLoadingReadback(Frame.m_Image, Extent, Bytes))
	{
		DestroyLoadingReadback();
		return;
	}
	if(vkWaitForFences(m_VKDevice, 1, &Read.m_Fence, VK_TRUE, 100000000) != VK_SUCCESS)
	{
		Read.m_Pending = true;
		return;
	}

	void *pData = nullptr;
	if(vkMapMemory(m_VKDevice, Read.m_Memory, 0, VK_WHOLE_SIZE, 0, &pData) == VK_SUCCESS)
	{
		VkMappedMemoryRange Range{};
		Range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
		Range.memory = Read.m_Memory;
		Range.size = VK_WHOLE_SIZE;
		if(vkInvalidateMappedMemoryRanges(m_VKDevice, 1, &Range) == VK_SUCCESS)
		{
			Image.m_Width = Extent.width;
			Image.m_Height = Extent.height;
			Image.m_Format = CImageInfo::FORMAT_RGBA;
			Image.Allocate();
			if(Image.m_pData)
			{
				mem_copy(Image.m_pData, pData, Bytes);
				for(size_t i = 0; i < Bytes; i += 4)
				{
					if(Bgra)
						std::swap(Image.m_pData[i], Image.m_pData[i + 2]);
					Image.m_pData[i + 3] = 255;
				}
			}
			else
				Image.Free();
		}
		vkUnmapMemory(m_VKDevice, Read.m_Memory);
	}
	DestroyLoadingReadback();
}

[[nodiscard]] bool DrawFrameTexture(VkCommandBuffer CommandBuffer, VkDescriptorSet Descriptor, const IGraphics::SFrameEffect &Effect, int BlendPassCount)
{
	CCommandBuffer::SState State{};
	State.m_BlendMode = EBlendMode::ALPHA;
	State.m_WrapMode = EWrapMode::CLAMP;
	State.m_Texture = 0;
	State.m_ScreenTL = vec2(0.0f, 0.0f);
	auto Viewport = m_VKSwapImgAndViewportExtent.GetPresentedImageViewport();
	State.m_ScreenBR = vec2((float)Viewport.width, (float)Viewport.height);
	State.m_ClipEnable = false;

	SRenderCommandExecuteBuffer ExecBuffer{};
	ExecBuffer.m_ThreadIndex = MAIN_THREAD_INDEX;
	ExecBuffer.m_IndexBuffer = m_IndexBuffer;
	ExecBufferFillDynamicStates(State, ExecBuffer);

	bool IsTextured;
	size_t BlendModeIndex;
	size_t DynamicIndex;
	size_t AddressModeIndex;
	GetStateIndices(ExecBuffer, State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);

	auto &PipeLayout = GetStandardPipeLayout(false, true, BlendModeIndex, DynamicIndex);
	auto &PipeLine = GetStandardPipe(false, true, BlendModeIndex, DynamicIndex);
	TBcFrameVertices aVertices;
	const auto Extent = m_VKSwapImgAndViewportExtent.m_SwapImageViewport;
	const bool Transition = Effect.m_Mode != IGraphics::SFrameEffect::EMode::OVERLAY || m_InlineFrameEffect;
	if(!Extent.width || !Extent.height || !Viewport.width || !Viewport.height)
		return false;
	const vec2 Scale = Transition ? State.m_ScreenBR / vec2(Extent.width, Extent.height) : vec2(1, 1);
	const int Count = BcFrameVertices(aVertices, Effect, State.m_ScreenBR, Scale, false);
	const size_t Size = sizeof(CCommandBuffer::SVertex) * 4 * Count;

	VkBuffer VKBuffer;
	SDeviceMemoryBlock VKBufferMem;
	size_t BufferOff = 0;
	if(!CreateStreamVertexBuffer(MAIN_THREAD_INDEX, VKBuffer, VKBufferMem, BufferOff, aVertices.data(), Size))
		return false;
	if(!Transition && !FlushManualVertexBufferRange(VKBufferMem, BufferOff, Size))
		return false;

	if(Effect.m_Mode != IGraphics::SFrameEffect::EMode::OVERLAY)
	{
		if(!m_InlineFrameEffect)
		{
			FinishFrameDraws(CommandBuffer);
			m_LastCommandsInPipeThreadIndex = std::numeric_limits<decltype(m_LastCommandsInPipeThreadIndex)>::max();
			m_InlineFrameEffect = true;
		}
		vkCmdEndRenderPass(CommandBuffer);
		CopyFrameToFrameBlendHistory(CommandBuffer);
		m_vFrameBlendImages[m_CurImageIndex].m_Valid = false;
		if(m_SavedFrameIndex == m_CurImageIndex)
			m_SavedFrameIndex = UINT32_MAX;
		BeginFramePass(CommandBuffer);
	}
	m_vLastPipeline[MAIN_THREAD_INDEX] = VK_NULL_HANDLE;
	vkCmdBindPipeline(CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, PipeLine);
	if(ExecBuffer.m_HasDynamicState)
	{
		vkCmdSetViewport(CommandBuffer, 0, 1, &ExecBuffer.m_Viewport);
		vkCmdSetScissor(CommandBuffer, 0, 1, &ExecBuffer.m_Scissor);
	}

	std::array<VkBuffer, 1> aVertexBuffers = {VKBuffer};
	std::array<VkDeviceSize, 1> aOffsets = {(VkDeviceSize)BufferOff};
	vkCmdBindVertexBuffers(CommandBuffer, 0, 1, aVertexBuffers.data(), aOffsets.data());
	vkCmdBindIndexBuffer(CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

	std::array<float, 4 * 2> aMatrix;
	GetStateMatrix(State, aMatrix);
	PushPrimitiveConstants(CommandBuffer, PipeLayout, aMatrix, false);
	vkCmdBindDescriptorSets(CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, PipeLayout, 0, 1, &Descriptor, 0, nullptr);
	for(int Pass = 0; Pass < BlendPassCount; ++Pass)
		vkCmdDrawIndexed(CommandBuffer, 6 * Count, 1, 0, 0, 0);
	return true;
}

[[nodiscard]] bool Cmd_FrameEffect(const IGraphics::SFrameEffect &Effect)
{
	using EMode = IGraphics::SFrameEffect::EMode;
	if(m_RenderingPaused || m_CurImageIndex >= m_vFrameBlendImages.size() || m_CurImageIndex >= m_vSwapChainImages.size())
		return true;
	if(Effect.m_Mode == EMode::SAVE_LOADING)
	{
		m_SaveLoadingFrame = true;
		return true;
	}

	const bool Captured = m_FrameCaptured;
	m_FrameCaptured = false;
	if(Effect.m_Mode == EMode::OVERLAY && !Captured)
		return true;
	auto &Frame = m_vFrameBlendImages[m_CurImageIndex];
	if(Frame.m_OpaqueView == VK_NULL_HANDLE)
	{
		Frame.m_OpaqueView = CreateImageView(Frame.m_Image, m_VKSurfFormat.format, VK_IMAGE_VIEW_TYPE_2D, 1, 1, true);
		if(Frame.m_OpaqueView == VK_NULL_HANDLE)
			return true;
	}
	if(Frame.m_OpaqueSet.m_Descriptor == VK_NULL_HANDLE)
	{
		const auto &vPools = m_StandardTextureDescrPool.m_vPools;
		if(std::none_of(vPools.begin(), vPools.end(), [](const auto &Pool) { return Pool.m_CurSize < Pool.m_Size; }) ||
			!CreateFrameBlendDescriptorSet(Frame.m_OpaqueView, Frame.m_OpaqueSet))
			return true;
	}

	if(DrawFrameTexture(GetMainGraphicCommandBuffer(), Frame.m_OpaqueSet.m_Descriptor, Effect, 1))
		m_FrameCaptured = Effect.m_Mode == EMode::CAPTURE;
	return true;
}
