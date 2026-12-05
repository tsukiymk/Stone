#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

struct ID3D11Device;
struct ID3D11Texture2D;

namespace stone::windows {
// RGBA storage allocated on the same D3D11 device as the consuming ANGLE display.
// The texture can be retained independently by EGLImage. CPU reads use staging
// storage and writes upload into the same texture, without exposing GPU mappings.
class D3D11Buffer {
public:
    static std::shared_ptr<D3D11Buffer> Create(ID3D11Device* device, uint32_t width, uint32_t height);
    ~D3D11Buffer();
    D3D11Buffer(const D3D11Buffer&) = delete;
    D3D11Buffer& operator=(const D3D11Buffer&) = delete;
    ID3D11Texture2D* Texture() const noexcept;
    bool HardwareDevice() const noexcept;
    std::vector<uint8_t> ReadRgba();
    void WriteRgba(std::span<const uint8_t> pixels);
    static uint64_t Readbacks() noexcept;

private:
    struct State;
    explicit D3D11Buffer(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};
}
