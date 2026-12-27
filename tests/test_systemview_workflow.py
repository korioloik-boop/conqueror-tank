"""Pure host tests for the opt-in build wrapper; no real compiler or board needed."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
try:
    import firmware as fw
    import systemview as sv
finally:
    sys.path.remove(str(TOOLS))


class SystemViewWorkflow(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="systemview test with spaces ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.checkout = self.root / "checkout"
        self.sketch = self.checkout / "esp32-cam-sta"
        self.sketch.mkdir(parents=True)
        (self.sketch / "esp32-cam-sta.ino").write_text("void setup(){}\nvoid loop(){}\n")
        (self.sketch / "example.cpp").write_text("// actual module\n")
        (self.sketch / "secrets.example.h").write_text("example\n")
        (self.sketch / "secrets.h").write_text("local private header\n")
        self.addCleanup(patch.stopall)
        patch.object(fw, "ROOT", self.checkout).start()
        patch.object(fw, "source_version", return_value=("0123456789abcdef", False)).start()
        self.dest = fw.owned_root(self.root / "build output", create=True)
        self.config = self.root / "sdkconfig"
        self.config.write_text("\n".join(f"{k}={v}" for k, v in sv.REQUIRED_CONFIG.items()))

    def test_dummy_stage_never_copies_real_header(self):
        project = self.root / "diagnostic project"
        sv.stage(project, True)
        text = (project / "main/secrets.h").read_text()
        self.assertIn('AP_SSID "systemview-compile-only"', text)
        self.assertNotIn("local private header", text)
        self.assertEqual((self.sketch / "secrets.h").read_text(), "local private header\n")
        self.assertEqual((project / "main/sketch.cpp").read_text(), (self.sketch / "esp32-cam-sta.ino").read_text())
        self.assertTrue((project / "main/example.cpp").exists())
        self.assertFalse((project / "main/secrets.example.h").exists())

    def test_local_stage_uses_existing_settings_without_editing_source(self):
        project = self.root / "local project"
        sv.stage(project, False)
        self.assertEqual((project / "main/secrets.h").read_text(), "local private header\n")
        (self.sketch / "secrets.h").unlink()
        with self.assertRaisesRegex(fw.Problem, "local.*secrets.h"):
            sv.stage(self.root / "missing", False)

    def test_resolved_configuration_required_not_just_header(self):
        sv.verify_config(self.config)
        with self.config.open("a") as f:
            f.write("\nCONFIG_APPTRACE_SV_ENABLE=n\n")
        with self.assertRaisesRegex(fw.Problem, "CONFIG_APPTRACE_SV_ENABLE"):
            sv.verify_config(self.config)

    def test_lock_must_not_change(self):
        lock = self.root / "dependencies.lock"
        lock.write_text((sv.TEMPLATE / "dependencies.lock").read_text())
        sv.verify_lock(lock)
        lock.write_text("wrong lock\n")
        with self.assertRaisesRegex(fw.Problem, "lock changed"):
            sv.verify_lock(lock)

    def test_checks_real_kernel_references_and_linked_trace_symbols(self):
        (self.root / "CMakeCache.txt").write_text("CMAKE_NM:FILEPATH=path/to/sdk-nm\n")
        refs = "\n".join(f" U {s}" for s in sv.TRACE_HOOKS)
        definitions = "\n".join(f"00000000 T {s}" for s in sv.TRACE_SYMBOLS)
        with patch.object(fw, "run", side_effect=[refs, definitions]) as run:
            actual = sv.verify_link(self.root)
            self.assertEqual(actual["freertos_references"], sorted(sv.TRACE_HOOKS))
            self.assertIn("libfreertos.a", str(run.call_args_list[0].args[0][-1]))
            self.assertIn(f"{sv.PROJECT}.elf", str(run.call_args_list[1].args[0][-1]))
        with patch.object(fw, "run", side_effect=["", definitions]):
            with self.assertRaisesRegex(fw.Problem, "missing"):
                sv.verify_link(self.root)
        with patch.object(fw, "run", side_effect=[refs, ""]):
            with self.assertRaisesRegex(fw.Problem, "missing"):
                sv.verify_link(self.root)

    def test_diagnostic_artifacts_are_isolated_from_regular_upload_pointer(self):
        standard = self.dest / "s3"
        standard.mkdir()
        pointer = standard / "latest.json"
        pointer.write_text('"normal-build"')

        def fake_compile(command, project, dummy):
            self.assertEqual(command, ["idf-python", "idf.py"])
            self.assertTrue(dummy)
            self.assertNotIn("local private header", (project / "main/secrets.h").read_text())
            (project / "sdkconfig").write_text(self.config.read_text())
            (project / "dependencies.lock").write_text((sv.TEMPLATE / "dependencies.lock").read_text())
            out = project / "out"
            images = {"0x0": "bootloader/bootloader.bin", "0x8000": "partition_table/partition-table.bin",
                      "0xe000": "ota_data_initial.bin", "0x10000": f"{sv.PROJECT}.bin"}
            paths = [*images.values(), f"{sv.PROJECT}.elf", f"{sv.PROJECT}.map"]
            for path in paths:
                p = out / path
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(b"mock compiled artifact")
            (out / "flasher_args.json").write_text(json.dumps({"flash_files": images, "flash_settings": {
                "flash_mode": "dio", "flash_size": "8MB", "flash_freq": "80m"}}))
            (out / "flash_args").write_text("flash args\n")

        with patch.object(sv, "idf_command", return_value=["idf-python", "idf.py"]), \
             patch.object(sv, "compile_only", side_effect=fake_compile), \
             patch.object(sv, "verify_link", return_value={"freertos_references": sorted(sv.TRACE_HOOKS)}), \
             contextlib.redirect_stdout(io.StringIO()):
            sv.build(self.dest, True)
        release = next((self.dest / sv.PROFILE).iterdir())
        manifest = json.loads((release / "manifest.json").read_text())
        self.assertEqual(manifest["target"], sv.PROFILE)
        self.assertEqual(manifest["mode"], "compile-only")
        self.assertTrue((release / f"{sv.PROJECT}.elf").is_file())
        self.assertFalse((release / "flash_args").exists())
        self.assertFalse((release / "secrets.h").exists())
        self.assertFalse((self.dest / sv.PROFILE / "latest.json").exists())
        self.assertEqual(pointer.read_text(), '"normal-build"')
        for path, digest in manifest["sha256"].items():
            self.assertEqual(fw.digest(release / path), digest)

    def test_rejects_non_s3_port_and_ci_local_build(self):
        for args, env in [(["systemview", "wrover"], {}), (["systemview", "--port", "COM5"], {}),
                          (["systemview"], {"CI": "true"})]:
            with patch.object(sys, "argv", ["firmware.py", *args]), patch.dict(fw.os.environ, env, clear=True):
                with self.assertRaises(fw.Problem):
                    fw.main()

    def test_idf_requires_exact_checkout_and_component_manager(self):
        sdk = self.root / "sdk"
        venv = self.root / "venv"
        driver = sdk / "tools/idf.py"
        python = venv / ("Scripts/python.exe" if fw.os.name == "nt" else "bin/python")
        for path in (driver, python):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        with patch.dict(fw.os.environ, {"IDF_PATH": str(sdk), "IDF_PYTHON_ENV_PATH": str(venv)}, clear=True):
            with patch.object(fw, "run", side_effect=[sv.IDF_REV, "", sv.COMPONENT_MANAGER]):
                # Windows TEMP can spell the same file with an 8.3 alias.
                self.assertEqual([p.resolve() for p in sv.idf_command()],
                                 [python.resolve(), driver.resolve()])
            with patch.object(fw, "run", return_value="wrong-revision"):
                with self.assertRaisesRegex(fw.Problem, "Expected ESP-IDF"):
                    sv.idf_command()
            with patch.object(fw, "run", side_effect=[sv.IDF_REV, " M changed_file"]):
                with self.assertRaisesRegex(fw.Problem, "tracked modifications"):
                    sv.idf_command()
            with patch.object(fw, "run", side_effect=[sv.IDF_REV, "", "0.0.0"]):
                with self.assertRaisesRegex(fw.Problem, "Component Manager"):
                    sv.idf_command()

    def test_flash_manifest_requires_expected_layout_and_local_mode_for_args(self):
        flash = {"flash_files": {"0x0": "bootloader/bootloader.bin", "0x8000": "partition_table/partition-table.bin",
                                 "0xe000": "ota_data_initial.bin", "0x10000": f"{sv.PROJECT}.bin"},
                 "flash_settings": {"flash_mode": "dio", "flash_size": "8MB", "flash_freq": "80m"}}
        path = self.root / "flasher_args.json"
        path.write_text(json.dumps(flash))
        self.assertIn("flash_args", sv.artifact_paths(self.root, False))
        self.assertNotIn("flash_args", sv.artifact_paths(self.root, True))
        flash["flash_files"]["0x10000"] = "wrong.bin"
        path.write_text(json.dumps(flash))
        with self.assertRaisesRegex(fw.Problem, "Unexpected image layout"):
            sv.artifact_paths(self.root, False)

    def test_missing_sdk_environment_is_clear(self):
        with patch.dict(fw.os.environ, {}, clear=True):
            with self.assertRaisesRegex(fw.Problem, "Activate the pinned ESP-IDF"):
                sv.idf_command()


if __name__ == "__main__":
    unittest.main()
