"""Build a product and a child app, then inspect their package without launching them."""
import json
from pathlib import Path
import shutil
import subprocess
import sys

tool, root_arg, cmake = sys.argv[1:]
root = Path(root_arg)
inputs = root.parent.parent / "resources" / "application tree 한글"
core = inputs / "sdk" / "iiSDKCore"
addon = inputs / "sdk" / "Addon"
app = inputs / "product"
child = app / "App" / "Uninstaller"
for directory in (core, addon, child, app / "App" / "Shared", app / "App" / "Empty"):
    directory.mkdir(parents=True)

(core / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(CoreFixture LANGUAGES CXX)
add_library(Core INTERFACE)
set_target_properties(Core PROPERTIES EXPORT_NAME iiSDKCore)
install(TARGETS Core EXPORT CoreTargets)
install(EXPORT CoreTargets NAMESPACE iiSDKCore:: DESTINATION lib/cmake/iiSDKCore)
''')
(addon / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(Addon LANGUAGES CXX)
add_library(UninstallSupport support.cpp)
set_target_properties(UninstallSupport PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
install(TARGETS UninstallSupport EXPORT AddonTargets RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
install(EXPORT AddonTargets NAMESPACE Addon:: DESTINATION lib/cmake/Addon)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/AddonConfig.cmake" "include(\\"\\${CMAKE_CURRENT_LIST_DIR}/AddonTargets.cmake\\")")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/AddonConfig.cmake" DESTINATION lib/cmake/Addon)
''')
(addon / "support.cpp").write_text('extern "C" int uninstall_support() { return 1; }\n')
(app / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(Society LANGUAGES CXX)
if(APPLE)
  add_executable(Society MACOSX_BUNDLE main.cpp)
else()
  add_executable(Society main.cpp)
endif()
''')
(app / "main.cpp").write_text("int main() { return 0; }\n")
child_cmake = '''cmake_minimum_required(VERSION 3.31)
project(Uninstaller LANGUAGES CXX)
find_package(Addon CONFIG REQUIRED)
add_executable(Uninstaller main.cpp)
target_link_libraries(Uninstaller PRIVATE Addon::UninstallSupport)
'''
(child / "CMakeLists.txt").write_text(child_cmake)
child_source = 'extern "C" int uninstall_support(); int main() { return uninstall_support() - 1; }\n'
(child / "main.cpp").write_text(child_source)
(app / "App" / "Shared" / "shared.cpp").write_text("int shared() { return 0; }\n")

host = {"darwin": "macos", "win32": "windows", "linux": "linux"}[sys.platform]
manifest = inputs / "manifest.json"
data = {"schema": 1, "app": {"name": "Society", "source": str(app), "targets": ["Society"], "depends": ["Addon"]},
        "sdks": [{"name": "Addon", "source": str(addon)}],
        "sdkRoot": str(inputs / "sdk"), "buildRoot": str(root / "build"), "cmake": cmake,
        "kits": [{"id": "host", "platform": host}], "jobs": 2}
manifest.write_text(json.dumps(data))

def invoke(action):
    result = subprocess.run([tool, action, "--manifest", str(manifest)],
                            capture_output=True, text=True, timeout=180)
    try:
        payload = json.loads(result.stdout)
    except ValueError:
        raise AssertionError(result.stdout + result.stderr) from None
    return result, payload

result, plan = invoke("plan")
assert result.returncode == 0, result.stderr
projects = plan["kits"][0]["projects"]
assert [project["name"] for project in projects] == ["iiSDKCore", "Addon", "Society", "Uninstaller"], projects
assert not (root / "build").exists(), "planning must not create files"

result, report = invoke("build")
assert result.returncode == 0 and report["succeeded"], result.stdout + result.stderr
kit = report["kits"][0]
assert len(kit["packages"]) == 1, kit
product = Path(kit["packages"][0])
assert product.name == "Society" and (product / ".iisdkbuilder-package").is_file()
if host == "macos":
    assert (product / "Society.app" / "Contents" / "MacOS" / "Society").is_file()
    assert (product / "Uninstaller.app" / "Contents" / "MacOS" / "Uninstaller").is_file()
    assert any("UninstallSupport" in item.name for item in (product / "Uninstaller.app" / "Contents" / "Frameworks").iterdir())
    assert not any("UninstallSupport" in item.name for item in (product / "Society.app" / "Contents" / "Frameworks").iterdir())
    for name in ("Society", "Uninstaller"):
        subprocess.run(["codesign", "--verify", "--strict", str(product / (name + ".app"))],
                       check=True, capture_output=True)
else:
    suffix = ".exe" if host == "windows" else ""
    for name in ("Society", "Uninstaller"):
        assert (product / (name + suffix) / "bin" / (name + suffix)).is_file()
assert any(step["project"] == "Uninstaller" and step["phase"] == "build" and
           step["status"] == "succeeded" for step in kit["steps"]), kit
assert len(kit["verifiedArtifacts"]) == 2, kit

# A standalone child and a source-only child can coexist with a root main app.
extra = app / "App" / "Helper"
extra.mkdir()
(extra / "main.cpp").write_text("int main() { return 0; }\n")
result, mixed = invoke("build")
assert result.returncode == 0 and mixed["succeeded"], result.stdout + result.stderr
assert len(mixed["kits"][0]["verifiedArtifacts"]) == 3, mixed
if host == "macos":
    assert (product / "Helper.app" / "Contents" / "MacOS" / "Helper").is_file()
else:
    suffix = ".exe" if host == "windows" else ""
    assert (product / ("Helper" + suffix) / "bin" / ("Helper" + suffix)).is_file()
shutil.rmtree(extra)

# A failed child build must leave the last complete product untouched.
sentinel = product / "preserve-on-failure"
sentinel.write_text("previous product")
(child / "main.cpp").write_text("this is not valid C++\n")
failed, failure_report = invoke("build")
assert failed.returncode != 0 and not failure_report["succeeded"]
assert sentinel.read_text() == "previous product"
(child / "main.cpp").write_text(child_source)

# A primary failure does not prevent an independent child from being attempted.
(app / "main.cpp").write_text("this is not valid C++\n")
failed, failure_report = invoke("build")
assert failed.returncode != 0 and not failure_report["succeeded"]
assert any(step["project"] == "Uninstaller" and step["phase"] == "build" and
           step["status"] == "succeeded" for step in failure_report["kits"][0]["steps"])
assert sentinel.read_text() == "previous product"
(app / "main.cpp").write_text("int main() { return 0; }\n")

# An interrupted transaction belongs to an earlier invocation and is preserved.
staging = Path(str(product) + ".staging")
staging.mkdir()
(staging / "keep").write_text("interrupted")
failed, _ = invoke("build")
assert failed.returncode != 0 and (staging / "keep").read_text() == "interrupted"
assert sentinel.read_text() == "previous product"
staging.joinpath("keep").unlink()
staging.rmdir()

# Each application can also be rooted under App/, including the primary app.
primary = app / "App" / "Society"
primary.mkdir()
(primary / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(Society LANGUAGES CXX)
add_executable(Society main.cpp)
''')
(primary / "main.cpp").write_text("int main() { return 0; }\n")
(app / "CMakeLists.txt").write_text('message(FATAL_ERROR "product root is not the primary app")\n')
result, plan = invoke("plan")
assert result.returncode == 0
assert [project["name"] for project in plan["kits"][0]["projects"]] == ["iiSDKCore", "Addon", "Society", "Uninstaller"]
result, report = invoke("build")
assert result.returncode == 0 and report["succeeded"], result.stdout + result.stderr
assert len(report["kits"][0]["packages"]) == 1
assert not sentinel.exists(), "successful replacement must remove stale product files"

