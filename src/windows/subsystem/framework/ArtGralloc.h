#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

namespace stone::windows {
class D3D11Buffer;
struct AndroidNativeWindowBuffer;
struct AndroidWindowRect;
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
int ArtImageWindowFormat(void* window);
int SetArtImageWindowGeometry(void* window, int width, int height, int format);
int LockArtImageWindow(void* window, AndroidNativeWindowBuffer* buffer, AndroidWindowRect* dirty);
int PostArtImageWindow(void* window);
int SetArtImageWindowDequeueTimeout(void* window, int64_t nanoseconds);
int SetArtImageWindowTimestamp(void* window, int64_t nanoseconds);
bool ConnectArtImageWindow(void* window, bool connect);
bool PresentArtImageWindow(void* display, void* window, int width, int height);
}
