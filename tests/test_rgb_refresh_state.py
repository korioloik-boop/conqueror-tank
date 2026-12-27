"""Exercise the actual single-pixel deduplication cache with an ordinary host build."""
import os
from pathlib import Path
import subprocess


def test_rgb_refresh_state(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("rgb_refresh_state.exe" if os.name == "nt" else "rgb_refresh_state")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "tests/rgb_refresh_state.cpp", "-o", str(exe)], cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)
