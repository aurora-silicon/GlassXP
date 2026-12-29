#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify scheduling and optional CPU and graphics workloads on a J516c NT boot."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re

from stage import MEDIA, check_layout, digest, run
from verify_desktop import CLEAR_CLOCKS, DRAW_TRACE_LIMIT, TIMER, benchmark_timing, compare_draws
from verify_early import require


def gameplay_timing(guest, offsets):
    """Time only the first three handshakes after the launcher verified the level."""
    marks = list(re.finditer(rb"\[GXPPLAY\] (launch|[0-3]) (\d+)\r?\n", guest))
    if (guest.count(b"[GXPPLAY]") != 5 or
            [m[1] for m in marks] != [b"launch", b"0", b"1", b"2", b"3"] or
            not all(key in offsets for key in ("fpsend", "bench", "game")) or
            not offsets["fpsend"] < marks[0].start() < offsets["bench"] or
            not offsets["bench"] < marks[1].start() < marks[-1].start() < offsets["game"]):
        return None
    stamps = [int(m[2]) for m in marks]
    if stamps[0] == 0 or any(b <= a for a, b in zip(stamps, stamps[1:])):
        return None
    launch, ready, *swaps = stamps
    # The first presentation may already be in flight at level entry.
    # Only the next two have both boundaries. Reject a startup-only GPU
    # trace followed by semaphore signals or repeated window repaints.
    intervals = []
    for previous, current in zip(marks[2:], marks[3:]):
        part = compare_draws(guest[previous.end():current.start()])
        if (not part["all_draws_matched"] or not part["partial_coverage_draws"] or
                part["matched_by_target"].get("320x240") != part["compared_draws"]):
            return None
        intervals.append(dict(draws=part["compared_draws"], render_call_ns=part["render_call_ns"]))
    return dict(launch_ns=launch, ready_ns=ready, swap_ns=swaps, intervals=intervals,
                launch_to_ready_s=(ready-launch)/1e9,
                first_three_at_s=[(t-launch)/1e9 for t in swaps],
                two_intervals_ms=[(b-a)/1e6 for a, b in zip(swaps, swaps[1:])])


def verify_play(serial, host):
    """Separate the direct draws, OpenGL scene and real game by flushed boundaries."""
    pre, _, guest = serial.partition(b"[CSM] Starting x86/x86_64 guest")
    require(b"[G9AGX] admitted 1 0 0" in pre and b"caps=0xB " in pre and
            host.get("frame_clock") and host.get("read_clock") and
            host["smp"].get("graphics_stream"), "missing AGX streaming or frame clocks")
    stream = re.findall(rb"\[GXPSTREAM\] groups=(\d+) in=(\d+) out=(\d+)\r?\n", serial)
    require(len(stream) == 1, "missing or duplicate graphics transport statistics")
    groups, read_words, sent_words = map(int, stream[0])
    guest, close, tail = guest.partition(b"[CSM-POWER] close ack=1")
    require(close and b"[G9AGX] power-off 0 " in tail, "missing hardware shutdown")
    phases = ("start", "d3dframe", "d8frame", "d9frame", "fpsbegin", "fpsend", "bench", "game", "stop", "end")
    codes, offsets = {}, {}
    for m in re.finditer(rb"\[GXPDESK\] ([a-z][a-z0-9]*)=(\d{1,2})\r?\n", guest):
        name = m[1].decode("ascii")
        if name in (*phases, *TIMER, *CLEAR_CLOCKS):
            require(name not in offsets, "duplicate graphics marker")
            offsets[name], codes[name] = m.start(), int(m[2])
    results = {name: codes[name] for name in phases if name in codes}
    ordered = [key for key in offsets if key in phases] == list(phases)
    draws = compare_draws(guest, full_run=True)
    passed = (ordered and not any(results.values()) and draws["all_draws_matched"] and
              groups > 0 and draws["compared_draws"] < DRAW_TRACE_LIMIT and
              0 <= guest.find(b"[GXPDESK] smp=0") < offsets["start"])
    parts = {}
    for before, after, size in (("start", "d3dframe", "128x128"), ("d3dframe", "d8frame", "128x128"),
                                ("d8frame", "d9frame", "128x128"), ("fpsbegin", "fpsend", "320x240"),
                                ("bench", "game", "320x240")):
        if before not in offsets or after not in offsets:
            passed = False
            continue
        part = compare_draws(guest[offsets[before]:offsets[after]])
        ok = (part["all_draws_matched"] and part["partial_coverage_draws"] > 0 and
              size in part["matched_by_target"] and codes[after] == 0)
        if after in ("d8frame", "d9frame"):
            ok &= part["shader_sequence"]
        if after == "fpsend":
            ok &= part["benchmark_batches"] >= 30 and codes.get("bench") == 0
        parts[after] = dict(passed=ok, draws=part["compared_draws"], pixels=part["compared_pixels"],
                            render_call_ns=part["render_call_ns"])
        passed &= ok
    timing = None
    if "start" in offsets:
        # The CPU timer may have run earlier on this boot.
        start = offsets["start"]
        timing = benchmark_timing(guest[start:], host, results,
                                  {k: v-start for k, v in offsets.items()},
                                  {k: codes[k] for k in TIMER if k in codes},
                                  {k: codes[k] for k in CLEAR_CLOCKS if k in codes}, True)
    gameplay = gameplay_timing(guest, offsets)
    return dict(passed=bool(passed and timing and gameplay), phase_exit=results, stages=parts,
                group_enables=groups, bulk_input_words=read_words, bulk_output_words=sent_words,
                benchmark=timing, gameplay=gameplay, compared_draws=draws["compared_draws"],
                compared_pixels=draws["compared_pixels"], all_draws_matched=draws["all_draws_matched"])


