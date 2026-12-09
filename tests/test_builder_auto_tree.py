"""Build and package App child entries through the Builder CLI without launching them."""

import json
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
CHILDREN = ("Society", "Daemon", "Uninstaller", "SocietyCommunity", "platform", "Shared")


class BuilderAppTreeTests(unittest.TestCase):
    """Check end-to-end discovery, target selection, and product packaging."""

    def test_builder_collects_all_app_entries_into_one_product(self):
        """A requested primary target must not suppress other declared apps."""
        state = ROOT / "resources/.state"
        state.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="builder-tree-input-", dir=state) as input_name, \
             tempfile.TemporaryDirectory(prefix="builder-tree-build-", dir=ROOT / "build") as build_name:
            inputs, build = Path(input_name), Path(build_name)
            source = inputs / "product"
            core = inputs / "sdk/iiSDKCore"
            core.mkdir(parents=True)
            (core / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\nproject(Core LANGUAGES CXX)\n"
                "add_library(Core INTERFACE)\ninstall(TARGETS Core EXPORT CoreTargets)\n"
                "install(EXPORT CoreTargets NAMESPACE iiSDKCore:: DESTINATION lib/cmake/iiSDKCore)\n")
            for child in CHILDREN:
                path = source / "App" / child
                path.mkdir(parents=True)
                (path / "main.cpp").write_text("int main() { return 0; }\n")
            (source / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\nproject(Society VERSION 1.2.3 LANGUAGES CXX)\n"
                "add_executable(Society App/Society/main.cpp)\n"
                "set_target_properties(Society PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER com.example.society)\n"
                "add_executable(SocietyDaemon App/Daemon/main.cpp)\n")
            host = {"darwin": "macos", "win32": "windows", "linux": "linux"}[sys.platform]
            manifest = inputs / "manifest.json"
            manifest.write_text(json.dumps({"schema": 1,
                "app": {"name": "Society", "source": str(source), "targets": ["Society"]},
                "sdkRoot": str(core.parent), "buildRoot": str(build / "matrix"),
                "kits": [{"id": "host", "platform": host}], "jobs": 2}))
            configured_cli = os.environ.get("IISDKBUILDER_TEST_CLI")
            cli = Path(configured_cli) if configured_cli else ROOT / "build" / ("iisdk-builder.exe" if os.name == "nt" else "iisdk-builder")
            result = subprocess.run([str(cli), "build", "--manifest", str(manifest)],
                                    capture_output=True, text=True, timeout=240)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            report = json.loads(result.stdout)
            kit = report["kits"][0]
            self.assertTrue(report["succeeded"], report)
            self.assertEqual(len(kit["verifiedArtifacts"]), len(CHILDREN))
            self.assertEqual(len(kit["packages"]), 1)
            product = Path(kit["packages"][0])
            if host == "macos":
                self.assertEqual({p.stem for p in product.glob("*.app")}, set(CHILDREN))
                for bundle in product.glob("*.app"):
                    self.assertTrue((bundle / "Contents/MacOS" / bundle.stem).is_file())
                    info = plistlib.loads((bundle / "Contents/Info.plist").read_bytes())
                    self.assertEqual(info["CFBundleVersion"], "1.2.3")
                    self.assertEqual(info["CFBundleShortVersionString"], "1.2.3")
            else:
                suffix = ".exe" if host == "windows" else ""
                for name in CHILDREN:
                    self.assertTrue((product / (name + suffix) / "bin" / (name + suffix)).is_file())


if __name__ == "__main__":
    unittest.main()
