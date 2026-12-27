"""Host tests for the actual optional manual steering/heading state."""
import os
from pathlib import Path
import subprocess


def test_heading_assist(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("heading_assist.exe" if os.name == "nt" else "heading_assist")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "tests/heading_assist.cpp", "-o", str(exe)], cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)
