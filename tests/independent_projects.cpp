#include <iiSDKBuilder/Builder.h>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace ii::builder;
namespace fs = std::filesystem;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
std::string pathText(const fs::path& path) {
    const auto value=path.generic_u8string();
    return {reinterpret_cast<const char*>(value.data()),value.size()};
}
int main(int argc,char** argv) try {
    check(argc==5,"expected source, Core source, build root and CMake paths");
    const fs::path source=argv[1],core=argv[2],build=argv[3];
    Request request;
    request.app={"Hello",source/"tests/fixtures/app",{"iiSDKCore","Addon"},{},{"hello"}};
    request.sdk_root=core.parent_path();
    request.sdks={{"Addon",source/"tests/fixtures/addon",{},{},{}}};
    request.build_root=build;
    request.cmake=argv[4];
    const auto host=host_platform();
    check(bool(host),"host platform");
    request.kits={{.id="host",.platform=*host}};
    const auto plan=make_plan(request);
    check(bool(plan),"independent SDK plan");
    bool discovered=false;
    ProductFileExecutor files=[&](const ProductFileRequest& operation) {
        if(operation.action==ProductFileAction::list_application_projects) discovered=true;
        return run_product_file(operation);
    };
    check(bool(make_plan(request,files)) && discovered,"application discovery uses the injected filesystem boundary");
    check(!make_plan(request,ProductFileExecutor{}),"an empty discovery executor is rejected");
    ProductFileExecutor escaping=[&](const ProductFileRequest& operation) {
        if(operation.action==ProductFileAction::list_application_projects) {
            ProductFileResult result;
            result.paths.push_back(source/"tests/fixtures/addon");
            return result;
        }
        return run_product_file(operation);
    };
    check(!make_plan(request,escaping),"injected discovery cannot add a project outside the direct App children");
    const auto& projects=plan->kits.front().projects;
    const auto addon=std::ranges::find_if(projects,[](const auto& p){return p.project.name=="Addon";});
    check(addon!=projects.end(),"selected SDK is present");
    const auto& args=addon->commands.front().arguments;
    check(std::ranges::none_of(args,[](const auto& arg){return arg.starts_with("-DiiSDKCore_DIR=");}),
          "independent SDK must not receive an implicit Core package path");
    const auto core_prefix=plan->kits.front().prefix/"iiSDKCore";
    const auto addon_prefix=plan->kits.front().prefix/"Addon";
    const auto& core_args=projects.front().commands.front().arguments;
    check(std::ranges::find(core_args,"-DBUILD_SHARED_LIBS=ON")!=core_args.end(),
          "desktop Core must request shared libraries by default");
    check(std::ranges::none_of(core_args,[](const auto& arg){ return arg=="-DIISDKCORE_STATIC_PLUGINS=ON"; }),
          "desktop Core must not force the static plugin catalog");
    check(std::ranges::find(args,"-DBUILD_SHARED_LIBS=ON")!=args.end(),
          "desktop SDK must request shared libraries by default");
    for (const auto& environment : {"CMAKE_PREFIX_PATH", "CMAKE_INCLUDE_PATH", "CMAKE_LIBRARY_PATH",
            "CMAKE_FRAMEWORK_PATH", "CMAKE_APPBUNDLE_PATH", "CPATH", "C_INCLUDE_PATH",
            "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH", "LIBRARY_PATH", "PKG_CONFIG_PATH",
            "PKG_CONFIG_LIBDIR", "DYLD_LIBRARY_PATH", "DYLD_FALLBACK_LIBRARY_PATH",
            "DYLD_FRAMEWORK_PATH", "LD_LIBRARY_PATH"}) {
        check(std::ranges::find(args,std::string("--unset=")+environment)!=args.end(),
              "SDK configure must clear inherited package, compiler and loader paths");
    }
    check(std::ranges::find(core_args,"-DCMAKE_PREFIX_PATH="+pathText(core_prefix))!=core_args.end(),
          "Core configure must see its own isolated prefix");
    check(std::ranges::find(args,"-DCMAKE_PREFIX_PATH="+pathText(addon_prefix))!=args.end(),
          "SDK configure must not search another selected SDK's prefix");
    check(std::ranges::find(args,"-DCMAKE_INSTALL_PREFIX="+pathText(addon_prefix))!=args.end(),
          "SDK configure must use its own install prefix");
    check(std::ranges::find(args,"-DCMAKE_FIND_NO_INSTALL_PREFIX=ON")!=args.end(),
          "CMake must not implicitly search the install prefix as a system prefix");
    check(std::ranges::find(addon->commands.back().arguments,pathText(addon_prefix))!=addon->commands.back().arguments.end(),
          "SDK install must use its own install prefix");
    check(addon->binary_dir==plan->kits.front().prefix.parent_path()/"sdk/Addon/isolated/build",
          "independent SDK must not reuse a shared-prefix CMake cache");
    const auto& app=projects.back();
    check(app.project.name=="Hello", "application follows the independently selected SDKs");
    check(std::ranges::any_of(app.commands.front().arguments,[](const auto& arg){return arg.starts_with("-DiiSDKCore_DIR=");}),
          "application may compose the selected Core package");
    const auto& app_args=app.commands.front().arguments;
    check(std::ranges::find(app_args,"-DCMAKE_FIND_NO_INSTALL_PREFIX=ON")!=app_args.end(),
          "application must not implicitly search the previous shared prefix");
    check(std::ranges::find(app_args,"-DCMAKE_PREFIX_PATH="+pathText(core_prefix)+";"+pathText(addon_prefix))!=app_args.end(),
          "application must receive the independent SDK prefixes");
    check(std::ranges::find(app_args,"-DiiSDKCore_DIR="+pathText(core_prefix/"lib/cmake/iiSDKCore"))!=app_args.end(),
          "application Core hint must point to Core's isolated prefix");
    check(app.binary_dir==plan->kits.front().prefix.parent_path()/"app/isolated/build",
          "application must not reuse a shared-prefix CMake cache");
    auto with_external=request;
    with_external.kits.front().prefixes={source/"resources"};
    const auto external_plan=make_plan(with_external);
    check(bool(external_plan),"plan with an explicit external prefix");
    const auto external=pathText(fs::weakly_canonical(fs::absolute(source/"resources")));
    const auto& external_sdk=external_plan->kits.front().projects[1].commands.front().arguments;
    check(std::ranges::find(external_sdk,"-DCMAKE_PREFIX_PATH="+pathText(addon_prefix)+";"+external)!=external_sdk.end(),
          "explicit external prefix follows the SDK's own prefix");
    const auto& external_app=external_plan->kits.front().projects.back().commands.front().arguments;
    check(std::ranges::find(external_app,"-DCMAKE_PREFIX_PATH="+pathText(core_prefix)+";"+pathText(addon_prefix)+";"+external)!=external_app.end(),
          "explicit external prefix follows the application SDK prefixes");
    auto with_environment=request;
    with_environment.kits.front().environment["CPATH"]="explicit-third-party-include";
    const auto environment_plan=make_plan(with_environment);
    check(bool(environment_plan),"plan with explicit child environment");
    const auto& environment_args=environment_plan->kits.front().projects[1].commands.front().arguments;
    const auto unset=std::ranges::find(environment_args,"--unset=CPATH");
    const auto supplied=std::ranges::find(environment_args,"CPATH=explicit-third-party-include");
    check(unset!=environment_args.end() && supplied!=environment_args.end() && unset<supplied,
          "explicit kit environment is applied after inherited path removal");
    auto explicit_static=request;
    explicit_static.app.cache["IISDKBUILDER_STATIC_NATIVE_AOT"]="ON";
    const auto static_plan=make_plan(explicit_static);
    check(bool(static_plan),"explicit static AOT plan");
    const auto& static_core_args=static_plan->kits.front().projects.front().commands.front().arguments;
    check(std::ranges::find(static_core_args,"-DBUILD_SHARED_LIBS=OFF")!=static_core_args.end() &&
          std::ranges::find(static_core_args,"-DIISDKCORE_STATIC_PLUGINS=ON")!=static_core_args.end(),
          "explicit static AOT must retain the private Core catalog");
    explicit_static.app.cache["IISDKBUILDER_STATIC_NATIVE_AOT"]="invalid";
    check(!make_plan(explicit_static),"invalid AOT selection rejected");
    auto invalid_setting=request;
    invalid_setting.app.cache["IISDKBUILDER_PACKAGE"]="not-a-boolean";
    check(!make_plan(invalid_setting),"invalid packaging mode rejected before building");
    invalid_setting=request;
    invalid_setting.app.cache["IISDKBUILDER_PRUNE_UNUSED_SHARED"]="invalid";
    check(!make_plan(invalid_setting),"invalid pruning mode rejected before building");
    invalid_setting=request;
    invalid_setting.app.cache["IISDKBUILDER_BUILD_TIME_PYTHON"]="generator.py";
    check(!make_plan(invalid_setting),"static-only Python configuration cannot be silently ignored");
    invalid_setting=request;
    invalid_setting.kits.front().cache["IISDKBUILDER_STATIC_NATIVE_AOT"]="ON";
    check(!make_plan(invalid_setting),"global static AOT selection cannot be silently set per kit");
    auto explicit_library=request;
    explicit_library.sdks.front().cache["BUILD_SHARED_LIBS"]="OFF";
    const auto library_plan=make_plan(explicit_library);
    check(bool(library_plan),"explicit library linkage plan");
    const auto& explicit_args=library_plan->kits.front().projects[1].commands.front().arguments;
    check(std::ranges::find(explicit_args,"-DBUILD_SHARED_LIBS=OFF")!=explicit_args.end(),
          "explicit SDK linkage override is respected");
    for (const auto& dependency:{"iiSDKCore","Addon","missing"}) {
        auto invalid=request;
        invalid.sdks.front().depends={dependency};
        check(!make_plan(invalid),"SDK-to-SDK dependency must be rejected");
    }
    auto unknown_app=request;
    unknown_app.app.depends={"missing"};
    check(!make_plan(unknown_app),"unknown application SDK must be rejected");
    check(!fs::exists(build),"planning does not create files");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
