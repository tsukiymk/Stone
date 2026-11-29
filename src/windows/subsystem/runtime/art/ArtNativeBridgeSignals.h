#pragma once
#include "hle/system/stub-libc.h"
#include <cstdint>

namespace stone::windows {
int ArtNativeBridgeSigaction(int signal, const AndroidSignalAction* action, AndroidSignalAction* previous);
bool TakeArtNativeBridgeSignalAction(int signal, AndroidSignalAction& action);
uint64_t ArtNativeBridgeSignalFailureGeneration();
}
