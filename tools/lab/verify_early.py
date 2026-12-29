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


def relock_time_floor(samples, auto_index, console):
    """Bound a delayed confirmation using the last timestamped Aura poll."""
    end = samples[auto_index][0]
    phases = re.finditer(rb"\[\s*(\d+\.\d+)\]\s+HV: CSM wake \w+ poll=(\d+) ", console)
    anchor = next((m for m in reversed(list(phases)) if 2 * int(m[2]) < end), None)
    if anchor is None:
        # Without a clock anchor, require evidence through the nominal
        # two-second cadence rather than accepting an earlier release.
        return end - samples[0][0]
    start = 2 * int(anchor[2])
    # NT polls after an unknown policy in 1.05 s instead of 2 s.
    fast = sum(start <= seq < end and mode == 0 for seq, mode, *_ in samples)
    return float(anchor[1]) + end - start - 0.95 * fast


def require_fan_release(console, serial, manual=False):
    """Reconcile ownership intervals even when a warm start has no wake message."""
    episodes = 0
    active = False
    cooldown = False
    cold_polls = []
    samples = [tuple(map(int, row)) for row in re.findall(
        rb"\[CSM-POWER\] seq=(\d+) [^\r\n]*?fan=(\d+) hot=(\d+) "
        rb"[^\r\n]*?rpm=(\d+),(\d+) max=(\d+),(\d+) ", serial)]
    takeover = b"HV: CSM fan boost ended by SMC"
    verified = b"HV: CSM fan release verified"
    releases = list(re.finditer(rb"(?:\[\s*(\d+\.\d+)\]\s+)?" + verified, console))
    last_control = max((i for i, row in enumerate(samples) if row[1] != 1), default=-1)
    if takeover in console:
        require(console.count(takeover) == 1 and console.partition(takeover)[2].count(verified) == 1,
                "missing final fan release")
    for i, (seq, mode, hot, left, right, max_left, max_right) in enumerate(samples):
        # Aura can verify a cooldown immediately. The next poll may acquire
        # again without publishing automatic mode between the two writes.
        stopped = left == right == 0
        acquiring = mode == 0 and hot >= (740 if stopped else 750)
        if mode == 1:
            active = False
        elif cooldown and acquiring:
            # Only a terminal interval can end in SMC takeover. Its serial
            # return to auto looks identical to delayed release readback.
            auto_next = i + 1 < len(samples) and samples[i + 1][1] == 1
            if auto_next and not (i == last_control and takeover in console):
                # Require positive timing evidence for the delayed relock.
                # A truncated console may end at the first cooldown instead.
                stamp = releases[episodes - 1][1] if episodes <= len(releases) else None
                require(stamp and float(stamp) >= relock_time_floor(samples, i + 1, console),
                        "missing delayed fan release")
            else:
                active = False
        if not active and (mode == 2 or acquiring):
            episodes += 1
            active = True
            if stopped:
                cold_polls.append(seq)
        # A brief dip below target during ramp is not a cooldown. The last
        # boost heartbeat may precede the cool interval after dense logging.
        cooldown = False
        if i and mode == 0 and 0 < hot <= 650:
            prev_seq, prev_mode, prev_hot = samples[i - 1][:3]
            cooldown = (prev_mode == 2 and (prev_hot <= 650 or
                        (seq >= 180 and seq > prev_seq + 2)) and
                        left * 10 >= max_left * 8 > 0 and right * 10 >= max_right * 8 > 0)
    wakes = re.findall(rb"HV: CSM wake system poll=(\d+) ", console)
    require(cold_polls == [2 * int(poll) for poll in wakes], "missing or mismatched fan wake")
    last = max(console.rfind(marker) for marker in (
        b"HV: CSM wake system", b"HV: CSM wake manual", takeover))
    if manual or last >= 0 or b"fan=2 " in serial:
        require(episodes > 0, "missing serial fan ownership evidence")
    require(len(releases) == episodes, "missing final fan release")
    if episodes:
        require(console.rfind(verified) > last, "missing final fan release")
    return bool(episodes)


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
    released = require_fan_release(console, serial)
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
        "fan_release": "verified" if released else "no wake logged",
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
