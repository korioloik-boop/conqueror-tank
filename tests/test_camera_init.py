"""Compile and execute the real camera initializer with both target profiles."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SKETCH = ROOT / "esp32-cam-sta"
FAKES = ROOT / "tests" / "camera_init_host"


class CameraInitTests(unittest.TestCase):
    def test_sensor_orientation_profiles(self):
        for target in ("ESP32S3", "ESP32"):
            with self.subTest(target=target), tempfile.TemporaryDirectory() as work:
                binary = Path(work) / ("camera.exe" if os.name == "nt" else "camera")
                subprocess.run([
                    os.environ.get("CXX") or "c++", "-std=c++11", "-Wall",
                    "-Wextra", "-Werror", f"-DCONFIG_IDF_TARGET_{target}",
                    "-I", str(FAKES), "-I", str(SKETCH), str(FAKES / "harness.cpp"),
                    str(SKETCH / "camera.cpp"), "-o", str(binary),
                ], check=True)
                subprocess.run([str(binary)], check=True)
