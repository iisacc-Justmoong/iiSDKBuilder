"""Inspect a generated macOS installer and its app-tree payload without installing it."""
import json
import hashlib
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET

tool, work_arg, cmake = sys.argv[1:]
work = Path(work_arg)
inputs = work.parent.parent / "resources" / "installer-fixture"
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
(product / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.31)
project(Society VERSION 1.2.3 LANGUAGES CXX)
add_executable(Society App/Society/main.cpp)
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
report = json.loads(result.stdout)
assert report["succeeded"] and report["mode"] == "application", report
kit = report["kits"][0]
assert kit["installerStatus"] == "succeeded" and len(kit["installers"]) == 1, kit
assert kit["installerIdentifierSource"] == "manifest" and kit["installerVersionSource"] == "cmake"
installer = Path(kit["installers"][0])
assert installer.is_file() and installer.suffix == ".pkg"
expanded = work / "expanded"
subprocess.run(["pkgutil", "--expand", str(installer), str(expanded)], check=True, capture_output=True)
info = ET.parse(expanded / "PackageInfo").getroot()
assert info.attrib["identifier"] == "com.example.society.fixture"
assert info.attrib["version"] == "1.2.3"
assert info.attrib["install-location"] == "/Applications/Society"
files = subprocess.run(["pkgutil", "--payload-files", str(installer)], check=True, capture_output=True, text=True).stdout
assert "Society.app/Contents/MacOS/Society" in files, files
assert "Uninstaller.app/Contents/MacOS/Uninstaller" in files, files
assert kit["execution"] == "not_requested"

# A failed installer tool must preserve both previously published outputs.
digest = hashlib.sha256(installer.read_bytes()).hexdigest()
sentinel = Path(kit["packages"][0]) / "preserve-on-failure"
sentinel.write_text("previous product")
for tool_path in ("/usr/bin/false", "/usr/bin/true"):
    data["installer"]["tool"] = tool_path
    manifest.write_text(json.dumps(data))
    failure = subprocess.run([tool, "build", "--manifest", str(manifest)], capture_output=True, text=True, timeout=180)
    assert failure.returncode != 0 and not json.loads(failure.stdout)["succeeded"]
    assert sentinel.read_text() == "previous product" and hashlib.sha256(installer.read_bytes()).hexdigest() == digest
print("Installer metadata and product payload verified without installation")
