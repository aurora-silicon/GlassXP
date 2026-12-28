#!/usr/bin/env python3
"""Reproducible NT5 guest lab archives with an explicit binary allowlist."""
import argparse
from hashlib import sha256
from pathlib import Path
import os
import tempfile
import zipfile

from media.pe_audit import parse_pe_bytes, check_pe_compatibility

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
BASE = ("GXPBUS.EXE", "GXPPNP.EXE", "GXPCTL.EXE", "GXP.SYS", "GXPSMC.EXE",
        "GXPINPUT.EXE", "GXPNET.EXE", "GXPWIFI.EXE", "GXPDISP.EXE", "GXPDRAW.EXE", "GXPPANEL.EXE")
GRAPHICS = ("GXPGPU.DLL", "G9XGL.DLL", "OPENGL32.DLL", "G9XD3D.DLL",
            "DDRAW.DLL", "D3D8.DLL", "D3D9.DLL",
            "GXPGPU.EXE", "GXPGLCHK.EXE", "GXPDDCHK.EXE")


def amd64_binary(source):
    """Only accept native NT 5.2 images from the separate AMD64 output tree."""
    if (source.parent.is_symlink() or source.is_symlink() or not source.is_file()
            or source.parent.resolve() != BUILD.resolve() / "x64"
            or not 0 < source.stat().st_size <= 16 << 20):
        raise ValueError(f"Missing or invalid AMD64 guest binary: {source.name}")
    data = source.read_bytes()
    pe = parse_pe_bytes(data, source.name, parse_abi=True)
    errors = [f.message for f in check_pe_compatibility(pe, "winxp_x64", source.suffix.lower())
              if f.severity == "error"]
    if errors or pe.timestamp or not pe.checksum_valid or not pe.entry_point_rva:
        raise ValueError(f"Invalid AMD64 NT 5.2 image {source.name}: {errors}")
    return data


def collect(graphics, *, amd64=False):
    if graphics and amd64:
        raise ValueError("the application-local graphics archive is Win32 only")
    folder = BUILD / "graphics" if graphics else BUILD
    files = {}
    for name in GRAPHICS if graphics else BASE:
        if amd64 and name in ("GXP.SYS", "GXPCTL.EXE"):
            files["GXP/" + name] = amd64_binary(BUILD / "x64" / name)
            continue
        source = folder / name
        if (source.is_symlink() or not source.is_file() or not source.resolve().is_relative_to(
                BUILD.resolve()) or not 0 < source.stat().st_size <= 16 << 20):
            raise ValueError(f"Missing or invalid guest binary: {name}")
        data = source.read_bytes()
        pe = parse_pe_bytes(data, name)
        errors = [f.message for f in check_pe_compatibility(pe, "win2000", source.suffix.lower())
                  if f.severity == "error"]
        if errors or pe.timestamp or (name.endswith(".SYS") and not pe.checksum_valid):
            raise ValueError(f"Invalid NT5 image {name}, timestamp={pe.timestamp}: {errors}")
        files["GXP/" + ("RENDER/" if graphics else "") + name] = data
    if not graphics and not amd64:
        script = (ROOT / "tools/lab/SMOKE.CMD").read_text(encoding="ascii")
        files["GXP/SMOKE.CMD"] = script.replace("\n", "\r\n").encode("ascii")
    notes = ("Application-local graphics experiment. Use only in a separate disposable game "
             "or test folder. Never copy over system libraries. Requires the matching GlassXP "
             "bridge and AGX firmware." if graphics else
             "GlassXP experimental guest tools for Windows 2000 Pro SP4 and XP Pro SP3 x86. "
             "Run GXPBUS and GXPPNP for inventory. As administrator on a disposable disk, "
             "run GXPCTL probe for a temporary bridge test. See tools/lab/README.md before "
             "loading a driver. No startup changes are necessary.")
    if amd64:
        files["GXP/GXPBUS64.EXE"] = amd64_binary(BUILD / "x64/GXPBUS64.EXE")
        for name, inf in (("gxpnet", "network/gxpnet.inf"),
                          ("gxpvbe", "display/gxpvbe_x64.inf")):
            base = "GXP/DRIVERS/" + name
            files[base + ".sys"] = amd64_binary(BUILD / "x64" / (name + ".sys"))
            staged = BUILD / "x64" / (name + ".inf")
            original = (ROOT / "drivers" / inf).read_text(encoding="ascii")
            expected = original.replace("\n", "\r\n").encode("ascii")
            if staged.is_symlink() or staged.read_bytes() != expected:
                raise ValueError(f"Unexpected AMD64 INF for {name}")
            files[base + ".inf"] = expected
        notes = ("GlassXP for Windows XP Professional x64 Edition SP2 only. "
                 "GXP.SYS, GXPCTL.EXE and GXPBUS64.EXE are native AMD64. "
                 "DRIVERS contains optional network and VBE miniports for manual tests. "
                 "Keep the original VGA recovery image. Companion Win32 applications "
                 "require WOW64. Use GXPCTL probe only on a disposable offline lab disk. "
                 "Never mix drivers from the i386 package. See docs/xp64.md for test status.")
    files["README.TXT"] = (notes + "\r\n").encode("ascii")
    files["SHA256.TXT"] = "".join(f"{sha256(data).hexdigest()}  {name}\r\n"
                                  for name, data in sorted(files.items())).encode("ascii")
    return files


def verify(path, files):
    with zipfile.ZipFile(path) as z:
        if z.namelist() != sorted(files):
            raise ValueError("Unexpected, duplicate or missing guest files")
        for entry in z.infolist():
            expected = files[entry.filename]
            if entry.file_size != len(expected) or z.read(entry) != expected:
                raise ValueError(f"Readback failed for {entry.filename}")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--graphics", action="store_true")
    mode.add_argument("--amd64", action="store_true", help="XP Professional x64 SP2")
    cli.add_argument("--verify", action="store_true", help="Compare archive against this build")
    args = cli.parse_args()
    files = collect(args.graphics, amd64=args.amd64)
    path = BUILD / ("GlassXP-x64.zip" if args.amd64 else
                    "GlassXP-graphics.zip" if args.graphics else "GlassXP.zip")
    if not args.verify:
        with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
            archive = Path(tmp) / path.name
            with zipfile.ZipFile(archive, "x") as z:
                for name, data in sorted(files.items()):
                    entry = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
                    entry.create_system = 0
                    entry.external_attr = 0x20
                    z.writestr(entry, data)
            verify(archive, files)
            os.replace(archive, path)
    verify(path, files)
    print(sha256(path.read_bytes()).hexdigest(), path.name)


if __name__ == "__main__":
    main()
