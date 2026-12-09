"""Contracts for isolated hosted dependency checkouts and installations."""
import importlib.util
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

WORK = Path(sys.argv.pop()).resolve()
SCRIPT = Path(__file__).resolve().parents[1] / ".github/scripts/hosted_build_test.py"
SPEC = importlib.util.spec_from_file_location("hosted_build_driver", SCRIPT)
DRIVER = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = DRIVER
SPEC.loader.exec_module(DRIVER)


class HostedBuildIsolation(unittest.TestCase):
    def test_builder_compiler_is_an_explicit_test_dependency(self):
        source = WORK / "isolated-builder"
        with patch.dict(os.environ, {}, clear=True), patch.object(DRIVER, "windows", return_value=False):
            environment = DRIVER.test_environment(WORK, [], source)
        self.assertEqual(environment["IISDKBUILDER_STATIC_PYTHON_COMPILER"],
                         str(source / "src/Python/CompileStaticPlugin.py"))
        with patch.dict(os.environ, {"IISDKBUILDER_STATIC_PYTHON_COMPILER": "/caller/compiler"}, clear=True), \
             patch.object(DRIVER, "windows", return_value=False):
            environment = DRIVER.test_environment(WORK, [], source)
        self.assertEqual(environment["IISDKBUILDER_STATIC_PYTHON_COMPILER"], "/caller/compiler")

    def test_rejects_unsafe_and_colliding_dependency_directories(self):
        for value in ("owner/..", "../module", "owner/module/name", "owner/Thing || other/thing"):
            with self.subTest(value=value), self.assertRaises(SystemExit):
                DRIVER.parse_dependencies(value)
        parsed = DRIVER.parse_dependencies("owner/module@stable -- -DBUILD_TESTING=OFF")
        self.assertEqual((parsed[0].owner, parsed[0].name, parsed[0].ref), ("owner", "module", "stable"))

    def test_existing_checkout_is_never_replaced(self):
        checkout = WORK / "existing-dependency"
        checkout.mkdir()
        sentinel = checkout / "keep.txt"
        sentinel.write_text("keep", encoding="utf-8")
        with patch.object(DRIVER, "run") as run, self.assertRaises(SystemExit):
            DRIVER.fetch_dependency(DRIVER.Dependency("owner", "module", ""), checkout)
        run.assert_not_called()
        self.assertEqual(sentinel.read_text(encoding="utf-8"), "keep")

    def test_clone_preserves_pinned_source_bytes(self):
        checkout = WORK / "fresh-dependency"
        with patch.object(DRIVER, "run") as run:
            DRIVER.fetch_dependency(DRIVER.Dependency("owner", "module", "main"), checkout)
        command = run.call_args.args[0]
        self.assertEqual(command[:4], ["git", "-c", "core.autocrlf=false", "clone"])
        self.assertEqual(command[-1], str(checkout))

    def test_main_owns_only_temporary_project_paths(self):
        project = WORK / "project"
        project.mkdir()
        (project / "CMakeLists.txt").write_text("project(Example LANGUAGES CXX)\n", encoding="utf-8")
        sibling = WORK / "iiSDKCore"
        sibling.mkdir()
        sentinel = sibling / "keep.txt"
        sentinel.write_text("untouched", encoding="utf-8")
        observed = {}

        def fetch(dependency, checkout):
            observed["checkout"] = checkout
            checkout.mkdir(parents=True)

        def install(source, build, prefix, prefixes, extra):
            observed["prefix"] = prefix
            prefix.mkdir(parents=True)

        environment = {"PROJECT_DIR": str(project), "INPUT_DEPENDENCIES": "owner/iiSDKCore@main",
                       "INPUT_CMAKE_ARGS": "", "INPUT_BUILD_TESTS": "false", "INPUT_APT_PACKAGES": "",
                       "INPUT_CHOCO_PACKAGES": ""}
        original_home = os.environ.get("HOME")
        with patch.dict(os.environ, environment), patch.object(sys, "argv", ["hosted_build_test.py"]), \
             patch.object(DRIVER, "windows", return_value=True), \
             patch.object(DRIVER, "install_windows_packages"), patch.object(DRIVER, "activate_msvc"), \
             patch.object(DRIVER, "install_cmake"), patch.object(DRIVER.shutil, "which", return_value="tool"), \
             patch.object(DRIVER, "capture", return_value="1.0"), patch.object(DRIVER, "fetch_dependency", side_effect=fetch), \
             patch.object(DRIVER, "build_and_install", side_effect=install), patch.object(DRIVER, "configure"), \
             patch.object(DRIVER, "run"):
            DRIVER.main()
        self.assertTrue(observed["checkout"].is_relative_to(project / "resources"))
        self.assertTrue(observed["prefix"].is_relative_to(project / "build"))
        self.assertFalse(observed["checkout"].exists())
        self.assertFalse(observed["prefix"].exists())
        self.assertEqual(sentinel.read_text(encoding="utf-8"), "untouched")
        self.assertEqual(os.environ.get("HOME"), original_home)


if __name__ == "__main__":
    unittest.main()
