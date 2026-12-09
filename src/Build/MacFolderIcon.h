#pragma once

#include <filesystem>

namespace ii::builder::detail {

// Copy the primary bundle's declared ICNS artwork to a product directory's
// Finder custom-icon resource. Both paths are owned by the caller and remain
// valid for this call. Return false when the bundle declares no icon; report
// malformed data or failed filesystem operations by exception. The caller
// serializes access to each directory and owns rollback and publication.
[[nodiscard]] bool set_macos_folder_icon(const std::filesystem::path &directory,
                                         const std::filesystem::path &primary_bundle);

} // namespace ii::builder::detail
