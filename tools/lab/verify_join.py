#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify one completed J516c lease check without publishing raw radio data."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re

from boot_join import digest
from verify_early import require_fan_release


def require(ok, reason):
    if not ok:
        raise SystemExit(reason)


def verify(folder, stage=None):
    def load(name):
        return json.loads((folder / name).read_bytes())

    boot = folder / "boot"
    serial = (boot / "guest-serial.bin").read_bytes()
    console = (boot / "console.log").read_bytes()
    fw = load("manifest.json")
    host = load("overlay.json")["host"]
    edition = host["target_guest"]
    inputs = load("inputs.json")
    profile = load("profile.json")
    firmware = digest(folder / "mu.fd")
    require(edition in ("win2k", "winxp") and fw["device"] == "j516c" and
            firmware == fw["firmware"]["sha256"] == profile["mu"]["sha256"] ==
            load("validate.json")["combined_sha256"], "firmware mismatch")
    require(host["lab_join"] and not host["offline"] and not host["offline_pcnet_enabled"]
            and not host["uploads_enabled"] and not profile["xfer"]["inbox"] and
            profile["name"] == f"j516c-{edition}-volatile", "wrong network profile")
    picker = host.get("picker_check", False)
    require(picker == (stage is not None), "supply --picker-stage only for a picker run")
    if picker:
        require(not host["desktop_check"] and stage["picker_check"] and stage["autostart"]
                and not stage["desktop_check"] and not stage["smoke"] and not stage["lease_check"]
                and {"2000": "win2k", "xp": "winxp"}.get(stage["edition"]) == edition
                and inputs[edition + ".hdd"] == stage["disk_sha256"]
                and inputs[edition + ".iso"] == stage["iso_sha256"]
                and re.fullmatch("[a-f0-9]{64}", stage["GlassXP.zip"]), "wrong picker disk")
    require([v for k, v in fw["defines"].items()
             if "_ANS_" in k or k.endswith("_ANS")] == ["FALSE"] * 5, "storage policy")
    require(set(inputs) == {edition + ".hdd", edition + ".iso", "tpmtfw-j516c.bin",
                            "j516wifi.bin", "g9join.buf"} and
            (folder / "serve/g9join.buf").read_bytes() == bytes(80) and
            inputs["j516wifi.bin"] == host["radio_sha256"] and
            all(digest(folder / "serve" / name) == value for name, value in inputs.items()),
            "staged input mismatch")
    transfers = [json.loads(s) for s in (boot / "xfer-commands.jsonl").read_bytes().splitlines()]
    reads = [i for i, x in enumerate(transfers) if x["tag"] == 5]
    require(len(reads) == 3 and reads[0] > 0 and reads[-1] == reads[0] + 2,
            "expected exactly one profile transaction")
    radio, opened, read, closed = transfers[reads[0] - 1:reads[-1] + 1]
    require(radio["tag"] == 4 and radio["cmd"] == "CLOSE" and not radio["status"] and
            radio["result"] == (folder / "serve/j516wifi.bin").stat().st_size and
            (opened["cmd"], read["cmd"], closed["cmd"]) == ("OPEN_BLK", "PREAD", "CLOSE") and
            all(x["status"] == 0 and x["result"] == 80 and x["stream"] == "g9join.buf"
                for x in (opened, read, closed)), "profile transfer incomplete")
    start = b"[CSM] Starting x86/x86_64 guest"
    stages = (b"[G9WIFI] radio ready 00000000", b"[G9WIFI] associated 00000000",
              b"[G9BOOT] link=1 before guest", b"chip=0x6031 board=0x46 caps=0xF ", start)
    pos = 0
    for token in stages:
        at = serial.find(token, pos)
        require(at >= 0, "missing admission or association")
        pos = at + len(token)
    require(serial.count(start) == 1 and not re.search(
        rb"\[G9WIFI\] (?:DART fault|quiesce|DMA drain)|"
        rb"\[TD\] status=|\[G9AGX\] (?:[a-z-]+-failed|poll-error|mismatch|z-mismatch)", serial),
        "restart or hardware fault")
    guest = serial[pos:]
    release = load("release.json")
    if "serial_sha256" in release:
        # The supervisor snapshots the UART after power-off. UEFI may append
        # reset messages before the host closes the capture.
        end = serial.find(b"[G9AGX] power-off 0 ", pos)
        require(end >= 0, "missing AGX power-off")
        snapshot = hashlib.sha256(serial[:end])
        for byte in serial[end:]:
            snapshot.update(bytes((byte,)))
            if snapshot.hexdigest() == release["serial_sha256"]:
                break
        else:
            require(False, "supervisor serial digest mismatch")
    require_fan_release(console, serial, release.get("manual", False))
    require(release.get("reason") not in ("power failure", "cooling guard", "stale", "graphics ended")
            and release["off"] and release["closed"] and not release["unconfirmed"] and
            b"[CSM-POWER] close ack=1" in guest and b"[G9AGX] power-off 0 " in guest and
            b"fan release unconfirmed" not in console and b"fan boost disarmed" not in console,
            "unconfirmed power or cooling handoff")
    require((folder / "session.log").read_text().strip().endswith("Live target: Mac15,9 0x6031 0x46"),
            "no return to proxy")
    counts = re.findall(rb"\[G9WIFI\] packets tx=(\d+) rx=(\d+) DHCP tx=(\d+) rx=(\d+)", guest)
    require(all(total_tx == tx and total_rx == rx for total_tx, total_rx, tx, rx in counts),
            "non-DHCP traffic observed")
    dhcp_tx, dhcp_rx = map(int, counts[-1][2:]) if counts else (0, 0)
    ui = None
    if picker:
        expected = ("wifistart", "picker", "lease", "wifistop", "wifiend")
        phases = {}
        for key, value in re.findall(rb"\[GXPDESK\] ([a-z]+)=(\d{1,2})\r?\n", guest):
            key = key.decode("ascii")
            require(key in expected and key not in phases, "unexpected picker marker")
            phases[key] = int(value)
        require(guest.count(b"[GXPDESK]") == len(phases), "malformed picker marker")
        before, scan_record, after = guest.partition(b"[G9WIFI] scan complete. Results present=1")
        scan = bool(scan_record)
        status = b"[GXP] guest radio status" in before
        post_status = b"[GXP] guest radio status" in after
        denied = b"[GXP] lab control denied" in serial
        ui = dict(phase_exit=phases, scan_results=scan, status_reply=status,
                  status_after_scan=post_status, denied=denied,
                  package_sha256=stage["GlassXP.zip"],
                  passed=bool(scan and status and post_status and not denied
                              and phases == dict.fromkeys(expected, 0)))
    return {
        "target": "j516c", "guest": edition, "firmware_sha256": firmware,
        "test_disk_sha256": inputs[edition + ".hdd"], "preboot_association": True,
        "power_released": True, "storage_disabled": True, "profile_reads": 1,
        "dhcp_tx_observed": dhcp_tx > 0, "dhcp_tx": dhcp_tx, "dhcp_rx": dhcp_rx,
        "adapter_dhcp_ack": b"[G9BOOT] DHCPACK for onboard adapter" in guest,
        "guest_used_lease": b"[GXP] Guest used leased IPv4 source (blocked)" in guest.partition(
            b"[G9BOOT] DHCPACK for onboard adapter")[2],
        "picker": ui,
        "windows_lease_probe": (ui["phase_exit"].get("lease") == 0 if ui else
                                bool(re.search(rb"\[NTLAB\] lease=0 *\r?\n", guest))),
        "translated_instructions": max(map(int, re.findall(rb"\[G9PROFILE\].*? native=(\d+)", guest)), default=0),
        "vbe_modes": sorted({v.decode() for v in re.findall(rb"\bVBE=([1-9]\d{1,3}x[1-9]\d{1,3}) ", guest)}),
    }


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("run", type=Path)
    cli.add_argument("receipt", type=Path)
    cli.add_argument("--picker-stage", type=Path, help="receipt from stage.py --picker-check")
    args = cli.parse_args()
    os.umask(0o077)
    result = verify(args.run, json.loads(args.picker_stage.read_bytes()) if args.picker_stage else None)
    with args.receipt.open("x") as out:
        json.dump(result, out, sort_keys=True, indent=2)
        out.write("\n")
    require(result["dhcp_tx_observed"] and result["dhcp_rx"] and result["adapter_dhcp_ack"],
            "missing DHCP exchange or final counter sample")
    require(result["windows_lease_probe"] or result["guest_used_lease"], "adapter received ACK, Windows address unverified")
    if args.picker_stage:
        require(result["picker"]["passed"], "live picker did not pass")


if __name__ == "__main__":
    main()
