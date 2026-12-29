#!/usr/bin/env python3
"""Check one offline J516c early-boot exercise. Emit only bounded public fields."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def require_fan_release(console, manual=False):
    """A warm takeover can occur without a wake marker, even on one fan."""
    last = max(console.rfind(marker) for marker in (
        b"HV: CSM wake system", b"HV: CSM wake manual", b"HV: CSM fan boost ended by SMC"))
    if manual or last >= 0:
        require(console.rfind(b"HV: CSM fan release verified") > last, "missing final fan release")


def verify(serial, console, receipt, inputs):
    profiles = {"xp": "winxp", "2000": "win2k"}
    guest = profiles.get(receipt.get("edition"))
    require(guest and receipt.get("autostart") and not receipt.get("smoke"), "wrong test profile")
    for key in ("iso_sha256", "disk_sha256", "early_sys_sha256"):
        require(re.fullmatch("[0-9a-f]{64}", receipt.get(key, "")), "invalid staging digest")
    require(inputs.get(guest + ".hdd") == receipt["disk_sha256"] and
            inputs.get(guest + ".iso") == receipt["iso_sha256"], "media differ from the staged inputs")
    require(not re.search(rb"\[G9AGX\] (?:\S*failed|(?:z-)?mismatch|poll-error)|\[TD\] status=", serial),
            "firmware failure")
    require(b"fan boost disarmed" not in console and b"fan release unconfirmed" not in console,
            "cooling fault")
    require_fan_release(console, b"fan=2 " in serial)
    # A matched clear or an off-screen triangle can have zero changed pixels.
    # The firmware compares every pixel before emitting this line. Values are hex.
    frames = re.findall(rb"\[G9AGX\] matched ([0-9A-Fa-f]+) 1000 ([0-9A-Fa-f]+)\r?\n", serial)
    drawn = [(seq, changed) for seq, changed in frames if 0 < int(changed, 16) < 4096]
    require(len(drawn) == 1, "expected one matched 64 x 64 frame with partial coverage")
    seq, changed = drawn[0]
    # Top-left rule excludes the 64 samples exactly on the hypotenuse.
    require(int(changed, 16) == (64 * 64 - 64) // 2, "unexpected triangle coverage")
    require(serial.count(b"[GXPEARLY] driver=loaded") == 1 and
            serial.count(b"[GXP] BIOS identity published") == 1 and
            not re.search(rb"\[GXPEARLY\] [a-z]+=failed", serial), "failed or mixed sessions")
    cursor = 0
    for marker in (
        b"[GXP] RAM HDD ready, 3072 MiB, no USB HDD, offline volatile",
        b"[G9AGX] admitted 1 0 0",
        b"[GXP] BIOS identity published at 0xFD080 chip=0x6031 board=0x46 caps=0xB ",
        b"[GXPEARLY] driver=loaded", b"[GXPEARLY] offline=verified",
        b"[GXPEARLY] power=sample", b"[GXPEARLY] input=sample",
        b"[GXPEARLY] adapter=T6031", b"[GXPEARLY] clear=pass",
        b"[G9AGX] submit " + seq + b" 40 40",
        b"[G9AGX] retired " + seq + b" ",
        b"[G9AGX] matched " + seq + b" 1000 " + changed,
        b"[GXPEARLY] pixels=pass", b"[GXPEARLY] triangle=pass",
        b"[GXPEARLY] end", b"[CSM-POWER] close ack=1", b"[G9AGX] power-off 0 ",
    ):
        pos = serial.find(marker, cursor)
        require(pos >= 0, "missing or out-of-order marker " + marker.decode("ascii"))
        cursor = pos + len(marker)
    return {
        "edition": receipt["edition"],
        "early_sys_sha256": receipt["early_sys_sha256"],
        "serial_sha256": hashlib.sha256(serial).hexdigest(),
        "console_sha256": hashlib.sha256(console).hexdigest(),
        "driver": "J516c offline kernel exercise",
        "adapter": "T6031",
        "power_sample": True,
        "input_sample": True,
        "compared_pixels": 4096,
        "changed_pixels": int(changed, 16),
        "fan_release": "verified" if release >= 0 else "no wake logged",
        "gpu_power_off": True,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("serial", "console", "receipt", "inputs", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    os.umask(0o077)
    for path in (args.serial, args.console, args.receipt, args.inputs):
        require(path.is_file() and not path.is_symlink(), "expected regular local files")
    result = verify(args.serial.read_bytes(), args.console.read_bytes(),
                    json.loads(args.receipt.read_bytes()), json.loads(args.inputs.read_bytes()))
    with args.output.open("x", encoding="ascii") as stream:
        json.dump(result, stream, indent=2, sort_keys=True)
        stream.write("\n")


if __name__ == "__main__":
    main()
