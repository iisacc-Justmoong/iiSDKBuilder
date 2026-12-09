"""A single library kit can reuse an existing project build without clobbering its cache."""
import json
from pathlib import Path
import subprocess
import sys

tool, work_arg, cmake = sys.argv[1:]
work = Path(work_arg)
inputs = work.parent.parent / "resources" / "project-build-directory"
project = inputs / "library"
(project / "src").mkdir(parents=True)
(project / "src" / "value.cpp").write_text("int value() { return 7; }\n")
(project / "CMakeLists.txt").write_text("""cmake_minimum_required(VERSION 3.31)
project(DirectLibrary LANGUAGES CXX)
include(CTest)
add_library(DirectLibrary STATIC src/value.cpp)
install(TARGETS DirectLibrary ARCHIVE DESTINATION lib)
""")
binary = project / "build"
original_prefix = inputs / "untouched-install"
subprocess.run([cmake, "-S", str(project), "-B", str(binary), "-G", "Ninja",
                "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON", "-DUSER_MARKER=retained",
                "-DCMAKE_INSTALL_PREFIX=" + str(original_prefix)], check=True, capture_output=True)
cache = binary / "CMakeCache.txt"
before = cache.read_bytes()
host = {"darwin": "macos", "win32": "windows", "linux": "linux"}[sys.platform]
manifest = inputs / "direct.json"
data = {"schema": 1, "mode": "library", "projectBuildDirectory": True,
        "project": {"name": "DirectLibrary", "source": str(project)},
        "kits": [{"id": "host", "platform": host}], "cmake": cmake}
manifest.write_text(json.dumps(data))

def invoke(action, *extra):
    return subprocess.run([tool, action, "--manifest", str(manifest), *extra],
                          capture_output=True, text=True, timeout=240)

planned = invoke("plan")
assert planned.returncode == 0, planned.stderr
plan = json.loads(planned.stdout)
commands = plan["kits"][0]["projects"][0]["commands"]
assert any(str(binary) in command["arguments"] for command in commands if command["phase"] == "configure")
assert cache.read_bytes() == before, "planning changed the user's build cache"
result = invoke("build")
assert result.returncode == 0, result.stdout + result.stderr
assert json.loads(result.stdout)["succeeded"]
assert (binary / "libDirectLibrary.a").is_file() or (binary / "DirectLibrary.lib").is_file()
contents = cache.read_text()
assert "BUILD_TESTING:BOOL=ON" in contents and "USER_MARKER:UNINITIALIZED=retained" in contents
assert "CMAKE_INSTALL_PREFIX:PATH=" + str(original_prefix) in contents
assert not original_prefix.exists(), "isolated staged installation wrote the user prefix"
assert not list((binary / "iiSDKBuilder").rglob("CMakeCache.txt")), "a second CMake build tree was created"

after = cache.read_bytes()
bad = {**data, "configuration": "Debug"}
manifest.write_text(json.dumps(bad))
assert invoke("plan").returncode != 0 and cache.read_bytes() == after, "conflicting configuration mutated the cache"
bad = {**data, "kits": [{"id": "host", "platform": host, "generator": "Unix Makefiles"}]}
manifest.write_text(json.dumps(bad))
assert invoke("plan").returncode != 0 and cache.read_bytes() == after, "conflicting generator was accepted"
bad = {**data, "projectBuildDirectory": "true"}
manifest.write_text(json.dumps(bad))
assert invoke("plan").returncode != 0, "projectBuildDirectory must be a boolean"
bad = {**data, "kits": [{"id": "one", "platform": host}, {"id": "two", "platform": host}]}
manifest.write_text(json.dumps(bad))
assert invoke("plan").returncode != 0, "one project build directory cannot serve multiple kits"
bad = {**data, "mode": "application"}
manifest.write_text(json.dumps(bad))
assert invoke("plan").returncode != 0, "application mode cannot use direct library build"

manifest.write_text(json.dumps(data))
lock = binary / ".iisdkbuilder-project.lock"
lock.mkdir()
locked = invoke("build")
lock.rmdir()
assert locked.returncode != 0 and "locked" in locked.stderr.lower() and cache.read_bytes() == after
cli = subprocess.run([tool, "plan", "--mode", "library", "--project", str(project),
                      "--project-build-directory", "--platform", "host"], capture_output=True, text=True, timeout=60)
assert cli.returncode == 0, cli.stderr
relative = subprocess.run([tool, "plan", "--mode", "library", "--project", ".",
                           "--project-build-directory", "--platform", "host"],
                          cwd=project, capture_output=True, text=True, timeout=60)
assert relative.returncode == 0, relative.stderr
assert Path(json.loads(relative.stdout)["kits"][0]["projects"][0]["binaryDir"]) == binary
initialized = inputs / "initialized.json"
created = subprocess.run([tool, "init", "--manifest", str(initialized), "--mode", "library",
                          "--project", str(project), "--project-build-directory", "--platform", "host"],
                         capture_output=True, text=True, timeout=60)
assert created.returncode == 0 and json.loads(initialized.read_text())["projectBuildDirectory"] is True, created.stderr
print("Existing project build directory preserved")
