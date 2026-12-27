"""Run the device watchdog's actual state machine with a gated mutex/clock."""
import os
from pathlib import Path
import subprocess


def test_server_watchdog(tmp_path):
    root = Path(__file__).resolve().parents[1]
    windows = os.name == "nt"
    exe = tmp_path / ("watchdog.exe" if windows else "watchdog")
    command = [os.environ.get("CXX") or "c++", "-std=c++11", "-Wall", "-Wextra", "-Werror"]
    if not windows:
        command.append("-pthread")
    subprocess.run([*command, "tests/server_watchdog.cpp", "-o", str(exe)], cwd=root, check=True)
    subprocess.run([str(exe)], check=True, timeout=15)
