"""Compile and test both ends of the ESP32-UNO link; check the generated files."""
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
CXX = os.environ.get("CXX") or "c++"


def test_uno_link(tmp_path):
    exe = tmp_path / ("uno_link.exe" if os.name == "nt" else "uno_link")
    codec = tmp_path / "uart_link_bp.o"
    flags = ["-Wall", "-Wextra", "-Werror"]
    subprocess.run([CXX, "-x", "c", *flags, "-c", "esp32-cam-sta/uart_link_bp.c", "-o", str(codec)],
                   cwd=ROOT, check=True)
    subprocess.run([CXX, "-std=c++17", *flags, "tests/uno_link.cpp", str(codec), "-o", str(exe)],
                   cwd=ROOT, check=True)
    subprocess.run([str(exe)], check=True, timeout=30)


def test_generated_protocol_is_current():
    subprocess.run([sys.executable, "tools/gen_protocol.py", "--check"], cwd=ROOT, check=True)
