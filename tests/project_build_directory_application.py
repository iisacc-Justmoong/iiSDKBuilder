"""Direct application builds preserve the cache and produce verified packages."""
import json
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
print("Existing application build and package verified")
