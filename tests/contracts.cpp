#include <iiSDKBuilder/Builder.h>
#include "Json.h"
#include "BinaryFixtures.h"
#include <algorithm>
#include <atomic>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <cmath>
#include <limits>

using namespace ii::builder;
namespace fs = std::filesystem;
using ii::builder::detail::Json;
using ii::builder::detail::parse_json;
using ii::builder::detail::dump_json;
using ii::builder::detail::read_json;
using ii::builder::detail::path_string;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
template<class T> void good(const T& result, const std::string& message) {
    if (!result) throw std::runtime_error(message + ": " + result.error().message);
}
bool contains(const Command& command, const std::string& argument) {
    return std::ranges::find(command.arguments, argument) != command.arguments.end();
}
Request request(const fs::path& source, const fs::path& core, const fs::path& output,
                const fs::path& cmake) {
    Request r;
    r.app = {"Hello", source / "tests/fixtures/app", {}, {}, {"hello"}};
    r.sdk_root = core.parent_path();
    r.sdks = {{"Addon", source / "tests/fixtures/addon", {}, {}, {}}};
    r.build_root = output;
    r.cmake = cmake;
    auto host = host_platform();
    good(host, "desktop host");
    r.kits = {{.id="host", .platform=*host}};
    return r;
}
void json_test() {
    for(double value:{-0.,1.25,std::numeric_limits<double>::denorm_min(),std::numeric_limits<double>::max()}){
        auto decoded=parse_json(dump_json(Json{value}));good(decoded,"Portable decimal roundtrip");
        const auto actual=std::get<double>(decoded->value);require(actual==value&&std::signbit(actual)==std::signbit(value),"Manifest decimal changed value or sign");
    }
    auto parsed = parse_json(R"({"escaped":"\"\\\n\uD83D\uDE00","n":12,"b":false,"a":[null,1.5]})");
    good(parsed, "JSON parse");
    require(parsed->at("n").integer() == 12, "integer value");
    require(parsed->at("escaped").string() == "\"\\\n\xF0\x9F\x98\x80", "surrogate decoding");
    auto roundtrip = parse_json(dump_json(*parsed));
    good(roundtrip, "JSON roundtrip");
    require(roundtrip->at("escaped").string() == parsed->at("escaped").string(), "escape roundtrip");
    for (const auto* invalid : {"{\"x\":1,\"x\":2}", "[1,]", "01", "1e", "NaN", "{} garbage",
                               "\"\\uD800\"", "\"\\uDC00\"", "\"\\u0000\"", "\"bad\nline\""})
        require(!parse_json(invalid), std::string("reject malformed JSON: ") + invalid);
    require(!parse_json(std::string(80, '[') + std::string(80, ']')), "bound JSON nesting");
    require(!parse_json("\"\xC0\x80\""), "overlong UTF-8 rejected");
    good(parse_json("\xEF\xBB\xBF{}"), "UTF-8 BOM accepted");
}
void manifest_test(Request r, const fs::path& output) {
    r.app.cache["GREETING"] = "quotes \" and spaces; preserved";
    r.kits.front().environment["BUILDER_EXAMPLE"] = "one=two";
    const auto file = output / "manifest.json";
    good(write_manifest(r, file), "write manifest");
    auto restored = read_manifest(file);
    good(restored, "read manifest");
    require(restored->app.cache == r.app.cache, "cache roundtrip");
    require(restored->kits.front().environment == r.kits.front().environment, "environment roundtrip");
    auto library=r;
    library.mode=BuildMode::library;
    library.installer_identifier="com.example.fixture";
    library.installer_version="1.2.3";
    library.installer_vendor="Example";
    library.installer_tool="packager";
    good(write_manifest(library,file),"write mode and installer metadata");
    auto library_manifest=read_manifest(file);
    good(library_manifest,"read mode and installer metadata");
    require(library_manifest->mode==BuildMode::library &&
            library_manifest->installer_identifier==library.installer_identifier &&
            library_manifest->installer_version==library.installer_version &&
            library_manifest->installer_vendor==library.installer_vendor &&
            library_manifest->installer_tool==library.installer_tool,"mode and installer options roundtrip");
    std::ofstream(file) << R"({"schema":1,"app":{"source":"relative"},"sdkRoot":"../core","typo":true})";
    require(!read_manifest(file), "unknown keys rejected");
    std::ofstream(file) << R"({"schema":1,"app":{"name":"test","source":"relative"},"sdkRoot":"../sdk","jobs":1.5})";
    require(!read_manifest(file), "fractional jobs rejected");
    std::ofstream(file) << R"({"schema":1,"app":{"name":"test","source":"relative"},"sdkRoot":"../sdk","kits":[]})";
    auto relative = read_manifest(file);
    good(relative, "relative paths parsed");
    require(relative->app.source == (output / "relative").lexically_normal(), "relative to manifest");
}
void publication_test(const fs::path& output) {
    fs::create_directories(output);
    const auto target = output / "provider-output.json";
    good(ii::builder::detail::write_text(target, R"({"version":1})"), "provider-owned initial publication");
    good(ii::builder::detail::write_text(target, R"({"version":2})"), "provider-owned atomic replacement");
    auto saved = read_json(target);
    good(saved, "published output remains valid JSON");
    require(saved->at("version").integer() == 2, "replacement is complete");
    require(!ii::builder::detail::write_text(target / "child.json", "incomplete"), "invalid parent is an explicit publication failure");
    saved = read_json(target);
    good(saved, "publication failure preserves existing data");
    require(saved->at("version").integer() == 2, "failed publication never truncates the original");
}
void graph_test(Request r) {
    r.sdks.push_back({"Extra", r.sdks.front().source, {}, {}, {}});
    std::reverse(r.sdks.begin(), r.sdks.end());
    auto plan = make_plan(r);
    good(plan, "graph planning");
    const auto& p = plan->kits.front().projects;
    require(p.size() == 4 && p[0].project.name == "iiSDKCore" &&
        p[1].project.name == "Extra" && p[2].project.name == "Addon" &&
        p[3].project.name == "Hello", "independent selection order, application last");
    r.sdks[1].depends = {"Extra"};
    require(!make_plan(r), "SDK dependency rejected");
    r.sdks[1].depends = {"Missing"};
    require(!make_plan(r), "unknown SDK dependency rejected");
    r.sdks[1].depends.clear();
    r.sdks[0].name = "../escape";
    require(!make_plan(r), "unsafe SDK directory rejected");
    r.sdks[0].name = "addon";
    require(!make_plan(r), "case insensitive SDK collisions rejected");
}
void kits_test(Request r) {
    r.kits = default_kits();
    auto plan = make_plan(r);
    good(plan, "six-platform plan");
    require(plan->kits.size() == 6, "all six platforms represented");
    auto host = host_platform();
    for (const auto& k : plan->kits) {
        if (k.kit.platform == *host) require(k.unavailable_reason.empty(), "native kit available");
        if (k.kit.platform != *host &&
            (k.kit.platform == Platform::windows || k.kit.platform == Platform::linux_os))
            require(!k.unavailable_reason.empty(), "foreign desktop needs toolchain");
    }
    r.kits.front().toolchain = r.build_root / "does-not-exist.cmake";
    plan = make_plan(r);
    good(plan, "unavailable kit still reportable");
    require(!plan->kits.front().unavailable_reason.empty(), "missing toolchain unavailable");
    r.kits[1].id = r.kits[0].id;
    require(!make_plan(r), "duplicate kit rejected");
    r.kits[1].id="CON";
    require(!make_plan(r), "Windows reserved kit name rejected on every host");
}
void commands_test(Request r) {
    r.app.cache["IISDKBUILDER_WINDOWS_PLUGINS"] = "sqldrivers|C:/fixture/qsqlite.dll";
    r.app.cache["IISDKBUILDER_WINDOWS_RUNTIME_DLLS"] = "C:/fixture/sqlite.dll";
    r.app.cache["GREETING"] = "space ; ' $(echo bad) \" \\";
    r.kits.front().environment["BUILD_COLOR"] = "two words";
    auto plan = make_plan(r);
    good(plan, "command planning");
    const auto& k = plan->kits.front();
    require(k.projects[0].commands.size() == 3, "SDK configure, build, install");
    require(k.projects.back().commands.size() == 2, "app configure, build");
    const auto& configure = k.projects.back().commands.front();
    require(std::ranges::none_of(configure.arguments, [](const auto& arg) {
        return arg.starts_with("-DIISDKBUILDER_WINDOWS_PLUGINS=") ||
               arg.starts_with("-DIISDKBUILDER_WINDOWS_RUNTIME_DLLS=");
    }), "Windows packaging metadata is not passed into project CMake");
    require(contains(configure, "-DGREETING=" + r.app.cache["GREETING"]), "literal cache argument");
    require(contains(configure, "BUILD_COLOR=two words"), "per-child environment");
    require(contains(configure, "-DCMAKE_PREFIX_PATH=" + path_string(k.prefix/"iiSDKCore") + ";" +
        path_string(k.prefix/"Addon")), "application receives each selected SDK prefix");
    require(contains(k.projects.back().commands.back(), "hello"), "app target selected");
    require(!fs::exists(r.build_root), "planning has no filesystem mutation");
    r.app.cache["CMAKE_TOOLCHAIN_FILE"] = "/wrong";
    require(!make_plan(r), "project cannot replace kit toolchain");
    r.app.cache.erase("CMAKE_TOOLCHAIN_FILE");
    r.app.cache["CMAKE_FIND_NO_INSTALL_PREFIX"] = "OFF";
    require(!make_plan(r), "project cannot restore the old shared-prefix search");
    r.app.cache.erase("CMAKE_FIND_NO_INSTALL_PREFIX");
    r.build_root = r.app.source;
    require(!make_plan(r), "source output refused");
    r.build_root = r.app.source.parent_path() / "out";
    require(!make_plan(r), "outputs belong under build");
    r.build_root = r.app.source / "build";
    r.kits.front().platform = Platform::android;
    r.kits.front().android_abi = "invalid-abi";
    require(!make_plan(r), "Android ABI validated");
}
void failure_test(Request r) {
    r.sdks.push_back({"Extra", r.sdks.front().source, {}, {}, {}});
    r.kits.push_back(r.kits.front());
    r.kits.back().id = "second";
    Builder b{[](const Command& c, std::stop_token) -> ii::core::Result<ProcessOutcome> {
        const bool first = path_string(c.log).find("/host/") != std::string::npos;
        if ((first && c.project == "iiSDKCore" && c.phase == Phase::build) ||
            (!first && c.project == "Hello" && c.phase == Phase::build))
            return ProcessOutcome{17};
        if (c.phase == Phase::configure) {
            const auto where=std::ranges::find(c.arguments,"-B");
            const fs::path binary=*(where+1);
            const auto host=host_platform();
            const auto system=*host==Platform::macos?"Darwin":(*host==Platform::windows?"Windows":"Linux");
            std::ofstream(binary/"iisdkbuilder-system.txt") << system << '\n';
        }
        return ProcessOutcome{0};
    }};
    auto report = b.build(r);
    good(report, "partial build report");
    require(!report->succeeded && report->kits.size() == 2, "partial matrix fails");
    require(report->kits[0].status == Status::failed && report->kits[1].status == Status::failed,
        "independent kits continue on failure");
    const auto& steps = report->kits[0].steps;
    for (const auto& sdk : {"Addon", "Extra"}) {
        require(std::ranges::count_if(steps, [&](const auto& s) {
            return s.command.project == sdk && s.status == Status::succeeded;
        }) == 3, "unrelated SDK must continue after another SDK fails");
    }
    require(report->kits[0].message == "Child exited with code 17", "first SDK failure remains visible");
    require(std::ranges::any_of(steps, [](const auto& s) {
        return s.command.project == "Hello" && s.status == Status::blocked;
    }), "dependent app blocked after SDK failure");
    auto json = read_json(report->file);
    good(json, "persisted failure report");
    require(json->at("kits").array()[0].at("steps").array()[1].at("exitCode").integer() == 17,
        "child exit code preserved");
    fs::create_directories(r.build_root / ".iisdkbuilder.lock");
    require(!b.build(r), "concurrent root locked");
    fs::remove(r.build_root / ".iisdkbuilder.lock");
}
void cancellation_test(Request r) {
    std::stop_source stop;
    stop.request_stop();
    std::atomic<unsigned> calls{0};
    Builder b{[&](const Command&, std::stop_token) -> ii::core::Result<ProcessOutcome> {
        ++calls;
        return ProcessOutcome{0};
    }};
    auto report = b.build(r, stop.get_token());
    good(report, "cancelled report");
    require(!report->succeeded && calls == 0 && report->kits[0].status == Status::cancelled,
        "pre-cancellation starts no child");
    r.sdks.push_back({"Extra", r.sdks.front().source, {}, {}, {}});
    Builder during{[](const Command& c, std::stop_token) -> ii::core::Result<ProcessOutcome> {
        if (c.project == "Addon" && c.phase == Phase::build) return ProcessOutcome{0, false, true};
        if (c.phase == Phase::configure) {
            const auto where=std::ranges::find(c.arguments,"-B");
            const auto host=host_platform();
            std::ofstream(fs::path(*(where+1))/"iisdkbuilder-system.txt") <<
                (*host==Platform::macos?"Darwin":(*host==Platform::windows?"Windows":"Linux")) << '\n';
        }
        return ProcessOutcome{0};
    }};
    auto mid = during.build(r);
    good(mid, "mid-build cancellation report");
    require(mid->kits[0].status == Status::cancelled, "child cancellation remains terminal");
    require(std::ranges::none_of(mid->kits[0].steps, [](const auto& step) {
        return (step.command.project == "Extra" || step.command.project == "Hello") &&
            step.status != Status::blocked;
    }), "cancelled build starts no later SDK or application commands");
    std::stop_source after_failure;
    Builder failed_then_cancelled{[&](const Command& c, std::stop_token) -> ii::core::Result<ProcessOutcome> {
        if (c.project == "iiSDKCore" && c.phase == Phase::build) {
            after_failure.request_stop();
            return ProcessOutcome{17};
        }
        if (c.phase == Phase::configure) {
            const auto where=std::ranges::find(c.arguments,"-B");
            const auto host=host_platform();
            std::ofstream(fs::path(*(where+1))/"iisdkbuilder-system.txt") <<
                (*host==Platform::macos?"Darwin":(*host==Platform::windows?"Windows":"Linux")) << '\n';
        }
        return ProcessOutcome{0};
    }};
    auto stopped = failed_then_cancelled.build(r, after_failure.get_token());
    good(stopped, "failure followed by cancellation report");
    require(stopped->kits[0].status == Status::cancelled, "cancellation takes effect after a failed SDK");
    require(std::ranges::none_of(stopped->kits[0].steps, [](const auto& step) {
        return (step.command.project == "Addon" || step.command.project == "Extra" || step.command.project == "Hello") &&
            step.status != Status::blocked;
    }), "stop after SDK failure blocks later projects");
}
void file_api_test(Request r) {
    auto fake=[&](const Command& c,std::stop_token) -> ii::core::Result<ProcessOutcome> {
        if(c.phase==Phase::installer) {
            // The injected tool supplies a nonempty installer without running it.
            const auto host=host_platform();
            fs::path output;
            if(*host==Platform::macos) output=fs::path(c.arguments.back());
            else {
                const auto directory=std::ranges::find(c.arguments,"-B");
                output=fs::path(*(directory+1))/(c.project+(*host==Platform::windows?".msi":".sh"));
            }
            std::ofstream(output) << "fixture installer";
        }
        if (c.phase==Phase::package) {
            for (const auto& arg:c.arguments) if(arg.starts_with("-DDESTINATION=")) {
                auto destination=fs::path(arg.substr(std::string("-DDESTINATION=").size()));
                fs::create_directories(destination);
                std::ofstream(destination/".iisdkbuilder-package") << "fixture";
            }
        }
        if (c.phase!=Phase::configure) return ProcessOutcome{0};
        const auto where=std::ranges::find(c.arguments,"-B");
        const fs::path binary=*(where+1);
        const auto host=host_platform();
        std::ofstream(binary/"iisdkbuilder-system.txt") <<
            (*host==Platform::macos?"Darwin":(*host==Platform::windows?"Windows":"Linux")) << '\n';
        if (c.project=="Hello") {
            const auto replies=binary/".cmake/api/v1/reply";
            fs::create_directories(replies);
            std::ofstream(replies/"index-fixture.json") <<
                R"({"reply":{"client-iiSDKBuilder":{"codemodel-v2":{"jsonFile":"model.json"}}}})";
            std::ofstream(replies/"model.json") <<
                R"({"configurations":[{"name":"Release","targets":[{"name":"hello","jsonFile":"target.json"}]}]})";
            std::ofstream(replies/"target.json") <<
                R"({"type":"EXECUTABLE","nameOnDisk":"hello","artifacts":[{"path":"Release${EFFECTIVE_PLATFORM_NAME}/hello"},{"path":"Release${EFFECTIVE_PLATFORM_NAME}/hello.pdb"}]})";
            fs::create_directories(binary/"Release");
            fixture::host_image(binary/"Release/hello");
            std::ofstream(binary/"Release/hello.pdb") << "auxiliary debug data\n";
        }
        return ProcessOutcome{0};
    };
    auto report=Builder{fake}.build(r);
    good(report,"File API fixture report");
    require(report->succeeded && report->kits[0].artifacts.size()==1,"File API references and Xcode placeholder resolved");
    require(report->kits[0].verified_artifacts.size()==1 &&
        report->kits[0].verified_artifacts[0].execution==ExecutionModel::native,"successful native artifact inspected");
    // Inject a publication failure after the previous product has been moved.
    // The original must be restored, and only this run's staging may be removed.
    const auto product=report->kits[0].packages.front();
    std::ofstream(product/"preserve") << "original";
    bool injected=false;
    ProductFileExecutor failing_files=[&](const ProductFileRequest& request) -> ProductFileResult {
        if(request.action==ProductFileAction::rename && request.path==fs::path(path_string(product)+".staging") &&
           request.other==product) {
            injected=true;
            throw std::runtime_error("injected final rename failure");
        }
        return run_product_file(request);
    };
    auto rolled_back=Builder{fake,failing_files}.build(r);
    good(rolled_back,"injected publication failure report");
    require(injected && !rolled_back->succeeded && fs::is_regular_file(product/"preserve"),
            "publication failure restores the previous complete product");
    require(!fs::exists(fs::path(path_string(product)+".staging")) &&
            !fs::exists(fs::path(path_string(product)+".previous")),
            "successful rollback removes only the current staging directory");
    const auto installer_dir=report->kits[0].installers.front().parent_path();
    std::ofstream(installer_dir/"preserve") << "previous installer";
    bool installer_rename_failed=false;
    ProductFileExecutor fail_installer_publish=[&](const ProductFileRequest& operation) -> ProductFileResult {
        if(operation.action==ProductFileAction::rename &&
           operation.path==fs::path(path_string(installer_dir)+".staging") && operation.other==installer_dir) {
            installer_rename_failed=true;
            throw std::runtime_error("injected installer publication failure");
        }
        return run_product_file(operation);
    };
    auto pair_rollback=Builder{fake,fail_installer_publish}.build(r);
    good(pair_rollback,"paired publication failure report");
    require(installer_rename_failed && !pair_rollback->succeeded && fs::is_regular_file(product/"preserve") &&
            fs::is_regular_file(installer_dir/"preserve"),"both old outputs survive installer publication failure");
    auto script=Builder{[&](const Command& c,std::stop_token stop) -> ii::core::Result<ProcessOutcome> {
        auto result=fake(c,stop);
        if (c.project=="Hello" && c.phase==Phase::build) {
            auto plan=make_plan(r);
            std::ofstream(plan->kits[0].projects.back().binary_dir/"Release/hello") << "#!/usr/bin/env node\nconsole.log('fake native app');\n";
        }
        return result;
    }}.build(r);
    good(script,"interpreter artifact report");
    require(!script->succeeded && script->kits[0].status==Status::failed && script->kits[0].verified_artifacts.empty(),
        "successful CMake exit cannot certify an interpreter launcher as native");
    r.kits.front().generator="Ninja Multi-Config";
    auto changed=Builder{fake}.build(r);
    good(changed,"changed identity report");
    require(!changed->succeeded && changed->kits[0].message.find("identity changed")!=std::string::npos,
        "incompatible kit cannot reuse cached outputs");
    r.kits.front().generator.clear();
    auto missing=Builder{[&](const Command& c,std::stop_token stop) -> ii::core::Result<ProcessOutcome> {
        auto result=fake(c,stop);
        if (c.project=="Hello" && c.phase==Phase::build) {
            const auto plan=make_plan(r);
            fs::remove(plan->kits[0].projects.back().binary_dir/"Release/hello");
        }
        return result;
    }}.build(r);
    good(missing,"missing artifact report");
    require(!missing->succeeded && missing->kits[0].steps.size()==8,"missing artifact fails while preserving completed command history");
    auto unverified=Builder{[](const Command&,std::stop_token) -> ii::core::Result<ProcessOutcome> {
        return ProcessOutcome{0};
    }}.build(r);
    good(unverified,"missing marker report");
    require(!unverified->succeeded && unverified->kits[0].steps[0].status==Status::failed,
        "successful process exit cannot bypass system verification");
}
void windows_library_policy_test(Request r,const fs::path& output) {
    fs::create_directories(output);
    const auto toolchain=output/"windows-toolchain.cmake";
    std::ofstream(toolchain) << "# fake toolchain for injected executor\n";
    r.kits={{.id="windows",.platform=Platform::windows,.toolchain=toolchain,.generator="Ninja"}};
    auto plan=make_plan(r);good(plan,"Windows library test plan");
    const auto lib=plan->kits.front().prefix/"Addon/lib/Addon.lib";
    const auto second_lib=plan->kits.front().prefix/"Addon/lib/Second.lib";
    bool is_import=true, corrupt=false, combined=false;
    auto fake=[&](const Command& command,std::stop_token) -> ii::core::Result<ProcessOutcome> {
        if(command.phase==Phase::package) {
            for(const auto& arg:command.arguments)if(arg.starts_with("-DDESTINATION=")) {
                const auto dest=fs::path(arg.substr(std::string("-DDESTINATION=").size()));
                fs::create_directories(dest);std::ofstream(dest/".iisdkbuilder-package") << "fixture";
            }
        }
        if(command.phase!=Phase::configure)return ProcessOutcome{0};
        const auto where=std::ranges::find(command.arguments,"-B");const fs::path binary=*(where+1);
        std::ofstream(binary/"iisdkbuilder-system.txt") << "Windows\nx86_64\n\n";
        if(command.project=="Hello") {
            fixture::write(lib,corrupt?fixture::Bytes{'b','a','d'}:fixture::coff_library(is_import));
            if(combined)fixture::write(second_lib,fixture::coff_library(false));
            const auto replies=binary/".cmake/api/v1/reply";fs::create_directories(replies);
            std::ofstream(replies/"index-fixture.json") <<
                R"({"reply":{"client-iiSDKBuilder":{"codemodel-v2":{"jsonFile":"model.json"}}}})";
            std::ofstream(replies/"model.json") <<
                R"({"configurations":[{"name":"Release","targets":[{"name":"hello","jsonFile":"target.json"}]}]})";
            std::ofstream(replies/"target.json") <<
                R"({"type":"EXECUTABLE","nameOnDisk":"hello.exe","artifacts":[{"path":"hello.exe"}],"link":{"commandFragments":[{"fragment":)"
                << dump_json(path_string(lib)+(combined?" "+path_string(second_lib):"")) << R"(}]}})";
            fixture::write(binary/"hello.exe",fixture::pe());
        }
        return ProcessOutcome{0};
    };
    r.app.cache["IISDKBUILDER_PACKAGE"]="OFF";
    auto imported=Builder{fake}.build(r);good(imported,"import archive report");
    require(imported->succeeded && imported->kits[0].static_sdk_links.empty(),"DLL import library is not static");
    combined=true;
    auto multi=Builder{fake}.build(r);good(multi,"combined archive report");
    require(multi->succeeded && multi->kits[0].linkage=="contains_static_sdk",
            "static library after import library in one link fragment is identified");
    combined=false;
    is_import=false;
    auto stat=Builder{fake}.build(r);good(stat,"static archive report");
    require(stat->succeeded && stat->kits[0].linkage=="contains_static_sdk","static .lib is identified");
    r.app.cache.erase("IISDKBUILDER_PACKAGE");
    stat=Builder{fake}.build(r);good(stat,"static archive policy report");
    require(!stat->succeeded && stat->kits[0].message.find("statically")!=std::string::npos,"static .lib blocked by default");
    corrupt=true;
    auto invalid=Builder{fake}.build(r);good(invalid,"invalid archive report");
    require(!invalid->succeeded && invalid->kits[0].message.find("classify Windows SDK")!=std::string::npos,
            "malformed .lib cannot be silently accepted");
}
void mobile_packaging_test(Request r) {
    if (*host_platform()!=Platform::macos) return;
    r.kits={{.id="ios",.platform=Platform::ios}};
    auto fake=[](const Command& command,std::stop_token) -> ii::core::Result<ProcessOutcome> {
        if(command.phase==Phase::package) {
            for(const auto& arg:command.arguments) if(arg.starts_with("-DDESTINATION=")) {
                const auto destination=fs::path(arg.substr(std::string("-DDESTINATION=").size()));
                fs::create_directories(destination);
                std::ofstream(destination/".iisdkbuilder-package") << "fixture";
                std::ofstream(destination/"app-unsigned.ipa") << "fixture archive";
            }
        }
        if(command.phase!=Phase::configure)return ProcessOutcome{0};
        const auto at=std::ranges::find(command.arguments,"-B");
        const fs::path binary=*(at+1);
        std::ofstream(binary/"iisdkbuilder-system.txt") << "iOS\narm64\narm64\n";
        if(command.project=="Hello") {
            const auto replies=binary/".cmake/api/v1/reply";
            fs::create_directories(replies);
            std::ofstream(replies/"index-fixture.json") <<
                R"({"reply":{"client-iiSDKBuilder":{"codemodel-v2":{"jsonFile":"model.json"}}}})";
            std::ofstream(replies/"model.json") <<
                R"({"configurations":[{"name":"Release","targets":[{"name":"hello","jsonFile":"target.json"}]}]})";
            std::ofstream(replies/"target.json") <<
                R"({"type":"EXECUTABLE","nameOnDisk":"hello","artifacts":[{"path":"hello"}]})";
            fixture::write(binary/"hello",fixture::mach(true));
        }
        return ProcessOutcome{0};
    };
    auto packaged=Builder{fake}.build(r);
    good(packaged,"mobile packaging report");
    require(packaged->succeeded && packaged->kits.front().packaging=="succeeded" &&
            packaged->kits.front().package_signing=="unsigned",
            "iOS package state must be distinct from deployment signing");
    r.app.cache["IISDKBUILDER_PACKAGE"]="OFF";
    auto compile_only=Builder{fake}.build(r);
    good(compile_only,"compile-only mobile report");
    require(compile_only->succeeded && compile_only->kits.front().packaging=="not_requested" &&
            compile_only->kits.front().packages.empty(),"explicit mobile compile-only result");
}
void process_test(const fs::path& output, const fs::path& cmake) {
    fs::create_directories(output);
    const std::string literal = "quotes \" ' ; $(touch SHOULD_NOT_EXIST) & trailing\\";
    Command c{Phase::build, "process", {path_string(cmake), "-E", "echo", literal}, output / "literal.log"};
    auto outcome = run_process(c);
    good(outcome, "spawn literal command");
    require(outcome->exit_code == 0, "echo succeeds");
    std::ifstream input(c.log);
    std::string line;
    std::getline(input, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    require(line == literal, "shell metacharacters and trailing slashes preserved");
    c.expected_output="BUILD_OK";
    c.arguments={path_string(cmake),"-E","echo","BUILD_OK"};
    outcome=run_process(c);good(outcome,"finite output observer");
    require(outcome->exit_code==0&&outcome->matched_output,"finite runner marker observed");
    c.expected_output="MISSING";
    outcome=run_process(c);good(outcome,"missing output observer");
    require(!outcome->matched_output,"exit zero cannot invent a boot marker");
    c.expected_output="BUILD_OK";c.stop_after_match=true;
    outcome=run_process(c);good(outcome,"bounded serial observer");
    require(outcome->matched_output&&!outcome->cancelled&&!outcome->timed_out&&outcome->exit_code==0,"owned observer completion is successful");
    c.expected_output.clear();require(!run_process(c),"serial observation requires marker");c.stop_after_match=false;
    c.arguments={path_string(cmake),"-E","false"};
    c.log=output/"nonzero.log";
    outcome=run_process(c);
    good(outcome,"nonzero native child result");
    require(outcome->exit_code==1 && !outcome->cancelled && !outcome->timed_out,"native child failure remains an exit outcome");
    c.arguments = {path_string(cmake), "-E", "sleep", "5"};
    c.log = output / "timeout.log";
    c.timeout = std::chrono::seconds{1};
    outcome = run_process(c);
    good(outcome, "timeout result");
    require(outcome->timed_out && outcome->exit_code != 0, "timeout terminates child");
    c.timeout = std::chrono::seconds{20};
    c.log = output / "cancel.log";
    std::stop_source stop;
    auto running = std::async(std::launch::async, [&] { return run_process(c, stop.get_token()); });
    std::this_thread::sleep_for(std::chrono::milliseconds{100});
    stop.request_stop();
    outcome = running.get();
    good(outcome, "cancellation result");
    require(outcome->cancelled, "running child cancelled");
    c.arguments.front() = path_string(output / "missing-executable");
    require(!run_process(c), "spawn error distinct from child exit");
    const auto script=output/"large-output.cmake";
    good(ii::builder::detail::write_text(script,
        "string(REPEAT \"binary-safe-build-output; \\\" 끝\" 65536 payload)\nmessage(\"${payload}\")\n"),"provider creates output fixture");
    c.arguments={path_string(cmake),"-P",path_string(script)};
    c.log=output/"large.log";
    outcome=run_process(c);
    good(outcome,"large output streamed through common Core process API");
    require(outcome->exit_code==0 && fs::file_size(c.log)>1024*1024,"large log completely drained without capture growth");
    c.log=output;
    require(!run_process(c),"log creation failure cannot report build success");
}
}

int main(int argc, char** argv) {
    try {
        require(argc == 6, "test arguments");
        const std::string which = argv[1];
        const fs::path source = argv[2], core = argv[3], output = argv[4], cmake = argv[5];
        if (fs::exists(output)) fs::remove_all(output);
        auto r = request(source, core, output, cmake);
        if (which == "json") { json_test(); publication_test(output); }
        else if (which == "manifest") manifest_test(r, output);
        else if (which == "graph") graph_test(r);
        else if (which == "kits") kits_test(r);
        else if (which == "commands") commands_test(r);
        else if (which == "failure") failure_test(r);
        else if (which == "cancellation") cancellation_test(r);
        else if (which == "file_api") file_api_test(r);
        else if (which == "mobile_packaging") mobile_packaging_test(r);
        else if (which == "windows_library_policy") windows_library_policy_test(r,output);
        else if (which == "process") process_test(output, cmake);
        else throw std::runtime_error("unknown test case");
        std::cout << which << ": passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
