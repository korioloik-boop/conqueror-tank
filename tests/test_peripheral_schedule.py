"""Host tests for the actual scheduler and healthy staged IMU configuration."""
import os
from pathlib import Path
import subprocess


def test_peripheral_schedule(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("peripheral_schedule.exe" if os.name == "nt" else "peripheral_schedule")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "-Itests/peripheral_fakes", "tests/peripheral_schedule.cpp",
         "ConquerorCar_Driver_20220311/MPU6050_getdata.cpp", "-o", str(exe)],
        cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)
