"""Stage a private J516c radio overlay and compile its ARM64 COFF library."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from backend import backend_args

LIMIT = 3 * 1024 * 1024
ROLES = ("firmware", "nvram", "signature", "clm", "txcap", "calibration_msf")
CSM_FILES = ("AuroraCsm.inf", "AuroraCsmBios.c", "AuroraCsmDevices.c",
             "AuroraCsmMachine.h", "AuroraCsmUefiHost.c")


def package(source, out, overlay):
    raw = (source / "manifest.json").read_bytes()
    manifest = json.loads(raw)
    if (manifest["machine"] != dict(target="J516c", compatible="apple,j516c",
                                    board_type="apple,jura") or
            manifest["pci"]["wifi"] != "14e4:4434"):
        raise ValueError("expected a J516c wireless manifest")
    parts = [raw]
    for role in ROLES:
        entry, = [e for e in manifest["files"] if e["role"] == "wifi_" + role]
        name = entry["source_name"]
        file = source / name
        if (Path(name).name != name or not file.is_file() or file.is_symlink()
                or not 0 < file.stat().st_size < LIMIT):
            raise ValueError("invalid wireless input for " + role)
        data = file.read_bytes()
        if sha256(data).hexdigest() != entry["sha256"]:
            raise ValueError("wireless input digest mismatch for " + role)
        parts.append(data)
    parts.append(os.urandom(4096))
    image = struct.pack("<8I", *map(len, parts)) + b"".join(parts)
    if len(image) >= LIMIT:
        raise ValueError("oversized wireless package")
    (out / "j516wifi.bin").write_bytes(image)
    (overlay / "G9Image.h").write_text(
        f'#define G9_IMAGE_BYTES {len(image)}u\n'
        f'#define G9_IMAGE_SHA "{sha256(image).hexdigest()}"\n')


def build(args):
    out = args.out.resolve()
    if any(out.is_relative_to(d.resolve()) for d in
           (HERE.parents[1], args.glass, args.csm, args.firmware) if d is not None):
        raise ValueError("choose a new private output directory outside the inputs")
    out.mkdir(mode=0o700)
    overlay = out / "overlay"
    overlay.mkdir()
    for name in ("G9Radio.inc", "G9WebIo.h", "radio.h"):
        shutil.copyfile(HERE / name, overlay / name)
    if args.csm:
        for name in CSM_FILES:
            shutil.copyfile(args.csm / name, overlay / name)
        # Apply to the copies only. A generic Mu checkout lacks the volatile boot hooks.
        subprocess.run(["git", "apply", str(HERE / "csm.patch")], cwd=overlay, check=True)
        # Older lab exports initialized frame capture for the first 45 seconds.
        # Never start a wireless-capable build with automatic uploads enabled.
        host = overlay / "AuroraCsmUefiHost.c"
        text = host.read_text().replace("STATIC BOOLEAN CaptureOff = FALSE;",
                                        "STATIC BOOLEAN CaptureOff = TRUE;")
        if text.count("STATIC BOOLEAN CaptureOff = TRUE;") != 1:
            raise ValueError("unexpected capture policy in CSM")
        host.write_text(text)
        # Keep the host SMC session and thermal timer through a guest reboot.
        subprocess.run(["git", "apply", HERE.parent / "restart-power.patch"], cwd=overlay, check=True)
        if "G9Startup(H);" not in (overlay / "AuroraCsmUefiHost.c").read_text():
            raise ValueError("radio patch did not apply in the output directory")
    control = HERE / "control" / "g9_control.c"
    if args.autojoin:
        staged = out / "autojoin"
        subprocess.run([sys.executable, "-B", HERE.parent / "autojoin" / "prepare.py",
                        overlay, control, staged], check=True)
        for name in ("G9Radio.inc", "AuroraCsmUefiHost.c"):
            shutil.copyfile(staged / name, overlay / name)
        control = staged / "g9_control.c"

    port = out / "port"
    shutil.copytree(HERE / "port", port)
    subprocess.run([sys.executable, "-B", port / "build_port.py"], cwd=port, check=True,
                   env=dict(os.environ, GLASS_ROOT=str(args.glass.resolve())))
    package(args.firmware, out, overlay)
    flags = [os.environ.get("CLANG", "clang"), "-target", "aarch64-windows-msvc",
             "-O2", "-fshort-wchar", "-ffreestanding", "-fno-builtin",
             "-fno-stack-protector", "-mno-stack-arg-probe", "-ffunction-sections",
             "-fdata-sections"]
    for directory in (port / "include/freestanding", port / "include", overlay, HERE / "control"):
        flags.extend(["-I", directory])
    objects = []
    for source, obj in ((HERE / "adapter.c", "adapter.obj"), (control, "control.obj")):
        subprocess.run([*flags, "-c", source, "-o", out / obj], check=True)
        objects.append(out / obj)
    objects.extend(sorted((port / "build").glob("*.obj")))
    subprocess.run([os.environ.get("LLVM_AR", "llvm-ar"), "rcs",
                    overlay / "G9Wifi.lib", *objects], check=True)
    files = [out / "j516wifi.bin", *sorted(f for f in overlay.rglob("*") if f.is_file())]
    (out / "evidence.sha256").write_text("".join(
        f"{sha256(f.read_bytes()).hexdigest()}  {f.relative_to(out)}\n" for f in files))
    print("Private overlay ready. Keep the entire output directory local.")


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("glass", "firmware", "out"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--csm", type=Path, help="stage the volatile CSM hooks as well")
    parser.add_argument("--autojoin", action="store_true")
    args = backend_args(parser, "radio", "bcm4388-j516c")
    if args.autojoin and not args.csm:
        parser.error("--autojoin requires --csm")
    build(args)
