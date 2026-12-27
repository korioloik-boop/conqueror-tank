"""Normal workflow / failure handling using a fake compiler. Never access a board."""
import contextlib
import importlib.util
import io
import json
import re
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("firmware_workflow", Path(__file__).parents[1] / "tools/firmware.py")
fw = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fw)


class Workflow(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="conqueror test with spaces ")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name) / "checkout with spaces"
        self.root.mkdir()
        self.target, self.board = "s3", fw.TARGETS["s3"]
        self.sketch = self.root / self.board["sketch"]
        self.sketch.mkdir()
        (self.sketch / "secrets.example.h").write_text("dummy\n")
        (self.sketch / "secrets.h").write_text("private\n")
        self.addCleanup(patch.stopall)
        patch.object(fw, "ROOT", self.root).start()
        patch.object(fw, "source_version", return_value=("0123456789abcdef", False)).start()
        patch.object(fw, "versions", return_value={"arduino_cli": "test-version"}).start()
        self.run = patch.object(fw, "run", side_effect=self.fake_run).start()
        self.dest = fw.owned_root(Path(tmp.name) / "artifacts", create=True)
        self.observed_creds = None
        self.uploaded = []

    def fake_run(self, argv, **_):
        if argv[1] == "compile":
            self.observed_creds = (Path(argv[-1]) / "secrets.h").read_text()
            build = Path(argv[argv.index("--build-path") + 1])
            build.mkdir()
            for filename in fw.filenames(self.board):
                (build / filename).write_bytes(b"fixture")
        elif argv[1] == "upload":
            self.uploaded.append(argv)
        else:
            self.fail(f"unexpected subprocess: {argv}")

    def build(self, dummy=False):
        with contextlib.redirect_stdout(io.StringIO()):
            fw.compile_board(self.target, self.board, self.dest, dummy)

    def upload(self, port):
        with contextlib.redirect_stdout(io.StringIO()):
            fw.upload(self.target, self.board, self.dest, port)

    def test_dummy_build_exercises_real_auth_without_overwriting_local_settings(self):
        self.build(dummy=True)
        # Do not echo even the temporary credentials in a failing CI assertion.
        for name in ("AP_PASS", "ACCESS_TOKEN"):
            self.assertTrue(bool(re.search(rf'^#define {name} "[0-9a-f]{{32}}"$', self.observed_creds, re.M)),
                            f"{name} must exercise the enabled Wi-Fi/auth path")
        previous = self.observed_creds
        self.build(dummy=True)
        self.assertTrue(previous != self.observed_creds, "each dummy build gets disposable values")
        self.assertEqual((self.sketch / "secrets.h").read_text(), "private\n")
        release, m = fw.latest(self.dest, self.target, self.board)
        self.assertEqual(m["mode"], "compile-only")
        self.assertNotIn("private", (release / "manifest.json").read_text())
        self.assertEqual(set(m["sha256"]), set(fw.filenames(self.board)))
        with self.assertRaisesRegex(fw.Problem, "compile-only"):
            self.upload("COM5")
        self.assertEqual(self.uploaded, [])

    def test_dummy_build_without_local_credentials(self):
        (self.sketch / "secrets.h").unlink()
        self.build(dummy=True)
        self.assertFalse((self.sketch / "secrets.h").exists())

    def test_failed_local_build_invalidates_previous_pointer(self):
        self.build()
        (self.sketch / "secrets.h").unlink()
        with self.assertRaisesRegex(fw.Problem, "secrets.h"):
            self.build()
        with self.assertRaisesRegex(fw.Problem, "No successful build"):
            self.upload("COM5")

    def test_port_required_listed_and_exact_artifact_selected(self):
        self.build()
        self.assertEqual(self.observed_creds, "private\n")
        with self.assertRaisesRegex(fw.Problem, "explicit"):
            self.upload("")
        with patch.object(fw, "cli_json", return_value={"detected_ports": [
                {"port": {"address": "COM5", "protocol": "serial"}}]}):
            with self.assertRaisesRegex(fw.Problem, "not currently listed"):
                self.upload("COM9")
            self.upload("COM5")  # intercepted by fake_run, no physical board
        self.assertEqual(len(self.uploaded), 1)
        self.assertEqual(self.uploaded[0][3], self.board["fqbn"])

    def test_changed_binary_not_uploaded(self):
        self.build()
        release, _ = fw.latest(self.dest, self.target, self.board)
        (release / fw.filenames(self.board)[0]).write_bytes(b"changed")
        with self.assertRaisesRegex(fw.Problem, "verification failed"):
            self.upload("COM5")
        self.assertEqual(self.uploaded, [])

    def test_refuse_unowned_clean_and_invalid_profile(self):
        parent = self.dest.parent / "other"
        (parent / "conqueror-fw").mkdir(parents=True)
        with self.assertRaisesRegex(fw.Problem, "not owned"):
            fw.owned_root(parent, create=False)
        self.build()
        release, manifest = fw.latest(self.dest, self.target, self.board)
        manifest["target"] = "wrover"
        (release / "manifest.json").write_text(json.dumps(manifest))
        with self.assertRaisesRegex(fw.Problem, "profile mismatch"):
            self.upload("COM5")

    def test_no_upload_in_ci_or_with_explicit_dummy_flag(self):
        for cli_args, env in [(["--dummy"], {}), ([], {"CI": "true"})]:
            with self.subTest(env=env, args=cli_args), patch.dict(fw.os.environ, env, clear=True), \
                    patch.object(fw.sys, "argv", ["firmware.py", "upload", "s3", "--port", "COM5", *cli_args]):
                with self.assertRaisesRegex(fw.Problem, "Upload is disabled"):
                    fw.main()
        self.run.assert_not_called()

    def test_unchanged_template_with_different_line_endings_is_not_deployable(self):
        (self.sketch / "secrets.h").write_bytes(b"dummy\r\n")
        with self.assertRaisesRegex(fw.Problem, "secrets.h"):
            self.build()
        self.run.assert_not_called()

    def test_setup_uses_exact_versions_and_never_uploads(self):
        with patch.object(fw, "run") as runner:
            fw.install(fw.TARGETS["uno"])
            calls = [c.args[0] for c in runner.call_args_list]
            core = fw.CONFIG["cores"]["uno"]
            self.assertIn(f"{core['id']}@{core['version']}", calls[1])
            self.assertEqual(calls[-1][3:], [f"{k}@{v}" for k, v in core["libraries"].items()])
            self.assertNotIn("IRremote", core["libraries"], "handheld IR dependency was removed")
            self.assertNotIn("upload", [c[1] for c in calls])
