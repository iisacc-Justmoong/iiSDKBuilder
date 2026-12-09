"""Identical re-signed dylibs may be packaged; genuinely different ones may not."""
import hashlib
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import uuid

root, cmake, script = Path(sys.argv[1]), sys.argv[2], sys.argv[3]
source = root / "sources"
external = root / "sdk"
app = root / "Fixture.app"
frameworks = app / "Contents/Frameworks"
for path in (source, external, frameworks, app / "Contents/MacOS"):
    path.mkdir(parents=True)
(source / "core.cpp").write_text('extern "C" int core() { return 1; }\n')
(source / "child.cpp").write_text('extern "C" int core(); extern "C" int child() { return core(); }\n')
(source / "main.cpp").write_text('extern "C" int core(); extern "C" int child(); int main() { return core() + child() - 2; }\n')
(app / "Contents/Info.plist").write_bytes(plistlib.dumps({"CFBundleIdentifier": "local.fixture",
    "CFBundleExecutable": "Fixture", "CFBundlePackageType": "APPL"}))

def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True)

core = external / "libCoreFixture.dylib"
child = external / "libChildFixture.dylib"
bundled = frameworks / core.name
run("clang++", "-dynamiclib", str(source / "core.cpp"), "-install_name", "@rpath/" + core.name, "-o", str(core))
run("clang++", "-dynamiclib", str(source / "child.cpp"), str(core), "-install_name", "@rpath/" + child.name,
    "-Wl,-rpath," + str(external), "-o", str(child))
shutil.copyfile(core, bundled)
run("codesign", "--force", "--sign", "-", "--identifier", "local.fixture.signed-copy", str(bundled))
run("clang++", str(source / "main.cpp"), str(core), str(child),
    "-Wl,-rpath,@executable_path/../Frameworks", "-Wl,-rpath," + str(external),
    "-o", str(app / "Contents/MacOS/Fixture"))
entitlements = source / "entitlements.plist"
entitlements.write_bytes(plistlib.dumps({"com.apple.security.application-groups": ["group.local.fixture"]}))
run("codesign", "--force", "--sign", "-", "--entitlements", str(entitlements), str(app))
assert hashlib.sha256(core.read_bytes()).digest() != hashlib.sha256(bundled.read_bytes()).digest()
scan = source / "scan.cmake"
scan.write_text('file(GET_RUNTIME_DEPENDENCIES EXECUTABLES "${INPUT}" DIRECTORIES "${SEARCH}" '
                'RESOLVED_DEPENDENCIES_VAR resolved UNRESOLVED_DEPENDENCIES_VAR unresolved '
                'CONFLICTING_DEPENDENCIES_PREFIX conflicts)\nmessage("CONFLICTS=${conflicts_FILENAMES}")\n')
scan_result = run(cmake, f"-DINPUT={app / 'Contents/MacOS/Fixture'}", f"-DSEARCH={external}", "-P", str(scan))
assert "libCoreFixture.dylib" in scan_result.stderr, scan_result.stderr
destination = root / "product"
def package():
    return subprocess.run([cmake, f"-DINPUT={app / 'Contents/MacOS/Fixture'}", f"-DSEARCH_DIRS={external}",
                           f"-DDESTINATION={destination}", "-DPLATFORM=macos", "-P", script],
                          capture_output=True, text=True, timeout=90)

same = package()
assert same.returncode == 0, same.stdout + same.stderr
assert (destination / "Fixture.app/Contents/Frameworks" / core.name).is_file()
signature = subprocess.run(["codesign", "-d", "--entitlements", ":-", str(destination / "Fixture.app")],
                           check=True, capture_output=True).stdout
assert "group.local.fixture" in plistlib.loads(signature).get("com.apple.security.application-groups", []), \
    "packaging stripped the application's entitlement"
sentinel = destination / "keep"
sentinel.write_text("previous product")
interrupted = Path(str(destination) + ".identity-check")
interrupted.mkdir()
(interrupted / "keep").write_text("earlier inspection")
blocked = package()
assert blocked.returncode != 0 and (interrupted / "keep").read_text() == "earlier inspection"
assert sentinel.read_text() == "previous product"
shutil.rmtree(interrupted)

# A forged matching UUID must not conceal a genuine machine-code difference.
original_uuid = re.search(r"UUID: ([0-9A-F-]+)", run("dwarfdump", "--uuid", str(core)).stdout).group(1)
(source / "core.cpp").write_text('extern "C" int core() { return 2; }\n')
run("clang++", "-dynamiclib", str(source / "core.cpp"), "-install_name", "@rpath/" + core.name, "-o", str(bundled))
other_uuid = re.search(r"UUID: ([0-9A-F-]+)", run("dwarfdump", "--uuid", str(bundled)).stdout).group(1)
blob = bundled.read_bytes()
before, after = uuid.UUID(other_uuid).bytes, uuid.UUID(original_uuid).bytes
assert blob.count(before) == 1 and before != after
bundled.write_bytes(blob.replace(before, after, 1))
run("codesign", "--force", "--sign", "-", "--identifier", "local.fixture.signed-copy", str(bundled))
different = package()
assert different.returncode != 0 and "Ambiguous runtime dependencies" in different.stdout + different.stderr
assert sentinel.read_text() == "previous product"
print("Equivalent signed runtimes package safely; divergent runtimes are rejected")
