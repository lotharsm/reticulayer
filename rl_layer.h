// rl_layer.h: the dispatch tables.
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// ---------------------------------------------------------------------------------------------
// Dispatch
// ---------------------------------------------------------------------------------------------
template <class T>
static void* Key(T dispatchable) {
    return *reinterpret_cast<void**>(dispatchable);
}

struct InstanceData {
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkDestroyInstance DestroyInstance;
    PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
    PFN_vkGetPhysicalDeviceMemoryProperties2 GetPhysicalDeviceMemoryProperties2;  // null where the instance has none
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR;  // three swapchain images; null without VK_KHR_surface
};

// the next layer's device functions the layer calls: one list for the members of DeviceData and for their loading in
// Layer_vkCreateDevice (F(name) is given the name without "vk")
#define RL_DEVICE_FUNCS(F) \
    F(DestroyDevice) \
    F(CreateSampler) \
    F(CreateShaderModule) \
    F(CreateGraphicsPipelines) \
    F(CreatePipelineLayout) \
    F(AllocateCommandBuffers) \
    F(CreateImage) \
    F(CreateImageView) \
    F(CreateFramebuffer) \
    F(CreateRenderPass) \
    F(DestroyRenderPass) \
    F(CmdClearAttachments) \
    F(CmdClearColorImage) \
    F(CmdCopyImageToBuffer) \
    F(CmdCopyImageToBuffer2) \
    F(CmdCopyImageToBuffer2KHR) \
    F(CmdSetScissor) \
    F(CmdEndRenderPass) \
    F(DestroyFramebuffer) \
    F(CmdPipelineBarrier2) \
    F(CmdPipelineBarrier2KHR) \
    F(CreateDescriptorSetLayout) \
    F(AllocateDescriptorSets) \
    F(UpdateDescriptorSets) \
    F(UpdateDescriptorSetWithTemplate) \
    F(UpdateDescriptorSetWithTemplateKHR) \
    F(CreateSwapchainKHR) \
    F(GetSwapchainImagesKHR) \
    F(QueuePresentKHR) \
    F(BeginCommandBuffer) \
    F(CmdBeginRenderPass) \
    F(CmdBindPipeline) \
    F(CmdBindDescriptorSets) \
    F(CmdDraw) \
    F(CmdDrawIndexed) \
    F(CmdBindVertexBuffers) \
    F(CmdSetViewport) \
    F(CmdPushConstants) \
    F(QueueSubmit) \
    F(QueueSubmit2) \
    F(QueueSubmit2KHR) \
    F(CmdBlitImage) \
    F(CmdCopyImage) \
    F(DestroySampler) \
    F(DestroyPipelineLayout) \
    F(DestroyDescriptorSetLayout) \
    F(CreateDescriptorPool) \
    F(DestroyDescriptorPool) \
    F(ResetDescriptorPool) \
    F(FreeDescriptorSets) \
    F(DestroyShaderModule) \
    F(DestroyPipeline) \
    F(BindBufferMemory) \
    F(BindBufferMemory2) \
    F(BindImageMemory) \
    F(MapMemory) \
    F(UnmapMemory) \
    F(FreeMemory) \
    F(CmdCopyBufferToImage) \
    F(CmdCopyBufferToImage2) \
    F(CmdCopyBufferToImage2KHR) \
    F(EndCommandBuffer) /* edge_defer_copy= */ \
    F(CmdExecuteCommands) \
    F(CmdClearDepthStencilImage) \
    F(CmdResolveImage) \
    F(CmdCopyImage2) \
    F(CmdCopyImage2KHR) \
    F(CmdBlitImage2) \
    F(CmdBlitImage2KHR) \
    F(CmdResolveImage2) \
    F(CmdResolveImage2KHR) \
    F(CmdBeginRenderPass2) \
    F(CmdBeginRenderPass2KHR) \
    F(CmdBeginRendering) \
    F(CmdBeginRenderingKHR) \
    F(CreateBuffer) \
    F(DestroyBuffer) \
    F(GetBufferMemoryRequirements) \
    F(GetImageMemoryRequirements) \
    F(AllocateMemory) \
    F(DestroyImage) \
    F(DestroyImageView) \
    F(CmdPipelineBarrier) \
    F(CreateComputePipelines) \
    F(CmdDispatch) \
    F(CreateQueryPool) /* gpu_timing= */ \
    F(DestroyQueryPool) \
    F(CmdResetQueryPool) \
    F(CmdWriteTimestamp) \
    F(GetQueryPoolResults)
struct DeviceData {
    VkDevice device;
    PFN_vkGetDeviceProcAddr gdpa;
#define F(name) PFN_vk##name name;
    RL_DEVICE_FUNCS(F)
#undef F
    float tsPeriod = 1.0f;  // ns per timestamp tick
    bool tsOk = false;      // timestamps on graphics and compute queues
    VkPhysicalDeviceMemoryProperties memProps;  // memory types for the layer's own images and buffers (MemType)
    std::vector<VkDescriptorPool> ownPools;  // pools for shadow sets (guarded by g_st)
    bool dualSrc = false;   // created with dualSrcBlend (seam_blend / hole_fill; see g_dualSrc)
};

static std::mutex g_dispMtx;
static std::unordered_map<void*, InstanceData*> g_instances;
static std::unordered_map<void*, DeviceData*> g_devices;
static VkInstance g_lastInstance = VK_NULL_HANDLE;
// every instance by its dispatch key (added in both modes; removed only when vkDestroyInstance is intercepted, i.e. in
// the game: a stale entry outside it is never looked up again): a physical device carries its instance's key, so vkCreateDevice finds
// the instance it belongs to (g_lastInstance only when the key is unknown)
static std::unordered_map<void*, VkInstance> g_instByKey;
static PFN_vkGetInstanceProcAddr g_passGipa = nullptr;  // next layer's GIPA, used in pass-through mode

template <class T>
static InstanceData* Inst(T h) {
    std::lock_guard<std::mutex> l(g_dispMtx);
    auto it = g_instances.find(Key(h));
    return it == g_instances.end() ? nullptr : it->second;
}

template <class T>
static DeviceData* Dev(T h) {
    std::lock_guard<std::mutex> l(g_dispMtx);
    auto it = g_devices.find(Key(h));
    return it == g_devices.end() ? nullptr : it->second;
}
