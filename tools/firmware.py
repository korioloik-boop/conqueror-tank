#!/usr/bin/env python3
"""Portable Arduino build entry point. Python 3.11+; no shell or third-party modules."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets as random_secrets
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[1]
CONFIG = json.loads((ROOT / "tools/firmware.json").read_text(encoding="utf-8"))
TARGETS = CONFIG["targets"]
CLI = os.environ.get("ARDUINO_CLI") or "arduino-cli"
MARKER = ".conqueror-firmware-output-v1"
HELP = """Examples (from repository root, prefix Windows commands with py -3):
  python3 tools/firmware.py setup s3
  python3 tools/firmware.py build s3 --dummy   # compile only, no local secrets used
  python3 tools/firmware.py build s3           # real local credentials
  python3 tools/firmware.py ports
  python3 tools/firmware.py upload s3 --port COM5
  make build TARGET=s3 DUMMY=1
  make systemview DUMMY=1                    # optional pinned ESP-IDF SDK; see SYSTEMVIEW.md
All platforms use tools/firmware.json. See BUILD.md for setup and commissioning."""


class Problem(Exception):
    pass


def run(argv, *, capture=False, cwd=ROOT, timeout=None):
    result = subprocess.run([str(x) for x in argv], cwd=cwd, check=True, timeout=timeout,
                            stdout=subprocess.PIPE if capture else None,
                            encoding="utf-8", errors="replace")
    return result.stdout.strip() if capture else None


def cli_json(*args):
    return json.loads(run([CLI, *args, "--json"], capture=True))


def require_cli():
    actual = cli_json("version").get("VersionString")
    if actual != CONFIG["cli"]:
        raise Problem(f"Expected Arduino CLI {CONFIG['cli']}, found {actual}. See BUILD.md.")


def core_for(board):
    return CONFIG["cores"][board["core"]]


def install(board):
    core = core_for(board)
    extra = ["--additional-urls", core["index"]] if "index" in core else []
    # Respect the operator's proxy, timeout and download cache.
    os.environ.setdefault("ARDUINO_NETWORK_CONNECTION_TIMEOUT", "15m")
    run([CLI, "core", "update-index", *extra])
    run([CLI, "core", "install", f"{core['id']}@{core['version']}", *extra])
    libs = [f"{k}@{v}" for k, v in core.get("libraries", {}).items()]
    if libs:
        run([CLI, "lib", "install", *libs])


def versions(board):
    core = core_for(board)
    platforms = cli_json("core", "list").get("platforms", [])
    present = {x["id"]: x.get("installed_version") or x.get("installed") for x in platforms}
    if present.get(core["id"]) != core["version"]:
        raise Problem(f"Install {core['id']}@{core['version']} with the setup target first.")
    expected = core.get("libraries", {})
    libs = {}
    if expected:
        for record in cli_json("lib", "list").get("installed_libraries", []):
            lib = record.get("library") or {}
            if lib.get("name") in expected:
                libs[lib["name"]] = lib.get("version")
        if libs != expected:
            raise Problem(f"Library versions differ from firmware.json. Run setup for {board['core']}.")
    return {"arduino_cli": CONFIG["cli"], "core": {core["id"]: core["version"]}, "libraries": libs}


def owned_root(output, *, create):
    # OUT is a parent, never a directory we delete. Only clean our marked child.
    parent = Path(output).expanduser().resolve()
    managed = parent / "conqueror-fw"
    marker = managed / MARKER
    if managed.is_symlink() or marker.is_symlink():
        raise Problem("Refusing to use a symlinked output tree.")
    if managed.exists():
        if not marker.is_file() or marker.read_text(encoding="utf-8") != str(ROOT):
            raise Problem(f"Output directory {managed} is not owned by this checkout.")
    elif create:
        managed.mkdir(parents=True)
        marker.write_text(str(ROOT), encoding="utf-8")
        (managed / ".gitignore").write_text("*\n", encoding="utf-8")
    return managed


def source_version():
    try:
        rev = run(["git", "rev-parse", "--verify", "HEAD"], capture=True)
        dirty = bool(run(["git", "status", "--porcelain", "--untracked-files=no"], capture=True))
        return rev, dirty
    except (OSError, subprocess.CalledProcessError):
        return "unversioned", None


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def filenames(board):
    return [f"{board['sketch']}.ino.{suffix}" for suffix in board["files"]]


def compile_board(name, board, dest, dummy):
    if dummy and board["core"] == "uno":
        raise Problem("--dummy is only for the ESP camera builds.")
    work = dest / name
    work.mkdir(parents=True, exist_ok=True)
    pointer = work / "latest.json"
    # A failed rebuild must never cause a later upload of a previous result.
    pointer.unlink(missing_ok=True)
    sketch = ROOT / board["sketch"]
    if board["core"] == "esp32" and not dummy:
        secrets = sketch / "secrets.h"
        template = (sketch / "secrets.example.h").read_text(encoding="utf-8").strip()
        if not secrets.is_file() or secrets.read_text(encoding="utf-8-sig").strip() == template:
            raise Problem("Create and edit local esp32-cam-sta/secrets.h first, or use --dummy to compile only.")
    installed = versions(board)
    commit, dirty = source_version()
    mode = "compile-only" if dummy else "local"
    with tempfile.TemporaryDirectory(prefix="conqueror-fw-") as tmp:
        tmp = Path(tmp)
        if dummy:
            # Exclude secrets.h before ever copying; never change the user's sketch.
            source = sketch
            sketch = tmp / source.name
            shutil.copytree(source, sketch, ignore=shutil.ignore_patterns("secrets.h"))
            # Exercise the real auth/network path in the linker. The public
            # template is intentionally blank and lets LTO discard that code.
            # Values are generated once, never logged, and this mode cannot upload.
            dummy_header = (
                '#pragma once\n#define STA_SSID ""\n#define STA_PASS ""\n'
                '#define AP_SSID "compile-only"\n'
                f'#define AP_PASS "{random_secrets.token_hex(16)}"\n'
                f'#define ACCESS_TOKEN "{random_secrets.token_hex(16)}"\n'
            )
            (sketch / "secrets.h").write_text(dummy_header, encoding="utf-8")
        build_dir = tmp / "output"
        args = [CLI, "compile", "--fqbn", board["fqbn"], "--build-path", build_dir]
        for prop in board.get("flags", []):
            args += ["--build-property", prop]
        run([*args, sketch])
        date = datetime.now(timezone.utc)
        release = Path(tempfile.mkdtemp(dir=work, prefix=f"{commit[:12]}-{mode}-{date:%Y%m%dT%H%M%SZ}-"))
        hashes = {}
        for filename in filenames(board):
            shutil.copyfile(build_dir / filename, release / filename)
            hashes[filename] = digest(release / filename)
        manifest = {"schema": 1, "target": name, "fqbn": board["fqbn"], "mode": mode,
                    "source_commit": commit, "tracked_changes": dirty,
                    "built_utc": date.isoformat(), "tools": installed,
                    "build_properties": board.get("flags", []), "sha256": hashes}
        (release / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        pointer.write_text(json.dumps(release.name), encoding="utf-8")
        print(f"Built {name} ({mode}): {release}", flush=True)


def latest(dest, name, board):
    work = dest / name
    pointer = work / "latest.json"
    if not pointer.is_file():
        raise Problem(f"No successful build selected for {name} in {dest}. Run build first.")
    version = json.loads(pointer.read_text(encoding="utf-8"))
    if not isinstance(version, str) or Path(version).name != version or version in ("", ".", ".."):
        raise Problem("Invalid build pointer; rebuild.")
    release = work / version
    if release.resolve().parent != work.resolve():
        raise Problem("Invalid artifact directory; rebuild.")
    manifest = json.loads((release / "manifest.json").read_text(encoding="utf-8"))
    if (manifest.get("schema"), manifest.get("target"), manifest.get("fqbn")) != (1, name, board["fqbn"]):
        raise Problem("Artifact target or profile mismatch; rebuild.")
    expected = filenames(board)
    if set(manifest.get("sha256", {})) != set(expected):
        raise Problem("Incomplete artifact manifest; rebuild.")
    for filename in expected:
        if digest(release / filename) != manifest["sha256"][filename]:
            raise Problem(f"Artifact verification failed for {filename}; rebuild.")
    return release, manifest


def upload(name, board, dest, port):
    if not port or not port.strip():
        raise Problem("Upload needs an explicit --port (Make: PORT=...). Use ports to list USB ports.")
    release, manifest = latest(dest, name, board)
    if manifest.get("mode") != "local":
        raise Problem("Refusing to upload a compile-only build. Build with local settings first.")
    if versions(board) != manifest["tools"]:
        raise Problem("Tool versions differ from the build. Repeat setup/build.")
    ports = [p.get("port", {}) for p in cli_json("board", "list").get("detected_ports", [])]
    if not any(p.get("address") == port and p.get("protocol") == "serial" for p in ports):
        raise Problem(f"Serial port {port} is not currently listed. Reconnect and use ports.")
    print(f"Uploading verified {name} build {release.name} to {port}", flush=True)
    run([CLI, "upload", "--fqbn", board["fqbn"], "--port", port, "--input-dir", release, ROOT / board["sketch"]])


def host_tests():
    run([sys.executable, "-m", "pytest", "-q"])
    run(["node", "tests/deck_state.js"])
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / ("leases.exe" if os.name == "nt" else "leases")
        run([os.environ.get("CXX") or "c++", "-std=c++11", "-Wall", "-Wextra", "-Werror",
             "tests/leases.cpp", "-o", binary])
        run([binary])


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=HELP, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", nargs="?", default="help", choices=[
        "help", "tool-version", "setup", "build", "ports", "upload", "test", "clean", "elf", "systemview"])
    parser.add_argument("target", nargs="?", choices=tuple(TARGETS))
    parser.add_argument("--out", default=os.environ.get("OUT") or str(ROOT / "build"))
    parser.add_argument("--port", default=os.environ.get("PORT"))
    parser.add_argument("--dummy", action="store_true", default=os.environ.get("DUMMY") == "1")
    a = parser.parse_args()
    cmd = a.command
    name = a.target or os.environ.get("TARGET") or None
    if cmd == "help":
        parser.print_help()
        return
    if cmd == "tool-version":
        print(CONFIG["cli"])
        return
    if cmd == "test":
        host_tests()
        return
    if cmd == "clean":
        owned = owned_root(a.out, create=False)
        if owned.exists():
            shutil.rmtree(owned)
        return
    if cmd == "systemview":
        if name not in (None, "s3") or a.port:
            raise Problem("SystemView is an S3-only build with no serial-port access. See SYSTEMVIEW.md.")
        if not a.dummy and os.environ.get("CI", "").lower() == "true":
            raise Problem("SystemView builds in CI require --dummy.")
        from systemview import build, fw as systemview_fw
        try:
            build(owned_root(a.out, create=True), a.dummy)
        except systemview_fw.Problem as exc:
            raise Problem(str(exc)) from exc
        return
    if cmd == "ports":
        require_cli()
        run([CLI, "board", "list"])
        return
    if name not in TARGETS:
        raise Problem("Select an explicit target: uno, s3 or wrover (Make: TARGET=...).")
    board = TARGETS[name]
    if cmd == "elf":  # simavr compatibility; no physical port is involved.
        if name != "uno":
            raise Problem("The simavr ELF is available only for uno.")
        release, _ = latest(owned_root(a.out, create=False), name, board)
        print(release / filenames(board)[1])
        return
    if cmd == "upload" and (a.dummy or os.environ.get("CI", "").lower() == "true"):
        raise Problem("Upload is disabled in CI or with dummy settings. No serial port was opened.")
    require_cli()
    if cmd == "setup":
        install(board)
    elif cmd == "build":
        compile_board(name, board, owned_root(a.out, create=True), a.dummy)
    elif cmd == "upload":
        upload(name, board, owned_root(a.out, create=False), a.port)


if __name__ == "__main__":
    try:
        main()
    except (Problem, OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f"firmware: {exc}", file=sys.stderr)
        if isinstance(exc, FileNotFoundError):
            print("Check the installed tools, PATH and local build files; see BUILD.md.", file=sys.stderr)
        if isinstance(exc, subprocess.CalledProcessError) and sys.argv[1:2] == ["setup"]:
            print("Download timeout? Retry setup (keep the cache); set ARDUINO_NETWORK_CONNECTION_TIMEOUT=15m.", file=sys.stderr)
        sys.exit(1)
