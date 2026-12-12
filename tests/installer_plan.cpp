#include "Installer.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

using namespace ii::builder;
namespace fs=std::filesystem;

// Fail the test with a useful explanation while keeping the fixture isolated.
void require(bool condition,const std::string& message) {
    if(!condition) throw std::runtime_error(message);
}

// Execute only build tools; the fixture's application payload is never run.
void run(const std::vector<std::string>& args,const fs::path& log) {
    Command command{Phase::installer,"fixture",args,log,std::chrono::seconds{60}};
    const auto result=run_process(command);
    if(!result || result->exit_code!=0) {
        std::ifstream input(log);
        const std::string text{std::istreambuf_iterator<char>(input),{}};
        throw std::runtime_error("installer tool failed: "+text);
    }
}

int main(int argc,char** argv) try {
    require(argc==3,"expected a work directory and CMake executable");
    const fs::path root=argv[1],cmake=argv[2],product=root/"product with spaces",stage=root/"installer";
    fs::create_directories(product/"Society.app/Contents/MacOS");
    fs::create_directories(stage);
    std::ofstream(product/"Society.app/Contents/MacOS/Society") << "fixture payload";
    detail::InstallerRequest request{Platform::linux_os,product,stage,cmake,{},"Society",
                                     "com.example.society","1.2.3",{}};
    auto linux_plan=detail::plan_installer(request);
    require(bool(linux_plan),"Linux installer plan");
    require(linux_plan->output.filename()=="Society.sh","Linux installer file name");
    std::ofstream(linux_plan->configuration) << linux_plan->configuration_text;
    run(linux_plan->arguments,root/"cpack.log");
    require(fs::is_regular_file(linux_plan->output),"self-extracting installer was generated");
#ifndef _WIN32
    require((fs::status(linux_plan->output).permissions() & fs::perms::owner_exec)!=fs::perms::none,
            "self-extracting installer has executable permission");
#endif

    // Inspect the embedded gzip/tar payload without executing the installer.
    std::ifstream input(linux_plan->output,std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(input),{}};
    const std::string magic{"\x1f\x8b\x08",3};
    const auto start=bytes.find(magic);
    require(start!=std::string::npos,"installer contains a gzip payload");
    const auto archive=root/"payload.tar.gz";
    std::ofstream output(archive,std::ios::binary);
    output.write(bytes.data()+start,static_cast<std::streamsize>(bytes.size()-start));output.close();
    run({cmake.string(),"-E","tar","tf",archive.string()},root/"payload.log");
    std::ifstream listing(root/"payload.log");
    const std::string paths{std::istreambuf_iterator<char>(listing),{}};
    require(paths.find("Society/Society.app/Contents/MacOS/Society")!=std::string::npos,
            "installer contains the product directory and app payload");

    request.platform=Platform::windows;
    require(!detail::plan_installer(request),"Windows packaging needs the product's license");
    request.license=root/"LICENSE";
    std::ofstream(request.license) << "Fixture license";
    auto windows=detail::plan_installer(request);
    require(bool(windows) && windows->output.filename()=="Society.msi","Windows MSI plan");
    require(windows->configuration_text.find("CPACK_WIX_UPGRADE_GUID")!=std::string::npos,
            "Windows upgrade identity is derived consistently from the supplied identifier");
    request.display_name="iisacc Society";
    const auto branded=detail::plan_installer(request);
    require(bool(branded) && branded->configuration_text.find("CPACK_PACKAGE_NAME [[iisacc Society]]")!=std::string::npos &&
            branded->configuration_text.find("CPACK_PACKAGE_INSTALL_DIRECTORY [[iisacc Society]]")!=std::string::npos &&
            branded->output.filename()=="Society.msi", "display and installation names do not alter the stable artifact identity");
    request.version="1.2";
    const auto padded=detail::plan_installer(request);
    require(bool(padded) && padded->version=="1.2.0","MSI receives three explicit version components");
    request.version="1.2.3.4";
    require(!detail::plan_installer(request),"MSI must not silently ignore a fourth version component");
    request.version="256.0.0";
    require(!detail::plan_installer(request),"MSI version component limits are enforced");
    request.version="1.2.3";
    request.platform=Platform::macos;request.bundle_names={"Name & Co.app"};
    auto mac=detail::plan_installer(request);
    require(bool(mac) && mac->configuration_text.find("Name &amp; Co.app")!=std::string::npos,
            "macOS component names are XML escaped");
    require(std::ranges::find(mac->arguments,"/Applications/Society")!=mac->arguments.end(),
            "macOS installer targets the product directory");
    request.platform=Platform::ios;
    require(!detail::plan_installer(request),"a desktop installer is not fabricated for iOS");
} catch(const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
