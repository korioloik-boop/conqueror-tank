"""Exercise the UNO's independent RGB request and timer with a host clock."""
import os
from pathlib import Path
import subprocess


def test_lighting_state(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("lighting_state.exe" if os.name == "nt" else "lighting_state")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "tests/lighting_state.cpp", "-o", str(exe)], cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)
