"""Host tests for the actual UNO manual mixer and ESP admission contract."""
import os
from pathlib import Path
import subprocess


def test_manual_motion_intent(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("motion_intent.exe" if os.name == "nt" else "motion_intent")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "tests/manual_motion_intent.cpp", "-o", str(exe)], cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)


def test_manual_wire_numbers(tmp_path):
    root = Path(__file__).resolve().parents[1]
    exe = tmp_path / ("wire_numbers.exe" if os.name == "nt" else "wire_numbers")
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "tests/manual_wire_numbers.cpp", "-o", str(exe)], cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)