def sustained_samples(serial, count, elapsed):
    section = serial.split(b"[GXPCLOCK] loadstart ", 1)[1].split(b"[GXPCLOCK] loadend ", 1)[0]
    power = [tuple(map(int, match)) for match in re.findall(
        rb"\[CSM-POWER\] seq=\d+ [^\r\n]*?hot=(\d+) pack=(\d+) rpm=(\d+),(\d+)", section)]
    live = [tuple(map(int, match)) for match in re.findall(
        rb"\[CSM-LIVE (\d+)s\] Insns=(\d+) \(\d+ MIPS, CPUs=(\d+)/(\d+)\)", section)]
    active = (len(live) > 1 and all(a == b == count for _, _, a, b in live) and
              all(0 < t2-t1 <= 10 and n2 > n1
                  for (t1, n1, _, _), (t2, n2, _, _) in zip(live, live[1:])))
    require(active and power and live[-1][0] - live[0][0] >= elapsed / 1e9 - 15 and
            all(0 < hot < 925 and 0 < pack < 410 for hot, pack, _, _ in power),
            "incomplete sustained CPU or power telemetry")
    return dict(rounds=64, tasks=64*192, samples=len(power), active_samples=len(live),
                peak_celsius=max(p[0] for p in power)/10, peak_battery_celsius=max(p[1] for p in power)/10,
                minimum_rpm=[min(p[i] for p in power) for i in (2, 3)],
                maximum_rpm=[max(p[i] for p in power) for i in (2, 3)])


