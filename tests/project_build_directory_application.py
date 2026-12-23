"""Direct application builds preserve the cache and produce verified packages."""
import json
import hashlib
import platform
from pathlib import Path
import subprocess
import sys

tool, work_arg, cmake = sys.argv[1:]
work = Path(work_arg)
inputs = work.parent.parent / "resources" / "direct-application"
app = inputs / "application"
core = inputs / "sdk" / "iiSDKCore"
package = inputs / "installed-core" / "lib" / "cmake" / "iiSDKCore"
for directory in (app, core, package):
    directory.mkdir(parents=True)
(core / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(Core LANGUAGES CXX)
add_library(CoreFixture STATIC core.cpp)
''')
(core / "core.cpp").write_text('int core_fixture() { return 1; }\n')
subprocess.run([cmake, "-S", str(core), "-B", str(core / "build"), "-G", "Ninja",
                "-DCMAKE_BUILD_TYPE=Release"], check=True, capture_output=True)
subprocess.run([cmake, "--build", str(core / "build")], check=True, capture_output=True)
archive = core / "build" / ("CoreFixture.lib" if sys.platform == "win32" else "libCoreFixture.a")
(package / "iiSDKCoreConfig.cmake").write_text('add_library(iiSDKCore::Runtime STATIC IMPORTED)\n'
    'set_target_properties(iiSDKCore::Runtime PROPERTIES IMPORTED_LOCATION "' + str(archive) + '")\n')
(app / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(DirectApp VERSION 1.2.3 LANGUAGES CXX)
include(CTest)
find_package(iiSDKCore CONFIG REQUIRED)
if(APPLE)
  add_executable(DirectApp MACOSX_BUNDLE main.cpp)
else()
  add_executable(DirectApp main.cpp)
endif()
target_link_libraries(DirectApp PRIVATE iiSDKCore::Runtime)
''')
(app / "main.cpp").write_text('int core_fixture(); int main() { return core_fixture() - 1; }\n')
binary = app / "build"
prefix = inputs / "untouched-install"
subprocess.run([cmake, "-S", str(app), "-B", str(binary), "-G", "Ninja",
                "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON", "-DUSER_MARKER=retained",
                "-DiiSDKCore_DIR=" + str(package), "-DCMAKE_INSTALL_PREFIX=" + str(prefix)],
               check=True, capture_output=True)
cache = binary / "CMakeCache.txt"
before = cache.read_bytes()
host = {"darwin": "macos", "win32": "windows", "linux": "linux"}[sys.platform]
manifest = inputs / "manifest.json"
data = {"schema": 1, "mode": "application", "projectBuildDirectory": True,
        "app": {"name": "DirectApp", "source": str(app), "targets": ["DirectApp"]},
        "sdkRoot": str(inputs / "sdk"), "kits": [{"id": "host", "platform": host}],
        "cmake": cmake, "jobs": 2}
manifest.write_text(json.dumps(data))

def invoke(action):
    return subprocess.run([tool, action, "--manifest", str(manifest)],
                          capture_output=True, text=True, timeout=240)

planned = invoke("plan")
assert planned.returncode == 0, planned.stderr
projects = json.loads(planned.stdout)["kits"][0]["projects"]
assert len(projects) == 1 and Path(projects[0]["binaryDir"]) == binary, projects
assert cache.read_bytes() == before, "planning changed the user's cache"
without_targets = {**data, "app": {key: value for key, value in data["app"].items() if key != "targets"}}
manifest.write_text(json.dumps(without_targets))
implicit = invoke("plan")
assert implicit.returncode == 0, implicit.stderr
commands = json.loads(implicit.stdout)["kits"][0]["projects"][0]["commands"]
assert any(command["phase"] == "build" and "--target" in command["arguments"] and
           "DirectApp" in command["arguments"] for command in commands), "implicit target could package test executables"
cli = subprocess.run([tool, "plan", "--mode", "application", "--project", str(app), "--target", "DirectApp",
                      "--sdk-root", str(inputs / "sdk"), "--platform", "host", "--project-build-directory"],
                     capture_output=True, text=True, timeout=60)
assert cli.returncode == 0, cli.stderr
cli_commands = json.loads(cli.stdout)["kits"][0]["projects"][0]["commands"]
assert any(command["phase"] == "build" and "--target" in command["arguments"] and
           "DirectApp" in command["arguments"] for command in cli_commands)
