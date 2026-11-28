#pragma once

#include <jni.h>
#include <cstdint>
#include <string_view>

namespace stone::windows {
struct AndroidBitmapInfo {
    uint32_t width, height, stride;
    int32_t format;
    uint32_t flags;
};

static_assert(sizeof(AndroidBitmapInfo) == 20);

bool AndroidBitmapBridgeAvailable();
uintptr_t AndroidBitmapImport(std::string_view name, bool hostAbi = false);
uint8_t* LockedAndroidBitmapData(uintptr_t address, unsigned bytes);
// Only after DestroyJavaVM: ART has reclaimed the retained Java references.
void ForgetAndroidBitmapBridge();
}
