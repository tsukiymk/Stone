#pragma once

#include <jni.h>
#include <cstdint>
#include <string_view>

namespace stone::windows {
class ElfImage;
void ConfigureArtNativeBridge(bool enabled);
bool ArtNativeBridgeEnabled();
bool ArtNativeBridgeHealthy();
void ValidateArtNativeBridgeImage();
void InitializeArtNativeBridge(JavaVM* vm);
JavaVM* ArtNativeBridgeVm();
JNIEnv* ArtNativeBridgeEnvironment(JNIEnv* environment);
JNIEnv* ArtNativeBridgeOriginal(JNIEnv* environment);
JavaVM* ArtNativeBridgeOriginal(JavaVM* vm);
uintptr_t ArtNativeBridgeImport(std::string_view symbol);
bool IsArtNativeBridgeLibrary(void* handle);
void* OpenArtNativeBridgeLibrary(const char* path, int flags);
bool CloseArtNativeBridgeLibrary(void* handle);
void BindArtNativeBridgeClassLoader(JNIEnv* environment, jobject loader);
void* ArtNativeBridgeTrampoline(void* handle, const char* name, const char* shorty, unsigned kind);
}
