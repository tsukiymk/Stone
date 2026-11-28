#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

namespace stone::windows {
class D3D11Buffer;
// Image libui's x64 gralloc adapter. The image still owns GraphicBuffer,
// AHardwareBuffer, Surface and BufferQueue objects; only their storage is host-owned.
uintptr_t ArtGrallocImport(std::string_view symbol);
bool InitializeArtGralloc();
std::shared_ptr<D3D11Buffer> ArtGrallocTexture(const void* nativeBuffer);
void TrackArtImageWindow(void* window);
void ForgetArtImageWindow(void* window);
bool IsArtImageWindow(const void* window);
void RetainArtImageWindow(void* window);
void ReleaseArtImageWindow(void* window);
int ArtImageWindowDimension(void* window, bool width);
bool ConnectArtImageWindow(void* window, bool connect);
bool PresentArtImageWindow(void* display, void* window, int width, int height);
}
