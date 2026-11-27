#include "CMakeCache.h"
#include <algorithm>
#include <cctype>
#include <fstream>

namespace ii::builder::detail {
std::optional<std::string> cmake_cache_entry(const std::filesystem::path &binary, std::string_view key)
{
    std::ifstream input(binary / "CMakeCache.txt");
    std::string line;
    const std::string prefix=std::string(key)+":";
    while (std::getline(input,line)) {
        if (!line.starts_with(prefix)) continue;
        const auto equal=line.find('=',prefix.size());
        if (equal==std::string::npos) return std::nullopt;
        auto value=line.substr(equal+1);
        if (!value.empty() && value.back()=='\r') value.pop_back();
        return value;
    }
    return std::nullopt;
}
std::optional<std::string> cmake_cached_system(const std::filesystem::path &binary)
{
    auto major=cmake_cache_entry(binary,"CMAKE_CACHE_MAJOR_VERSION");
    auto minor=cmake_cache_entry(binary,"CMAKE_CACHE_MINOR_VERSION");
    auto patch=cmake_cache_entry(binary,"CMAKE_CACHE_PATCH_VERSION");
    auto valid=[](const std::optional<std::string> &v) {
        return v && !v->empty() && v->size()<8 && std::ranges::all_of(*v,[](unsigned char c){return std::isdigit(c);});
    };
    if (!valid(major) || !valid(minor) || !valid(patch)) return std::nullopt;
    std::ifstream input(binary / "CMakeFiles" / (*major+"."+*minor+"."+*patch) / "CMakeSystem.cmake");
    std::string line;
    constexpr std::string_view prefix="set(CMAKE_SYSTEM_NAME \"";
    while (std::getline(input,line)) {
        if (!line.starts_with(prefix)) continue;
        const auto end=line.find('"',prefix.size());
        if (end==std::string::npos) return std::nullopt;
        return line.substr(prefix.size(),end-prefix.size());
    }
    return std::nullopt;
}
}
