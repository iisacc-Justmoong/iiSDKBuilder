#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ii::builder::detail {
// Read one named CMake cache entry without modifying the existing build tree.
// Missing files or keys return nullopt; the caller owns the returned string.
std::optional<std::string> cmake_cache_entry(const std::filesystem::path &binary, std::string_view key);
// Read the target system from CMake's versioned generated system description.
// Missing or malformed metadata returns nullopt rather than guessing the host.
std::optional<std::string> cmake_cached_system(const std::filesystem::path &binary);
}
