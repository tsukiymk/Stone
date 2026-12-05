#include "D3D11Buffer.h"

#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstring>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace stone::windows {
using Microsoft::WRL::ComPtr;

namespace {
std::atomic_uint64_t readbacks{0};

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

struct D3D11Buffer::State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Multithread> thread;
    ComPtr<ID3D11Texture2D> texture, staging;
    std::mutex mutex;
    uint32_t width, height;
    bool hardware;
};

std::shared_ptr<D3D11Buffer> D3D11Buffer::Create(ID3D11Device* device, uint32_t width, uint32_t height)
{
    if (!device || !width || !height || width > 8192 || height > 8192 || uint64_t(width) * height > 16777216)
        throw std::invalid_argument("Invalid D3D11 buffer dimensions or device");
    auto state = std::make_unique<State>();
    state->device = device;
    state->width = width;
    state->height = height;
    device->GetImmediateContext(&state->context);
    Check(state->context.As(&state->thread), "D3D11 buffer requires multithread protection");
    state->thread->SetMultithreadProtected(TRUE);
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter1> adapter1;
    DXGI_ADAPTER_DESC1 description{};
    Check(state->device.As(&dxgi), "Cannot query the D3D11 buffer device");
    Check(dxgi->GetAdapter(&adapter), "Cannot query the D3D11 buffer adapter");
    Check(adapter.As(&adapter1), "Cannot query D3D11 adapter capabilities");
    Check(adapter1->GetDesc1(&description), "Cannot describe the D3D11 buffer adapter");
    state->hardware = !(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
    D3D11_TEXTURE2D_DESC texture{};
    texture.Width = width;
    texture.Height = height;
    texture.MipLevels = texture.ArraySize = 1;
    texture.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texture.SampleDesc.Count = 1;
    texture.Usage = D3D11_USAGE_DEFAULT;
    texture.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    Check(device->CreateTexture2D(&texture, nullptr, &state->texture), "Cannot allocate D3D11 RGBA texture");
    return std::shared_ptr<D3D11Buffer>(new D3D11Buffer(std::move(state)));
}

D3D11Buffer::D3D11Buffer(std::unique_ptr<State> state) : state_(std::move(state))
{
}

D3D11Buffer::~D3D11Buffer() = default;

ID3D11Texture2D* D3D11Buffer::Texture() const noexcept
{
    return state_->texture.Get();
}

bool D3D11Buffer::HardwareDevice() const noexcept
{
    return state_->hardware;
}

std::vector<uint8_t> D3D11Buffer::ReadRgba()
{
    ++readbacks;
    const std::lock_guard bufferLock(state_->mutex);
    const ContextLock contextLock(state_->thread.Get());
    if (!state_->staging) {
        D3D11_TEXTURE2D_DESC description{};
        state_->texture->GetDesc(&description);
        description.Usage = D3D11_USAGE_STAGING;
        description.BindFlags = 0;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Check(state_->device->CreateTexture2D(&description, nullptr, &state_->staging),
              "Cannot allocate D3D11 readback storage");
    }
    state_->context->CopyResource(state_->staging.Get(), state_->texture.Get());
    std::vector<uint8_t> pixels(size_t(state_->width) * state_->height * 4);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(state_->context->Map(state_->staging.Get(), 0, D3D11_MAP_READ, 0, &mapped),
          "Cannot map D3D11 readback storage");
    for (uint32_t y = 0; y < state_->height; ++y)
        std::memcpy(pixels.data() + size_t(y) * state_->width * 4,
                    static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch, size_t(state_->width) * 4);
    state_->context->Unmap(state_->staging.Get(), 0);
    return pixels;
}

uint64_t D3D11Buffer::Readbacks() noexcept
{
    return readbacks.load();
}

void D3D11Buffer::WriteRgba(std::span<const uint8_t> pixels)
{
    if (pixels.size() != size_t(state_->width) * state_->height * 4)
        throw std::invalid_argument("Invalid D3D11 RGBA upload size");
    const std::lock_guard bufferLock(state_->mutex);
    const ContextLock contextLock(state_->thread.Get());
    state_->context->UpdateSubresource(state_->texture.Get(), 0, nullptr, pixels.data(), state_->width * 4, 0);
    Check(state_->device->GetDeviceRemovedReason(), "D3D11 RGBA upload device was removed");
}
}
