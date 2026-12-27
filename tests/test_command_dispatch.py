"""Compile the production dispatcher with injected time and ordinary wire service."""
import os
from pathlib import Path
import subprocess


def test_command_dispatch(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("dispatch.exe" if os.name == "nt" else "dispatch")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "tests/command_dispatch.cpp", "-o", str(exe)], cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)
