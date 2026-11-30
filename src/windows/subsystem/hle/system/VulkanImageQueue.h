#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan_core.h>
#include <chrono>
#include <memory>
#include <mutex>
#include <vector>

namespace stone::windows {
struct AndroidImageQueue;

bool VulkanImageQueueFormat(VkFormat format);

// Private host resources never enter the guest handle tables. Each WSI image
// has its own present semaphore, reused only when that image is acquired again.
class VulkanImageQueue {
public:
    VulkanImageQueue(VkDevice device, PFN_vkGetDeviceProcAddr lookup, const VkPhysicalDeviceMemoryProperties& memory,
                     VkExtent2D extent, VkFormat format, std::shared_ptr<AndroidImageQueue> queue, uint32_t imageCount,
                     bool diagnostics = false);
    ~VulkanImageQueue();
    VkResult Present(VkQueue queue, uint32_t family, VkImage image, uint32_t index, VkPresentInfoKHR info);

private:
    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer command = VK_NULL_HANDLE;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore ready = VK_NULL_HANDLE;
        void* mapped = nullptr;
        uint32_t family = 0;
        bool coherent = false;
        bool submitted = false;
        bool cached = false;
    };

    template <typename F> F Function(const char* name) const
    {
        return reinterpret_cast<F>(lookup_(device_, name));
    }

    VkResult Initialize(Frame& frame, uint32_t family);
    void Destroy(Frame& frame);
    VkResult Capture(Frame& frame, VkQueue queue, VkImage image, const VkPresentInfoKHR& info);
    VkResult Publish(const Frame& frame);

    VkDevice device_;
    PFN_vkGetDeviceProcAddr lookup_;
    VkPhysicalDeviceMemoryProperties memory_;
    VkExtent2D extent_;
    VkFormat format_;
    std::shared_ptr<AndroidImageQueue> queue_;
    std::vector<Frame> frames_;
    std::mutex mutex_;
    VkResult failure_ = VK_SUCCESS;
    bool diagnostics_;
    uint64_t published_ = 0;
    bool colored_ = false;
    std::chrono::steady_clock::time_point firstPublish_;
};
}
