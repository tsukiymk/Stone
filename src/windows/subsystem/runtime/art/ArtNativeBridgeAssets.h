#pragma once
#include "abi/Arm64ExecutionBridge.h"

namespace stone::windows {
Arm64AssetBridge MakeArtNativeBridgeAssets();
uintptr_t ArtNativeBridgeAssetImport(std::string_view name);
}
