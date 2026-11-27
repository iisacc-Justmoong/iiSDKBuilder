"""Check automatic App/<name>/main.cpp targets without launching the apps."""

import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
HOOK = ROOT / "cmake/iiSDKBuilderAppTree.cmake"
CHILDREN = ("Society", "Daemon", "Uninstaller", "SocietyCommunity", "platform", "Shared")


class AppTreeTests(unittest.TestCase):
    """Exercise discovery against disposable projects and real CMake targets."""

    def setUp(self):
        """Place generated source inputs in resources and compiler outputs in build."""
        state = ROOT / "resources/.state"
        state.mkdir(parents=True, exist_ok=True)
        self.sources_owner = tempfile.TemporaryDirectory(prefix="app-tree-input-", dir=state)
        self.output_owner = tempfile.TemporaryDirectory(prefix="app-tree-build-", dir=ROOT / "build")
        self.addCleanup(self.sources_owner.cleanup)
        self.addCleanup(self.output_owner.cleanup)
        self.source = Path(self.sources_owner.name)
        self.build = Path(self.output_owner.name)

    def project(self, missing=None, collision=False):
        """Write one main per application and two existing CMake targets."""
        for child in CHILDREN:
            directory = self.source / "App" / child
            directory.mkdir(parents=True)
            if child != missing:
                (directory / "main.cpp").write_text("int main() { return 0; }\n")
        (self.source / "other.cpp").write_text("int main() { return 0; }\n")
        lines = ["cmake_minimum_required(VERSION 3.25)", "project(TreeProduct VERSION 1.2.3 LANGUAGES CXX)",
                 "add_executable(ExistingSociety App/Society/main.cpp)",
                 "set_target_properties(ExistingSociety PROPERTIES OUTPUT_NAME Society MACOSX_BUNDLE_GUI_IDENTIFIER com.example.tree MACOSX_BUNDLE_BUNDLE_VERSION 8.7.6 MACOSX_BUNDLE_SHORT_VERSION_STRING 8.7.6)",
                 "add_executable(ExistingDaemon App/Daemon/main.cpp)",
                 "add_executable(Unrelated EXCLUDE_FROM_ALL other.cpp)",
                 "function(legacy_bundle_policy)",
                 "  set_target_properties(ExistingDaemon PROPERTIES MACOSX_BUNDLE FALSE RUNTIME_OUTPUT_DIRECTORY_RELEASE \"${CMAKE_BINARY_DIR}/legacy\")",
                 "endfunction()",
                 "cmake_language(DEFER CALL legacy_bundle_policy)"]
        if collision:
            lines.append("add_executable(iiSDKBuilder_App_Uninstaller EXCLUDE_FROM_ALL other.cpp)")
        (self.source / "CMakeLists.txt").write_text("\n".join(lines) + "\n")

    def test_includes_a_child_cmake_project_only_once(self):
        """A child can define its own target and dependencies alongside plain entries."""
        self.project()
        (self.source / "App/Shared/CMakeLists.txt").write_text(
            "add_executable(CustomShared main.cpp)\n")
        with (self.source / "CMakeLists.txt").open("a") as cmake:
            cmake.write("add_subdirectory(App/Shared)\n")
        result = self.configure()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        targets = dict(line.split("\t", 1) for line in
                       (self.build / "iisdkbuilder-app-tree.txt").read_text().splitlines())
        self.assertEqual(targets["Shared"], "CustomShared")

    def test_rejects_unconfigured_child_cmake_project(self):
        """Never silently ignore a child's declared CMake configuration."""
        self.project()
        (self.source / "App/Shared/CMakeLists.txt").write_text("add_executable(CustomShared main.cpp)\n")
        result = self.configure()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("App/Shared/CMakeLists.txt", result.stdout + result.stderr)

    def configure(self):
        """Configure with the same top-level hook used by iiSDKBuilder."""
        return subprocess.run(["cmake", "-S", str(self.source), "-B", str(self.build),
                               "-DCMAKE_BUILD_TYPE=Release",
                               f"-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES={HOOK}"],
                              capture_output=True, text=True)

    def test_discovers_and_builds_each_child_as_a_separate_app(self):
        """Reuse declared targets and build the four previously undeclared apps."""
        self.project()
        result = self.configure()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        targets = dict(line.split("\t", 1) for line in
                       (self.build / "iisdkbuilder-app-tree.txt").read_text().splitlines())
        self.assertEqual(set(targets), set(CHILDREN))
        self.assertEqual(targets["Society"], "ExistingSociety")
        self.assertEqual(targets["Daemon"], "ExistingDaemon")
        result = subprocess.run(["cmake", "--build", str(self.build),
                                 "--target", "iisdkbuilder-app-tree", "--parallel", "2"],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        if sys.platform == "darwin":
            bundles = sorted((self.build / "iiSDKBuilderApps").glob("*.app"))
            self.assertEqual({p.stem for p in bundles}, set(CHILDREN))
            identifiers = set()
            for bundle in bundles:
                info = plistlib.loads((bundle / "Contents/Info.plist").read_bytes())
                self.assertTrue((bundle / "Contents/MacOS" / info["CFBundleExecutable"]).is_file())
                version = "8.7.6" if bundle.stem == "Society" else "1.2.3"
                self.assertEqual(info["CFBundleVersion"], version)
                self.assertEqual(info["CFBundleShortVersionString"], version)
                identifiers.add(info["CFBundleIdentifier"])
            self.assertEqual(len(identifiers), len(CHILDREN))
        else:
            suffix = ".exe" if os.name == "nt" else ""
            self.assertEqual({p.name for p in (self.build / "iiSDKBuilderApps").iterdir()},
                             {name + suffix for name in CHILDREN})
        self.assertFalse((self.build / "Unrelated").exists())

    def test_rejects_child_without_entry_point(self):
        """An incomplete application tree must report the missing main.cpp."""
        self.project(missing="Shared")
        result = self.configure()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("App/Shared/main.cpp", result.stdout + result.stderr)

    def test_rejects_a_conflicting_generated_target(self):
        """Never overwrite an unrelated project target with an automatic app."""
        self.project(collision=True)
        result = self.configure()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("iiSDKBuilder_App_Uninstaller", result.stdout + result.stderr)

    def test_legacy_single_app_is_left_unchanged(self):
        """A project without immediate child app entries keeps its old layout."""
        (self.source / "App/Plugins").mkdir(parents=True)
        (self.source / "App/main.cpp").write_text("int main() { return 0; }\n")
        (self.source / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\nproject(Legacy LANGUAGES CXX)\n"
            "add_executable(legacy App/main.cpp)\n")
        result = self.configure()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse((self.build / "iisdkbuilder-app-tree.txt").exists())


if __name__ == "__main__":
    unittest.main()
