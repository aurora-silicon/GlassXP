#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Operator-directed J516c DHCP check using the local GlassXP Keychain helper."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import resource
import runpy
import sys

# The host transfer subclass serves exactly one pre-OS read over a non-debug
# proxy immediately after the complete radio package. Pin the implementation,
# never the contents or digest of a user's network profile.
TRANSFER_SHA256 = "fb0b19abf36255596c70233207b07fc1dae26cc1e5e83a5e6ed56c9eb065f580"


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def preflight(args):
    cfg = json.loads(args.profile.read_bytes())
    folder = args.profile.parent
    overlay = json.loads((folder / "overlay.json").read_bytes())["host"]
    build = json.loads((folder / "manifest.json").read_bytes())
    serves = Path(cfg["xfer"]["serve_dir"])
    edition = overlay["target_guest"]
    ans = {k for k, v in build["defines"].items() if v == "FALSE"}
    storage = {"BLD_*_NTASI_ENABLE_ANS", "BLD_*_NTASI_ANS_DXE_BRINGUP",
               "BLD_*_NTASI_ANS_PRESERVE_FOR_OS", "BLD_*_NTASI_ANS_PUBLISH_ACPI",
               "BLD_*_NTASI_ANS_PUBLISH_BLOCK_IO"}
    if (edition not in ("win2k", "winxp") or
            cfg["name"] != f"j516c-{edition}-volatile" or
            cfg["target"] != {"model": "Mac15,9", "chip_id": "0x6031"} or
            build["device"] != "j516c" or not storage <= ans or
            build["defines"].get("BLD_*_NTASI_ENABLE_WIRELESS_DART_HANDOFF") != "1" or
            cfg["xfer"]["inbox"] or overlay["uploads_enabled"] or overlay["offline"] or
            overlay["offline_pcnet_enabled"] or overlay["lab_join"] is not True or
            args.device != os.environ["AURADEVICE"] or
            args.guest_serial_device != args.device[:-1] + "3" or
            "Live target: Mac15,9 0x6031 0x46" not in
            (folder / "identity-after.log").read_text().splitlines() or
            args.sha256 != cfg["mu"]["sha256"] or args.sha256 != build["firmware"]["sha256"] or
            args.sha256 != digest(Path(cfg["mu"]["path"])) or
            args.sha256 != json.loads((folder / "validate.json").read_bytes())["combined_sha256"]):
        raise ValueError("boot policy")
    files = {edition + ".hdd", edition + ".iso", "tpmtfw-j516c.bin", "j516wifi.bin", "g9join.buf"}
    if (serves != folder / "serve" or serves.is_symlink() or
            {p.name for p in serves.iterdir()} != files or
            any(p.is_symlink() or not p.is_file() for p in serves.iterdir()) or
            (serves / "g9join.buf").stat().st_size != 80 or
            (serves / "g9join.buf").read_bytes() != bytes(80) or
            digest(serves / "j516wifi.bin") != overlay["radio_sha256"] or
            not args.helper.is_absolute() or args.helper.is_symlink() or
            not args.helper.is_file() or not os.access(args.helper, os.X_OK) or
            args.helper.stat().st_uid != os.getuid() or args.helper.stat().st_mode & 0o077):
        raise ValueError("transfer policy")
    return serves


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("helper", type=Path)
    parser.add_argument("sha256")
    parser.add_argument("launcher", type=Path)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--device", required=True)
    parser.add_argument("--guest-serial-device", required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("action", choices=["boot"])
    args = parser.parse_args()
    source = Path(__file__).resolve().with_name("join_transfer.py")
    try:
        serves = preflight(args)
        if digest(source) != TRANSFER_SHA256:
            raise ValueError("transfer source")
    except (ValueError, OSError, KeyError, TypeError):
        raise SystemExit("J516c one-boot join preflight refused") from None

    from aura.hv import xfer
    transfer = runpy.run_path(str(source))
    xfer.XferHostDevice = transfer["pinned_transfer"](serves, args.helper)
    sys.argv = [str(args.launcher), "--profile", str(args.profile), "--device", args.device,
                "--guest-serial-device", args.guest_serial_device, "--out", str(args.out), "boot"]
    runpy.run_path(str(args.launcher), run_name="__main__")


if __name__ == "__main__":
    main()
