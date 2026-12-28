import importlib.util
import json
import os
import tempfile
import unittest
from unittest import mock

from helpers import TOOL_DIR, make_ctx

spec = importlib.util.spec_from_file_location(
    "coreos_under_test", os.path.join(TOOL_DIR, "scripts", "coreos.py"))
coreos = importlib.util.module_from_spec(spec)
spec.loader.exec_module(coreos)


def touch(root, rel, text=""):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(text)
    return path


def full_project(root):
    for name in ("CMakeLists.txt", "sdkconfig.defaults"):
        touch(root, f"PurrOS/{name}")
    for b in coreos.BOARDS:
        touch(root, f"PurrOS/sdkconfig.board.{b}")
        touch(root, f"PurrOS/partitions/{b}.csv")
    for p in coreos.PROFILES:
        touch(root, f"PurrOS/sdkconfig.profile.{p}")


class FindIdfTests(unittest.TestCase):
    def setUp(self):
        self.home = tempfile.mkdtemp()

    def manifest(self, path, script, selected="b"):
        touch(os.path.dirname(path), os.path.basename(path), json.dumps({
            "idfSelectedId": selected,
            "idfInstalled": [
                {"id": "a", "path": "/a", "activationScript": script, "name": "v5.1.0"},
                {"id": "b", "path": "/b", "activationScript": script, "name": "v5.3.5"}]}))

    def test_active_shell_wins(self):
        idf = coreos.find_idf(env={"IDF_PATH": self.home}, home=self.home,
                              windows=False, which=lambda n: "/x/idf.py")
        self.assertEqual(idf.kind, "active")

    def test_idf_path_without_idf_py_is_not_active(self):
        idf = coreos.find_idf(env={"IDF_PATH": self.home}, home=self.home,
                              windows=False, which=lambda n: None)
        self.assertIsNone(idf)

    def test_manifest_selects_chosen_install(self):
        script = touch(self.home, "act.sh")
        self.manifest(os.path.join(self.home, ".espressif", "eim_idf.json"), script)
        idf = coreos.find_idf(env={}, home=self.home, windows=False,
                              which=lambda n: None)
        self.assertEqual((idf.kind, idf.version, idf.path), ("manifest", "5.3.5", "/b"))

    def test_manifest_with_missing_activation_script_is_skipped(self):
        self.manifest(os.path.join(self.home, ".espressif", "eim_idf.json"),
                      os.path.join(self.home, "gone.sh"))
        self.assertIsNone(coreos.find_idf(env={}, home=self.home, windows=False,
                                          which=lambda n: None))

    def test_export_sh_fallback(self):
        touch(self.home, "esp/v5.3.5/esp-idf/export.sh")
        idf = coreos.find_idf(env={}, home=self.home, windows=False,
                              which=lambda n: None)
        self.assertEqual((idf.kind, idf.version), ("export", "5.3.5"))

    def test_export_sh_in_the_esp_folder_next_to_the_version(self):
        touch(self.home, "esp/esp-idf-v5.3.5/export.sh")
        idf = coreos.find_idf(env={}, home=self.home, windows=False, which=lambda n: None)
        self.assertEqual((idf.kind, idf.version), ("export", "5.3.5"))

    def test_windows_checkout_without_the_installer_manifest(self):
        touch(self.home, "root/esp-idf-5.3.5/export.ps1")
        idf = coreos.find_idf(env={}, home=self.home, windows=True, which=lambda n: None,
                              win_roots=[os.path.join(self.home, "root")])
        self.assertEqual((idf.kind, idf.version), ("export", "5.3.5"))
        self.assertTrue(idf.activation.endswith("export.ps1"))
        self.assertIsNone(coreos.find_idf(env={}, home=self.home, windows=True, which=lambda n: None, win_roots=[]))

    def test_nothing_found(self):
        self.assertIsNone(coreos.find_idf(env={}, home=self.home, windows=False,
                                          which=lambda n: None))


