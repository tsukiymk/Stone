#pragma once

#include <cstdint>
#include <memory>

struct HWND__;
struct ID3D11Texture2D;

namespace stone::windows {
// Owned and called by the window thread. Copies stay on the source ANGLE
// device's immediate GPU command queue; no mapped/staging resources are used.
class DxgiPresenter {
public:
    explicit DxgiPresenter(HWND__* window);
    ~DxgiPresenter();
    DxgiPresenter(const DxgiPresenter&) = delete;
    DxgiPresenter& operator=(const DxgiPresenter&) = delete;
    void Present(ID3D11Texture2D* texture);
    uint64_t Presents() const noexcept;
    uint64_t Resizes() const noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
