#include <iiSDKBuilder/Builder.h>
#include <iiSDKBuilder/NativeAot.h>
#include <iiSDKCore/Runtime/EventLoop.h>
#include "Json.h"
#include "CMakeCache.h"
#include "Targets.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>
#include <stdexcept>

namespace ii::builder {
namespace {
namespace fs=std::filesystem;
using detail::path_string;
[[noreturn]] void invalid(const std::string& message) { throw std::invalid_argument(message); }
std::string lower(std::string text) {
    for (auto& c:text) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
bool boolean_option(const Variables& variables,std::string_view key,bool fallback=false) {
    const auto found=variables.find(std::string(key));
    if(found==variables.end())return fallback;
    const auto value=lower(found->second);
    if(value=="on"||value=="true"||value=="yes"||value=="1")return true;
    if(value=="off"||value=="false"||value=="no"||value=="0")return false;
    invalid(std::string(key)+" must be ON or OFF");
}
bool identifier(std::string_view value) {
    return !value.empty() && value!="." && value!=".." && value.size()<=128 &&
        std::ranges::all_of(value,[](unsigned char c) { return (c>='a'&&c<='z') || (c>='A'&&c<='Z') || (c>='0'&&c<='9') || c=='_' || c=='-' || c=='.'; });
}
bool portable_name(const std::string& value) {
    if (!identifier(value) || value.back()=='.') return false;
    const auto base=lower(value.substr(0,value.find('.')));
    if (base=="con" || base=="prn" || base=="aux" || base=="nul") return false;
    if (base.size()==4 && (base.starts_with("com") || base.starts_with("lpt")) && base[3]>='1' && base[3]<='9') return false;
    return true;
}
void no_nul(std::string_view value) { if (value.find('\0')!=std::string_view::npos) invalid("NUL is not allowed in process arguments"); }
fs::path normalized_path(const fs::path& path) {
    no_nul(path_string(path));
    return fs::weakly_canonical(fs::absolute(path));
}
std::string cmake_paths(const std::vector<fs::path>& paths) {
    std::string result;
    for(const auto& path:paths) {
        const auto value=path_string(path);
        if(value.find_first_of(";\n\r")!=std::string::npos)
            invalid("Static plugin paths cannot contain CMake list separators or newlines");
        if(!result.empty())result+=';';
        result+=value;
    }
    return result;
}
bool within(const fs::path& path,const fs::path& root) {
    auto p=path.begin();
    for (auto r=root.begin();r!=root.end();++r,++p) {
        if (p==path.end()) return false;
#ifdef _WIN32
        if (lower(path_string(*p))!=lower(path_string(*r))) return false;
#else
        if (*p!=*r) return false;
#endif
    }
    return true;
}
std::string environment(const Kit& kit,const std::string& name) {
    if (const auto i=kit.environment.find(name);i!=kit.environment.end()) return i->second;
    const auto* value=std::getenv(name.c_str());
    return value?value:"";
}
fs::path executable(const fs::path& input) {
    std::error_code ec;
    auto found=[&](const fs::path& p) -> fs::path {
        if (fs::is_regular_file(p,ec)) return normalized_path(p);
#ifdef _WIN32
        if (p.extension().empty() && fs::is_regular_file(p.wstring()+L".exe",ec)) return normalized_path(p.wstring()+L".exe");
#endif
        return {};
    };
    if (input.has_parent_path()) return found(input);
    const auto* raw=std::getenv("PATH");
    std::string_view paths=raw?raw:"";
#ifdef _WIN32
    constexpr char separator=';';
#else
    constexpr char separator=':';
#endif
    while (!paths.empty()) {
        const auto end=paths.find(separator);
        if (auto p=found(detail::utf8_path(paths.substr(0,end))/input);!p.empty()) return p;
        if (end==std::string_view::npos) break;
        paths.remove_prefix(end+1);
    }
    return {};
}
void cache_valid(const Variables& variables) {
    static const std::set<std::string> reserved={"CMAKE_TOOLCHAIN_FILE","CMAKE_SYSTEM_NAME","CMAKE_INSTALL_PREFIX",
        "CMAKE_PREFIX_PATH","CMAKE_FIND_NO_INSTALL_PREFIX","CMAKE_BUILD_TYPE","CMAKE_GENERATOR","CMAKE_GENERATOR_PLATFORM",
        "CMAKE_OSX_ARCHITECTURES","CMAKE_OSX_SYSROOT","CMAKE_ANDROID_ARCH_ABI","ANDROID_ABI",
        "ANDROID_PLATFORM","CMAKE_SYSTEM_VERSION"};
    for (const auto& [key,value]:variables) {
        if (!identifier(key) || key.front()=='-' || reserved.contains(key)) invalid("Reserved or invalid CMake variable: "+key+"; use kit fields");
        no_nul(value);
    }
}
void validate(CMakeProject& project,const fs::path& root,bool cmake=true) {
    if (!portable_name(project.name)) invalid("Invalid project name: "+project.name);
    if (project.source.empty()) invalid("Missing source for "+project.name);
    project.source=normalized_path(project.source);
    if (cmake && !fs::is_regular_file(project.source/"CMakeLists.txt")) invalid("Missing CMakeLists.txt for "+project.name+": "+path_string(project.source));
    if (within(project.source,root)) invalid("Build root must not contain source: "+path_string(project.source));
    cache_valid(project.cache);
    (void)boolean_option(project.cache,"IISDKBUILDER_PRUNE_UNUSED_SHARED",true);
    for (const auto& target:project.targets) if (!identifier(target) || target.front()=='-') invalid("Invalid build target: "+target);
}
std::string preliminary(Kit& kit,const fs::path& cmake) {
    auto host=host_platform();
    if (!host) return host.error().message;
    if (cmake.empty()) return "CMake executable not found on PATH";
    if (kit.generator.empty()) kit.generator=kit.platform==Platform::ios?"Xcode":"Ninja";
    if (kit.generator=="Ninja" || kit.generator=="Ninja Multi-Config") {
        const auto make=kit.cache.find("CMAKE_MAKE_PROGRAM");
        if (executable(make==kit.cache.end()?fs::path{"ninja"}:detail::utf8_path(make->second)).empty()) return "Ninja executable not found";
    }
    if(detail::extended_target(kit)) {
        if(detail::adapter_target(kit))return detail::target_preflight(kit);
        if(kit.target.system=="Android") {
            auto android=kit;android.platform=Platform::android;android.target={};
            const auto reason=preliminary(android,cmake);kit.toolchain=android.toolchain;return reason;
        }
        if(kit.toolchain.empty() && !(kit.target.system=="Linux"&&*host==Platform::linux_os))
            return "Provide the vendor/BSP CMake toolchain for "+kit.target.profile;
        if(!kit.toolchain.empty()) {
            kit.toolchain=normalized_path(kit.toolchain);
            if(!fs::is_regular_file(kit.toolchain))return "Vendor/BSP toolchain does not exist: "+path_string(kit.toolchain);
        }
        return {};
    }
    if ((kit.platform==Platform::macos || kit.platform==Platform::ios) && *host!=Platform::macos)
        return "Apple targets require a macOS host with Xcode";
    if ((kit.platform==Platform::windows || kit.platform==Platform::linux_os) && kit.platform!=*host && kit.toolchain.empty())
        return "A target CMake toolchain (compiler and sysroot) is required for this desktop platform";
    if (kit.platform==Platform::ios) {
        if (executable("xcrun").empty()) return "xcrun not found; install/select Xcode";
        if (kit.architecture.empty()) kit.architecture="arm64";
        if (kit.sysroot.empty()) kit.sysroot="iphoneos";
    }
    if (kit.platform==Platform::android && kit.toolchain.empty()) {
        for (const auto* key:{"ANDROID_NDK_HOME","ANDROID_NDK_ROOT"}) {
            const auto root=environment(kit,key);
            if (root.empty()) continue;
            const auto candidate=detail::utf8_path(root)/"build/cmake/android.toolchain.cmake";
            if (fs::is_regular_file(candidate)) { kit.toolchain=normalized_path(candidate); break; }
        }
        if (kit.toolchain.empty()) return "Set ANDROID_NDK_HOME/ANDROID_NDK_ROOT or kit.toolchain to the NDK CMake toolchain";
    }
    if (kit.platform==Platform::wasm && kit.toolchain.empty()) {
        std::vector<fs::path> roots;
        if (auto root=environment(kit,"EMSDK");!root.empty()) roots.push_back(detail::utf8_path(root)/"upstream/emscripten");
        if (auto root=environment(kit,"EMSCRIPTEN");!root.empty()) roots.push_back(detail::utf8_path(root));
        if (auto emcc=executable("emcc");!emcc.empty()) roots.push_back(emcc.parent_path());
        for (const auto& root:roots) {
            const auto candidate=root/"cmake/Modules/Platform/Emscripten.cmake";
            if (fs::is_regular_file(candidate)) { kit.toolchain=normalized_path(candidate); break; }
        }
        if (kit.toolchain.empty()) return "Activate emsdk or set kit.toolchain to Emscripten.cmake";
    }
    if (!kit.toolchain.empty()) {
        kit.toolchain=normalized_path(kit.toolchain);
        if (!fs::is_regular_file(kit.toolchain)) return "CMake toolchain does not exist: "+path_string(kit.toolchain);
    }
    return {};
}
std::vector<std::string> prefix_command(const Request& r,const Kit& kit,std::vector<std::string> args) {
    std::vector<std::string> out{path_string(r.cmake),"-E","env"};
    // The host's shell may expose installed SDKs to CMake, the compiler,
    // pkg-config or the dynamic loader. A kit may explicitly restore paths
    // it owns after these inherited values have been removed.
    for (const auto* name:{"CMAKE_PREFIX_PATH","CMAKE_INCLUDE_PATH","CMAKE_LIBRARY_PATH",
            "CMAKE_FRAMEWORK_PATH","CMAKE_APPBUNDLE_PATH","CPATH","C_INCLUDE_PATH",
            "CPLUS_INCLUDE_PATH","OBJC_INCLUDE_PATH","LIBRARY_PATH","PKG_CONFIG_PATH",
            "PKG_CONFIG_LIBDIR","DYLD_LIBRARY_PATH","DYLD_FALLBACK_LIBRARY_PATH",
            "DYLD_FRAMEWORK_PATH","LD_LIBRARY_PATH"})
        out.push_back(std::string("--unset=")+name);
    for (const auto& [key,value]:kit.environment) out.push_back(key+"="+value);
    out.push_back("--"); out.push_back(path_string(r.cmake));
    out.insert(out.end(),args.begin(),args.end());
    return out;
}
// Plan each independently configured child without mixing its CMake cache or logs
// with the primary application or adding app directories to SDK search prefixes.
ProjectPlan project_plan(const Request& r,const KitPlan& kp,const CMakeProject& p,bool sdk,bool child=false,
                         bool integrated=false,bool primary=false,const std::vector<std::string>& excluded={}) {
    const auto kitroot=r.build_root/"kits"/kp.kit.id/r.configuration;
    // Keep the previous shared-prefix CMake caches untouched. A cached
    // <Package>_DIR from that layout could otherwise silently reconnect SDKs.
    const auto component=sdk?kitroot/"sdk"/p.name:(child?kitroot/"apps"/p.name:kitroot/"app");
    ProjectPlan plan{p,component/"isolated"/"build",{},false,!sdk,child,integrated,primary};
    const bool direct = r.project_build_directory && ((sdk && r.mode==BuildMode::library) || (!sdk && r.mode==BuildMode::application));
    if (direct) { plan.binary_dir=p.source/"build"; plan.project_build_directory=true; }
    const auto& k=kp.kit;
    Variables vars=k.cache;
    for (const auto& [key,value]:p.cache) vars[key]=value;
    if(child && k.platform==Platform::macos) vars.try_emplace("CMAKE_MACOSX_BUNDLE","ON");
    if(integrated) {
        vars["IISDKBUILDER_APP_TREE_ENTRYPOINTS_ONLY"]="ON";
        auto& names=vars["IISDKBUILDER_APP_TREE_EXCLUDE"];
        names.clear();
        for(const auto& name:excluded) {if(!names.empty())names+=';';names+=name;}
    }
    if (!direct) {
        vars.try_emplace("BUILD_TESTING","OFF");
        vars.try_emplace("IISDKCORE_BUILD_EXAMPLES","OFF");
        vars.try_emplace("IISDKBUILDER_PRUNE_UNUSED_SHARED","ON");
    }
    vars.erase("IISDKBUILDER_RUNTIME_MODULES");
    vars.erase("IISDKBUILDER_WINDOWS_PLUGINS");
    vars.erase("IISDKBUILDER_WINDOWS_RUNTIME_DLLS");
    vars.erase("IISDKBUILDER_ALLOW_STATIC_MODULES");
    vars.erase("IISDKBUILDER_PACKAGE");
    for(const auto* key:{"IISDKBUILDER_ANDROID_SDK","IISDKBUILDER_ANDROID_NDK","IISDKBUILDER_ANDROID_MANIFEST",
                         "IISDKBUILDER_ANDROID_ASSETS","IISDKBUILDER_ANDROID_RES","IISDKBUILDER_ANDROID_DEX"}) vars.erase(key);
    const bool static_only=k.platform==Platform::arduino || k.platform==Platform::fpga ||
        (detail::extended_target(k) && k.target.foundation=="embedded");
    if (!direct) vars.try_emplace("BUILD_SHARED_LIBS",static_only?"OFF":"ON");
    if(sdk && p.name=="iiSDKCore" && (k.platform==Platform::ios || k.platform==Platform::wasm) &&
       boolean_option(vars,"BUILD_SHARED_LIBS") && !boolean_option(vars,"IISDKCORE_STATIC_PLUGINS"))
        vars.try_emplace("IISDKCORE_DYNAMIC_MOBILE","ON");
    // NDK/Emscripten distributions may omit clang-scan-deps. Ordinary SDK
    // headers/sources need no C++ module scanning; module projects opt in.
    if (!direct) vars.try_emplace("CMAKE_CXX_SCAN_FOR_MODULES","OFF");
    if(detail::extended_target(k)) {
        vars["CMAKE_CXX_STANDARD"]="23";vars["CMAKE_CXX_STANDARD_REQUIRED"]="ON";vars["CMAKE_CXX_EXTENSIONS"]="OFF";
        if(sdk&&p.name=="iiSDKCore"&&k.target.foundation=="embedded")vars["IISDKCORE_EMBEDDED_ONLY"]="ON";
    }
    vars["CMAKE_BUILD_TYPE"]=r.configuration;
    const auto project_prefix=sdk ? kp.prefix/p.name : kp.prefix;
    if (!direct) vars["CMAKE_INSTALL_PREFIX"]=path_string(project_prefix);
    // Android's toolchain searches only re-rooted target paths. The isolated
    // SDK prefixes are already target builds and must not be re-rooted again.
    if(!direct && !sdk && (k.platform==Platform::android || k.platform==Platform::wasm || k.platform==Platform::ios))
        vars["CMAKE_STAGING_PREFIX"]=path_string(kp.prefix);
    if (!direct) {
        vars["CMAKE_INSTALL_LIBDIR"]="lib";
        vars["CMAKE_FIND_USE_PACKAGE_REGISTRY"]="OFF";
        vars["CMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY"]="OFF";
    }
    // The app prefix was formerly shared by every SDK. Do not let CMake
    // implicitly add it as a system search prefix and find stale packages.
    if (!direct) vars["CMAKE_FIND_NO_INSTALL_PREFIX"]="ON";
    std::string prefixes;
    if (sdk && !direct) prefixes=path_string(project_prefix);
    else for (const auto& selected:kp.projects) {
        if(selected.application) continue;
        if (!prefixes.empty()) prefixes+=';';
        prefixes+=path_string(kp.prefix/selected.project.name);
    }
    for (const auto& prefix:k.prefixes) { if (!prefixes.empty()) prefixes+=';'; prefixes+=path_string(normalized_path(prefix)); }
    if (!direct || !k.prefixes.empty()) vars["CMAKE_PREFIX_PATH"]=prefixes;
    if (!direct) {
        auto& includes=vars["CMAKE_PROJECT_TOP_LEVEL_INCLUDES"];
        if (!includes.empty()) includes+=';';
        includes+=path_string(plan.binary_dir/"iisdkbuilder-verify.cmake");
        if(integrated) includes+=';'+path_string(plan.binary_dir/"iisdkbuilder-app-tree.cmake");
    }
    if(k.platform==Platform::wasm && !direct) {
        auto& after=vars["CMAKE_PROJECT_INCLUDE"];
        if(!after.empty())after+=';';
        after+=path_string(plan.binary_dir/"iisdkbuilder-after-project.cmake");
    }
    if (!sdk && !direct) vars["iiSDKCore_DIR"]=path_string(kp.prefix/"iiSDKCore/lib/cmake/iiSDKCore");
    if (!k.toolchain.empty()) vars["CMAKE_TOOLCHAIN_FILE"]=path_string(k.toolchain);
    if ((k.platform==Platform::macos || k.platform==Platform::ios) && !k.architecture.empty()) vars["CMAKE_OSX_ARCHITECTURES"]=k.architecture;
    if (!k.sysroot.empty()) vars["CMAKE_OSX_SYSROOT"]=k.sysroot;
    if (k.platform==Platform::ios) {
        vars["CMAKE_SYSTEM_NAME"]="iOS";
        vars.try_emplace("CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED","NO");
        vars.try_emplace("CMAKE_XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY","");
    }
    if (k.platform==Platform::android || (detail::extended_target(k)&&k.target.system=="Android")) {
        vars["ANDROID_ABI"]=k.android_abi;
        vars["ANDROID_PLATFORM"]="android-"+std::to_string(k.android_api);
    }
    std::vector<std::string> args{"-S",path_string(p.source),"-B",path_string(plan.binary_dir),"-G",k.generator};
    if (k.generator.starts_with("Visual Studio") && !k.architecture.empty()) { args.push_back("-A"); args.push_back(k.architecture); }
    for (const auto& [key,value]:vars) args.push_back("-D"+key+"="+value);
    const auto logroot=kitroot/"logs"/(sdk?"sdk":(child?"apps":"app"))/(sdk||child?p.name:"");
    plan.commands.push_back({Phase::configure,p.name,prefix_command(r,k,std::move(args)),logroot/"configure.log",r.timeout});
    args={"--build",path_string(plan.binary_dir),"--config",r.configuration,"--parallel",std::to_string(r.jobs)};
    if(!integrated || primary) {
        auto main_args=args;
        if(!p.targets.empty()) {main_args.push_back("--target");main_args.insert(main_args.end(),p.targets.begin(),p.targets.end());}
        plan.commands.push_back({Phase::build,p.name,prefix_command(r,k,std::move(main_args)),logroot/"build.log",r.timeout});
    }
    if(integrated) {
        args.push_back("--target");args.push_back("iisdkbuilder-app-tree");
        plan.commands.push_back({Phase::build,p.name,prefix_command(r,k,std::move(args)),logroot/"app-tree-build.log",r.timeout});
    }
    if(sdk && r.mode==BuildMode::library) {
        // An install script must not escape the isolated staging prefix through
        // an absolute CMake install destination.
        const auto staging=fs::path(path_string(project_prefix)+".staging");
        plan.commands.push_back({Phase::install,p.name,prefix_command(r,k,
            {"-DCMAKE_INSTALL_PREFIX="+path_string(staging),"-DCMAKE_INSTALL_CONFIG_NAME="+r.configuration,
             "-DCMAKE_ERROR_ON_ABSOLUTE_INSTALL_DESTINATION=ON","-P",path_string(plan.binary_dir/"cmake_install.cmake")}),
             logroot/"install.log",r.timeout});
    } else if (sdk) plan.commands.push_back({Phase::install,p.name,prefix_command(r,k,
        {"--install",path_string(plan.binary_dir),"--config",r.configuration,"--prefix",path_string(project_prefix)}),logroot/"install.log",r.timeout});
    return plan;
}
}

std::string_view platform_name(Platform platform) {
    switch (platform) {
    case Platform::windows:return "windows";
    case Platform::macos:return "macos";
    case Platform::linux_os:return "linux";
    case Platform::android:return "android";
    case Platform::ios:return "ios";
    case Platform::wasm:return "wasm";
    case Platform::automotive:return "automotive";case Platform::arduino:return "arduino";case Platform::fpga:return "fpga";
    }
    return "unknown";
}
core::Result<Platform> parse_platform(std::string_view name) {
    for (const auto p:{Platform::windows,Platform::macos,Platform::linux_os,Platform::android,Platform::ios,Platform::wasm,Platform::automotive,Platform::arduino,Platform::fpga})
        if (name==platform_name(p)) return p;
    return core::fail(core::ErrorCode::invalid_argument,"Unknown platform: "+std::string(name));
}
core::Result<Platform> host_platform() {
    switch (ii::runtime::current_platform()) {
    case ii::runtime::Platform::windows:return Platform::windows;
    case ii::runtime::Platform::macos:return Platform::macos;
    case ii::runtime::Platform::linux_os:return Platform::linux_os;
    default:return core::fail(core::ErrorCode::unsupported,"iiSDKBuilder requires a Windows, macOS or Linux build host");
    }
}
std::vector<Kit> default_kits() {
    std::vector<Kit> kits;
    for (const auto p:{Platform::windows,Platform::macos,Platform::linux_os,Platform::android,Platform::ios,Platform::wasm})
        kits.push_back({.id=std::string(platform_name(p)),.platform=p});
    return kits;
}
std::string_view phase_name(Phase phase) {
    switch (phase) { case Phase::configure:return "configure";case Phase::build:return "build";case Phase::install:return "install";case Phase::verify:return "verify";case Phase::deploy:return "deploy";case Phase::run:return "run";case Phase::synthesize:return "synthesize";case Phase::package:return "package";case Phase::installer:return "installer"; }
    return "unknown";
}
std::string_view build_mode_name(BuildMode mode) {
    switch(mode) {case BuildMode::application:return "application";case BuildMode::library:return "library";}
    return "unknown";
}
core::Result<BuildMode> parse_build_mode(std::string_view name) {
    if(name=="application") return BuildMode::application;
    if(name=="library") return BuildMode::library;
    return core::fail(core::ErrorCode::invalid_argument,"Unknown build mode: "+std::string(name));
}
core::Result<Plan> make_plan(const Request& input) {
    return make_plan(input,run_product_file);
}
core::Result<Plan> make_plan(const Request& input,const ProductFileExecutor& product_files) {
    try {
        if(!product_files) invalid("Product source discovery executor is required");
        Plan plan{input,{}};
        auto& r=plan.request;
        if (r.kits.empty() || r.kits.size()>256) invalid("Between 1 and 256 target kits are required");
        if (!r.jobs || r.jobs>1024 || !r.parallel_kits || r.parallel_kits>64 || r.timeout.count()<=0) invalid("jobs, parallelKits and timeoutSeconds must be positive and bounded (1024 jobs, 64 kits)");
        if (!portable_name(r.configuration)) invalid("Invalid CMake configuration");
        if(build_mode_name(r.mode)=="unknown") invalid("Invalid build mode");
        if(r.project_build_directory && r.kits.size()!=1)
            invalid("Project build directory requires exactly one kit");
        if (r.mode==BuildMode::application && r.sdk_root.empty()) invalid("sdkRoot is required for application mode");
        if(!r.sdk_root.empty()) r.sdk_root=normalized_path(r.sdk_root);
        if (r.app.source.empty()) invalid("Project source is required");
        if (r.build_root.empty()) r.build_root=r.app.source/"build/iiSDKBuilder";
        r.build_root=normalized_path(r.build_root);
        if (std::ranges::none_of(r.build_root,[](const auto& part) { return part=="build"; })) invalid("Build root must be inside a directory named build");
        r.app.source=normalized_path(r.app.source);
        if(r.project_build_directory && !within(r.build_root,normalized_path(r.app.source/"build")))
            invalid("Project build directory reports must remain inside the project's build directory");
        for(auto& kit:r.kits)detail::validate_target(kit,r);
        validate(r.app,r.build_root,std::ranges::any_of(r.kits,[](const Kit& k){return !detail::adapter_target(k);}));
        if (r.build_root==r.app.source) invalid("Build root cannot be the app source");
        if(!r.installer_identifier.empty() && !identifier(r.installer_identifier)) invalid("Invalid installer identifier");
        no_nul(r.installer_vendor);
        if(r.installer_vendor.size()>256) invalid("Installer vendor is too long");
        no_nul(path_string(r.installer_tool));
        if(!r.installer_version.empty() && (r.installer_version.size()>64 || r.installer_version.front()=='.' ||
            r.installer_version.back()=='.' || r.installer_version.find("..")!=std::string::npos ||
            !std::ranges::all_of(r.installer_version,[](unsigned char c){return std::isdigit(c)||c=='.';})))
            invalid("Installer version must contain numeric components separated by dots");
        const auto resolved_cmake=executable(r.cmake);
        if (!resolved_cmake.empty()) r.cmake=resolved_cmake;
        // Validate every kit identically in both modes before scheduling work.
        auto validate_kit=[&](const Kit& kit,std::set<std::string>& ids) {
            if (!portable_name(kit.id) || !ids.insert(lower(kit.id)).second) invalid("Invalid or duplicate kit id: "+kit.id);
            if (platform_name(kit.platform)=="unknown") invalid("Invalid target platform");
            cache_valid(kit.cache);
            (void)boolean_option(kit.cache,"IISDKBUILDER_PACKAGE",true);
            (void)boolean_option(kit.cache,"IISDKBUILDER_PRUNE_UNUSED_SHARED",true);
            (void)boolean_option(kit.cache,"IISDKBUILDER_ALLOW_STATIC_MODULES");
            if(kit.cache.contains("IISDKBUILDER_STATIC_NATIVE_AOT"))
                invalid("IISDKBUILDER_STATIC_NATIVE_AOT must be set in the application cache");
            for (const auto& [key,value]:kit.environment) {
                if (!identifier(key) || key.find_first_of(".-")!=std::string::npos || key=="CMAKE_PREFIX_PATH") invalid("Invalid or reserved child environment variable: "+key);
                no_nul(value);
            }
            no_nul(kit.architecture);no_nul(kit.sysroot);no_nul(kit.generator);
            if (!kit.sysroot.empty() && kit.platform!=Platform::ios && kit.platform!=Platform::macos) invalid("Use a toolchain file for non-Apple sysroots");
            if (kit.platform==Platform::android) {
                constexpr std::string_view abis[]{"arm64-v8a","armeabi-v7a","x86","x86_64"};
                if (kit.android_api<21 || kit.android_api>100 || std::ranges::find(abis,kit.android_abi)==std::end(abis)) invalid("Invalid Android API/ABI");
            }
        };
        // A direct build shares the user's cache. Verify its identity before
        // planning any commands and retain its actual generator if unspecified.
        auto validate_direct_cache=[&](Kit &kit) {
            const auto binary=r.app.source/"build";
            if (fs::exists(binary/"CMakeCache.txt")) {
                const auto source=detail::cmake_cache_entry(binary,"CMAKE_HOME_DIRECTORY");
                const auto generator=detail::cmake_cache_entry(binary,"CMAKE_GENERATOR");
                const auto configuration=detail::cmake_cache_entry(binary,"CMAKE_BUILD_TYPE");
                const auto system=detail::cmake_cached_system(binary);
                if (!source || normalized_path(detail::utf8_path(*source))!=r.app.source || !generator || !system)
                    invalid("Existing project build has incompatible or unreadable CMake metadata");
                if (!kit.generator.empty() && kit.generator!=*generator)
                    invalid("Existing project build uses a different CMake generator");
                kit.generator=*generator;
                if (configuration && !configuration->empty() && *configuration!=r.configuration &&
                    !kit.generator.starts_with("Visual Studio") && kit.generator!="Xcode" && kit.generator!="Ninja Multi-Config")
                    invalid("Existing project build uses a different CMake configuration");
                if (*system!=detail::target_system(kit,false))
                    invalid("Existing project build targets a different CMake system");
                if (!kit.architecture.empty() && (kit.platform==Platform::macos || kit.platform==Platform::ios)) {
                    auto cached=detail::cmake_cache_entry(binary,"CMAKE_OSX_ARCHITECTURES");
                    if (!cached || cached->empty()) cached=detail::cmake_cached_processor(binary);
                    if (!cached || *cached!=kit.architecture)
                        invalid("Existing project build targets a different architecture");
                }
                if (!kit.sysroot.empty() && (kit.platform==Platform::macos || kit.platform==Platform::ios)) {
                    const auto cached=detail::cmake_cache_entry(binary,"CMAKE_OSX_SYSROOT");
                    if (!cached || *cached!=kit.sysroot) invalid("Existing project build uses a different Apple SDK");
                }
                if (!kit.toolchain.empty()) {
                    const auto cached=detail::cmake_cache_entry(binary,"CMAKE_TOOLCHAIN_FILE");
                    if (!cached || normalized_path(detail::utf8_path(*cached))!=normalized_path(kit.toolchain))
                        invalid("Existing project build uses a different CMake toolchain");
                }
            } else if (fs::is_directory(binary) && !fs::is_empty(binary)) {
                invalid("Nonempty project build directory has no CMake cache");
            }
        };
        if(r.mode==BuildMode::library) {
            if(!fs::is_directory(r.app.source/"src")) invalid("Library mode requires a src/ directory");
            if(!r.sdks.empty() || !r.app.depends.empty()) invalid("Library mode cannot compose other SDK projects");
            if(r.deploy || r.run || !r.installer_identifier.empty() || !r.installer_version.empty() || !r.installer_vendor.empty() || !r.installer_tool.empty())
                invalid("Library mode does not produce or deploy an application installer");
            std::set<std::string> ids;
            for(auto kit:r.kits) {
                validate_kit(kit,ids);
                if (r.project_build_directory) validate_direct_cache(kit);
                KitPlan kp{std::move(kit),{},{},{}};
                kp.prefix=r.build_root/"kits"/kp.kit.id/r.configuration/"prefix";
                kp.unavailable_reason=preliminary(kp.kit,resolved_cmake);
                if(detail::adapter_target(kp.kit)) kp.unavailable_reason="Library mode requires a CMake target, not a board adapter";
                if(!kp.kit.architecture.empty() && kp.kit.platform!=Platform::macos && kp.kit.platform!=Platform::ios &&
                   !kp.kit.generator.starts_with("Visual Studio") && !detail::extended_target(kp.kit))
                    invalid("architecture requires an Apple target or Visual Studio generator; use a target toolchain");
                auto library=project_plan(r,kp,r.app,true);
                library.library_project=true;
                kp.projects.push_back(std::move(library));
                plan.kits.push_back(std::move(kp));
            }
            return plan;
        }
        // An immediate standalone CMake project is the app boundary. Plain
        // source, shared-code and empty folders are not executable projects.
        std::vector<CMakeProject> children;
        bool primary_in_tree=false;
        const auto app_tree=r.app.source/"App";
        const auto entries=product_files({ProductFileAction::list_application_projects,app_tree}).paths;
        const auto entrypoints=product_files({ProductFileAction::list_application_entrypoints,app_tree}).paths;
        if(!entries.empty()) {
            if(!within(normalized_path(app_tree),r.app.source)) invalid("App directory must stay within the product source");
            std::set<std::string> names;
            for(const auto& entry:entries) {
                if(entry.parent_path().lexically_normal()!=app_tree.lexically_normal())
                    invalid("Child application must be an immediate App/ directory: "+path_string(entry));
                const auto name=path_string(entry.filename());
                if(name.starts_with('.')) continue;
                CMakeProject child{name,entry,r.app.depends,r.app.cache,{}};
                validate(child,r.build_root);
                if(!within(child.source,normalized_path(app_tree))) invalid("Child app source escapes App/: "+name);
                if(!names.insert(lower(name)).second) invalid("Duplicate application name: "+name);
                if(lower(name)==lower(r.app.name)) {
                    primary_in_tree=true;
                    child.targets=r.app.targets;
                }
                children.push_back(std::move(child));
            }
            std::ranges::sort(children,{},&CMakeProject::name);
        }
        std::vector<std::string> excluded;
        std::set<std::string> standalone;
        for(const auto& child:children) {excluded.push_back(child.name);standalone.insert(lower(child.name));}
        bool integrated=false, primary_is_entry=false;
        for(const auto& entry:entrypoints) {
            if(entry.parent_path().lexically_normal()!=app_tree.lexically_normal())
                invalid("Application entry must be an immediate App/ directory: "+path_string(entry));
            const auto name=path_string(entry.filename());
            if(name.starts_with('.')) continue;
            if(!portable_name(name)) invalid("Invalid application entry name: "+name);
            if(!standalone.contains(lower(name))) {
                integrated=true;
                if(lower(name)==lower(r.app.name)) primary_is_entry=true;
            }
        }
        if(integrated && !within(normalized_path(app_tree),r.app.source)) invalid("App directory must stay within the product source");
        if (r.project_build_directory) {
            // Source-only App/ entrypoints can be targets of this existing
            // CMake project. Direct mode builds and inspects only the selected
            // targets below; independently configured children and SDKs still
            // require their own isolated build trees.
            if (!children.empty() || !r.sdks.empty() || !r.app.depends.empty())
                invalid("Direct application builds cannot compose SDK sources or child applications");
            if (boolean_option(r.app.cache,"IISDKBUILDER_STATIC_NATIVE_AOT"))
                invalid("Static native AOT requires the isolated Core composition build");
            (void)boolean_option(r.app.cache,"IISDKBUILDER_PACKAGE",true);
            (void)boolean_option(r.app.cache,"IISDKBUILDER_ALLOW_STATIC_MODULES");
            // Existing caches commonly enable CTest. Building and packaging
            // every executable would ship test helpers as applications.
            if (r.app.targets.empty()) r.app.targets.push_back(r.app.name);
            const auto binary=r.app.source/"build";
            const auto core=detail::cmake_cache_entry(binary,"iiSDKCore_DIR");
            if (!core || core->empty() || !fs::is_regular_file(detail::utf8_path(*core)/"iiSDKCoreConfig.cmake"))
                invalid("Direct application builds require an existing configured iiSDKCore package");
            std::set<std::string> ids;
            auto kit=r.kits.front();validate_kit(kit,ids);validate_direct_cache(kit);
            if (detail::adapter_target(kit)) invalid("Direct application builds require a CMake target");
            if (!kit.architecture.empty() && kit.platform!=Platform::macos && kit.platform!=Platform::ios &&
                !kit.generator.starts_with("Visual Studio") && !detail::extended_target(kit))
                invalid("architecture requires an Apple target or Visual Studio generator; use a target toolchain");
            KitPlan kp{std::move(kit),{},{},{}};
            kp.prefix=r.build_root/"kits"/kp.kit.id/r.configuration/"prefix";
            kp.unavailable_reason=preliminary(kp.kit,resolved_cmake);
            kp.projects.push_back(project_plan(r,kp,r.app,false));
            plan.kits.push_back(std::move(kp));
            return plan;
        }
        const bool integrated_primary=integrated && !primary_in_tree && !primary_is_entry;
        if((!children.empty() || integrated) && std::ranges::any_of(r.kits,[](const Kit& kit){return detail::extended_target(kit);}))
            invalid("Child applications are not yet supported by board adapters or embedded targets");
        std::vector<CMakeProject> projects{{"iiSDKCore",r.sdk_root/"iiSDKCore",{},{},{}}};
        bool explicit_core=false;
        for (const auto& sdk:r.sdks) {
            if (sdk.name=="iiSDKCore") {
                if (explicit_core) invalid("Duplicate iiSDKCore source declaration");
                projects[0]=sdk;explicit_core=true;
            }
            else projects.push_back(sdk);
        }
        std::map<std::string,std::size_t> indexes;
        for (std::size_t i=0;i<projects.size();++i) {
            validate(projects[i],r.build_root);
            if (!indexes.emplace(lower(projects[i].name),i).second) invalid("Duplicate SDK name: "+projects[i].name);
            if (!projects[i].depends.empty())
                invalid("SDK projects cannot depend on other SDK projects: "+projects[i].name);
        }
        for (const auto& name:r.app.depends) if (!indexes.contains(lower(name))) invalid("Unknown application SDK dependency: "+name);
        // Static AOT is an explicit alternative to the default shared module ABI.
        const bool static_aot=boolean_option(r.app.cache,"IISDKBUILDER_STATIC_NATIVE_AOT");
        if(static_aot && (!children.empty() || integrated)) invalid("Static native AOT does not yet support independent child applications");
        (void)boolean_option(r.app.cache,"IISDKBUILDER_PACKAGE",true);
        (void)boolean_option(r.app.cache,"IISDKBUILDER_ALLOW_STATIC_MODULES");
        if(!static_aot) for(const auto* key:{"IISDKBUILDER_BUILD_TIME_PYTHON","IISDKBUILDER_STATIC_PYTHON_COMPILER"}) {
            const auto found=r.app.cache.find(key);
            if(found!=r.app.cache.end()&&!found->second.empty())
                invalid(std::string(key)+" requires IISDKBUILDER_STATIC_NATIVE_AOT=ON");
        }
        std::vector<fs::path> plugin_sources,python_sources;
        if(static_aot) {
            // Discover before configuring Core so its private archive contains the
            // application's selected plugin code, with no runtime library loading.
            std::vector<fs::path> include_dirs{r.app.source};
            const auto app_root=fs::is_directory(r.app.source/"App")?r.app.source/"App":r.app.source;
            if(app_root!=r.app.source)include_dirs.push_back(app_root);
            auto discover=[&](const fs::path& root) {
                auto found=discover_static_plugins(root);
                if(!found)invalid(found.error().message);
                plugin_sources.insert(plugin_sources.end(),found->begin(),found->end());
            };
            discover(app_root);
            auto unsupported=discover_uncompiled_runtime(app_root);
            if(!unsupported)invalid(unsupported.error().message);
            if(!unsupported->empty())
                invalid("Runtime code has no static native compiler: "+path_string(unsupported->front()));
            auto discovered_python=discover_static_python(app_root);
            if(!discovered_python)invalid(discovered_python.error().message);
            python_sources=std::move(*discovered_python);
            // A project can explicitly identify host-only generators that happen
            // to live under App/. All other discovered sources remain candidates
            // for native compilation and cannot silently fall back to Python.
            if(const auto configured=r.app.cache.find("IISDKBUILDER_BUILD_TIME_PYTHON");
               configured!=r.app.cache.end()&&!configured->second.empty()) {
                std::string_view values=configured->second;
                while(true) {
                    const auto separator=values.find(';');
                    const auto value=values.substr(0,separator);
                    if(value.empty())invalid("Build-time Python source list contains an empty path");
                    auto path=detail::utf8_path(value);
                    if(!path.is_absolute())path=r.app.source/path;
                    if(!fs::is_regular_file(path))invalid("Build-time Python source does not exist: "+path_string(path));
                    path=normalized_path(path);
                    if(!within(path,app_root))invalid("Build-time Python source is outside the application source tree: "+path_string(path));
                    const auto found=std::ranges::find(python_sources,path);
                    if(found==python_sources.end())invalid("Build-time Python source was not discovered or was declared twice: "+path_string(path));
                    python_sources.erase(found);
                    if(separator==std::string_view::npos)break;
                    values.remove_prefix(separator+1);
                }
            }
            fs::path python_compiler;
            if(!python_sources.empty()){
                if(const auto configured=r.app.cache.find("IISDKBUILDER_STATIC_PYTHON_COMPILER");
                   configured!=r.app.cache.end()&&!configured->second.empty())
                    python_compiler=detail::utf8_path(configured->second);
                else if(const auto* configured=std::getenv("IISDKBUILDER_STATIC_PYTHON_COMPILER");configured&&*configured)
                    python_compiler=detail::utf8_path(configured);
                else python_compiler=r.sdk_root/"iiSDKBuilder/src/Python/CompileStaticPlugin.py";
                if(!python_compiler.is_absolute())invalid("IISDKBUILDER_STATIC_PYTHON_COMPILER must be an absolute path");
                python_compiler=normalized_path(python_compiler);
                if(!fs::is_regular_file(python_compiler))
                    invalid("Native Python source compiler is unavailable; set IISDKBUILDER_STATIC_PYTHON_COMPILER");
            }
            for(std::size_t i=1;i<projects.size();++i){
                const auto root=projects[i].source/"src";
                if(fs::is_directory(root)){include_dirs.push_back(root);discover(root);}
            }
            std::ranges::sort(plugin_sources);
            plugin_sources.erase(std::unique(plugin_sources.begin(),plugin_sources.end()),plugin_sources.end());
            auto& core_cache=projects.front().cache;
            core_cache["BUILD_SHARED_LIBS"]="OFF";
            core_cache["IISDKCORE_BUILD_CPYTHON"]="OFF";
            core_cache["IISDKCORE_STATIC_PLUGINS"]="ON";
            core_cache["IISDKCORE_STATIC_PLUGIN_SOURCES"]=cmake_paths(plugin_sources);
            core_cache["IISDKCORE_STATIC_PLUGIN_INCLUDE_DIRS"]=cmake_paths(include_dirs);
            core_cache["IISDKCORE_STATIC_PYTHON_SOURCES"]=cmake_paths(python_sources);
            core_cache["IISDKCORE_STATIC_PYTHON_COMPILER"]=python_compiler.empty()?"":cmake_paths({python_compiler});
        } else {
            auto& core_cache=projects.front().cache;
            core_cache.try_emplace("IISDKCORE_STATIC_PLUGINS","OFF");
            core_cache.try_emplace("IISDKCORE_STATIC_PLUGIN_SOURCES","");
            core_cache.try_emplace("IISDKCORE_STATIC_PLUGIN_INCLUDE_DIRS","");
            core_cache.try_emplace("IISDKCORE_STATIC_PYTHON_SOURCES","");
            core_cache.try_emplace("IISDKCORE_STATIC_PYTHON_COMPILER","");
        }
        std::set<std::string> ids;
        for (auto kit:r.kits) {
            validate_kit(kit,ids);
            KitPlan kp{std::move(kit),{},{},{}};
            kp.prefix=r.build_root/"kits"/kp.kit.id/r.configuration/"prefix";
            kp.unavailable_reason=preliminary(kp.kit,resolved_cmake);
            // Embedded-only Core and board/hardware adapters bypass the
            // hosted Core catalog. Refuse the kit instead of reporting a
            // successful build that silently omits discovered code.
            if((!plugin_sources.empty()||!python_sources.empty()) &&
               (detail::adapter_target(kp.kit) ||
                (detail::extended_target(kp.kit)&&kp.kit.target.foundation=="embedded")))
                kp.unavailable_reason="This target cannot include the static plugin catalog";
            if (!kp.kit.architecture.empty() && kp.kit.platform!=Platform::macos && kp.kit.platform!=Platform::ios &&
                !kp.kit.generator.starts_with("Visual Studio") && !detail::extended_target(kp.kit))
                invalid("architecture requires an Apple target or Visual Studio generator; use androidAbi or a target toolchain for "+kp.kit.id);
            if(detail::adapter_target(kp.kit)) {
                auto host=kp;host.kit.platform=*host_platform();host.kit.target={};host.kit.toolchain.clear();host.kit.architecture.clear();host.kit.sysroot.clear();host.kit.cache.clear();host.kit.generator="Ninja";
                auto core=projects.front();core.cache["IISDKCORE_EMBEDDED_ONLY"]="ON";
                auto policy=project_plan(r,host,core,true);policy.host_validation=true;
                std::erase_if(policy.commands,[](const Command& c){return c.phase==Phase::install;});
                kp.projects.push_back(std::move(policy));
                auto app=detail::adapter_plan(r,kp);app.application=true;kp.projects.push_back(std::move(app));
            }else {
                for (const auto& project:projects)
                    kp.projects.push_back(project_plan(r,kp,project,true));
                if(!primary_in_tree || integrated) {
                    auto app=r.app;
                    app.cache.erase("IISDKBUILDER_STATIC_NATIVE_AOT");
                    app.cache.erase("IISDKBUILDER_BUILD_TIME_PYTHON");
                    app.cache.erase("IISDKBUILDER_STATIC_PYTHON_COMPILER");
                    kp.projects.push_back(project_plan(r,kp,app,false,false,integrated,integrated_primary,excluded));
                }
                for(const auto& child:children) kp.projects.push_back(project_plan(r,kp,child,false,true));
            }
            if(kp.unavailable_reason.empty()&&r.deploy&&kp.kit.target.deploy.empty()&&!(kp.kit.target.adapter=="arduino"&&!kp.kit.target.port.empty()))
                kp.unavailable_reason="Deployment requested without an explicit board/programmer contract";
            if(kp.unavailable_reason.empty()&&r.run&&kp.kit.target.run.empty()&&kp.kit.target.adapter!="verilator"&&!(kp.kit.target.adapter=="arduino"&&!kp.kit.target.port.empty()&&!kp.kit.target.expected_output.empty()))
                kp.unavailable_reason="Execution requested without a finite device/emulator/serial runner";
            plan.kits.push_back(std::move(kp));
        }
        return plan;
    } catch (const std::exception& e) { return core::fail(core::ErrorCode::invalid_argument,e.what()); }
}
} // namespace ii::builder
