"""Opt-in, native ESP-IDF build of the existing S3 sketch; no device operations."""
import json
import os
from pathlib import Path
import secrets
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone

import firmware as fw

# Exactly the IDF revision recorded in Arduino-ESP32 3.2.1's packaged
# esp32-arduino-libs-idf-release_v5.4-858a988d-v1.zip/versions.txt.
IDF_REV = "858a988d6eb90f54661abe282c523879c6ad0116"
COMPONENT_MANAGER = "2.5.3"
PROFILE = "systemview-s3"
PROJECT = "conqueror-systemview"
TEMPLATE = fw.ROOT / "diagnostics/systemview"
REQUIRED_CONFIG = {
    "CONFIG_IDF_TARGET": '"esp32s3"',
    "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ": "240",
    "CONFIG_ESPTOOLPY_FLASHSIZE": '"8MB"',
    "CONFIG_ESPTOOLPY_FLASHMODE_QIO": "y",
    "CONFIG_ESPTOOLPY_FLASHFREQ_80M": "y",
    "CONFIG_PARTITION_TABLE_CUSTOM": "y",
    "CONFIG_SPIRAM": "y",
    "CONFIG_SPIRAM_MODE_OCT": "y",
    "CONFIG_SPIRAM_SPEED_80M": "y",
    "CONFIG_AUTOSTART_ARDUINO": "y",
    "CONFIG_FREERTOS_HZ": "1000",
    "CONFIG_HTTPD_WS_SUPPORT": "y",
    "CONFIG_FREERTOS_USE_TRACE_FACILITY": "y",
    "CONFIG_APPTRACE_ENABLE": "y",
    "CONFIG_APPTRACE_DEST_JTAG": "y",
    "CONFIG_APPTRACE_DEST_TRAX": "y",
    "CONFIG_APPTRACE_SV_ENABLE": "y",
    "CONFIG_APPTRACE_SV_DEST_JTAG": "y",
    "CONFIG_APPTRACE_SV_EVT_TASK_START_EXEC_ENABLE": "y",
    "CONFIG_APPTRACE_SV_TS_SOURCE_ESP_TIMER": "y",
    "CONFIG_APPTRACE_SV_BUF_WAIT_TMO": "500",
    "CONFIG_APPTRACE_SV_MAX_TASKS": "64",
    "CONFIG_APPTRACE_SV_EVT_ISR_ENTER_ENABLE": "y",
}
FORBIDDEN_CONFIG = {"CONFIG_FREERTOS_UNICORE", "CONFIG_FREERTOS_SMP", "CONFIG_PM_ENABLE",
                    "CONFIG_APPTRACE_DEST_UART", "CONFIG_APPTRACE_DEST_USB_CDC"}
TRACE_HOOKS = {"SEGGER_SYSVIEW_OnTaskStartExec", "SEGGER_SYSVIEW_RecordEnterISR"}
TRACE_SYMBOLS = TRACE_HOOKS | {"SEGGER_SYSVIEW_Conf", "esp_apptrace_init"}


def idf_command():
    """Use the activated SDK's own Python even when launched via Windows py -3."""
    if not os.environ.get("IDF_PATH") or not os.environ.get("IDF_PYTHON_ENV_PATH"):
        raise fw.Problem("Activate the pinned ESP-IDF environment first; see SYSTEMVIEW.md.")
    idf = Path(os.environ["IDF_PATH"]).resolve()
    venv = Path(os.environ["IDF_PYTHON_ENV_PATH"])
    python = venv / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
    driver = idf / "tools/idf.py"
    if not python.is_file() or not driver.is_file():
        raise fw.Problem("ESP-IDF or its Python environment is incomplete; see SYSTEMVIEW.md.")
    rev = fw.run(["git", "-C", idf, "rev-parse", "HEAD"], capture=True)
    if rev != IDF_REV:
        raise fw.Problem(f"Expected ESP-IDF {IDF_REV}, found {rev}; see SYSTEMVIEW.md.")
    if fw.run(["git", "-C", idf, "status", "--porcelain", "--untracked-files=no"], capture=True):
        raise fw.Problem("Pinned ESP-IDF checkout has tracked modifications or mismatched submodules.")
    manager = fw.run([python, "-c", "from importlib.metadata import version; print(version('idf-component-manager'))"],
                     capture=True)
    if manager != COMPONENT_MANAGER:
        raise fw.Problem(f"Expected IDF Component Manager {COMPONENT_MANAGER}, found {manager}; see SYSTEMVIEW.md.")
    return [python, driver]