manifest.write_text(json.dumps(data))
result = invoke("build")
assert result.returncode != 0 and "static" in result.stdout.lower(), result.stdout + result.stderr
assert not list((binary / "iiSDKBuilder").rglob(".iisdkbuilder-package"))
data["app"]["cache"] = {"IISDKBUILDER_ALLOW_STATIC_MODULES": "ON"}
manifest.write_text(json.dumps(data))
result = invoke("build")
assert result.returncode == 0, result.stdout + result.stderr
report = json.loads(result.stdout)["kits"][0]
assert report["status"] == "succeeded" and report["packaging"] == "succeeded", report
assert report["installerStatus"] == "succeeded" and report["verifiedArtifacts"], report
assert report["linkage"] == "contains_static_sdk" and report["staticSdkLinks"], report
assert report["installerVersion"] == "1.2.3", report
content = cache.read_text()
assert "USER_MARKER:UNINITIALIZED=retained" in content and "BUILD_TESTING:BOOL=ON" in content
assert "iiSDKCore_DIR:UNINITIALIZED=" + str(package) in content
assert "CMAKE_INSTALL_PREFIX:PATH=" + str(prefix) in content and not prefix.exists()
assert not list((binary / "iiSDKBuilder").rglob("CMakeCache.txt"))
after = cache.read_bytes()
for bad in ({**data, "configuration": "Debug"},
            {**data, "kits": [{"id": "one", "platform": host}, {"id": "two", "platform": host}]},
            {**data, "sdks": [{"name": "Other", "source": str(core)}]},
            {**data, "app": {**data["app"], "depends": ["Other"]}}):
    manifest.write_text(json.dumps(bad))
    assert invoke("plan").returncode != 0 and cache.read_bytes() == after, bad
if host == "macos":
    wrong_arch = "x86_64" if platform.machine() == "arm64" else "arm64"
    manifest.write_text(json.dumps({**data, "kits": [{"id": "host", "platform": host, "architecture": wrong_arch}]}))
    assert invoke("plan").returncode != 0 and cache.read_bytes() == after, "a different cached target architecture was accepted"
manifest.write_text(json.dumps(data))
lock = binary / ".iisdkbuilder-project.lock"
lock.mkdir()
try:
    locked = invoke("build")
    assert locked.returncode != 0 and "locked" in locked.stderr.lower() and cache.read_bytes() == after
finally:
    lock.rmdir()

# Source-only App/ entrypoints can already be explicit targets of the same
# configured root project. Direct mode must reuse that cache, inspect only the
# requested targets, and leave independently configured children unsupported.
integrated = inputs / "integrated-product"
for name in ("DirectMain", "Worker", "Unrelated"):
    source = integrated / "App" / name
    source.mkdir(parents=True)
    (source / "main.cpp").write_text('int core_fixture(); int main() { return core_fixture() - 1; }\n')
