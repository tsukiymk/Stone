#pragma once

#include <filesystem>
#include <span>
#include <string>

namespace stone::windows {
// Prepare a temporary, read-only stored ZIP of the complete primary/multidex set.
// The caller retains the original APK as dex-location and cache identity.
void PrepareArtAotInput(const std::filesystem::path& apk, const std::filesystem::path& output);
std::string BuildArtStartupProfile(std::span<const std::string> classes);
}
