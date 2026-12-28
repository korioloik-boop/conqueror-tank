"""Compile and test both ends of the ESP32-UNO link; check the generated files."""
import os
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
CXX = os.environ.get("CXX") or "c++"


@pytest.mark.parametrize("name", ["uno_link", "command_delivery"])
def test_uno_link(tmp_path, name):
    exe = tmp_path / (name + ".exe" if os.name == "nt" else name)
    codec = tmp_path / "uart_link_bp.o"
    flags = ["-Wall", "-Wextra", "-Werror"]
    subprocess.run([CXX, "-x", "c", *flags, "-c", "esp32-cam-sta/uart_link_bp.c", "-o", str(codec)],
                   cwd=ROOT, check=True)
    subprocess.run([CXX, "-std=c++17", *flags, f"tests/{name}.cpp", str(codec), "-o", str(exe)],
                   cwd=ROOT, check=True)
    subprocess.run([str(exe)], check=True, timeout=30)


def test_generated_protocol_is_current():
    subprocess.run([sys.executable, "tools/gen_protocol.py", "--check"], cwd=ROOT, check=True)
