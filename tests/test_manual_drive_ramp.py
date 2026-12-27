"""Compile the production open-loop manual PWM state machine; no hardware."""
import os
from pathlib import Path
import subprocess


def test_manual_drive_ramp(tmp_path):
    root = Path(__file__).resolve().parents[1]
    binary = tmp_path / ('manual_drive_ramp.exe' if os.name == 'nt' else 'manual_drive_ramp')
    subprocess.run([os.environ.get('CXX') or 'c++', '-std=c++17',
                    '-Wall', '-Wextra', '-Werror', 'tests/manual_drive_ramp.cpp',
                    '-o', str(binary)], cwd=root, check=True)
    subprocess.run([str(binary)], check=True, timeout=10)
