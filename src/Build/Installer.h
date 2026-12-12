#pragma once

#include "Builder.h"

namespace ii::builder::detail {

// Describes one already-built product and the explicit output/tool boundaries
// needed to create a desktop installer without installing or running the app.
struct InstallerRequest final {
    Platform platform;
    std::filesystem::path product_directory, staging_directory, cmake, tool;
    std::string product_name, identifier, version;
    std::vector<std::string> bundle_names;
    // An explicit publisher label and project license are used by MSI metadata.
    std::string vendor;
    std::filesystem::path license;
    // The payload root contains the product directory when its Finder metadata
    // must survive macOS installation; the final destination is unchanged.
    bool product_directory_payload = false;
    // Optional user-facing installer name; product and receipt identities stay stable.
    std::string display_name;
};

// Contains only the generated metadata and literal argv. The caller owns file
// publication, command execution, cancellation, and transactional replacement.
struct InstallerPlan final {
    std::filesystem::path output, configuration;
    std::string configuration_text, version;
    std::vector<std::string> arguments;
};

// Plan the target-native installer; unsupported platforms return an error.
core::Result<InstallerPlan> plan_installer(const InstallerRequest &request);

} // namespace ii::builder::detail
