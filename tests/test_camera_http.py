"""Run the real ESP32 stream, snapshot and session handlers on simulated frames."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SKETCH = ROOT / "esp32-cam-sta"
FAKES = ROOT / "tests" / "camera_http_host"
SDK_HEADERS = ("Arduino.h", "esp_http_server.h", "esp_camera.h", "esp_system.h",
               "esp_attr.h", "pgmspace.h", "lwip/sockets.h")


class CameraHttpTests(unittest.TestCase):
    def test_scenarios(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            # A copy, so that a developer's real secrets.h is never read.
            for source in (*SKETCH.glob("*.h"), SKETCH / "httpd_servers.cpp"):
                if source.name != "secrets.h":
                    shutil.copyfile(source, work / source.name)
            (work / "secrets.h").write_text("#define ACCESS_TOKEN TEST_TOKEN\n", encoding="ascii")
            (work / "lwip").mkdir()
            for name in SDK_HEADERS:
                (work / name).write_text('#include "mock_sdk.h"\n', encoding="ascii")
            binary = work / ("camera_http.exe" if os.name == "nt" else "camera_http")
            subprocess.run([
                os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                *(["-D_CRT_SECURE_NO_WARNINGS"] if os.name == "nt" else []),
                "-DCONFIG_IDF_TARGET_ESP32S3", '-DTEST_TOKEN="synthetic-key"',
                "-I", str(work), "-I", str(FAKES),
                str(work / "httpd_servers.cpp"), str(FAKES / "harness.cpp"), "-o", str(binary),
            ], check=True)
            names = subprocess.check_output([str(binary)], text=True, timeout=10).split()
            self.assertGreater(len(names), 10)
            for name in names:
                with self.subTest(scenario=name):
                    # The timeout turns an endless stream loop into a failure.
                    run = subprocess.run([str(binary), name], stderr=subprocess.PIPE,
                                         text=True, timeout=10)
                    self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
