#include "graphics/DxgiPresenter.h"
#include "graphics/D3D11Buffer.h"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
using Microsoft::WRL::ComPtr;

void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

struct Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;

    Device()
    {
        Check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                          &device, nullptr, &context)),
              "physical D3D11 device");
    }
};

struct Window {
    HWND window = nullptr;

    Window()
    {
        WNDCLASSW type{};
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"Stone.DxgiPresenter.Test";
        Check(RegisterClassW(&type) != 0, "register presentation test window");
        window = CreateWindowW(type.lpszClassName, L"Stone GPU presentation test", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                               CW_USEDEFAULT, 320, 240, nullptr, nullptr, type.hInstance, nullptr);
        Check(window != nullptr, "create presentation window");
        ShowWindow(window, SW_SHOWNOACTIVATE);
    }

    ~Window()
    {
        if (window)
            DestroyWindow(window);
    }
};

template <class F> void Reject(F action, const char* message)
{
    try {
        action();
    }
    catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}
}
int main()
try {
    Device gpu;
    Window window;
    stone::windows::DxgiPresenter presenter(window.window);
    auto smallBuffer = stone::windows::D3D11Buffer::Create(gpu.device.Get(), 17, 9);
    auto largeBuffer = stone::windows::D3D11Buffer::Create(gpu.device.Get(), 33, 19);
    Check(smallBuffer->HardwareDevice(), "WARP cannot establish hardware presentation");
    const auto baseline = stone::windows::D3D11Buffer::Readbacks();
    for (int i = 0; i < 8; i++) {
        auto source = i % 2 ? largeBuffer : smallBuffer;
        ComPtr<ID3D11RenderTargetView> target;
        Check(SUCCEEDED(gpu.device->CreateRenderTargetView(source->Texture(), nullptr, &target)), "GPU source target");
        const float color[]{i % 2 ? 1.f : 0.f, i % 2 ? 0.f : 1.f, 0.f, 1.f};
        gpu.context->ClearRenderTargetView(target.Get(), color);
        presenter.Present(source->Texture());
    }
    Check(presenter.Presents() == 8 && presenter.Resizes() == 7,
          "DXGI accepted GPU presents and texture-size transitions");
    Reject(
        [&] {
            presenter.Present(nullptr);
        },
        "null texture was accepted");
    std::atomic_bool rejected = false;
    std::thread otherThread([&] {
        try {
            presenter.Present(smallBuffer->Texture());
        }
        catch (const std::invalid_argument&) {
            rejected = true;
        }
    });
    otherThread.join();
    Check(rejected, "cross-thread presentation was accepted");
    Device otherDevice;
    auto foreign = stone::windows::D3D11Buffer::Create(otherDevice.device.Get(), 17, 9);
    Reject(
        [&] {
            presenter.Present(foreign->Texture());
        },
        "another device entered the window swap chain");
    presenter.Present(smallBuffer->Texture());
    Check(presenter.Presents() == 9, "failed inputs damaged the live presentation path");
    Check(stone::windows::D3D11Buffer::Readbacks() == baseline, "DXGI presentation used CPU readback");
    std::puts(
        "PASS physical D3D11 -> DXGI flip window; resize; null, wrong-thread and device rejection; recovery; zero readbacks");
    return 0;
}
catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL DXGI presentation: %s\n", error.what());
    return 1;
}
