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
    # The 2019 amalgamation unconditionally defines both Microsoft __int64
    # and C++11 long long traits on Windows, where they are the same type.
    # For this host-only test, disable duplicate alias specializations in
    # a temporary copy. Numeric parser and bundled production header stay
    # unchanged. The test explicitly uses the AVR's float/non-long-long mode.
    header = (root / "ConquerorCar_Driver_20220311" / "ArduinoJson-v6.11.1.h").read_text()
    if os.name == "nt":
        old = "#if defined(_MSC_VER)\n#define ARDUINOJSON_HAS_INT64 1"
        assert header.count(old) == 1
        header = header.replace(old, "#if defined(_MSC_VER) && __cplusplus < 201103L\n#define ARDUINOJSON_HAS_INT64 1")
    (tmp_path / "ArduinoJson-v6.11.1.h").write_text(header)
    subprocess.run(
        [os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "-I", str(tmp_path), "tests/manual_wire_numbers.cpp", "-o", str(exe)], cwd=root, check=True
    )
    subprocess.run([str(exe)], check=True, timeout=15)
