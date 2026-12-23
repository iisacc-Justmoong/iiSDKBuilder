"""Inspect real PE dependency packaging without executing Windows code.

The fixture places a fake OpenMP runtime and a fake OS DLL under an isolated
SystemRoot. Only the linked redistributable belongs in the product package.
The cross tools are optional; absence is reported as a CTest skip.
"""
from pathlib import Path
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile


root, cmake, packager, builder_build = Path(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4]
compiler = shutil.which("x86_64-w64-mingw32-gcc")
objdump = shutil.which("x86_64-w64-mingw32-objdump")
if not compiler or not objdump:
    print("Windows PE fixture needs the MinGW cross compiler and objdump")
    raise SystemExit(77)

source = root / "resources"
source.mkdir(parents=True)
(source / "openmp.c").write_text("__declspec(dllexport) int omp_fixture(void) { return 7; }\n")
(source / "system.c").write_text("__declspec(dllexport) int system_fixture(void) { return 5; }\n")
(source / "both.c").write_text(
    "__declspec(dllimport) int omp_fixture(void); __declspec(dllimport) int system_fixture(void); "
    "int fixture_entry(void) { return omp_fixture() + system_fixture(); }\n")
(source / "system_only.c").write_text(
    "__declspec(dllimport) int system_fixture(void); int fixture_entry(void) { return system_fixture(); }\n")


def run(args, *, env=None):
    result = subprocess.run([str(arg) for arg in args], env=env, capture_output=True, text=True, timeout=30)
    if result.returncode:
        raise AssertionError(f"Command failed: {args[0]}\n{result.stdout}\n{result.stderr}")
    return result.stdout


with tempfile.TemporaryDirectory(prefix="windows-openmp-", dir=builder_build) as temporary:
    # Generated PE files and packages belong in the project's build directory;
    # fixture sources above remain in the resource workspace.
    build = Path(temporary)
    system_root = build / "Windows Fixture"
    system = system_root / "System32"
    system.mkdir(parents=True)
    for name, input_file, import_file in (("VCOMP140.DLL", "openmp.c", "openmp.a"),
                                          ("fake-system.dll", "system.c", "system.a")):
        run([compiler, "-shared", "-nostdlib", "-Wl,-e,0", f"-Wl,--out-implib,{build / import_file}",
             "-o", system / name, source / input_file])

    with_openmp = build / "with-openmp.exe"
    without_openmp = build / "without-openmp.exe"
    run([compiler, "-nostdlib", "-Wl,-e,fixture_entry", "-o", with_openmp,
         source / "both.c", build / "openmp.a", build / "system.a"])
    run([compiler, "-nostdlib", "-Wl,-e,fixture_entry", "-o", without_openmp,
         source / "system_only.c", build / "system.a"])
    imports = run([objdump, "-p", with_openmp]).lower()
    assert "dll name: vcomp140.dll" in imports and "dll name: fake-system.dll" in imports
    assert "dll name: vcomp140.dll" not in run([objdump, "-p", without_openmp]).lower()

    environment = os.environ.copy()
    environment["SystemRoot"] = str(system_root)

    def package(binary, destination, script):
        run([cmake, f"-DINPUT={binary}", f"-DDESTINATION={destination}", "-DPLATFORM=windows",
             f"-DSEARCH_DIRS={system}", "-DCMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM=windows+pe",
             "-DCMAKE_GET_RUNTIME_DEPENDENCIES_TOOL=objdump", f"-DCMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND={objdump}",
             "-P", script], env=environment)

    with_package = build / "with-package"
    without_package = build / "without-package"
    package(with_openmp, with_package, packager)
    runtime = with_package / "bin" / "VCOMP140.DLL"
    assert runtime.is_file(), "linked OpenMP redistributable was discarded as a Windows OS DLL"
    assert hashlib.sha256(runtime.read_bytes()).digest() == hashlib.sha256((system / "VCOMP140.DLL").read_bytes()).digest()
    assert not (with_package / "bin" / "fake-system.dll").exists(), "ordinary Windows system DLL was copied"
    package(without_openmp, without_package, packager)
    assert not (without_package / "bin" / "VCOMP140.DLL").exists(), "unlinked OpenMP runtime was copied"
    prefix = build / "installed-builder"
    run([cmake, "--install", builder_build, "--config", "Release", "--prefix", prefix])
    installed_scripts = list(prefix.rglob("iiSDKBuilderPackageRuntime.cmake"))
    assert len(installed_scripts) == 1, "installed builder runtime packager was not found uniquely"
    installed_package = build / "installed-package"
    package(with_openmp, installed_package, installed_scripts[0])
    assert (installed_package / "bin" / "VCOMP140.DLL").is_file(), "installed packager discarded OpenMP"
    assert not (installed_package / "bin" / "fake-system.dll").exists(), "installed packager copied an OS DLL"
print("Windows PE package includes only its linked OpenMP redistributable")
