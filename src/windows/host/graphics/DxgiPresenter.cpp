#include "DxgiPresenter.h"

#include <windows.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <stdexcept>

namespace stone::windows {
using Microsoft::WRL::ComPtr;

namespace {
void Check(HRESULT result, const char* message)
{
    if (FAILED(result))
        throw std::runtime_error(message);
}

struct ContextLock {
    ID3D11Multithread* thread;

    explicit ContextLock(ID3D11Multithread* value) : thread(value)
    {
        thread->Enter();
    }

    ~ContextLock()
    {
        thread->Leave();
    }
};
}

struct DxgiPresenter::State {
    HWND window;
    DWORD owner;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Multithread> thread;
    ComPtr<IDXGISwapChain1> chain;
    UINT width = 0, height = 0;
    uint64_t presents = 0, resizes = 0;
};

DxgiPresenter::DxgiPresenter(HWND window) : state_(std::make_unique<State>())
{
    if (!window || GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId())
        throw std::invalid_argument("DXGI presentation requires the owning window thread");
    state_->window = window;
    state_->owner = GetCurrentThreadId();
}

DxgiPresenter::~DxgiPresenter() = default;

void DxgiPresenter::Present(ID3D11Texture2D* texture)
{
    if (!texture || GetCurrentThreadId() != state_->owner || !IsWindow(state_->window))
        throw std::invalid_argument("Invalid DXGI presentation texture or window thread");
    D3D11_TEXTURE2D_DESC input{};
    texture->GetDesc(&input);
    if (!input.Width || !input.Height || input.Width > 8192 || input.Height > 8192 || input.ArraySize != 1 ||
        input.MipLevels != 1 || input.SampleDesc.Count != 1 || input.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
        throw std::invalid_argument("DXGI presentation requires a single RGBA8 texture");
    ComPtr<ID3D11Device> device;
    texture->GetDevice(&device);
    if (state_->device && state_->device.Get() != device.Get())
        throw std::invalid_argument("A window cannot change its ANGLE D3D11 presentation device");
    if (!state_->chain) {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        ComPtr<IDXGISwapChain1> chain;
        ComPtr<ID3D11DeviceContext> context;
        ComPtr<ID3D11Multithread> thread;
        Check(device.As(&dxgi), "Cannot query the presentation device");
        Check(dxgi->GetAdapter(&adapter), "Cannot query the presentation adapter");
        Check(adapter->GetParent(IID_PPV_ARGS(&factory)), "Cannot query the presentation factory");
        DXGI_SWAP_CHAIN_DESC1 description{};
        description.Width = input.Width;
        description.Height = input.Height;
        description.Format = input.Format;
        description.SampleDesc.Count = 1;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount = 2;
        description.Scaling = DXGI_SCALING_STRETCH;
        description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        Check(factory->CreateSwapChainForHwnd(device.Get(), state_->window, &description, nullptr, nullptr, &chain),
              "Cannot create the GPU window swap chain");
        device->GetImmediateContext(&context);
        Check(context.As(&thread), "Cannot protect the GPU presentation context");
        thread->SetMultithreadProtected(TRUE);
        Check(factory->MakeWindowAssociation(state_->window, DXGI_MWA_NO_ALT_ENTER),
              "Cannot disable DXGI fullscreen transitions");
        state_->chain = chain;
        state_->device = device;
        state_->context = context;
        state_->thread = thread;
        state_->width = input.Width;
        state_->height = input.Height;
    }
    if (state_->width != input.Width || state_->height != input.Height) {
        Check(state_->chain->ResizeBuffers(0, input.Width, input.Height, DXGI_FORMAT_UNKNOWN, 0),
              "Cannot resize the GPU window swap chain");
        state_->width = input.Width;
        state_->height = input.Height;
        ++state_->resizes;
    }
    ComPtr<ID3D11Texture2D> output;
    Check(state_->chain->GetBuffer(0, IID_PPV_ARGS(&output)), "Cannot acquire the GPU window back buffer");
    {
        const ContextLock lock(state_->thread.Get());
        state_->context->CopyResource(output.Get(), texture);
    }
    // Do not hold the D3D immediate-context lock during window-system waits.
    const auto result = state_->chain->Present(1, 0);
    Check(result, "Cannot present the GPU window frame");
    if (result == S_OK)
        ++state_->presents;
}

uint64_t DxgiPresenter::Presents() const noexcept
{
    return state_->presents;
}

uint64_t DxgiPresenter::Resizes() const noexcept
{
    return state_->resizes;
}
}