def check_completion(folder, release, serial, console, gaming):
    """Bind automatic close to the completed game, firmware shutdown and fresh return."""
    target = "Live target: Mac15,9 0x6031 0x46"
    # A warm acquisition may have no wake marker. After either kind of
    # takeover a preceding episode's release cannot establish shutdown.
    takeover = console.rfind(b"HV: CSM fan boost ended by SMC")
    if takeover >= 0:
        require(console.rfind(b"HV: CSM fan release verified") > takeover,
                "missing verified fan release after controller takeover")
    if release["reason"] == "requested":
        require((folder / "session.log").read_text().strip().endswith(target),
                "missing manual session return identity")
        return
    require(gaming and release["reason"] == "desktop complete" and
            release.get("serial_sha256") == hashlib.sha256(serial).hexdigest(),
            "unexpected or unbound automatic release")
    marks = (b"[GXPDESK] game=0\r\n", b"[GXPDESK] stop=0\r\n", b"[GXPDESK] end=0\r\n",
             b"[CSM-POWER] close ack=1\r\n", b"[G9AGX] power-off 0 ")
    positions = [serial.find(marker) for marker in marks]
    prefixes = (b"[GXPDESK] game=", b"[GXPDESK] stop=", b"[GXPDESK] end=",
                b"[CSM-POWER] close ack=", b"[G9AGX] power-off ")
    require(all(serial.count(prefix) == 1 for prefix in prefixes) and
            min(positions) >= 0 and positions == sorted(positions),
            "missing, repeated or out-of-order game shutdown")
    wake = max(console.rfind(b"CSM wake system"), console.rfind(b"CSM wake manual"))
    if release["manual"] or wake >= 0:
        require(console.rfind(b"fan release verified") > wake, "missing final fan release")
    # The automated supervisor records the proxy check separately. Do not
    # accept the pre-boot identity or an old return file from an earlier run.
    files = [folder / f for f in ("release.json", "vdm.log", "ready.log", "identity.log")]
    require(all(p.is_file() and not p.is_symlink() for p in files) and
            all(x.stat().st_mtime_ns < y.stat().st_mtime_ns for x, y in zip(files, files[1:])) and
            "Rebooting target into normal mode... OK" in files[1].read_text() and
            "proxy responding" in files[2].read_text() and
            files[3].read_text().strip().endswith(target), "unverified automatic proxy return")


