#include "../../support/test-suite.h"
#include "hle/system/stub-libvulkan.h"
#include "hle/system/stub-libandroid.h"
#include "hle/system/stub-libandroid-hardware-buffer.h"
#include "hle/system/stub-libmediandk-image-reader.h"
#include "abi/Arm64ExecutionBridge.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_android.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <type_traits>
#include <vector>

namespace stone::windows::test {
namespace {
struct VulkanProbe {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE, rendered = VK_NULL_HANDLE;
    std::shared_ptr<NativeWindow> window = std::make_shared<NativeWindow>();

    template <typename T> static uint64_t Argument(T value)
    {
        if constexpr (std::is_pointer_v<T>)
            return reinterpret_cast<uintptr_t>(value);
        else
            return static_cast<uint64_t>(value);
    }

    template <typename... T> uint64_t Call(std::string_view name, T... values)
    {
        std::array<uint64_t, 10> storage{};
        const std::array<uint64_t, sizeof...(T)> input{Argument(values)...};
        std::copy(input.begin(), input.end(), storage.begin());
        return CallArm64Vulkan(
            name, std::span<const uint64_t, 8>(storage.data(), 8), reinterpret_cast<uintptr_t>(storage.data() + 8),
            [](uintptr_t address, unsigned, bool) {
                return reinterpret_cast<uint8_t*>(address);
            },
            [](uintptr_t address, unsigned limit) {
                const auto* text = reinterpret_cast<const char*>(address);
                return std::string(text, strnlen_s(text, limit));
            },
            [](unsigned) {
                return 0.0f;
            },
            [&](uintptr_t address) {
                return address == reinterpret_cast<uintptr_t>(window.get()) ? window : nullptr;
            });
    }

    template <typename... T> void Check(std::string_view name, T... values)
    {
        const auto result = static_cast<int32_t>(Call(name, values...));
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
            throw std::runtime_error(std::string(name) + " returned " + std::to_string(result));
    }

    void Close()
    {
        if (device) {
            Check("vkDeviceWaitIdle", device);
            if (pool) {
                Call("vkDestroyCommandPool", device, pool, 0);
                pool = VK_NULL_HANDLE;
            }
            if (swapchain) {
                Call("vkDestroySwapchainKHR", device, swapchain, 0);
                swapchain = VK_NULL_HANDLE;
            }
            if (acquired) {
                Call("vkDestroySemaphore", device, acquired, 0);
                acquired = VK_NULL_HANDLE;
            }
            if (rendered) {
                Call("vkDestroySemaphore", device, rendered, 0);
                rendered = VK_NULL_HANDLE;
            }
            Call("vkDestroyDevice", device, 0);
            device = VK_NULL_HANDLE;
        }
        if (surface) {
            Call("vkDestroySurfaceKHR", instance, surface, 0);
            surface = VK_NULL_HANDLE;
        }
        if (instance) {
            Call("vkDestroyInstance", instance, 0);
            instance = VK_NULL_HANDLE;
        }
    }

