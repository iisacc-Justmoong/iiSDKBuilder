"""Exercise Windows plugin layouts and dependency closure without executing PE code.

The fixture binaries live under the builder's build directory; their source
files belong to the disposable resource workspace. Existing packages must
survive rejected selections, including a plugin changed during inspection.
"""
from pathlib import Path
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile


root, cmake, packager, builder_build = Path(sys.argv[1]), sys.argv[2], sys.argv[3], Path(sys.argv[4])
compiler = shutil.which("x86_64-w64-mingw32-gcc")
objdump = shutil.which("x86_64-w64-mingw32-objdump")
if not compiler or not objdump:
    print("Windows plugin fixture needs the MinGW cross compiler and objdump")
    raise SystemExit(77)

source = root / "resources"
source.mkdir(parents=True)
(source / "dependency.c").write_text("__declspec(dllexport) int dependency(void) { return 7; }\n")
(source / "alternate.c").write_text("__declspec(dllexport) int dependency(void) { return 9; }\n")
(source / "plugin.c").write_text(
    "__declspec(dllimport) int dependency(void); "
    "__declspec(dllexport) int plugin(void) { return dependency(); }\n")
(source / "other.c").write_text("__declspec(dllexport) int plugin(void) { return 2; }\n")
(source / "main.c").write_text("int fixture_entry(void) { return 0; }\n")
(source / "linked.c").write_text(
    "__declspec(dllimport) int dependency(void); int fixture_entry(void) { return dependency(); }\n")


def run(args, *, env=None, check=True):
    """Execute only host build/inspection tools and return their captured result."""
    result = subprocess.run([str(arg) for arg in args], env=env, capture_output=True, text=True, timeout=90)
    if check and result.returncode:
        raise AssertionError(f"Command failed: {args[0]}\n{result.stdout}\n{result.stderr}")
    return result


def digest(path):
    """Compare exact selected plugin and dependency bytes across packaging."""
    return hashlib.sha256(path.read_bytes()).digest()