def stage(project, dummy):
    """Copy only the known sketch source files; never copy a real header in dummy mode."""
    main = project / "main"
    main.mkdir(parents=True)
    for rel in ("CMakeLists.txt", "sdkconfig.defaults", "partitions.csv", "dependencies.lock",
                "main/CMakeLists.txt", "main/idf_component.yml"):
        shutil.copyfile(TEMPLATE / rel, project / rel)
    sketch = fw.ROOT / fw.TARGETS["s3"]["sketch"]
    if not (sketch / f"{sketch.name}.ino").is_file():
        raise fw.Problem("Expected ESP32 sketch source is missing.")
    for source in sorted(sketch.iterdir()):
        if source.name in ("secrets.h", "secrets.example.h"):
            continue
        if source.is_file() and source.suffix in (".ino", ".cpp", ".c", ".h", ".hpp"):
            if source.suffix == ".ino" and source.name != f"{sketch.name}.ino":
                raise fw.Problem("Additional sketch tabs need an explicit C++ staging entry.")
            name = "sketch.cpp" if source.suffix == ".ino" else source.name
            shutil.copyfile(source, main / name)
    if dummy:
        header = (
            '#pragma once\n#define STA_SSID ""\n#define STA_PASS ""\n'
            '#define AP_SSID "systemview-compile-only"\n'
            f'#define AP_PASS "{secrets.token_hex(16)}"\n'
            f'#define ACCESS_TOKEN "{secrets.token_hex(16)}"\n'
        )
        (main / "secrets.h").write_text(header, encoding="utf-8")
    else:
        header = sketch / "secrets.h"
        template = (sketch / "secrets.example.h").read_text(encoding="utf-8").strip()
        if not header.is_file() or header.read_text(encoding="utf-8-sig").strip() == template:
            raise fw.Problem("Create local esp32-cam-sta/secrets.h or use --dummy; see BUILD.md.")
        shutil.copyfile(header, main / "secrets.h")


def config_values(path):
    return dict(line.split("=", 1) for line in path.read_text(encoding="utf-8").splitlines()
                if line.startswith("CONFIG_") and "=" in line)


def verify_config(path):
    values = config_values(path)
    wrong = [key for key, value in REQUIRED_CONFIG.items() if values.get(key) != value]
    wrong += [key for key in sorted(FORBIDDEN_CONFIG) if values.get(key) == "y"]
    if wrong:
        raise fw.Problem("SystemView resolved sdkconfig mismatch: " + ", ".join(wrong))


def symbols(output):
    return {line.split()[-1] for line in output.splitlines() if len(line.split()) >= 2}


def verify_link(build_dir):
    # Inspect the real, rebuilt FreeRTOS archive AND final, linked application.
    # A generated sdkconfig.h or an unused trace library is not sufficient proof.
    cache = (build_dir / "CMakeCache.txt").read_text(encoding="utf-8")
    nm_path = next((line.split("=", 1)[1] for line in cache.splitlines()
                    if line.startswith("CMAKE_NM:")), None)
    if not nm_path:
        raise fw.Problem("Unable to locate the SDK's nm executable for the link check.")
    kernel = build_dir / "esp-idf/freertos/libfreertos.a"
    elf = build_dir / f"{PROJECT}.elf"
    refs = symbols(fw.run([nm_path, "-u", kernel], capture=True))
    defined = symbols(fw.run([nm_path, "--defined-only", elf], capture=True))
    if not TRACE_HOOKS <= refs or not TRACE_SYMBOLS <= defined:
        raise fw.Problem("SystemView scheduler hooks or trace implementation missing from the built SDK/ELF.")
    return {"freertos_references": sorted(TRACE_HOOKS), "elf_definitions": sorted(TRACE_SYMBOLS)}


