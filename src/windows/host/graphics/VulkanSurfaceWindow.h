#pragma once

#include <windows.h>
#include <memory>
#include <thread>

namespace stone::windows {
// An unshown WSI target for Vulkan images consumed by Android's compositor.
// Its message pump is independent of the Android/UI thread.
class VulkanSurfaceWindow {
public:
    static std::unique_ptr<VulkanSurfaceWindow> Create(int width, int height);
    ~VulkanSurfaceWindow();

    HWND Handle() const
    {
        return window_;
    }

    bool Resize(int width, int height);

private:
    VulkanSurfaceWindow() = default;
    HWND window_ = nullptr;
    std::thread thread_;
};
}
