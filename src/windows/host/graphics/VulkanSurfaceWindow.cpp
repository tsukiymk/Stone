#include "VulkanSurfaceWindow.h"

#include <future>
#include <mutex>

namespace stone::windows {
namespace {
constexpr UINT ResizeMessage = WM_APP + 1;

LRESULT CALLBACK SurfaceWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == ResizeMessage)
        return SetWindowPos(window, nullptr, 0, 0, static_cast<int>(wparam), static_cast<int>(lparam),
                            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (message == WM_CLOSE) {
        DestroyWindow(window);
        return 0;
    }
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}
}

std::unique_ptr<VulkanSurfaceWindow> VulkanSurfaceWindow::Create(int width, int height)
{
    if (width <= 0 || height <= 0)
        return {};
    auto result = std::unique_ptr<VulkanSurfaceWindow>(new VulkanSurfaceWindow);
    std::promise<HWND> ready;
    auto future = ready.get_future();
    result->thread_ = std::thread([width, height, &ready] {
        static std::once_flag registered;
        static ATOM atom = 0;
        std::call_once(registered, [] {
            WNDCLASSW cls{};
            cls.lpfnWndProc = SurfaceWindowProc;
            cls.hInstance = GetModuleHandleW(nullptr);
            cls.lpszClassName = L"StoneVulkanSurface";
            atom = RegisterClassW(&cls);
        });
        const auto window =
            atom ? CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, MAKEINTATOM(atom), L"", WS_POPUP, 0, 0, width,
                                   height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr)
                 : nullptr;
        ready.set_value(window);
        if (!window)
            return;
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (IsWindow(window))
            DestroyWindow(window);
    });
    result->window_ = future.get();
    return result->window_ ? std::move(result) : nullptr;
}

VulkanSurfaceWindow::~VulkanSurfaceWindow()
{
    if (window_)
        PostMessageW(window_, WM_CLOSE, 0, 0);
    if (thread_.joinable())
        thread_.join();
}

bool VulkanSurfaceWindow::Resize(int width, int height)
{
    if (width <= 0 || height <= 0)
        return false;
    RECT bounds{};
    if (GetClientRect(window_, &bounds) && bounds.right == width && bounds.bottom == height)
        return true;
    return SendMessageW(window_, ResizeMessage, width, height) != 0;
}
}
