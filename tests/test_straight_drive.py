"""Real gyro driver, heading assist and ramp driving a simple chassis model."""
import os
from pathlib import Path
import subprocess


def test_straight_drive(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("straight_drive.exe" if os.name == "nt" else "straight_drive")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-O2", "-D_USE_MATH_DEFINES", "-Wall", "-Wextra", "-Werror",
         "-Itests/peripheral_fakes", "tests/straight_drive.cpp",
         "ConquerorCar_Driver_20220311/MPU6050_getdata.cpp", "-o", str(exe)],
        cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=60)