    ~VulkanProbe()
    {
        try {
            Close();
        }
        catch (const std::exception& error) {
            std::cerr << "Vulkan test cleanup: " << error.what() << '\n';
        }
    }
};

void CheckVulkanSoftwareSurface()
{
    VulkanProbe probe;
    int notifications = 0;
    probe.window->imageQueue = CreateAndroidSoftwareSurfaceQueue(37, 23, [&] {
        ++notifications;
    });
    STONE_CHECK(probe.window->imageQueue);
    const char* extensions[]{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
    const VkInstanceCreateInfo instance{
        VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, nullptr, 0, nullptr, 2, extensions};
    probe.Check("vkCreateInstance", &instance, 0, &probe.instance);
    const VkAndroidSurfaceCreateInfoKHR surface{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, nullptr, 0,
                                                reinterpret_cast<ANativeWindow*>(probe.window.get())};
    probe.Check("vkCreateAndroidSurfaceKHR", probe.instance, &surface, 0, &probe.surface);
    VkSurfaceKHR duplicate = VK_NULL_HANDLE;
    STONE_CHECK(static_cast<int32_t>(probe.Call("vkCreateAndroidSurfaceKHR", probe.instance, &surface, 0,
                                                &duplicate)) == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR &&
                !duplicate);
    uint32_t count = 0;
    probe.Check("vkEnumeratePhysicalDevices", probe.instance, &count, 0);
    STONE_CHECK(count);
    std::vector<VkPhysicalDevice> devices(count);
    probe.Check("vkEnumeratePhysicalDevices", probe.instance, &count, devices.data());
    uint32_t family = UINT32_MAX;
    for (const auto device : devices) {
        probe.Call("vkGetPhysicalDeviceQueueFamilyProperties", device, &count, 0);
        for (uint32_t i = 0; i < count; ++i) {
            VkBool32 supported = VK_FALSE;
            probe.Check("vkGetPhysicalDeviceSurfaceSupportKHR", device, i, probe.surface, &supported);
            if (supported) {
                probe.physical = device;
                family = i;
                break;
            }
        }
        if (probe.physical)
            break;
    }
    STONE_CHECK(probe.physical && family != UINT32_MAX);
    VkPhysicalDeviceProperties properties{};
    probe.Call("vkGetPhysicalDeviceProperties", probe.physical, &properties);
    std::cout << "Vulkan software Surface device: " << properties.deviceName << '\n';
    const float priority = 1;
    const VkDeviceQueueCreateInfo queueInfo{
        VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &priority};
    const char* deviceExtension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    const VkDeviceCreateInfo device{
        VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &queueInfo, 0, nullptr, 1, &deviceExtension, nullptr};
    probe.Check("vkCreateDevice", probe.physical, &device, 0, &probe.device);
    VkQueue queue = VK_NULL_HANDLE;
    probe.Call("vkGetDeviceQueue", probe.device, family, 0, &queue);
    const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    probe.Check("vkCreateSemaphore", probe.device, &semaphore, 0, &probe.acquired);
    probe.Check("vkCreateSemaphore", probe.device, &semaphore, 0, &probe.rendered);
    const VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, family};
    probe.Check("vkCreateCommandPool", probe.device, &pool, 0, &probe.pool);
    VkCommandBuffer command = VK_NULL_HANDLE;
    const VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, probe.pool,
                                               VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    probe.Check("vkAllocateCommandBuffers", probe.device, &allocate, &command);
    probe.Check("vkGetPhysicalDeviceSurfaceFormatsKHR", probe.physical, probe.surface, &count, 0);
    std::vector<VkSurfaceFormatKHR> formats(count);
    probe.Check("vkGetPhysicalDeviceSurfaceFormatsKHR", probe.physical, probe.surface, &count, formats.data());
    STONE_CHECK(!formats.empty());
    bool tested = false;
    for (const auto format : formats) {
        if (format.format != VK_FORMAT_B8G8R8A8_UNORM && format.format != VK_FORMAT_R8G8B8A8_UNORM)
            continue;
        tested = true;
        for (const auto size : {VkExtent2D{37, 23}, VkExtent2D{73, 41}}) {
            STONE_CHECK(ResizeAndroidSoftwareSurfaceQueue(*probe.window->imageQueue, size.width, size.height) == 0);
            VkSurfaceCapabilitiesKHR caps{};
            probe.Check("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", probe.physical, probe.surface, &caps);
            STONE_CHECK(caps.currentExtent.width == size.width && caps.currentExtent.height == size.height);
            const auto old = probe.swapchain;
            const VkSwapchainCreateInfoKHR create{
                VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                nullptr,
                0,
                probe.surface,
                std::max(2u, caps.minImageCount),
                format.format,
                format.colorSpace,
                size,
                1,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                VK_SHARING_MODE_EXCLUSIVE,
                0,
                nullptr,
                VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
                static_cast<VkCompositeAlphaFlagBitsKHR>(caps.supportedCompositeAlpha &
                                                         (~caps.supportedCompositeAlpha + 1)),
                VK_PRESENT_MODE_FIFO_KHR,
                VK_TRUE,
                old};
            probe.Check("vkCreateSwapchainKHR", probe.device, &create, 0, &probe.swapchain);
            if (old) {
                uint32_t invalid = UINT32_MAX;
                STONE_CHECK(static_cast<int32_t>(probe.Call("vkAcquireNextImageKHR", probe.device, old, 0,
                                                            probe.acquired, 0, &invalid)) == VK_ERROR_OUT_OF_DATE_KHR);
                STONE_CHECK(invalid == UINT32_MAX);
                probe.Call("vkDestroySwapchainKHR", probe.device, old, 0);
            }
            probe.Check("vkGetSwapchainImagesKHR", probe.device, probe.swapchain, &count, 0);
            std::vector<VkImage> images(count);
            probe.Check("vkGetSwapchainImagesKHR", probe.device, probe.swapchain, &count, images.data());
            for (unsigned frame = 0; frame < 10; ++frame) {
                uint32_t index = UINT32_MAX;
                probe.Check("vkAcquireNextImageKHR", probe.device, probe.swapchain, UINT64_MAX, probe.acquired, 0,
                            &index);
                STONE_CHECK(index < images.size());
                probe.Check("vkResetCommandPool", probe.device, probe.pool, 0);
                const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                probe.Check("vkBeginCommandBuffer", command, &begin);
                VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                             nullptr,
                                             0,
                                             VK_ACCESS_TRANSFER_WRITE_BIT,
                                             VK_IMAGE_LAYOUT_UNDEFINED,
                                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                             VK_QUEUE_FAMILY_IGNORED,
                                             VK_QUEUE_FAMILY_IGNORED,
                                             images[index],
                                             {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
                probe.Call("vkCmdPipelineBarrier", command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &barrier);
                const VkClearColorValue color{
                    {frame % 2 ? 0.25f : 1.0f, 0.5f, frame % 2 ? 1.0f : 0.25f, frame % 2 ? 0.0f : 1.0f}};
                probe.Call("vkCmdClearColorImage", command, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color,
                           1, &barrier.subresourceRange);
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = 0;
                barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                probe.Call("vkCmdPipelineBarrier", command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, 0, 0, 0, 1, &barrier);
                probe.Check("vkEndCommandBuffer", command);
                const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
                const VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                          nullptr,
                                          1,
                                          &probe.acquired,
                                          &stage,
                                          1,
                                          &command,
                                          1,
                                          &probe.rendered};
                probe.Check("vkQueueSubmit", queue, 1, &submit, 0);
                VkResult status = VK_ERROR_UNKNOWN;
                const VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                               nullptr,
                                               1,
                                               &probe.rendered,
                                               1,
                                               &probe.swapchain,
                                               &index,
                                               &status};
                const int before = notifications;
                if (frame == 9) {
                    // Resize only the Android consumer, after rendering. The
                    // readback must cancel its locked buffer, not post stale pixels.
                    STONE_CHECK(
                        ResizeAndroidSoftwareSurfaceQueue(*probe.window->imageQueue, size.width + 1, size.height) == 0);
                    STONE_CHECK(static_cast<int32_t>(probe.Call("vkQueuePresentKHR", queue, &present)) ==
                                VK_ERROR_OUT_OF_DATE_KHR);
                    STONE_CHECK(status == VK_ERROR_OUT_OF_DATE_KHR && notifications == before);
                    STONE_CHECK(!AndroidImageQueueHasFrames(*probe.window->imageQueue));
                    AndroidNativeWindowBuffer cancelled{};
                    STONE_CHECK(LockAndroidImageQueue(*probe.window->imageQueue, cancelled, nullptr) == 0);
                    STONE_CHECK(CancelAndroidImageQueue(*probe.window->imageQueue) == 0);
                    STONE_CHECK(CancelAndroidImageQueue(*probe.window->imageQueue) != 0);
                    continue;
                }
                probe.Check("vkQueuePresentKHR", queue, &present);
                STONE_CHECK(status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR);
                STONE_CHECK(notifications == before + 1);
                int64_t timestamp = 0;
                auto* pixels = TakeAndroidImageFrame(*probe.window->imageQueue, timestamp);
                STONE_CHECK(pixels && timestamp > 0);
                AndroidHardwareBufferDesc description{};
                DescribeAndroidHardwareBuffer(pixels, &description);
                STONE_CHECK(description.width == size.width && description.height == size.height);
                void* data = nullptr;
                STONE_CHECK(LockAndroidHardwareBuffer(pixels, 3, -1, nullptr, &data) == 0);
                bool valid = true;
                for (uint32_t y = 0; y < size.height; ++y) {
                    for (uint32_t x = 0; x < size.width; ++x) {
                        const auto* pixel = static_cast<const uint8_t*>(data) + (y * description.stride + x) * 4;
                        // Fixed-point conversion may round half-way UNORM values
                        // differently across drivers; endpoints remain exact.
                        valid &= (frame % 2 ? pixel[0] >= 63 && pixel[0] <= 64 : pixel[0] == 255) && pixel[1] >= 127 &&
                                 pixel[1] <= 128 && (frame % 2 ? pixel[2] == 255 : pixel[2] >= 63 && pixel[2] <= 64) &&
                                 pixel[3] == 255;
                    }
                }
                if (!valid) {
                    const auto* first = static_cast<const uint8_t*>(data);
                    std::cerr << "Vulkan pixel mismatch: format=" << format.format << " frame=" << frame
                              << " extent=" << size.width << 'x' << size.height << " RGBA=" << unsigned(first[0]) << ','
                              << unsigned(first[1]) << ',' << unsigned(first[2]) << ',' << unsigned(first[3]) << '\n';
                }
                STONE_CHECK(UnlockAndroidHardwareBuffer(pixels, nullptr) == 0);
                ReleaseAndroidHardwareBuffer(pixels);
                STONE_CHECK(valid);
            }
            probe.Check("vkDeviceWaitIdle", probe.device);
        }
    }
    STONE_CHECK(tested && notifications >= 18);
    probe.Close(); // Cleanup errors must fail the normal test path.
    CloseAndroidImageQueue(*probe.window->imageQueue);
}
}

void TestVulkan(Suite& suite)
{
    suite.Run("vulkan-software-surface-real-pixels-reuse-resize-and-retirement", CheckVulkanSoftwareSurface);
}
}