(integrated / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(IntegratedProduct VERSION 1.2.3 LANGUAGES CXX)
include(CTest)
find_package(iiSDKCore CONFIG REQUIRED)
foreach(name IN ITEMS DirectMain Worker Unrelated)
  if(APPLE)
    add_executable(${name} MACOSX_BUNDLE App/${name}/main.cpp)
  else()
    add_executable(${name} App/${name}/main.cpp)
  endif()
  target_link_libraries(${name} PRIVATE iiSDKCore::Runtime)
endforeach()
''')
integrated_build = integrated / "build"
integrated_prefix = inputs / "integrated-untouched-install"
subprocess.run([cmake, "-S", str(integrated), "-B", str(integrated_build), "-G", "Ninja",
                "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON", "-DUSER_MARKER=keep-integrated",
                "-DiiSDKCore_DIR=" + str(package), "-DCMAKE_INSTALL_PREFIX=" + str(integrated_prefix)],
               check=True, capture_output=True)
subprocess.run([cmake, "--build", str(integrated_build), "--target", "Unrelated"],
               check=True, capture_output=True)
unrelated = (integrated_build / "Unrelated.app/Contents/MacOS/Unrelated" if host == "macos"
             else integrated_build / ("Unrelated.exe" if host == "windows" else "Unrelated"))
unrelated_sha = hashlib.sha256(unrelated.read_bytes()).hexdigest()
integrated_cache = integrated_build / "CMakeCache.txt"
integrated_before = integrated_cache.read_bytes()
direct_tree = {**data, "app": {"name": "DirectMain", "source": str(integrated),
                               "cache": {"IISDKBUILDER_PACKAGE": "OFF"}}}
manifest.write_text(json.dumps(direct_tree))
tree_plan = invoke("plan")
assert tree_plan.returncode == 0, tree_plan.stderr
tree_projects = json.loads(tree_plan.stdout)["kits"][0]["projects"]
assert len(tree_projects) == 1 and Path(tree_projects[0]["binaryDir"]) == integrated_build, tree_projects
assert not tree_projects[0]["integratedAppTree"], "direct builds must not inject another app-tree build"
tree_commands = tree_projects[0]["commands"]
assert any(row["phase"] == "build" and "--target" in row["arguments"] and
           "DirectMain" in row["arguments"] and "iisdkbuilder-app-tree" not in row["arguments"]
           for row in tree_commands), tree_commands
assert integrated_cache.read_bytes() == integrated_before, "planning changed the integrated app cache"
single = invoke("build")
assert single.returncode == 0, single.stdout + single.stderr
single_report = json.loads(single.stdout)["kits"][0]
assert single_report["status"] == "succeeded" and single_report["packaging"] == "not_requested", single_report
assert len(single_report["artifacts"]) == 1 and "DirectMain" in single_report["artifacts"][0], single_report
assert hashlib.sha256(unrelated.read_bytes()).hexdigest() == unrelated_sha, "unselected artifact changed"
assert not integrated_prefix.exists(), "direct build wrote the cached installation prefix"

direct_tree["app"]["targets"] = ["DirectMain", "Worker"]
manifest.write_text(json.dumps(direct_tree))
multiple = invoke("build")
assert multiple.returncode == 0, multiple.stdout + multiple.stderr
multiple_report = json.loads(multiple.stdout)["kits"][0]
assert multiple_report["status"] == "succeeded" and multiple_report["packaging"] == "not_requested", multiple_report
assert len(multiple_report["artifacts"]) == 2, multiple_report
assert any("DirectMain" in path for path in multiple_report["artifacts"]), multiple_report
assert any("Worker" in path for path in multiple_report["artifacts"]), multiple_report
assert all("Unrelated" not in path for path in multiple_report["artifacts"]), multiple_report
assert hashlib.sha256(unrelated.read_bytes()).hexdigest() == unrelated_sha, "unselected artifact changed"
assert "USER_MARKER:UNINITIALIZED=keep-integrated" in integrated_cache.read_text()
assert not list((integrated_build / "iiSDKBuilder").rglob("CMakeCache.txt"))

# When packaging is explicitly requested, only selected root-project targets
# may enter the product, even if another application artifact already exists.
direct_tree["app"]["cache"] = {"IISDKBUILDER_PACKAGE": "ON", "IISDKBUILDER_ALLOW_STATIC_MODULES": "ON"}
manifest.write_text(json.dumps(direct_tree))
packaged = invoke("build")
assert packaged.returncode == 0, packaged.stdout + packaged.stderr
packaged_report = json.loads(packaged.stdout)["kits"][0]
assert packaged_report["status"] == "succeeded" and packaged_report["packaging"] == "succeeded", packaged_report
assert len(packaged_report["packages"]) == 1 and len(packaged_report["verifiedArtifacts"]) == 2, packaged_report
product = Path(packaged_report["packages"][0])
if host == "macos":
    assert (product / "DirectMain.app/Contents/MacOS/DirectMain").is_file()
    assert (product / "Worker.app/Contents/MacOS/Worker").is_file()
    assert not (product / "Unrelated.app").exists(), "unselected app entered the product"
else:
    suffix = ".exe" if host == "windows" else ""
    assert (product / ("DirectMain" + suffix) / "bin" / ("DirectMain" + suffix)).is_file()
    assert (product / ("Worker" + suffix) / "bin" / ("Worker" + suffix)).is_file()
    assert not (product / ("Unrelated" + suffix)).exists(), "unselected app entered the product"
assert hashlib.sha256(unrelated.read_bytes()).hexdigest() == unrelated_sha, "unselected artifact changed"

standalone = integrated / "App/Independent"
standalone.mkdir()
(standalone / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.31)\nproject(Independent)\n")
cache_before_rejection = integrated_cache.read_bytes()
rejected = invoke("plan")
assert rejected.returncode != 0 and integrated_cache.read_bytes() == cache_before_rejection, rejected.stdout
print("Existing application build and package verified")
