#include "MacFolderIcon.h"

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <sys/xattr.h>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace ii::builder::detail {
namespace {
namespace fs = std::filesystem;

// Read bounded, caller-selected metadata without consulting the process locale.
std::vector<std::uint8_t> read_file(const fs::path &path, std::uintmax_t limit) {
    const auto size = fs::file_size(path);
    if (size > limit) throw std::runtime_error("macOS icon input is too large");
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot read macOS icon input");
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), {});
    if (stream.bad() || bytes.size() != size) throw std::runtime_error("Cannot read complete macOS icon input");
    return bytes;
}

// Core Foundation accepts both XML and binary Info.plist encodings. Its
// returned objects are local to this call and released on every error path.
std::string icon_name(const fs::path &plist) {
    if (!fs::is_regular_file(plist)) return {};
    const auto bytes = read_file(plist, 1024 * 1024);
    using Data = std::unique_ptr<const __CFData, decltype(&CFRelease)>;
    using Value = std::unique_ptr<const void, decltype(&CFRelease)>;
    Data data(CFDataCreate(kCFAllocatorDefault, bytes.data(), static_cast<CFIndex>(bytes.size())), CFRelease);
    if (!data) throw std::runtime_error("Cannot allocate macOS bundle metadata");
    Value root(CFPropertyListCreateWithData(kCFAllocatorDefault, data.get(), kCFPropertyListImmutable, nullptr, nullptr), CFRelease);
    if (!root || CFGetTypeID(root.get()) != CFDictionaryGetTypeID())
        throw std::runtime_error("Invalid macOS bundle Info.plist");
    const auto value = CFDictionaryGetValue(static_cast<CFDictionaryRef>(root.get()), CFSTR("CFBundleIconFile"));
    if (!value) return {};
    if (CFGetTypeID(value) != CFStringGetTypeID()) throw std::runtime_error("Invalid macOS bundle icon name");
    const auto text = static_cast<CFStringRef>(value);
    const auto length = CFStringGetLength(text);
    const auto maximum = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8);
    if (maximum < 0 || maximum > 4096) throw std::runtime_error("macOS bundle icon name is too long");
    std::string result(static_cast<std::size_t>(maximum) + 1, '\0');
    if (!CFStringGetCString(text, result.data(), static_cast<CFIndex>(result.size()), kCFStringEncodingUTF8))
        throw std::runtime_error("Cannot decode macOS bundle icon name");
    result.resize(std::strlen(result.c_str()));
    return result;
}

// Resource-fork integers are network-order regardless of the host CPU.
void append16(std::vector<std::uint8_t> &out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8)); out.push_back(static_cast<std::uint8_t>(value));
}
void append32(std::vector<std::uint8_t> &out, std::uint32_t value) {
    append16(out, static_cast<std::uint16_t>(value >> 16)); append16(out, static_cast<std::uint16_t>(value));
}

// Finder's custom icon is one `icns` resource with the conventional ID
// -16455. Its resource fork embeds the original ICNS bytes without changing
// the signed application bundle or depending on an image-processing service.
std::vector<std::uint8_t> icon_fork(const std::vector<std::uint8_t> &icon) {
    const auto data_length = static_cast<std::uint32_t>(icon.size() + 4);
    const std::array<std::uint32_t, 4> header{256, 256 + data_length, data_length, 50};
    std::vector<std::uint8_t> out;
    out.reserve(256 + data_length + 50);
    for (auto value : header) append32(out, value);
    out.resize(256, 0);
    append32(out, static_cast<std::uint32_t>(icon.size()));
    out.insert(out.end(), icon.begin(), icon.end());
    for (auto value : header) append32(out, value);
    append32(out, 0); append16(out, 0); append16(out, 0); append16(out, 28); append16(out, 50);
    append16(out, 0); out.insert(out.end(), {'i', 'c', 'n', 's'}); append16(out, 0); append16(out, 10);
    append16(out, 0xbfb9); append16(out, 0xffff); append32(out, 0); append32(out, 0);
    return out;
}

// Preserve unrelated Finder flags when setting the custom-icon bit. The
// function only accesses the path supplied by the caller; no global state or
// GUI application is created, and errors prevent publication of the staging.
std::array<std::uint8_t, 32> finder_info(const fs::path &path) {
    std::array<std::uint8_t, 32> info{};
    const auto read = getxattr(path.c_str(), "com.apple.FinderInfo", info.data(), info.size(), 0, 0);
    if (read < 0 && errno == ENOATTR) return info;
    if (read != static_cast<ssize_t>(info.size())) throw std::runtime_error("Cannot read Finder metadata");
    return info;
}
void write_attr(const fs::path &path, const char *name, const void *data, std::size_t size) {
    if (setxattr(path.c_str(), name, data, size, 0, 0) != 0)
        throw std::runtime_error(std::string("Cannot write macOS icon metadata: ") + std::strerror(errno));
}
} // namespace

bool set_macos_folder_icon(const fs::path &directory, const fs::path &primary_bundle) {
    if (!fs::is_directory(primary_bundle)) return false;
    auto name = icon_name(primary_bundle / "Contents" / "Info.plist");
    if (name.empty()) return false;
    fs::path file(name);
    if (file.has_parent_path() || file.filename() == "." || file.filename() == "..")
        throw std::runtime_error("macOS bundle icon must be a resource filename");
    if (file.extension().empty()) file += ".icns";
    const auto source = primary_bundle / "Contents" / "Resources" / file;
    const auto bytes = read_file(source, 32 * 1024 * 1024);
    if (bytes.size() < 8 || std::string(bytes.begin(), bytes.begin() + 4) != "icns")
        throw std::runtime_error("Invalid macOS ICNS icon");
    const auto size = (std::uint32_t(bytes[4]) << 24) | (std::uint32_t(bytes[5]) << 16) |
                      (std::uint32_t(bytes[6]) << 8) | std::uint32_t(bytes[7]);
    if (size != bytes.size()) throw std::runtime_error("Incomplete macOS ICNS icon");
    const auto fork = icon_fork(bytes);
    const auto target = directory / "Icon\r";
    if (fs::exists(fs::symlink_status(target))) throw std::runtime_error("Product icon path already exists");
    auto folder_info = finder_info(directory);
    {
        std::ofstream output(target, std::ios::binary | std::ios::out);
        if (!output) throw std::runtime_error("Cannot create macOS folder icon resource");
    }
    try {
        write_attr(target, "com.apple.ResourceFork", fork.data(), fork.size());
        std::array<std::uint8_t, 32> file_info{}; file_info[8] = 0x40; // kIsInvisible
        write_attr(target, "com.apple.FinderInfo", file_info.data(), file_info.size());
        folder_info[8] |= 0x04; // kHasCustomIcon
        write_attr(directory, "com.apple.FinderInfo", folder_info.data(), folder_info.size());
    } catch (...) {
        std::error_code ignored; fs::remove(target, ignored);
        throw;
    }
    return true;
}
} // namespace ii::builder::detail
#else
namespace ii::builder::detail {
bool set_macos_folder_icon(const std::filesystem::path &, const std::filesystem::path &) { return false; }
} // namespace ii::builder::detail
#endif
