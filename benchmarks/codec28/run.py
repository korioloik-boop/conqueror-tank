#!/usr/bin/env python3
"""Build standalone data-only codecs; optional ATmega328P CPU simulation.

No board connection, firmware replacement, command dispatch, or flash/upload.
Generated Bitproto sources are already included. See README.md for regeneration.
"""
import argparse
import os
from pathlib import Path
import platform
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent
NAMES = {1: "arduinojson", 2: "bitproto", 3: "fixed"}


def run(args, *, capture=False, env=None):
    cmd = [str(x) for x in args]
    p = subprocess.run(cmd, check=True, stdout=subprocess.PIPE if capture else None,
                       text=True, env=env)
    if capture:
        return p.stdout


def digest(text):
    return next(line.split("=", 1)[1] for line in text.splitlines()
                if line.startswith("wire_digest="))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--avr-bin", type=Path, help="directory containing pinned avr-g++/avr-gcc")
    parser.add_argument("--simavr-include", type=Path, help="contains simavr/sim_avr.h")
    parser.add_argument("--simavr-lib", type=Path, help="contains libsimavr.so")
    parser.add_argument("--rounds", type=int, default=None,
                        help="round trips per shape; default 30000 host, 2048 with AVR")
    parser.add_argument("--output", type=Path, help="optional directory for textual measurement output")
    a = parser.parse_args()
    rounds = a.rounds if a.rounds is not None else (2048 if a.avr_bin else 30000)
    if not 1 <= rounds <= 65534:
        parser.error("--rounds must be between 1 and 65534")
    if a.avr_bin and (not a.simavr_include or not a.simavr_lib):
        parser.error("AVR cycle/stack comparison additionally requires simavr include and library paths")
    if a.output:
        a.output.mkdir(parents=True, exist_ok=True)

    def report(name, text):
        print(f"\n=== {name} ===\n{text.rstrip()}", flush=True)
        if a.output:
            (a.output / (name + ".txt")).write_text(text, encoding="utf-8")

    cc, cxx = os.environ.get("CC", "cc"), os.environ.get("CXX", "c++")
    suffix = ".exe" if os.name == "nt" else ""
    report("host_metadata", f"{platform.platform()}\n{run([cxx,'--version'],capture=True)}rounds={rounds}\n")
    with tempfile.TemporaryDirectory(prefix="codec28-") as directory:
        d = Path(directory)
        common = [ROOT / "codec.cpp", ROOT / "benchmark.cpp"]
        generated = ROOT / "generated" / "records_bp.c"
        obj = d / "generated.o"
        run([cc, "-std=c99", "-O2", "-c", generated, "-o", obj])
        host_hashes = {}
        for mode, name in NAMES.items():
            exe = d / ("host_" + name + suffix)
            run([cxx, "-std=c++17", "-O2", f"-DCODEC={mode}", f"-DROUNDS={rounds}",
                 *common, obj, "-o", exe])
            output = run([exe], capture=True)
            host_hashes[name] = digest(output)
            report("host_" + name, output)
        if not a.avr_bin:
            return

        avr = a.avr_bin.expanduser().resolve()
        gcc, gxx = avr / ("avr-gcc" + suffix), avr / ("avr-g++" + suffix)
        version = run([gcc, "--version"], capture=True)
        if "7.3.0" not in version.splitlines()[0]:
            raise RuntimeError("Use gcc 7.3.0 from pinned Arduino AVR core 1.8.6")
        pkg = a.simavr_lib / "pkgconfig" / "simavr.pc"
        sim_version = next((line.split(":",1)[1].strip()
                            for line in pkg.read_text().splitlines() if line.startswith("Version:")), "unknown") if pkg.exists() else "unknown"
        report("avr_metadata", f"{version}target=ATmega328P, 16 MHz CPU model\nrounds={rounds}\n"
               f"simavr version={sim_version}\n"
               "Pinned profile: Arduino AVR 1.8.6's 7.3.0-atmel3.6.1-arduino7\n"
               "Generator: Bitproto 1.3.3, upstream ec51a5bee47532e793777cdefa9236502cd0c4e5; optimized C little-endian\n")
        flags = ["-mmcu=atmega328p", "-Os", "-flto", "-ffunction-sections",
                 "-fdata-sections", "-mcall-prologues"]
        avr_obj = d / "avr_generated.o"
        run([gcc, *flags, "-std=gnu11", "-c", generated, "-o", avr_obj])
        runner = d / ("simulate" + suffix)
        si, sl = a.simavr_include.resolve(), a.simavr_lib.resolve()
        run([cc, "-std=c99", "-O2", "-Wall", "-Wextra", f"-I{si}",
             ROOT/"simulate.c", f"-L{sl}", f"-Wl,-rpath,{sl}", "-lsimavr", "-o", runner])
        sizes = ["codec,flash_B,static_sram_B,text_B,data_B,bss_B"]
        env = {**os.environ, "LD_LIBRARY_PATH": str(sl) + os.pathsep + os.environ.get("LD_LIBRARY_PATH", "")}
        for mode, name in NAMES.items():
            elf = d / ("avr_" + name + ".elf")
            run([gxx, *flags, "-std=gnu++11", "-fno-exceptions", "-fno-threadsafe-statics",
                 f"-DCODEC={mode}", f"-DROUNDS={rounds}", *common, avr_obj,
                 "-Wl,--gc-sections,--relax,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free",
                 "-o", elf])
            size = run([avr/("avr-size"+suffix), elf], capture=True)
            text, initialized, bss = map(int,size.splitlines()[-1].split()[:3])
            sizes.append(f"{name},{text+initialized},{initialized+bss},{text},{initialized},{bss}")
            symbols = run([avr/("avr-nm"+suffix), elf], capture=True)
            allocator_names = {"malloc","calloc","realloc","free","__wrap_malloc","__wrap_calloc",
                               "__wrap_realloc","__wrap_free"}
            included = sorted({line.split()[-1] for line in symbols.splitlines()
                               if line.split() and line.split()[-1] in allocator_names})
            output = run([runner, elf, rounds], capture=True, env=env)
            if digest(output) != host_hashes[name]:
                raise RuntimeError(f"{name}: host/AVR encoded bytes differ")
            if "heap_calls=0" not in output:
                raise RuntimeError(f"{name}: unexpected heap activity")
            output += "linked_allocator_symbols=" + (",".join(included) if included else "none") + "\n"
            output += "host_avr_wire_digest=match\n"
            report("avr_"+name, output)
        report("avr_sizes", "\n".join(sizes)+"\n")


if __name__ == "__main__":
    main()
