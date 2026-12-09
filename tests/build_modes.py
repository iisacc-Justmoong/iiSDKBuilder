"""Exercise independent library mode and its CLI/manifest without launching a product."""
import json
from pathlib import Path
import subprocess
import sys

tool, work_arg, cmake = sys.argv[1:]
work = Path(work_arg)
inputs = work.parent.parent / "resources" / "build-modes"
project = inputs / "ExampleLibrary"
(project / "src").mkdir(parents=True)
(project / "App" / "NotALibraryApp").mkdir(parents=True)
(project / "App" / "NotALibraryApp" / "main.cpp").write_text("not valid C++\n")
(project / "src" / "Math.h").write_text("int answer();\n")
(project / "src" / "Math.cpp").write_text('#include "Math.h"\nint answer() { return 42; }\n')
(project / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(ExampleLibrary VERSION 2.3.4 LANGUAGES CXX)
add_library(ExampleLibrary STATIC src/Math.cpp)
target_include_directories(ExampleLibrary PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>" "$<INSTALL_INTERFACE:include>")
install(TARGETS ExampleLibrary EXPORT ExampleTargets ARCHIVE DESTINATION lib)
install(EXPORT ExampleTargets NAMESPACE Example:: DESTINATION lib/cmake/ExampleLibrary)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ExampleLibraryConfig.cmake" "include(\\"\\${CMAKE_CURRENT_LIST_DIR}/ExampleTargets.cmake\\")")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/ExampleLibraryConfig.cmake" DESTINATION lib/cmake/ExampleLibrary)
install(FILES src/Math.h DESTINATION include)
''')
host = {"darwin": "macos", "win32": "windows", "linux": "linux"}[sys.platform]
manifest = inputs / "manifest.json"
data = {"schema": 1, "mode": "library", "project": {"name": "ExampleLibrary", "source": str(project)},
        "buildRoot": str(work / "build"), "cmake": cmake, "kits": [{"id": "host", "platform": host}]}

def invoke(action, value=data):
    manifest.write_text(json.dumps(value))
    return subprocess.run([tool, action, "--manifest", str(manifest)], capture_output=True, text=True, timeout=180)

result = invoke("plan")
assert result.returncode == 0, result.stderr
plan = json.loads(result.stdout)
assert plan["mode"] == "library"
projects = plan["kits"][0]["projects"]
assert [item["name"] for item in projects] == ["ExampleLibrary"], projects
assert [command["phase"] for command in projects[0]["commands"]] == ["configure", "build", "install"]
assert not (work / "build").exists(), "planning must not write build output"

result = invoke("build")
assert result.returncode == 0, result.stdout + result.stderr
report = json.loads(result.stdout)
assert report["succeeded"] and report["mode"] == "library", report
kit = report["kits"][0]
prefix = Path(kit["installedPrefix"])
assert (prefix / "include" / "Math.h").is_file()
assert any(path.suffix in (".a", ".lib") for path in (prefix / "lib").iterdir())
assert kit["packaging"] == "not_applicable" and not kit["installers"]
assert not any(step["project"] == "NotALibraryApp" for step in kit["steps"])
consumer = inputs / "consumer"
consumer.mkdir()
(consumer / "main.cpp").write_text('#include <Math.h>\nint main() { return answer() - 42; }\n')
(consumer / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(Consumer LANGUAGES CXX)
find_package(ExampleLibrary CONFIG REQUIRED)
add_executable(Consumer main.cpp)
target_link_libraries(Consumer PRIVATE Example::ExampleLibrary)
''')
consumer_build = work / "consumer" / "build"
subprocess.run([cmake, "-S", str(consumer), "-B", str(consumer_build),
                "-DCMAKE_PREFIX_PATH=" + str(prefix)], check=True, capture_output=True)
subprocess.run([cmake, "--build", str(consumer_build)], check=True, capture_output=True)
stale = prefix / "obsolete-file"
stale.write_text("old")
assert invoke("build").returncode == 0
assert not stale.exists(), "a successful replacement must not retain obsolete files"

# An empty or unsafe install must not erase the preceding complete prefix.
sentinel = prefix / "preserve-on-failure"
sentinel.write_text("previous")
original = (project / "CMakeLists.txt").read_text()
(project / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(ExampleLibrary LANGUAGES CXX)
add_library(ExampleLibrary STATIC src/Math.cpp)
''')
failed = invoke("build")
assert failed.returncode != 0 and sentinel.read_text() == "previous", failed.stdout + failed.stderr
outside = inputs / "outside-prefix"
(project / "CMakeLists.txt").write_text(original +
    '\ninstall(FILES src/Math.h DESTINATION "' + str(outside) + '")\n')
failed = invoke("build")
assert failed.returncode != 0 and not outside.exists() and sentinel.read_text() == "previous"
(project / "CMakeLists.txt").write_text(original)

without_src = inputs / "MissingSource"
without_src.mkdir()
(without_src / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.31)\nproject(Missing)\n")
bad = {**data, "project": {"name": "MissingSource", "source": str(without_src)}}
result = invoke("plan", bad)
assert result.returncode != 0 and "src" in result.stderr.lower()
bad = {**data, "mode": "invalid"}
result = invoke("plan", bad)
assert result.returncode != 0 and "mode" in result.stderr.lower()
bad = {**data, "app": data["project"]}
result = invoke("plan", bad)
assert result.returncode != 0, "ambiguous project and app fields must fail"

result = subprocess.run([tool, "plan", "--mode", "library", "--project", str(project),
                         "--platform", "host", "--build-root", str(work / "cli" / "build")],
                        capture_output=True, text=True, timeout=30)
assert result.returncode == 0 and json.loads(result.stdout)["mode"] == "library", result.stderr
print("Independent library mode and CLI selection verified")