def compile_only(command, project, dummy):
    # Do not let a compiler error echo a source line containing a real password/token.
    print("Compiling the SDK and diagnostic sketch (first build also downloads components)...", flush=True)
    output = subprocess.run([str(x) for x in [*command, "-B", "out", "build"]], cwd=project,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            encoding="utf-8", errors="replace")
    if output.returncode:
        if dummy:
            # Disposable values are still redacted before giving useful build diagnostics.
            text = output.stdout
            for line in (project / "main/secrets.h").read_text(encoding="utf-8").splitlines():
                if '"' in line:
                    value = line.split('"', 2)[1]
                    if value:
                        text = text.replace(value, "[redacted]")
            print(text[-24000:], file=sys.stderr)
        raise fw.Problem(f"ESP-IDF build failed ({output.returncode}). "
                         "Use a dummy build for detailed diagnostics; see SYSTEMVIEW.md.")


def verify_lock(path):
    # Compare normalized text so a Windows checkout with CRLF is accepted,
    # but do not allow the component manager to silently resolve a new graph.
    if path.read_text(encoding="utf-8") != (TEMPLATE / "dependencies.lock").read_text(encoding="utf-8"):
        raise fw.Problem("Component lock changed during build; review dependencies before rebuilding.")


def artifact_paths(build_dir, dummy):
    # IDF's flash_args lists relative paths from the build directory. Copy only
    # the explicit image set; never copy the staged source, logs, or SDK tree.
    paths = [f"{PROJECT}.elf", f"{PROJECT}.map", f"{PROJECT}.bin",
             "bootloader/bootloader.bin", "partition_table/partition-table.bin"]
    flash = json.loads((build_dir / "flasher_args.json").read_text(encoding="utf-8"))
    expected = {"0x0": "bootloader/bootloader.bin", "0x8000": "partition_table/partition-table.bin",
                "0xe000": "ota_data_initial.bin", "0x10000": f"{PROJECT}.bin"}
    if flash.get("flash_files") != expected or flash.get("flash_settings") != {
            "flash_mode": "dio", "flash_size": "8MB", "flash_freq": "80m"}:
        raise fw.Problem("Unexpected image layout or flash settings in ESP-IDF flash manifest.")
    paths.append("ota_data_initial.bin")
    if not dummy:
        paths += ["flash_args", "flasher_args.json"]
    return paths


def build(dest, dummy):
    command = idf_command()
    commit, dirty = fw.source_version()
    with tempfile.TemporaryDirectory(prefix="cqsv-") as temporary:
        project = Path(temporary) / "project"
        stage(project, dummy)
        compile_only(command, project, dummy)
        output = project / "out"
        verify_config(project / "sdkconfig")
        verify_lock(project / "dependencies.lock")
        evidence = verify_link(output)
        files = [(output / rel, rel) for rel in artifact_paths(output, dummy)]
        files += [(project / "sdkconfig", "sdkconfig"), (project / "dependencies.lock", "dependencies.lock")]
        work = dest / PROFILE
        if work.is_symlink():
            raise fw.Problem("Refusing symlinked diagnostic output directory.")
        work.mkdir(parents=True, exist_ok=True)
        mode = "compile-only" if dummy else "local"
        date = datetime.now(timezone.utc)
        release = Path(tempfile.mkdtemp(dir=work, prefix=f"{commit[:12]}-{mode}-{date:%Y%m%dT%H%M%SZ}-"))
        try:
            hashes = {}
            for source, rel in files:
                target = release / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, target)
                hashes[rel] = fw.digest(target)
            manifest = {"schema": 1, "target": PROFILE, "mode": mode, "source_commit": commit,
                        "tracked_changes": dirty, "built_utc": date.isoformat(), "idf_commit": IDF_REV,
                        "arduino": "3.2.1", "esp32_camera": "2.0.15", "component_manager": COMPONENT_MANAGER,
                        "trace_evidence": evidence,
                        "sha256": hashes}
            (release / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        except BaseException:
            shutil.rmtree(release)
            raise
        print(f"Built {PROFILE} ({mode}); verified compiled trace hooks and ELF: {release}", flush=True)
