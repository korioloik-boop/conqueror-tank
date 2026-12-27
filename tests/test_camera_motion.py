"""Compile the same fixed-point pan/tilt state machine used by the UNO."""
import os
from pathlib import Path
import subprocess


def test_camera_motion(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("camera_motion.exe" if os.name == "nt" else "camera_motion")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "tests/camera_motion.cpp", "-o", str(exe)], cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)
