"""Verify product folder icon metadata survives macOS installer packaging."""
import binascii
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import xml.etree.ElementTree as ET
import zlib

tool, work_arg, cmake = sys.argv[1:]
work = Path(work_arg)
inputs = work.parent.parent / "resources" / "folder-icon-fixture"
core = inputs / "sdk" / "iiSDKCore"
product = inputs / "product"
for directory in (core, product / "App" / "Society", product / "App" / "Uninstaller"):
    directory.mkdir(parents=True)
(core / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(Core LANGUAGES CXX)
add_library(Core INTERFACE)
install(TARGETS Core EXPORT CoreTargets)
install(EXPORT CoreTargets NAMESPACE iiSDKCore:: DESTINATION lib/cmake/iiSDKCore)
''')

# A small valid PNG-backed icon keeps this fixture independent of any product.
def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", binascii.crc32(kind + data))

raw = b"".join(b"\0" + bytes((200, 30, 80, 255)) * 32 for _ in range(32))
png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 32, 32, 8, 6, 0, 0, 0))
       + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
entry = b"icp5" + struct.pack(">I", len(png) + 8) + png
icon = b"icns" + struct.pack(">I", len(entry) + 8) + entry
(product / "Fixture.icns").write_bytes(icon)
(product / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(Society VERSION 1.2.3 LANGUAGES CXX)
add_executable(Society MACOSX_BUNDLE App/Society/main.cpp Fixture.icns)
set_target_properties(Society PROPERTIES MACOSX_BUNDLE_ICON_FILE Fixture.icns)
set_source_files_properties(Fixture.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
''')
for child in ("Society", "Uninstaller"):
    (product / "App" / child / "main.cpp").write_text("int main() { return 0; }\n")

manifest = inputs / "manifest.json"
data = {"schema": 1, "mode": "application", "project": {"name": "Society", "source": str(product)},
        "sdkRoot": str(core.parent), "buildRoot": str(work / "build"), "cmake": cmake,
        "installer": {"identifier": "com.example.society.fixture"},
        "kits": [{"id": "host", "platform": "macos"}]}
manifest.write_text(json.dumps(data))
result = subprocess.run([tool, "build", "--manifest", str(manifest)], capture_output=True, text=True, timeout=180)
assert result.returncode == 0, result.stdout + result.stderr
kit = json.loads(result.stdout)["kits"][0]
folder = Path(kit["packages"][0])

def xattr(path, name):
    return subprocess.run(["/usr/bin/xattr", "-px", name, str(path)], check=True,
                          capture_output=True, text=True).stdout

def verify_icon(path):
    assert path.is_dir() and (path / "Society.app").is_dir() and (path / "Uninstaller.app").is_dir()
    finder_info = bytes.fromhex(xattr(path, "com.apple.FinderInfo"))
    assert len(finder_info) == 32 and finder_info[8] & 0x04, finder_info.hex()
    icon_file = path / "Icon\r"
    assert icon_file.is_file(), path
    icon_info = bytes.fromhex(xattr(icon_file, "com.apple.FinderInfo"))
    assert len(icon_info) == 32 and icon_info[8] & 0x40, icon_info.hex()
    fork = bytes.fromhex(xattr(icon_file, "com.apple.ResourceFork"))
    assert icon in fork and b"icns" in fork and b"\xbf\xb9" in fork

verify_icon(folder)
installer = Path(kit["installers"][0])
expanded = work / "expanded"
subprocess.run(["/usr/sbin/pkgutil", "--expand-full", str(installer), str(expanded)],
               check=True, capture_output=True)
# The install location plus payload must still resolve to /Applications/Society.
location = ET.parse(expanded / "PackageInfo").getroot().attrib["install-location"]
payload_folder = expanded / "Payload" / "Society"
assert location == "/Applications", location
verify_icon(payload_folder)
assert kit["execution"] == "not_requested"

# A packaging failure must leave both previously published outputs untouched.
digest = hashlib.sha256(installer.read_bytes()).hexdigest()
sentinel = folder / "keep-on-failure"
sentinel.write_text("previous product")
data["installer"]["tool"] = "/usr/bin/false"
manifest.write_text(json.dumps(data))
failed = subprocess.run([tool, "build", "--manifest", str(manifest)], capture_output=True, text=True, timeout=180)
assert failed.returncode != 0 and not json.loads(failed.stdout)["succeeded"]
assert sentinel.read_text() == "previous product" and hashlib.sha256(installer.read_bytes()).hexdigest() == digest
assert not Path(str(folder) + ".staging").exists()
assert not Path(str(installer.parent) + ".staging").exists()

# A broken icon is an error, not a reason to publish a misleading package.
data["installer"].pop("tool")
manifest.write_text(json.dumps(data))
(product / "Fixture.icns").write_bytes(b"not an ICNS image")
invalid = subprocess.run([tool, "build", "--manifest", str(manifest)], capture_output=True, text=True, timeout=180)
invalid_report = json.loads(invalid.stdout)
assert invalid.returncode != 0 and not invalid_report["succeeded"]
assert any("ICNS" in item["message"] for item in invalid_report["kits"]), invalid_report
assert sentinel.read_text() == "previous product" and hashlib.sha256(installer.read_bytes()).hexdigest() == digest
assert not Path(str(folder) + ".staging").exists()
assert not Path(str(installer.parent) + ".staging").exists()
print("Finder icon, installer metadata and rollback verified without installation")