class CommandTests(unittest.TestCase):
    def test_idf_args(self):
        args = coreos.idf_args("cyd_24c", "recovery")
        self.assertEqual(args[:3], ["idf.py", "-B", "build/cyd_24c-recovery"])
        self.assertIn("IDF_TARGET=esp32", args)                    # the board decides the chip
        self.assertIn("SDKCONFIG=build/cyd_24c-recovery/sdkconfig", args)
        self.assertIn("SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board.cyd_24c;"
                      "sdkconfig.profile.recovery", args)
        self.assertIn("IDF_TARGET=esp32s3", coreos.idf_args("tdeck_plus", "full"))

    def test_vm_flavor_adds_its_overlay_and_its_own_build_directory(self):
        args = coreos.idf_args("tdeck_plus", "full", "vm")
        self.assertEqual(args[:3], ["idf.py", "-B", "build/tdeck_plus-full-vm"])
        self.assertIn("SDKCONFIG=build/tdeck_plus-full-vm/sdkconfig", args)
        self.assertIn("SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board.tdeck_plus;"
                      "sdkconfig.profile.full;sdkconfig.flavor.vm", args)
        # the standard flavor is unchanged, and keeps its old directory
        self.assertEqual(coreos.build_dir_name("tdeck_plus", "full"), "build/tdeck_plus-full")
        self.assertEqual(coreos.build_dir_name("tdeck_plus", "full", "standard"), "build/tdeck_plus-full")
        self.assertNotIn("sdkconfig.flavor", ";".join(coreos.idf_args("tdeck_plus", "full")))

    def test_android_shell_adds_its_overlay_after_the_profile_and_its_own_build_directory(self):
        args = coreos.idf_args("tdeck_plus", "full", "standard", "android")
        self.assertEqual(args[:3], ["idf.py", "-B", "build/tdeck_plus-full-android"])
        self.assertIn("SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board.tdeck_plus;"
                      "sdkconfig.profile.full;sdkconfig.shell.android", args)
        self.assertEqual(coreos.build_dir_name("tdeck_plus", "full", "vm", "android"), "build/tdeck_plus-full-vm-android")
        # the default shell is unchanged
        self.assertEqual(coreos.build_dir_name("tdeck_plus", "full"), "build/tdeck_plus-full")
        self.assertNotIn("sdkconfig.shell", ";".join(coreos.idf_args("tdeck_plus", "full")))

    def test_vm_flavor_overlay_file_is_required(self):
        # the repo's real PurrOS/ has it; a tree without it is reported like any missing file
        real = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "PurrOS")
        self.assertEqual(coreos.project_problems(real, "tdeck_plus", "full", "vm"), [])
        problems = coreos.project_problems(tempfile.mkdtemp(), "tdeck_plus", "full", "vm")
        self.assertTrue(any("sdkconfig.flavor.vm" in p for p in problems))

    def test_wrap_active_is_unchanged(self):
        idf = coreos.Idf("active")
        self.assertEqual(coreos.wrap(idf, ["idf.py", "build"], windows=False), ["idf.py", "build"])

    def test_wrap_active_on_windows_runs_idf_py_with_the_idf_python(self):
        # CreateProcess cannot start a .py file ([WinError 193]); an active ESP-IDF shell must not mean "run idf.py directly"
        with tempfile.TemporaryDirectory() as env_dir:
            py = touch(env_dir, os.path.join("Scripts", "python.exe"))
            env = {"IDF_PYTHON_ENV_PATH": env_dir}
            which = lambda name: {"idf.py": r"C:\esp\tools\idf.py", "python": r"C:\kit\python\python.exe"}.get(name)
            self.assertEqual(coreos._idf_py_command(["idf.py", "-B", "d", "build"], env=env, which=which),
                             [py, r"C:\esp\tools\idf.py", "-B", "d", "build"])

    def test_idf_py_exe_launcher_is_used_by_its_full_path(self):
        # the installer's idf.py.exe is found by shutil.which as idf.py.EXE: run it, do not hand it to python
        which = lambda name: {"idf.py": r"C:\Users\x\.espressif\tools\idf-exe\1.0.3\idf.py.EXE", "python": r"C:\p\python.exe"}.get(name)
        self.assertEqual(coreos._idf_py_command(["idf.py", "-B", "d"], env={}, which=which),
                         [r"C:\Users\x\.espressif\tools\idf-exe\1.0.3\idf.py.EXE", "-B", "d"])

    def test_idf_py_script_is_found_through_idf_path_when_not_on_path(self):
        with tempfile.TemporaryDirectory() as idf_dir:
            script = touch(idf_dir, os.path.join("tools", "idf.py"))
            which = lambda name: {"python": r"C:\p\python.exe"}.get(name)
            self.assertEqual(coreos._idf_py_command(["idf.py", "build"], env={"IDF_PATH": idf_dir}, which=which), [r"C:\p\python.exe", script, "build"])

    def test_idf_py_without_the_idf_environment_uses_the_python_on_path(self):
        which = lambda name: {"idf.py": r"C:\esp\tools\idf.py", "python": r"C:\p\python.exe"}.get(name)
        self.assertEqual(coreos._idf_py_command(["idf.py", "build"], env={}, which=which), [r"C:\p\python.exe", r"C:\esp\tools\idf.py", "build"])
        # a stale IDF_PYTHON_ENV_PATH (no python there) falls back the same way
        self.assertEqual(coreos._idf_py_command(["idf.py", "build"], env={"IDF_PYTHON_ENV_PATH": r"C:\gone"}, which=which)[0], r"C:\p\python.exe")

    def test_idf_py_not_found_or_another_command_is_unchanged(self):
        self.assertEqual(coreos._idf_py_command(["idf.py", "build"], env={}, which=lambda n: None), ["idf.py", "build"])
        self.assertEqual(coreos._idf_py_command(["cmake", "--version"], env={}, which=lambda n: r"C:\x"), ["cmake", "--version"])

    def test_wrap_active_on_windows_goes_through_the_helper(self):
        with mock.patch.object(coreos.shutil, "which", side_effect=lambda n: {"idf.py": r"C:\t\idf.py", "python": r"C:\p\python.exe"}.get(n)), \
                mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("IDF_PYTHON_ENV_PATH", None)
            cmd = coreos.wrap(coreos.Idf("active"), ["idf.py", "build"], windows=True)
        self.assertEqual(cmd, [r"C:\p\python.exe", r"C:\t\idf.py", "build"])

    def test_wrap_powershell_quotes_arguments(self):
        idf = coreos.Idf("manifest", activation=r"C:\it's\act.ps1")
        cmd = coreos.wrap(idf, ["idf.py", "-D", "A=b;c"], windows=True)
        self.assertEqual(cmd[0], "powershell")
        script = cmd[-1]
        self.assertIn(r". 'C:\it''s\act.ps1' *> $null; idf.py '-D' 'A=b;c'", script)
        self.assertTrue(script.endswith("exit $LASTEXITCODE"))

    def test_wrap_bash(self):
        idf = coreos.Idf("export", activation="/home/me/my esp/export.sh")
        cmd = coreos.wrap(idf, ["idf.py", "-D", "A=b;c"], windows=False)
        self.assertEqual(cmd[:2], ["bash", "-c"])
        self.assertIn(". '/home/me/my esp/export.sh'", cmd[2])
        self.assertIn("exec idf.py -D 'A=b;c'", cmd[2])


