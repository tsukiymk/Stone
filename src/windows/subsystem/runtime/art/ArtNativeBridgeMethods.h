#pragma once

#include <jni.h>
#include <cstddef>
#include <cstdint>

namespace stone::windows {
// A checked ARM64 view of a translated native method, never writable ART storage.
jlong ArtNativeBridgeMethodView(JNIEnv* env, jobject object, jfieldID field, jlong value);
uint8_t* ArtNativeBridgeMethodData(uintptr_t address, size_t bytes, bool write);
void CommitArtNativeBridgeMethods(JNIEnv* env);
uintptr_t ArtNativeBridgeOriginalFunction(uintptr_t trampoline);
}
