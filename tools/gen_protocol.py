#!/usr/bin/env python3
"""Generate the UART codec of both firmwares from protocol/.

Arduino sketches cannot include files from outside their own folder, so each
sketch holds identical generated copies. Needs bitproto (requirements-dev.txt).
Use --check to only report copies that are out of date.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "protocol"
SKETCHES = [ROOT / "ConquerorCar_Driver_20220311", ROOT / "esp32-cam-sta"]
NOTICE = "// Generator: bitproto 1.3.3, BSD-3-Clause, see protocol/LICENSE-bitproto.txt\n"


def generate():
    """Return {file name: text} for one sketch."""
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([sys.executable, "-c", "from bitproto._main import run_bitproto; run_bitproto()",
                        "c", str(SOURCE / "uart_link.bitproto"), tmp, "-O", "--endian", "little", "-q"],
                       check=True)
        files = {p.name: NOTICE + p.read_text(encoding="utf-8").rstrip() + "\n"
                 for p in sorted(Path(tmp).iterdir())}
    files["uart_frame.h"] = (SOURCE / "uart_frame.h").read_text(encoding="utf-8")
    return files


def stale():
    return [sketch / name for name, text in generate().items() for sketch in SKETCHES
            if not (sketch / name).is_file() or (sketch / name).read_text(encoding="utf-8") != text]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    if parser.parse_args().check:
        old = stale()
        for path in old:
            print(f"out of date: {path.relative_to(ROOT)}")
        return bool(old)
    for name, text in generate().items():
        for sketch in SKETCHES:
            (sketch / name).write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
