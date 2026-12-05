#pragma once

#include <jni.h>
#include <span>

namespace stone::windows {
std::span<const JNINativeMethod> ArtMediaPlayerMethods();
void ShutdownArtMediaPlayers(JNIEnv* env);
}
