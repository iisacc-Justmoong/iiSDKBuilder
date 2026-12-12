#include "Installer.h"
#include <charconv>
#include <stdexcept>

namespace ii::builder::detail {
namespace {
namespace fs = std::filesystem;

// Convert a path to UTF-8 without consulting a process-global locale.
std::string path_text(const fs::path& path) {
    const auto value=path.generic_u8string();
    return {reinterpret_cast<const char*>(value.data()),value.size()};
}

// Quote names in a generated Apple property list without treating them as XML.
std::string xml_text(std::string_view input) {
    std::string result;
    for(const char c:input) switch(c) {
    case '&':result+="&amp;";break;case '<':result+="&lt;";break;case '>':result+="&gt;";break;
    case '"':result+="&quot;";break;case '\'':result+="&apos;";break;default:result+=c;
    }
    return result;
}

// Preserve literal paths in CMake metadata even when they contain bracket tokens.
std::string cmake_literal(std::string_view text) {
    std::string equals;
    while(text.find("]"+equals+"]")!=std::string_view::npos) equals+='=';
    return "["+equals+"["+std::string(text)+"]"+equals+"]";
}

// MSI compares only three bounded numeric fields. Reject a fourth instead of
// silently making two distinct product versions indistinguishable to upgrades.
std::string windows_version(std::string_view input) {
    std::vector<unsigned> components;
    while(!input.empty()) {
        const auto separator=input.find('.');
        const auto part=input.substr(0,separator);
        unsigned value=0;
        const auto parsed=std::from_chars(part.data(),part.data()+part.size(),value);
        if(part.empty() || parsed.ec!=std::errc{} || parsed.ptr!=part.data()+part.size())
            throw std::invalid_argument("Windows installer version must be numeric");
        components.push_back(value);
        if(separator==std::string_view::npos) break;
        input.remove_prefix(separator+1);
        if(input.empty()) throw std::invalid_argument("Windows installer version has an empty component");
    }
    if(components.empty() || components.size()>3) throw std::invalid_argument("Windows installer needs at most three version components");
    while(components.size()<3) components.push_back(0);
    if(components[0]>255 || components[1]>255 || components[2]>65535)
        throw std::invalid_argument("Windows installer version exceeds MSI component limits");
    return std::to_string(components[0])+"."+std::to_string(components[1])+"."+std::to_string(components[2]);
}
} // namespace

core::Result<InstallerPlan> plan_installer(const InstallerRequest& request) {
    try {
        if(request.product_name.empty() || request.identifier.empty() || request.version.empty() ||
           request.product_directory.empty() || request.staging_directory.empty())
            throw std::invalid_argument("Installer planning needs a product, identity, version and output paths");
        const bool mac=request.platform==Platform::macos,windows=request.platform==Platform::windows;
        if(!mac && !windows && request.platform!=Platform::linux_os)
            throw std::invalid_argument("No desktop installer for the selected platform");
        if(windows && request.license.empty())
            throw std::invalid_argument("Windows MSI generation requires the product LICENSE file");
        InstallerPlan plan;
        const auto& display_name=request.display_name.empty()?request.product_name:request.display_name;
        plan.version=windows?windows_version(request.version):request.version;
        plan.output=request.staging_directory/(request.product_name+(mac?".pkg":(windows?".msi":".sh")));
        auto tool=request.tool;
        if(mac) {
            if(tool.empty()) tool="pkgbuild";
            plan.configuration=request.staging_directory/"components.plist";
            plan.configuration_text="<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                "<plist version=\"1.0\"><array>\n";
            for(const auto& name:request.bundle_names)
                plan.configuration_text+="<dict><key>RootRelativeBundlePath</key><string>"+
                    xml_text((request.product_directory_payload?request.product_name+"/":"")+name)+
                    "</string><key>BundleIsRelocatable</key><false/></dict>\n";
            plan.configuration_text+="</array></plist>\n";
            plan.arguments={path_text(tool),"--root",path_text(request.product_directory_payload?
                request.staging_directory/"payload":request.product_directory),
                "--component-plist",path_text(plan.configuration),"--identifier",request.identifier,
                "--version",plan.version,"--install-location",request.product_directory_payload?
                    "/Applications":"/Applications/"+request.product_name,path_text(plan.output)};
        } else {
            if(tool.empty()) tool=request.cmake.has_parent_path()?request.cmake.parent_path()/(windows?"cpack.exe":"cpack"):fs::path{"cpack"};
            plan.configuration=request.staging_directory/"CPackConfig.cmake";
            plan.configuration_text="set(CPACK_PACKAGE_NAME "+cmake_literal(display_name)+")\n"+
                "set(CPACK_PACKAGE_DESCRIPTION "+cmake_literal(display_name+" application package")+")\n"+
                "set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "+cmake_literal(display_name+" application package")+")\n"+
                "set(CPACK_PACKAGE_VERSION "+cmake_literal(plan.version)+")\n"+
                "set(CPACK_PACKAGE_FILE_NAME "+cmake_literal(request.product_name)+")\n"+
                "set(CPACK_PACKAGE_DIRECTORY "+cmake_literal(path_text(request.staging_directory))+")\n"+
                "set(CPACK_PACKAGE_INSTALL_DIRECTORY "+cmake_literal(display_name)+")\n"+
                "set(CPACK_INSTALLED_DIRECTORIES "+cmake_literal(path_text(request.product_directory))+" "+
                    cmake_literal(windows?"/":"/"+request.product_name)+")\n"+
                "set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)\n";
            if(windows) {
                plan.configuration_text+="set(CPACK_PACKAGE_VENDOR "+cmake_literal(request.vendor.empty()?request.identifier:request.vendor)+")\n"+
                    "file(READ "+cmake_literal(path_text(request.license))+" _iisdk_license)\n"+
                    "file(WRITE \"${CMAKE_CURRENT_LIST_DIR}/iiSDKBuilderLicense.txt\" \"${_iisdk_license}\")\n"+
                    "set(CPACK_RESOURCE_FILE_LICENSE \"${CMAKE_CURRENT_LIST_DIR}/iiSDKBuilderLicense.txt\")\n"+
                    "string(UUID CPACK_WIX_UPGRADE_GUID NAMESPACE 6ba7b811-9dad-11d1-80b4-00c04fd430c8 NAME "+
                        cmake_literal("https://iisdkbuilder.invalid/installer/"+request.identifier)+" TYPE SHA1 UPPER)\n";
            }
            plan.arguments={path_text(tool),"--config",path_text(plan.configuration),"-G",windows?"WIX":"STGZ",
                "-B",path_text(request.staging_directory)};
        }
        return plan;
    } catch(const std::exception& error) {
        return core::fail(core::ErrorCode::invalid_argument,error.what());
    }
}

} // namespace ii::builder::detail
