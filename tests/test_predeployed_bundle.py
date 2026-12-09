"""Check a predeployed macOS framework bundle without starting an application."""

from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
PACKAGER = ROOT / "cmake/iiSDKBuilderPackageRuntime.cmake"


@unittest.skipUnless(sys.platform == "darwin", "Mach-O framework packaging requires macOS")
class PredeployedBundleTests(unittest.TestCase):
    """Exercise framework resources, plugins, and closure validation."""

    def setUp(self):
        """Keep generated source fixtures in resources and output in build/."""
        state = ROOT / "resources/.state"
        state.mkdir(parents=True, exist_ok=True)
        self.sources_owner = tempfile.TemporaryDirectory(prefix="framework-input-", dir=state)
        self.outputs_owner = tempfile.TemporaryDirectory(prefix="framework-build-", dir=ROOT / "build")
        self.addCleanup(self.sources_owner.cleanup)
        self.addCleanup(self.outputs_owner.cleanup)
        self.sources = Path(self.sources_owner.name)
        self.build = Path(self.outputs_owner.name)
        self.app = self.build / "Fixture.app"
        self.output = self.build / "package"
        (self.sources / "framework.cpp").write_text('extern "C" int fixture() { return 7; }\n')
        (self.sources / "main.cpp").write_text('extern "C" int fixture(); int main() { return fixture() - 7; }\n')
        (self.sources / "plugin.cpp").write_text('extern "C" int fixture(); extern "C" int plugin() { return fixture(); }\n')
        (self.sources / "external.cpp").write_text('extern "C" int external() { return 1; }\n')
        framework = self.app / "Contents/Frameworks/Fixture.framework"
        version = framework / "Versions/A"
        (version / "Resources").mkdir(parents=True)
        (version / "Resources/example.txt").write_text("preserve framework resources")
        (version / "Resources/Info.plist").write_bytes(plistlib.dumps({
            "CFBundleIdentifier": "com.example.fixture.framework", "CFBundleExecutable": "Fixture",
            "CFBundleName": "Fixture", "CFBundlePackageType": "FMWK"}))
        (framework / "Versions/Current").symlink_to("A")
        (framework / "Fixture").symlink_to("Versions/Current/Fixture")
        (framework / "Resources").symlink_to("Versions/Current/Resources")
        self.run_tool("clang++", "-dynamiclib", str(self.sources / "framework.cpp"),
                      "-install_name", "@rpath/Fixture.framework/Versions/A/Fixture", "-o", str(version / "Fixture"))
        (self.app / "Contents/MacOS").mkdir(parents=True)
        (self.app / "Contents/PlugIns").mkdir()
        (self.app / "Contents/Resources").mkdir()
        (self.app / "Contents/Resources/asset.txt").write_text("preserve app resources")
        (self.app / "Contents/Info.plist").write_bytes(plistlib.dumps({
            "CFBundleIdentifier": "com.example.fixture", "CFBundleExecutable": "Fixture",
            "CFBundleName": "Fixture", "CFBundlePackageType": "APPL"}))
        framework_dir = self.app / "Contents/Frameworks"
        self.run_tool("clang++", str(self.sources / "main.cpp"), "-F", str(framework_dir),
                      "-framework", "Fixture", "-Wl,-rpath,@executable_path/../Frameworks",
                      "-o", str(self.app / "Contents/MacOS/Fixture"))
        self.build_plugin()
        self.sign()

    def run_tool(self, *command):
        """Run a compiler or static platform tool and surface its diagnostic."""
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def build_plugin(self, external=None):
        """Build a plugin with an optional explicit external dependency."""
        source = self.sources / "plugin.cpp"
        args = ["clang++", "-dynamiclib", str(source), "-F", str(self.app / "Contents/Frameworks"),
                "-framework", "Fixture", "-Wl,-rpath,@loader_path/../Frameworks"]
        if external:
            source.write_text('extern "C" int external(); extern "C" int plugin() { return external(); }\n')
            args.append(str(external))
        self.run_tool(*args, "-o", str(self.app / "Contents/PlugIns/plugin.dylib"))

    def sign(self):
        """Sign the disposable fixture so the copied bundle can be verified."""
        self.run_tool("codesign", "--force", "--deep", "--sign", "-", str(self.app))

    def package(self):
        """Call the native packager with explicit input and output paths."""
        return subprocess.run(["cmake", f"-DINPUT={self.app / 'Contents/MacOS/Fixture'}",
                               f"-DDESTINATION={self.output}", "-DPLATFORM=macos", "-P", str(PACKAGER)],
                              capture_output=True, text=True)

    def test_keeps_complete_framework_and_plugin_resources(self):
        """Preserve a complete framework bundle and its nested plugin."""
        result = self.package()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        bundle = self.output / "Fixture.app"
        self.assertEqual((bundle / "Contents/Resources/asset.txt").read_text(), "preserve app resources")
        self.assertEqual((bundle / "Contents/Frameworks/Fixture.framework/Resources/example.txt").read_text(),
                         "preserve framework resources")
        self.assertTrue((bundle / "Contents/PlugIns/plugin.dylib").is_file())
        self.run_tool("codesign", "--verify", "--deep", "--strict", str(bundle))

    def test_rejects_an_external_plugin_dependency_without_replacing_package(self):
        """Inspect plugin dependencies and keep the last complete package on failure."""
        result = self.package()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        marker = self.output / "keep"
        marker.write_text("previous package")
        external = self.build / "external.dylib"
        self.run_tool("clang++", "-dynamiclib", str(self.sources / "external.cpp"),
                      "-install_name", str(external), "-o", str(external))
        self.build_plugin(external)
        self.sign()
        result = self.package()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(marker.read_text(), "previous package")

    def test_rejects_a_modified_signed_bundle(self):
        """A complete-looking bundle must not bypass signature verification."""
        (self.app / "Contents/Resources/asset.txt").write_text("modified after signing")
        result = self.package()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("signature is invalid", result.stdout + result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_a_symlink_outside_the_bundle(self):
        """An otherwise signed bundle cannot depend on an external resource tree."""
        external = self.build / "external-resources"
        external.mkdir()
        (external / "resource.txt").write_text("outside")
        (self.app / "Contents/Resources/outside").symlink_to(external, target_is_directory=True)
        self.sign()
        result = self.package()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("symlink escapes", result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
