# SPDX-License-Identifier: MIT
"""Create a deterministic, read-only NT 5 guest inventory ZIP with readback verification."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import stat
import struct
import tempfile
import zipfile

from devices import GUESTS, ROOT, require_live_identity, resolve, selection_args

DEFAULT_PROBE = ROOT / "build" / "GXPBUS.EXE"
INVENTORY_DOC = Path(__file__).with_name("INVENTORY.TXT")
MAX_PROBE_BYTES = 4 << 20
IMAGE_FILE_MACHINE_I386 = 0x014C
IMAGE_FILE_MACHINE_AMD64 = 0x8664
PE32_MAGIC = 0x010B
PE32_PLUS_MAGIC = 0x020B
IMAGE_SUBSYSTEM_WINDOWS_CUI = 3


def load_probe(probe_path, guests):
    try:
        st = probe_path.stat()
    except OSError as exc:
        raise ValueError(
            f"missing guest probe {probe_path}; run `make build/GXPBUS.EXE` first"
        ) from exc
    if not stat.S_ISREG(st.st_mode) or st.st_size < 64 or st.st_size > MAX_PROBE_BYTES:
        raise ValueError(f"invalid guest probe binary: {probe_path}")
    blob = probe_path.read_bytes()
    if not blob.startswith(b"MZ"):
        raise ValueError(f"guest probe is not a PE executable: {probe_path}")
    pe_off = struct.unpack_from("<I", blob, 0x3C)[0]
    if pe_off + 24 > len(blob) or blob[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise ValueError(f"guest probe has invalid PE header: {probe_path}")
    machine = struct.unpack_from("<H", blob, pe_off + 4)[0]
    opt_size = struct.unpack_from("<H", blob, pe_off + 20)[0]
    opt_off = pe_off + 24
    if opt_size < 70 or opt_off + opt_size > len(blob):
        raise ValueError(f"guest probe has truncated PE optional header: {probe_path}")
    magic = struct.unpack_from("<H", blob, opt_off)[0]
    os_major, os_minor = struct.unpack_from("<HH", blob, opt_off + 40)
    subsys_major, subsys_minor = struct.unpack_from("<HH", blob, opt_off + 48)
    subsystem = struct.unpack_from("<H", blob, opt_off + 68)[0]
    if subsystem != IMAGE_SUBSYSTEM_WINDOWS_CUI:
        raise ValueError(
            f"guest probe must be a console executable (subsystem=3, got {subsystem}): {probe_path}"
        )

    guest_arches = {GUESTS[g]["arch"] for g in guests}
    min_nt = min((GUESTS[g]["major"], GUESTS[g]["minor"]) for g in guests)

    if machine == IMAGE_FILE_MACHINE_I386:
        if magic != PE32_MAGIC:
            raise ValueError(
                f"x86 guest probe must be PE32 (magic 0x010b, got 0x{magic:04x}): {probe_path}"
            )
        if not (4, 0) <= (subsys_major, subsys_minor) <= min_nt:
            raise ValueError(
                f"x86 guest probe subsystem {subsys_major}.{subsys_minor} incompatible with "
                f"target NT {min_nt[0]}.{min_nt[1]}: {probe_path}"
            )
        if (os_major, os_minor) > min_nt:
            raise ValueError(
                f"x86 guest probe OS version {os_major}.{os_minor} exceeds "
                f"target NT {min_nt[0]}.{min_nt[1]}: {probe_path}"
            )
        execution_modes = {
            g: ("wow64-x86" if GUESTS[g]["arch"] == "amd64" else "native-x86")
            for g in guests
        }
        meta = {
            "filename": "GXP/GXPBUS.EXE",
            "machine": "i386",
            "arch": "x86",
            "format": "PE32",
            "os_version": f"{os_major}.{os_minor}",
            "subsystem_version": f"{subsys_major}.{subsys_minor}",
            "execution_modes": execution_modes,
            "sha256": sha256(blob).hexdigest(),
        }
        return blob, meta

    if machine == IMAGE_FILE_MACHINE_AMD64:
        if "x86" in guest_arches:
            raise ValueError(
                f"AMD64 PE32+ probe cannot target x86 or shared inventory ({', '.join(guests)}); "
                f"use x86 PE32 probe: {probe_path}"
            )
        if magic != PE32_PLUS_MAGIC:
            raise ValueError(
                f"AMD64 guest probe must be PE32+ (magic 0x020b, got 0x{magic:04x}): {probe_path}"
            )
        if not (4, 0) <= (subsys_major, subsys_minor) <= min_nt:
            raise ValueError(
                f"AMD64 guest probe subsystem {subsys_major}.{subsys_minor} incompatible with "
                f"target NT {min_nt[0]}.{min_nt[1]}: {probe_path}"
            )
        if (os_major, os_minor) > min_nt:
            raise ValueError(
                f"AMD64 guest probe OS version {os_major}.{os_minor} exceeds "
                f"target NT {min_nt[0]}.{min_nt[1]}: {probe_path}"
            )
        meta = {
            "filename": "GXP/GXPBUS64.EXE",
            "machine": "amd64",
            "arch": "amd64",
            "format": "PE32+",
            "os_version": f"{os_major}.{os_minor}",
            "subsystem_version": f"{subsys_major}.{subsys_minor}",
            "execution_modes": {g: "native-amd64" for g in guests},
            "sha256": sha256(blob).hexdigest(),
        }
        return blob, meta

    raise ValueError(
        f"guest probe must be x86 PE32 or (for amd64-only) amd64 PE32+ "
        f"(got 0x{machine:04x}): {probe_path}"
    )


def default_output(device, probe_meta):
    suffix = f"-{device['guests'][0]}" if len(device["guests"]) == 1 else ""
    if probe_meta["arch"] == "amd64":
        suffix += "-native"
    return ROOT / "build" / f"GlassXP-{device['target']}{suffix}-inventory.zip"


def build_inventory(device, *, probe_path=DEFAULT_PROBE, output_path=None):
    probe, probe_meta = load_probe(Path(probe_path), device["guests"])
    target = Path(output_path) if output_path is not None else default_output(device, probe_meta)
    if target.is_symlink() or target.is_dir():
        raise ValueError(f"refusing non-regular output path: {target}")
    receipt = dict(device)
    receipt["inventory_probe"] = probe_meta
    files = {
        probe_meta["filename"]: probe,
        "TARGET.JSN": (json.dumps(receipt, indent=2, sort_keys=True) + "\r\n").encode("ascii"),
        "README.TXT": INVENTORY_DOC.read_text("ascii").replace("\n", "\r\n").encode("ascii"),
    }
    files["SHA256.TXT"] = "".join(
        f"{sha256(data).hexdigest()}  {name}\r\n" for name, data in sorted(files.items())
    ).encode("ascii")

    target.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=".glassxp-inv-", suffix=".zip", dir=target.parent)
    tmp_path = Path(tmp_name)
    try:
        os.close(fd)
        with zipfile.ZipFile(tmp_path, "w") as archive:
            for name, blob in sorted(files.items()):
                info = zipfile.ZipInfo(name)
                info.create_system = 0
                info.external_attr = 0x20
                archive.writestr(info, blob, compress_type=zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(tmp_path) as archive:
            if (set(archive.namelist()) != set(files)
                    or any(archive.read(k) != v for k, v in files.items())):
                raise ValueError("inventory archive readback verification failed")
        os.replace(tmp_path, target)
    except Exception:
        tmp_path.unlink(missing_ok=True)
        raise
    digest = sha256(target.read_bytes()).hexdigest()
    return target, digest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    selection_args(parser)
    parser.add_argument(
        "--require-live-identity",
        action="store_true",
        help="require separately verified live identity before packaging inventory",
    )
    parser.add_argument(
        "--probe",
        type=Path,
        default=DEFAULT_PROBE,
        help="path to built GXPBUS.EXE (x86 PE32, or amd64 PE32+ for winxp-sp2-amd64 only)",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=None,
        help="destination ZIP path (default: build/GlassXP-<target>[-<guest>][-native]-inventory.zip)",
    )
    args = parser.parse_args()
    try:
        device = resolve(args)
        if args.require_live_identity:
            require_live_identity(device)
        out_path, digest = build_inventory(device, probe_path=args.probe, output_path=args.output)
        print(f"{digest}  {out_path.name}")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
