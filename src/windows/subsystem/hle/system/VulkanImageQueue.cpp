#include "VulkanImageQueue.h"
#include "stub-libmediandk-image-reader.h"
#include "abi/Arm64ExecutionBridge.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <limits>

namespace stone::windows {
bool VulkanImageQueueFormat(VkFormat format)
{
    return format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB ||
           format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
}

VulkanImageQueue::VulkanImageQueue(VkDevice device, PFN_vkGetDeviceProcAddr lookup,
                                   const VkPhysicalDeviceMemoryProperties& memory, VkExtent2D extent, VkFormat format,
                                   std::shared_ptr<AndroidImageQueue> queue, uint32_t imageCount, bool diagnostics)
    : device_(device), lookup_(lookup), memory_(memory), extent_(extent), format_(format), queue_(std::move(queue)),
      frames_(imageCount), diagnostics_(diagnostics)
{
}

VulkanImageQueue::~VulkanImageQueue()
{
    // Guest swapchain destruction already requires completion of its uses.
    // Also complete the bridge's own submissions before freeing mapped storage.
    if (std::ranges::any_of(frames_, [](const Frame& frame) {
            return frame.submitted;
        }))
        Function<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(device_);
    for (auto& frame : frames_)
        Destroy(frame);
}

void VulkanImageQueue::Destroy(Frame& frame)
{
    if (frame.mapped)
        Function<PFN_vkUnmapMemory>("vkUnmapMemory")(device_, frame.memory);
    if (frame.pool)
        Function<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(device_, frame.pool, nullptr);
    if (frame.buffer)
        Function<PFN_vkDestroyBuffer>("vkDestroyBuffer")(device_, frame.buffer, nullptr);
    if (frame.memory)
        Function<PFN_vkFreeMemory>("vkFreeMemory")(device_, frame.memory, nullptr);
    if (frame.fence)
        Function<PFN_vkDestroyFence>("vkDestroyFence")(device_, frame.fence, nullptr);
    if (frame.ready)
        Function<PFN_vkDestroySemaphore>("vkDestroySemaphore")(device_, frame.ready, nullptr);
    frame = {};
}

VkResult VulkanImageQueue::Initialize(Frame& frame, uint32_t family)
{
    if (frame.command)
        return frame.family == family ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
    if (!VulkanImageQueueFormat(format_) || !extent_.width || !extent_.height ||
        extent_.width > (std::numeric_limits<size_t>::max() / 4) / extent_.height)
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(extent_.width) * extent_.height * 4;
    const VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                    nullptr,
                                    0,
                                    bytes,
                                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    VK_SHARING_MODE_EXCLUSIVE,
                                    0,
                                    nullptr};
    auto result = Function<PFN_vkCreateBuffer>("vkCreateBuffer")(device_, &buffer, nullptr, &frame.buffer);
    if (result != VK_SUCCESS)
        return result;
    VkMemoryRequirements requirements{};
    Function<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(device_, frame.buffer, &requirements);
    uint32_t type = memory_.memoryTypeCount;
    unsigned bestScore = 0;
    for (uint32_t i = 0; i < memory_.memoryTypeCount; ++i) {
        const auto flags = memory_.memoryTypes[i].propertyFlags;
        if ((requirements.memoryTypeBits & (1u << i)) && (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
            // Upload heaps can be coherent but write-combined. Reading them
            // pixel by pixel is extremely slow; prefer a cached readback heap,
            // even if it requires explicit invalidation after the GPU fence.
            const unsigned score = ((flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ? 2u : 0u) |
                                   ((flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ? 1u : 0u);
            if (type == memory_.memoryTypeCount || score > bestScore) {
                type = i;
                bestScore = score;
            }
        }
    }
    if (type == memory_.memoryTypeCount)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    frame.coherent = (memory_.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
    frame.cached = (memory_.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;
    const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, requirements.size, type};
    result = Function<PFN_vkAllocateMemory>("vkAllocateMemory")(device_, &allocation, nullptr, &frame.memory);
    if (result != VK_SUCCESS)
        return result;
    result = Function<PFN_vkBindBufferMemory>("vkBindBufferMemory")(device_, frame.buffer, frame.memory, 0);
    if (result != VK_SUCCESS)
        return result;
    result = Function<PFN_vkMapMemory>("vkMapMemory")(device_, frame.memory, 0, VK_WHOLE_SIZE, 0, &frame.mapped);
    if (result != VK_SUCCESS)
        return result;
    const VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, family};
    result = Function<PFN_vkCreateCommandPool>("vkCreateCommandPool")(device_, &pool, nullptr, &frame.pool);
    if (result != VK_SUCCESS)
        return result;
    const VkCommandBufferAllocateInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, frame.pool,
                                              VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    result = Function<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(device_, &command, &frame.command);
    if (result != VK_SUCCESS)
        return result;
    const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    result = Function<PFN_vkCreateFence>("vkCreateFence")(device_, &fence, nullptr, &frame.fence);
    if (result != VK_SUCCESS)
        return result;
    const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    result = Function<PFN_vkCreateSemaphore>("vkCreateSemaphore")(device_, &semaphore, nullptr, &frame.ready);
    frame.family = family;
    return result;
}

VkResult VulkanImageQueue::Capture(Frame& frame, VkQueue queue, VkImage image, const VkPresentInfoKHR& info)
{
    auto result = Function<PFN_vkResetCommandPool>("vkResetCommandPool")(device_, frame.pool, 0);
    if (result != VK_SUCCESS)
        return result;
    result = Function<PFN_vkResetFences>("vkResetFences")(device_, 1, &frame.fence);
    if (result != VK_SUCCESS)
        return result;
    const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                         VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    result = Function<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(frame.command, &begin);
    if (result != VK_SUCCESS)
        return result;
    VkImageMemoryBarrier imageBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                      nullptr,
                                      VK_ACCESS_MEMORY_WRITE_BIT,
                                      VK_ACCESS_TRANSFER_READ_BIT,
                                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                      VK_QUEUE_FAMILY_IGNORED,
                                      VK_QUEUE_FAMILY_IGNORED,
                                      image,
                                      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    const auto barrier = Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
    barrier(frame.command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
            nullptr, 1, &imageBarrier);
    const VkBufferImageCopy copy{
        0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {extent_.width, extent_.height, 1}};
    Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(
        frame.command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, frame.buffer, 1, &copy);
    imageBarrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    imageBarrier.dstAccessMask = 0;
    imageBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    imageBarrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    const VkBufferMemoryBarrier hostBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                            nullptr,
                                            VK_ACCESS_TRANSFER_WRITE_BIT,
                                            VK_ACCESS_HOST_READ_BIT,
                                            VK_QUEUE_FAMILY_IGNORED,
                                            VK_QUEUE_FAMILY_IGNORED,
                                            frame.buffer,
                                            0,
                                            VK_WHOLE_SIZE};
    barrier(frame.command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &hostBarrier,
            1, &imageBarrier);
    result = Function<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(frame.command);
    if (result != VK_SUCCESS)
        return result;
    const std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    const VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO,
                              nullptr,
                              info.waitSemaphoreCount,
                              info.pWaitSemaphores,
                              stages.data(),
                              1,
                              &frame.command,
                              1,
                              &frame.ready};
    result = Function<PFN_vkQueueSubmit>("vkQueueSubmit")(queue, 1, &submit, frame.fence);
    if (result != VK_SUCCESS)
        return result;
    frame.submitted = true;
    return Function<PFN_vkWaitForFences>("vkWaitForFences")(device_, 1, &frame.fence, VK_TRUE, UINT64_MAX);
}

VkResult VulkanImageQueue::Publish(const Frame& frame)
{
    if (!frame.coherent) {
        const VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, frame.memory, 0, VK_WHOLE_SIZE};
        const auto result =
            Function<PFN_vkInvalidateMappedMemoryRanges>("vkInvalidateMappedMemoryRanges")(device_, 1, &range);
        if (result != VK_SUCCESS)
            return result;
    }
    AndroidNativeWindowBuffer buffer{};
    if (LockAndroidImageQueue(*queue_, buffer, nullptr) != 0)
        return VK_ERROR_SURFACE_LOST_KHR;
    if (buffer.width <= 0 || buffer.height <= 0 || static_cast<uint32_t>(buffer.width) != extent_.width ||
        static_cast<uint32_t>(buffer.height) != extent_.height || buffer.format != 1) {
        CancelAndroidImageQueue(*queue_);
        return VK_ERROR_OUT_OF_DATE_KHR;
    }
    const bool bgra = format_ == VK_FORMAT_B8G8R8A8_UNORM || format_ == VK_FORMAT_B8G8R8A8_SRGB;
    for (uint32_t y = 0; y < extent_.height; ++y) {
        const auto* source = static_cast<const uint8_t*>(frame.mapped) + static_cast<size_t>(y) * extent_.width * 4;
        auto* target = static_cast<uint8_t*>(buffer.bits) + static_cast<size_t>(y) * buffer.stride * 4;
        if (!bgra) {
            std::memcpy(target, source, static_cast<size_t>(extent_.width) * 4);
            auto* pixels = reinterpret_cast<uint32_t*>(target);
            for (uint32_t x = 0; x < extent_.width; ++x)
                pixels[x] |= 0xff000000;
        }
        else {
            for (uint32_t x = 0; x < extent_.width; ++x) {
                target[x * 4] = source[x * 4 + 2];
                target[x * 4 + 1] = source[x * 4 + 1];
                target[x * 4 + 2] = source[x * 4];
                // OPAQUE presentation ignores the image's alpha channel. The
                // software compositor must see the same result as native WSI.
                target[x * 4 + 3] = 255;
            }
        }
    }
    bool colored = false;
    if (diagnostics_ && (!colored_ || (published_ + 1) % 120 == 0)) {
        for (uint32_t y = 0; y < extent_.height && !colored; ++y) {
            const auto* row = static_cast<const uint32_t*>(buffer.bits) + static_cast<size_t>(y) * buffer.stride;
            for (uint32_t x = 0; x < extent_.width; ++x) {
                if (row[x] & 0x00ffffff) {
                    colored = true;
                    break;
                }
            }
        }
    }
    if (PostAndroidImageQueue(*queue_) != 0)
        return VK_ERROR_SURFACE_LOST_KHR;
    if (diagnostics_) {
        const auto now = std::chrono::steady_clock::now();
        if (++published_ == 1)
            firstPublish_ = now;
        if (published_ == 1 || (colored && !colored_) || published_ % 120 == 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - firstPublish_).count();
            std::fprintf(stderr,
                         "[android-vulkan] software-frame=%llu extent=%ux%u content=%s source-alpha=%u "
                         "elapsed-ms=%lld host-cached=%u\n",
                         static_cast<unsigned long long>(published_), extent_.width, extent_.height,
                         colored ? "colored" : "black", static_cast<const uint8_t*>(frame.mapped)[3],
                         static_cast<long long>(elapsed), frame.cached ? 1u : 0u);
        }
        colored_ = colored_ || colored;
    }
    return VK_SUCCESS;
}

VkResult VulkanImageQueue::Present(VkQueue queue, uint32_t family, VkImage image, uint32_t index, VkPresentInfoKHR info)
{
    const std::lock_guard lock(mutex_);
    if (failure_ != VK_SUCCESS)
        return failure_;
    if (info.swapchainCount != 1 || index >= frames_.size())
        return VK_ERROR_INITIALIZATION_FAILED;
    auto& frame = frames_[index];
    auto result = Initialize(frame, family);
    if (result != VK_SUCCESS) {
        if (!frame.submitted)
            Destroy(frame);
        return result;
    }
    result = Capture(frame, queue, image, info);
    if (result != VK_SUCCESS) {
        failure_ = result;
        return result;
    }
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &frame.ready;
    result = Function<PFN_vkQueuePresentKHR>("vkQueuePresentKHR")(queue, &info);
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
        const auto publish = Publish(frame);
        if (publish != VK_SUCCESS) {
            if (info.pResults)
                *info.pResults = publish;
            failure_ = publish;
            return publish;
        }
    }
    else
        failure_ = result;
    return result;
}
}
