#include "CMakeCache.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>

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
namespace {
std::optional<std::string> cmake_system_setting(const std::filesystem::path &binary,std::string_view name)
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
    const auto prefix=std::string("set(")+std::string(name)+" \"";
    while (std::getline(input,line)) {
        if (!line.starts_with(prefix)) continue;
        const auto end=line.find('"',prefix.size());
        if (end==std::string::npos) return std::nullopt;
        return line.substr(prefix.size(),end-prefix.size());
    }
    return std::nullopt;
}
}
std::optional<std::string> cmake_cached_system(const std::filesystem::path &binary)
{
    return cmake_system_setting(binary,"CMAKE_SYSTEM_NAME");
}
std::optional<std::string> cmake_cached_processor(const std::filesystem::path &binary)
{
    return cmake_system_setting(binary,"CMAKE_SYSTEM_PROCESSOR");
}
std::vector<std::filesystem::path> cmake_cached_sdk_prefixes(const std::filesystem::path &binary)
{
    std::ifstream input(binary/"CMakeCache.txt");
    std::set<std::filesystem::path> prefixes;
    std::string line;
    while (std::getline(input,line)) {
        const auto colon=line.find(':'),equal=line.find('=');
        if (colon==std::string::npos || equal==std::string::npos || colon>equal) continue;
        const auto key=line.substr(0,colon);
        if (!key.ends_with("_DIR") || !(key.starts_with("ii") || key=="LVUI_DIR")) continue;
        auto value=line.substr(equal+1);
        if (!value.empty() && value.back()=='\r') value.pop_back();
        const std::filesystem::path package(value);
        if (!package.is_absolute() || !std::filesystem::is_directory(package)) continue;
        // Typical packages live in <prefix>/lib/cmake/<name> or
        // <prefix>/share/cmake/<name>. Ignore non-package cache entries.
        for (auto current=package;!current.empty() && current!=current.root_path();current=current.parent_path()) {
            if (current.filename()=="cmake" &&
                (current.parent_path().filename()=="lib" || current.parent_path().filename()=="lib64" ||
                 current.parent_path().filename()=="share")) {
                prefixes.insert(current.parent_path().parent_path().lexically_normal());break;
            }
        }
    }
    return {prefixes.begin(),prefixes.end()};
}
}