def verify(folder: Path, receipt: dict, stage: dict | None) -> dict:
    def read(name):
        return json.loads((folder / name).read_bytes())

    host = read("overlay.json")["host"]
    build, profile = read("manifest.json"), read("profile.json")
    release, inputs = read("release.json"), read("inputs.json")
    edition = receipt["edition"]
    name, _, iso_sha, hal_sha = MEDIA[edition]
    count = receipt["processors"]
    amd64 = edition == "xp64"
    if amd64:
        require(stage is None and receipt["original_hal_preserved"] and
                host["smp"]["hal"] == "acpi", "XP x64 requires its own ACPI HAL")
    else:
        require(stage is not None and stage["edition"] == edition and stage["hal_profile"] == "mps" and
                host["smp"]["hal"] == "mps" and stage["boot_ini"]["default_target"] == "smp" and
                stage["cross_imports_verified"] and stage["original_kernel_preserved"] and
                stage["original_hal_preserved"] and stage["input_disk_sha256"] == receipt["disk_sha256"] and
                stage["preserved_lab_artifacts"]["gxpobs_sha256"] == receipt["observer_sha256"],
                "MP boot copy does not match the probe disk")
    physical = host["smp"].get("physical_cores", False)
    allowed = {"2000": (2,), "xp": (2, 4, 8, 16, 32), "xp64": (2, 4, 8, 12, 16, 32, 64)}
    sustained = "sustain_rounds" in receipt
    gaming = "game_sha256" in receipt
    if physical or count == 12 or "corebench_sha256" in receipt or sustained or gaming:
        require(physical is True and amd64 and count in (4, 8, 12, 16) and
                host["smp"]["worker_limit"] == count, "incorrect physical CPU profile")
    require(count in allowed[edition] and receipt["iso_sha256"] == iso_sha and receipt["autostart"] and
            host["smp"]["vcpus"] == count and host["target_guest"] == name and
            host["offline"] and host["desktop_check"] and not host["uploads_enabled"] and
            not host["lab_join"] and not profile["xfer"]["inbox"] and
            build["device"] == "j516c", "expected an offline J516c SMP run")
    require([v for k, v in build["defines"].items()
             if "_ANS_" in k or k.endswith("_ANS")] == ["FALSE"] * 5, "storage enabled")
    firmware = digest(folder / "mu.fd")
    require(firmware == build["firmware"]["sha256"] == profile["mu"]["sha256"] ==
            read("validate.json")["combined_sha256"], "firmware mismatch")
    disk = folder / "serve" / (name + ".hdd")
    check_layout(disk)
    require(set(inputs) == {name + ".hdd", name + ".iso", "tpmtfw-j516c.bin"} and
            inputs[name + ".iso"] == iso_sha and inputs[name + ".hdd"] == (stage or receipt)["disk_sha256"] and
            all(digest(folder / "serve" / f) == h for f, h in inputs.items()), "input mismatch")
    def file_digest(path):
        return hashlib.sha256(run("mtype", "-i", str(disk) + "@@32256", "::/" + path)).hexdigest()

    probe = "GXP/GXPSMP64.EXE" if amd64 else "GXP/GXPSMP.EXE"
    require(file_digest(probe) == receipt["probe_sha256"] and
            file_digest("WINNT/System32/GXPOBS.EXE") == receipt["observer_sha256"], "probe mismatch")
    if amd64:
        require(file_digest("WINNT/System32/HAL.DLL") == hal_sha and
                file_digest("BOOT.INI") == receipt["boot_ini_sha256"], "modified XP x64 loader")
    bench = receipt.get("corebench_sha256")
    if sustained:
        require(bench and receipt["sustain_rounds"] == 64, "invalid sustained profile")
    if bench is not None or gaming:
        startup = "Documents and Settings/All Users/Start Menu/Programs/Startup/GXPLAB.CMD"
        script = run("mtype", "-i", str(disk) + "@@32256", "::/" + startup)
        commands = [f"GXPSMP64.EXE {count} > NUL 2>&1"]
        if bench is not None:
            require(file_digest("GXP/GXPCORE.EXE") == bench, "CPU binary mismatch")
            suffix = " /sustain" if sustained else ""
            commands.append(f"GXPCORE.EXE {count}{suffix} > NUL 2>&1")
        if gaming:
            demo = receipt["game_demo"]
            files = receipt["game_sha256"] | receipt["play_files"]
            require(demo in (1, 2, 3) and
                    {"GXP/GXP.SYS", "GXP/GXPCTL.EXE", "GXP/GXPGAME.EXE", "GXP/GXPDRAW.EXE",
                     "GXP/GXPFPS.EXE", "GXP/X64PLAY.CMD", "Q/GLQUAKE.EXE", "Q/ID1/PAK0.PAK",
                     "Q/OPENGL32.DLL", "Q/GXPGPU.DLL"} <= files.keys() and
                    all(file_digest(path) == sha for path, sha in files.items()), "gaming inputs mismatch")
            if receipt.get("game_bsp"):
                commands.append('set "GXP_LAB_BSP=1"')
            commands.append(f"call X64PLAY.CMD /demo{demo} > NUL 2>&1")
        require(script.splitlines()[-len(commands):] == [cmd.encode() for cmd in commands],
                "unexpected startup sequence")
    pair = receipt.get("inventory_pair")
    if pair is not None:
        require(amd64 and set(pair) == {"GXP/BUSPAIR.CMD", "GXP/GXPBUS64.EXE", "GXP/GXPBUS.EXE"}
                and all(file_digest(name) == sha for name, sha in pair.items()),
                "incorrect XP x64 inventory pair")
    serial = (folder / "boot/guest-serial.bin").read_bytes()
    console = (folder / "boot/console.log").read_bytes()
    require(serial.count(b"[CSM] Starting x86/x86_64 guest") == 1 and
            b"[GXP] RAM HDD ready, 3072 MiB, no USB HDD, offline volatile" in serial and
            b"[G9WIFI] radio ready" not in serial and b"chip=0x6031 board=0x46 " in serial,
            "unexpected boot target or storage")
    check_completion(folder, release, serial, console, gaming)
    require(release["closed"] and release["off"] and not release["unconfirmed"] and
            (not release["manual"] or release["released"]) and
            b"fan release unconfirmed" not in console and b"fan boost disarmed" not in console,
            "cooling or proxy handoff incomplete")
    launch = re.findall(rb"\[GXPSMP\] threads=(\d+) workers=(\d+) online=(\d+)\r?\n", serial)
    require(len(launch) == 1, "missing or duplicate SMP boot")
    contexts, workers, online = map(int, launch[0])
    require(contexts == count and 0 < workers == online < count and
            workers + 1 <= host["smp"].get("worker_limit", count), "incomplete core launch")
    starts = re.findall(rb"\[CSM\] SMP: vCPU(\d+) online on MPIDR=0x([a-fA-F0-9]+)", serial)
    require([int(i) for i, _ in starts] == list(range(1, workers+1)) and
            len({int(cpu, 16) for _, cpu in starts}) == workers, "physical worker mismatch")
    parked = re.findall(rb"\[GXPSMP\] parked=(\d+)\r?\n", serial)
    require(list(map(int, parked)) == list(range(1, workers+1)), "incomplete park")
    roles = None
    if physical:
        bsp = re.findall(rb"\[GXPCORE\] bsp=0x([a-fA-F0-9]+) p=1 secondary=[01]\r?\n", serial)
        require(len(bsp) == 1 and int(bsp[0], 16) not in {int(cpu, 16) for _, cpu in starts},
                "boot CPU missing or duplicated in worker list")
        layout = re.findall(rb"\[GXPCORE\] physical=(\d+) p=(\d+) e=(\d+) bsp_p=(\d+)\r?\n", serial)
        p = min(count, 12)
        require(workers + 1 == count and [tuple(map(int, r)) for r in layout] ==
                [(count, p, count-p, 1)], "incomplete P/E mapping or wrong boot core")
        waits = re.findall(rb"\[GXPCORE\] cpu=(\d+) idle=(\d+) waits=(\d+)\r?\n", serial)
        require([int(i) for i, _, _ in waits] == list(range(1, count)), "missing AP statistics")
        peaks = re.findall(rb"\[GXPCORE\] peak_aps=(\d+)\r?\n", serial)
        require(len(peaks) == 1 and int(peaks[0]) <= workers, "invalid AP burst peak")
        # Check the per-CPU Aff2 fields independently of the summary count.
        # On this T6031 the boot core is a P core and low AP IDs get E cores.
        types = [(int(cpu, 16) >> 16) & 0xff for _, cpu in starts]
        require(((int(bsp[0], 16) >> 16) & 0xff) == 1 and
                types == [0] * (count-p) + [1] * (p-1), "unexpected J516c P/E placement")
        timer = re.findall(rb"\[GXPCORE\] physical_clock=1 bsp_offset=(\d+)\r?\n", serial)
        offsets = re.findall(rb"\[GXPCORE\] ap=(\d+) offset=(\d+)\r?\n", serial)
        require(len(timer) == 1 and [int(i) for i, _ in offsets] == list(range(1, count)),
                "missing physical timebase or per-core counter samples")
        values = [int(timer[0])] + [int(value) for _, value in offsets]
        roles = dict(performance=p, efficiency=count-p, bsp_performance=True,
                     peak_concurrent_aps=int(peaks[0]), physical_clock=True,
                     virtual_offset_spread_ticks=max(values)-min(values),
                     halt_waits=[int(h) for _, h, _ in waits],
                     budget_waits=[int(w) for _, _, w in waits])
    execution = re.findall(rb"\[GXPSMP\] cpu=(\d+) insns=(\d+)\r?\n", serial)
    require([int(i) for i, _ in execution] == list(range(count)), "incomplete CPU evidence")
    instructions = [int(n) for _, n in execution]
    status = {}
    for key, code in re.findall(rb"\[GXPDESK\] (smp[a-z]*)=(\d{1,2})\r?\n", serial):
        key = key.decode("ascii")
        require(key not in status, "repeated probe marker")
        status[key] = int(code)
    expected = dict(smpcount=count, smpwork=count, smpids=count, smp=0)
    temperatures = [int(t) for t in re.findall(
        rb"\[CSM-POWER\] seq=\d+ [^\r\n]*?hot=(\d+) ", serial)]
    require(temperatures, "no firmware temperature samples")
    shell = re.findall(rb"\[GXPDESK\] shell=(\d{1,2})\r?\n", serial)
    fault = bool(re.search(rb"\[TD\] status=|\[G9AGX\] (?:\S*failed|(?:z-)?mismatch|poll-error)"
                           rb"|\[GXPSMP\] park failure|\[CSM\] SMP: .*failed", serial))
    scheduling_passed = (not fault and all(instructions) and status == expected and
                         (not physical or roles["peak_concurrent_aps"] > 0) and
                         serial.count(b"[GXPDESK] smp") == len(expected))
    desktop_clear = shell == [b"0"] and serial.count(b"[GXPDESK] shell=") == 1
    measured = None
    elapsed = None
    extra = {}
    if bench is not None:
        prefix = b"load" if sustained else b"work"
        keys = [prefix + word for word in (b"start", b"end", b"rc")]
        marks = re.findall(rb"\[GXPDESK\] ((?:work|load)[a-z]+)=(\d+)\r?\n", serial)
        clock = re.findall(rb"\[GXPCLOCK\] ((?:work|load)[a-z]+) (\d+)\r?\n", serial)
        measured = (scheduling_passed and marks == [(k, b"0") for k in keys] and
                    [k for k, _ in clock] == keys[:2]
                    and 0 < int(clock[0][1]) < int(clock[1][1])
                    and serial.index(b"[GXPDESK] smp=0") < serial.index(b"[GXPCLOCK] " + keys[0]))
        if measured:
            elapsed = int(clock[1][1]) - int(clock[0][1])
            if sustained:
                extra["sustained"] = sustained_samples(serial, count, elapsed)
    played = None
    if gaming:
        play = verify_play(serial, host)
        if measured and b"[GXPDESK] start=" in serial:
            require(serial.index(b"[GXPDESK] " + keys[2]) < serial.find(b"[GXPDESK] start="),
                    "overlapping CPU and game phases")
        extra.update(gaming=play, game_demo=demo, gaming_inputs=files)
        if receipt.get("game_bsp"):
            extra["game_bsp"] = True
        played = play["passed"]
    bus = re.findall(rb"\[GXPDESK\] bus=(\d{1,2})\r?\n", serial)
    paired = None
    if pair is not None:
        paired = bus == [b"0"] and serial.count(b"[GXPDESK] bus=") == 1
    else:
        require(b"[GXPDESK] bus=" not in serial, "unexpected inventory marker")
    nic = "e1000" if host.get("offline_e1000_enabled") else "pcnet" if host.get("offline_pcnet_enabled") else "none"
    return dict(target="j516c", firmware_sha256=firmware, edition=edition, processors=count,
                physical_cpus=workers+1, instructions=instructions, probe=status,
                core_mapping=roles, corebench_sha256=bench, benchmark_passed=measured,
                elapsed_ns=elapsed,
                shell_codes=[int(code) for code in shell], release_reason=release["reason"],
                peak_celsius=max(temperatures) / 10, temperature_samples=len(temperatures),
                disk_sha256=inputs[name + ".hdd"], probe_sha256=receipt["probe_sha256"],
                serial_sha256=digest(folder / "boot/guest-serial.bin"),
                workers_parked=workers, cooling_released=True, returned_to_proxy=True,
                offline=True, offline_nic=nic, storage_disabled=True,
                scheduling_passed=scheduling_passed, desktop_clear=desktop_clear,
                inventory_pair=pair, wow64_passed=paired, bus_codes=[int(code) for code in bus],
                passed=(scheduling_passed and desktop_clear and paired is not False and
                        measured is not False and played is not False), **extra)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("run", "probe_receipt", "output"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--mp-receipt", type=Path, help="smp_stage.py receipt (i386 only)")
    args = parser.parse_args()
    os.umask(0o077)
    result = verify(args.run, json.loads(args.probe_receipt.read_bytes()),
                    json.loads(args.mp_receipt.read_bytes()) if args.mp_receipt else None)
    with args.output.open("x") as file:
        json.dump(result, file, indent=2, sort_keys=True)
        file.write("\n")
    require(result["scheduling_passed"], "SMP exercise incomplete or failed")
    require(result["benchmark_passed"] is not False, "fixed-work benchmark incomplete or failed")
    require(result["desktop_clear"], "SMP scheduling passed, desktop check failed")
    require(result["wow64_passed"] is not False, "XP x64 inventory comparison failed")
    require(result["passed"], "gaming exercise incomplete or failed")
