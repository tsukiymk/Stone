#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <span>

namespace stone::windows {
void ConfigureArtAotCache(const std::filesystem::path& system, const std::string& bootClassPath,
                          const std::string& bootImage = {});
void ConfigureArtAot(const std::filesystem::path& compiler, const std::filesystem::path& system,
                     const std::filesystem::path& data, std::string bootClassPath, std::string bootImage = {});
bool ArtStartupAotEnabled();
void PrepareArtAot(std::string_view apk, std::span<const std::string> startupClasses = {});
std::string PrepareArtBootAot(const std::filesystem::path& compiler, const std::filesystem::path& system,
                              const std::filesystem::path& data, const std::string& bootClassPath);
}