class ChildEnvTests(unittest.TestCase):
    def test_msys_variables_are_removed(self):
        env = coreos.child_env({"MSYSTEM": "MINGW64", "mingw_prefix": "x",
                                "PATH": "p", "IDF_PATH": "i"})
        self.assertEqual(env, {"PATH": "p", "IDF_PATH": "i"})


class ActionTests(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.ctx, self.out = make_ctx(self.root)
        self.idf = coreos.Idf("active", "/idf", "", "5.3.5")

    def test_project_problems_lists_missing_files(self):
        touch(self.root, "PurrOS/CMakeLists.txt")
        problems = coreos.project_problems(os.path.join(self.root, "PurrOS"),
                                           "tdeck_plus", "recovery")
        self.assertIn("PurrOS/partitions/tdeck_plus.csv is missing", problems)
        self.assertIn("PurrOS/sdkconfig.profile.recovery is missing", problems)
        self.assertNotIn("PurrOS/CMakeLists.txt is missing", problems)

    def test_build_refuses_when_project_incomplete(self):
        with mock.patch.object(self.ctx, "run") as run:
            code = coreos.build(self.ctx, "tdeck_plus", "recovery", False)
        self.assertEqual(code, 1)
        run.assert_not_called()
        self.assertIn("is missing", self.out.getvalue())

    def test_build_runs_expected_command(self):
        full_project(self.root)
        with mock.patch.object(coreos, "find_idf", return_value=self.idf), \
                mock.patch.object(self.ctx, "run", return_value=0) as run:
            code = coreos.build(self.ctx, "tdeck_plus", "full", False)
        self.assertEqual(code, 0)
        argv = run.call_args.args[0]
        self.assertEqual(argv[-1], "build")
        self.assertIn("IDF_TARGET=esp32s3", argv)
        self.assertEqual(run.call_args.kwargs["cwd"], os.path.join(self.root, "PurrOS"))
        self.assertNotIn("MSYSTEM", run.call_args.kwargs["env"])

    def test_build_failure_is_reported(self):
        full_project(self.root)
        with mock.patch.object(coreos, "find_idf", return_value=self.idf), \
                mock.patch.object(self.ctx, "run", return_value=3):
            self.assertEqual(coreos.build(self.ctx, "tdeck_plus", "recovery", False), 3)
        self.assertIn("build failed", self.out.getvalue())

    def test_build_without_idf_fails_cleanly(self):
        full_project(self.root)
        with mock.patch.object(coreos, "find_idf", return_value=None):
            self.assertEqual(coreos.build(self.ctx, "tdeck_plus", "recovery", False), 1)
        self.assertIn("ESP-IDF not found", self.out.getvalue())

    def test_clean_flag_removes_old_build_dir(self):
        full_project(self.root)
        stale = touch(self.root, "PurrOS/build/tdeck_plus-recovery/old.txt")
        with mock.patch.object(coreos, "find_idf", return_value=self.idf), \
                mock.patch.object(self.ctx, "run", return_value=0):
            coreos.build(self.ctx, "tdeck_plus", "recovery", True)
        self.assertFalse(os.path.exists(stale))

    def test_foreign_cmake_cache_is_cleaned_automatically(self):
        full_project(self.root)
        stale = touch(self.root, "PurrOS/build/tdeck_plus-minimal/CMakeCache.txt",
                      "CMAKE_HOME_DIRECTORY:INTERNAL=D:/Projects/PURR-OS-ESP32/PurrOS\n")
        with mock.patch.object(coreos, "find_idf", return_value=self.idf), \
                mock.patch.object(self.ctx, "run", return_value=0):
            coreos.build(self.ctx, "tdeck_plus", "minimal", False)
        self.assertFalse(os.path.exists(stale))
        # matching cache stays untouched
        bdir = os.path.join(self.root, "PurrOS/build/tdeck_plus-minimal")
        proj = os.path.join(self.root, "PurrOS")
        good = touch(self.root, "PurrOS/build/tdeck_plus-minimal/CMakeCache.txt",
                     f"CMAKE_HOME_DIRECTORY:INTERNAL={os.path.realpath(proj)}\n"
                     f"CMAKE_CACHEFILE_DIR:INTERNAL={os.path.realpath(bdir)}\n")
        with mock.patch.object(coreos, "find_idf", return_value=self.idf), \
                mock.patch.object(self.ctx, "run", return_value=0):
            coreos.build(self.ctx, "tdeck_plus", "minimal", False)
        self.assertTrue(os.path.exists(good))

    def test_clean_action(self):
        touch(self.root, "PurrOS/build/tdeck_plus-recovery/x")
        self.assertEqual(coreos.clean(self.ctx, "tdeck_plus", "recovery"), 0)
        self.assertFalse(os.path.isdir(os.path.join(self.root, "PurrOS/build/tdeck_plus-recovery")))
        self.assertEqual(coreos.clean(self.ctx, "tdeck_plus", "recovery"), 0)

    def test_size_needs_a_build(self):
        self.assertEqual(coreos.size(self.ctx, "tdeck_plus", "recovery"), 1)

    def test_check_reports_ready_and_missing(self):
        full_project(self.root)
        with mock.patch.object(coreos, "find_idf", return_value=self.idf):
            self.assertEqual(coreos.check(self.ctx), 0)
        os.remove(os.path.join(self.root, "PurrOS/sdkconfig.profile.full"))
        with mock.patch.object(coreos, "find_idf", return_value=self.idf):
            self.assertEqual(coreos.check(self.ctx), 1)

    def test_check_without_project_dir(self):
        with mock.patch.object(coreos, "find_idf", return_value=self.idf):
            self.assertEqual(coreos.check(self.ctx), 1)
        self.assertIn("PurrOS/ does not exist", self.out.getvalue())


if __name__ == "__main__":
    unittest.main()


class TestDebugBuildNeverShips(unittest.TestCase):
    """The test console (PURR_TEST_DEBUG) gives full debug access over USB: an image that carries it can be packaged only with --test-build."""

    def _pack(self, payload, **kw):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "k.bin")
            with open(src, "wb") as fh:
                fh.write(payload)
            ctx, _ = make_ctx()
            rc = coreos.package_component(ctx, "kernel", src, "1.2", "tdeck_plus", os.path.join(d, "k.cat"), **kw)
            return rc, os.path.isfile(os.path.join(d, "k.cat"))

    def test_a_plain_kernel_packages(self):
        self.assertEqual(self._pack(b"\x00" * 64), (0, True))

    def test_a_test_build_is_refused(self):
        self.assertEqual(self._pack(b"x" + coreos.TEST_DEBUG_MARKER + b"y"), (1, False))

    def test_a_bench_image_needs_the_flag(self):
        self.assertEqual(self._pack(b"x" + coreos.TEST_DEBUG_MARKER, test_build=True), (0, True))