with tempfile.TemporaryDirectory(prefix="windows-plugins-", dir=builder_build) as temporary:
    build = Path(temporary)
    system = build / "Windows Fixture/System32"
    dependencies = build / "selected runtime"
    sqlite = build / "selected plugins/sqldrivers/qsqlite.dll"
    platform = build / "selected plugins/platforms/qwindows.dll"
    for directory in (system, dependencies, sqlite.parent, platform.parent):
        directory.mkdir(parents=True)
    dep = dependencies / "fixturedep.dll"
    dep_import = build / "fixturedep.a"
    run([compiler, "-shared", "-nostdlib", "-Wl,-e,0", f"-Wl,--out-implib,{dep_import}",
         "-o", dep, source / "dependency.c"])
    run([compiler, "-shared", "-nostdlib", "-Wl,-e,0", "-o", sqlite, source / "plugin.c", dep_import])
    run([compiler, "-shared", "-nostdlib", "-Wl,-e,0", "-o", platform, source / "other.c"])
    exe, linked = build / "fixture.exe", build / "linked.exe"
    run([compiler, "-nostdlib", "-Wl,-e,fixture_entry", "-o", exe, source / "main.c"])
    run([compiler, "-nostdlib", "-Wl,-e,fixture_entry", "-o", linked, source / "linked.c", dep_import])
    assert "dll name: fixturedep.dll" in run([objdump, "-p", sqlite]).stdout.lower()
    assert "fixturedep.dll" not in run([objdump, "-p", exe]).stdout.lower()

    environment = os.environ.copy()
    environment["SystemRoot"] = str(system.parent)
    specs = f"sqldrivers|{sqlite};platforms|{platform}"

    def package(binary, destination, selected, *, runtimes="", search=None, script=packager,
                platform_name="windows", inspector=objdump, env=environment):
        """Run the native package script against PE fixtures only."""
        return run([cmake, f"-DINPUT={binary}", f"-DDESTINATION={destination}", f"-DPLATFORM={platform_name}",
                    f"-DSEARCH_DIRS={search or dependencies}", f"-DPLUGIN_SPECS={selected}",
                    f"-DRUNTIME_DLLS={runtimes}",
                    "-DCMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM=windows+pe",
                    "-DCMAKE_GET_RUNTIME_DEPENDENCIES_TOOL=objdump",
                    f"-DCMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND={inspector}", "-P", script], env=env, check=False)

    destination = build / "package"
    result = package(exe, destination, specs)
    assert result.returncode == 0, result.stdout + result.stderr
    for selected, target in ((sqlite, destination / "bin/sqldrivers/qsqlite.dll"),
                             (platform, destination / "bin/platforms/qwindows.dll"),
                             (dep, destination / "bin/fixturedep.dll")):
        assert target.is_file() and digest(selected) == digest(target), target
    assert not (destination / "bin/qsqlite.dll").exists()
    assert not (destination / "bin/qwindows.dll").exists()
    marker = destination / "preserve"
    marker.write_text("existing complete package")

    # A same-named older DLL appears earlier in the ordinary search path. An
    # explicit runtime must win, and a selected but otherwise unused DLL must
    # still be included as a dependency root.
    alternate = build / "alternate/fixturedep.dll"
    alternate.parent.mkdir()
    run([compiler, "-shared", "-nostdlib", "-Wl,-e,0", "-o", alternate, source / "alternate.c"])
    extra = build / "extra/extra.dll"
    extra.parent.mkdir()
    shutil.copyfile(platform, extra)
    shutil.copyfile(alternate, extra.parent / 'fixturedep.dll')
    selected_package = build / "selected-runtime-package"
    result = package(exe, selected_package, specs, runtimes=f"{extra};{dep}",
                     search=f"{alternate.parent};{dependencies}")
    assert result.returncode == 0, result.stdout + result.stderr
    assert digest(selected_package / "bin/fixturedep.dll") == digest(dep)
    assert digest(selected_package / "bin/extra.dll") == digest(extra)

    duplicate = build / "duplicate/QSQLITE.DLL"
    duplicate.parent.mkdir()
    shutil.copyfile(sqlite, duplicate)
    reserved = build / "reserved/CON.dll"
    reserved.parent.mkdir()
    shutil.copyfile(sqlite, reserved)
    for invalid in (f"../outside|{sqlite}", f"NUL|{sqlite}", "sqldrivers|relative/qsqlite.dll",
                    f"sqldrivers|{build / 'missing.dll'}", f"sqldrivers|{reserved}",
                    f"sqldrivers|{sqlite};platforms|{duplicate}",
                    f"sqldrivers|{sqlite};SQLDRIVERS|{platform}"):
        rejected = package(exe, destination, invalid)
        assert rejected.returncode != 0, invalid
        assert marker.read_text() == "existing complete package"
        assert not Path(str(destination) + ".staging").exists()
    duplicate_runtime = build / "duplicate/FIXTUREDEP.DLL"
    shutil.copyfile(alternate, duplicate_runtime)
    system_runtime = system / "fixturedep.dll"
    shutil.copyfile(dep, system_runtime)
    for invalid in ("relative/fixturedep.dll", str(build / "missing-runtime.dll"),
                    f"{dep};{duplicate_runtime}", str(sqlite), str(system_runtime), str(dep)):
        rejected = package(exe, destination, specs, runtimes=invalid)
        assert rejected.returncode != 0, invalid
        assert marker.read_text() == "existing complete package"
        assert not Path(str(destination) + ".staging").exists()
    system_runtime.unlink()
    collision = package(linked, destination, f"sqldrivers|{dep}")
    assert collision.returncode != 0 and marker.read_text() == "existing complete package"
    assert not Path(str(destination) + ".staging").exists()
    wrong_platform = package(exe, destination, specs, platform_name="linux")
    assert wrong_platform.returncode != 0 and "Windows" in (wrong_platform.stdout + wrong_platform.stderr)
    assert marker.read_text() == "existing complete package"
    wrong_runtime_platform = package(exe, destination, "", runtimes=str(dep), platform_name="linux")
    assert wrong_runtime_platform.returncode != 0 and "Windows" in (wrong_runtime_platform.stdout + wrong_runtime_platform.stderr)
    assert marker.read_text() == "existing complete package"

    compiler32 = shutil.which("i686-w64-mingw32-gcc")
    if compiler32:
        wrong_arch = build / "wrong-architecture/other.dll"
        wrong_arch.parent.mkdir()
        run([compiler32, "-shared", "-nostdlib", "-Wl,-e,0", "-o", wrong_arch, source / "other.c"])
        for selected, runtime_selection in ((f"sqldrivers|{wrong_arch}", ""), (specs, str(wrong_arch))):
            rejected = package(exe, destination, selected, runtimes=runtime_selection)
            assert rejected.returncode != 0, 'a DLL with a different PE architecture was accepted'
            assert marker.read_text() == "existing complete package"
            assert not Path(str(destination) + ".staging").exists()
        wrong_dependency = wrong_arch.parent / 'fixturedep.dll'
        run([compiler32, "-shared", "-nostdlib", "-Wl,-e,0", "-o", wrong_dependency, source / "dependency.c"])
        rejected = package(exe, destination, specs, search=str(wrong_arch.parent))
        assert rejected.returncode != 0, 'a dependency with a different PE architecture was accepted'
        assert marker.read_text() == "existing complete package"
        assert not Path(str(destination) + ".staging").exists()

    if os.name != "nt":
        wrapper = source / "mutating-objdump"
        wrapper.write_text(
            "#!" + sys.executable + "\nimport os, subprocess, sys\n"
            "result = subprocess.run([os.environ['FIXTURE_OBJDUMP'], *sys.argv[1:]], capture_output=True)\n"
            "sys.stdout.buffer.write(result.stdout); sys.stderr.buffer.write(result.stderr)\n"
            "target = os.environ['FIXTURE_PLUGIN']\n"
            "if target in sys.argv[1:] and not os.path.exists(os.environ['FIXTURE_MARKER']):\n"
            "    open(target, 'ab').write(b'changed-after-inspection')\n"
            "    open(os.environ['FIXTURE_MARKER'], 'w').close()\n"
            "sys.exit(result.returncode)\n")
        wrapper.chmod(0o755)
        mutated = build / "mutating/qsqlite.dll"
        mutated.parent.mkdir()
        shutil.copyfile(sqlite, mutated)
        mutation_marker = build / "plugin-mutated"
        mutating_environment = dict(environment, FIXTURE_OBJDUMP=objdump, FIXTURE_PLUGIN=str(mutated),
                                    FIXTURE_MARKER=str(mutation_marker))
        changed = package(exe, destination, f"sqldrivers|{mutated}", inspector=wrapper, env=mutating_environment)
        assert mutation_marker.exists(), "the PE inspection did not exercise the source mutation"
        assert changed.returncode != 0 and marker.read_text() == "existing complete package"

        mutated_runtime = build / "mutating-runtime/fixturedep.dll"
        mutated_runtime.parent.mkdir()
        shutil.copyfile(dep, mutated_runtime)
        runtime_marker = build / "runtime-mutated"
        mutating_environment = dict(environment, FIXTURE_OBJDUMP=objdump, FIXTURE_PLUGIN=str(mutated_runtime),
                                    FIXTURE_MARKER=str(runtime_marker))
        changed = package(exe, destination, specs, runtimes=str(mutated_runtime), inspector=wrapper,
                          env=mutating_environment)
        assert runtime_marker.exists(), "the PE inspection did not exercise runtime mutation"
        assert changed.returncode != 0 and marker.read_text() == "existing complete package"

    prefix = build / "installed-builder"
    run([cmake, "--install", builder_build, "--config", "Release", "--prefix", prefix])
    installed = list(prefix.rglob("iiSDKBuilderPackageRuntime.cmake"))
    assert len(installed) == 1
    installed_package = build / "installed-package"
    result = package(exe, installed_package, specs, script=installed[0])
    assert result.returncode == 0, result.stdout + result.stderr
    assert digest(installed_package / "bin/sqldrivers/qsqlite.dll") == digest(sqlite)
    assert digest(installed_package / "bin/fixturedep.dll") == digest(dep)
print("Windows plugins retain their categories and exact dependency closure; rejected inputs preserve the package")