# The primary app can itself be standalone while a source-only sibling is built
# through the product's root CMake configuration.
extra.mkdir()
(extra / "main.cpp").write_text("int main() { return 0; }\n")
(app / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.31)\nproject(Society LANGUAGES CXX)\n")
result, mixed = invoke("build")
assert result.returncode == 0 and mixed["succeeded"], result.stdout + result.stderr
assert len(mixed["kits"][0]["verifiedArtifacts"]) == 3, mixed
shutil.rmtree(extra)
(app / "CMakeLists.txt").write_text('message(FATAL_ERROR "product root is not the primary app")\n')

# Two independently built apps cannot overwrite one another inside the product.
sentinel.write_text("last complete product")
with (child / "CMakeLists.txt").open("a") as output:
    output.write('\nset_target_properties(Uninstaller PROPERTIES OUTPUT_NAME Society)\n')
failed, failure_report = invoke("build")
assert failed.returncode != 0 and not failure_report["succeeded"]
assert "colliding" in failure_report["kits"][0]["message"], failure_report
assert sentinel.read_text() == "last complete product"
(child / "CMakeLists.txt").write_text(child_cmake)

# An app directory that builds only a library cannot masquerade as an app.
(child / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(NotAnApp LANGUAGES CXX)
add_library(NotAnApp SHARED library.cpp)
''')
(child / "library.cpp").write_text("int library() { return 0; }\n")
failed, failure_report = invoke("build")
assert failed.returncode != 0 and "no executable" in failure_report["kits"][0]["message"].lower()
assert sentinel.read_text() == "last complete product"
(child / "CMakeLists.txt").write_text(child_cmake)

# A directory without the ownership marker is never replaced.
marker = product / ".iisdkbuilder-package"
marker_content = marker.read_text()
marker.unlink()
failed, failure_report = invoke("build")
assert failed.returncode != 0 and "not owned" in failure_report["kits"][0]["message"].lower()
assert sentinel.read_text() == "last complete product"
marker.write_text(marker_content)

# Unsupported combined static catalogs fail in planning rather than omit apps.
data["app"]["cache"] = {"IISDKBUILDER_STATIC_NATIVE_AOT": "ON"}
manifest.write_text(json.dumps(data))
result = subprocess.run([tool, "plan", "--manifest", str(manifest)], capture_output=True, text=True, timeout=30)
assert result.returncode != 0 and "child applications" in result.stderr.lower(), result.stderr

print("Automatic child app builds and transactional product package verified")
