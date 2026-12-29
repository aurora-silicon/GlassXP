#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reduce a supervised NT5 graphics run to fixed results. No raw strings."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re

from verify_early import require

STAGES = ("begin", "bus", "pnp", "display", "network", "probe", "start", "panel",
          "level", "smc", "input", "gpu", "gl", "dd", "glframe", "ddframe",
          "d3dframe", "stop", "end")
SAMPLES = ("session1", "session2", "session3", "session4")
TIMER = ("fpshi", "fpsmid", "fpslo")
CLEAR_CLOCKS = tuple(name + part for name in ("qpc", "tick") for part in ("hi", "mid", "lo"))
GESTURES = ("motion", "secondary", "wheel", "tab")
# G9_GAME_RENDER with comparison enabled in the pinned AGX platform.
DRAW_TRACE_LIMIT = 4096
MODES = (None, "1728x1117", "1920x1200", "1920x1080", "1680x1050", "1600x900",
         "1440x900", "1280x1024", "1280x800", "1024x768")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def compare_draws(guest, *, full_run=False):
    """Require a complete submit, state, retire and pixel comparison per ID."""
    records = {}
    frames = {}
    # Later TA records are sampled. Count multiple triangles only with
    # an exact match for the submission ID and pipeline flags.
    for seq, count, state in re.findall(
            rb"\[G9TA\] frame ([\da-fA-F]+) ([\da-fA-F]+) ([\da-fA-F]+)\r?\n", guest):
        tag = int(seq, 16)
        require(tag not in frames, "duplicate TA frame")
        frames[tag] = (int(count, 16), int(state, 16))
    for event, seq, first, second in re.findall(
            rb"\[G9AGX\] (submit|state|retired|matched) ([\da-fA-F]+) "
            rb"([\da-fA-F]+) ([\da-fA-F]+)\r?\n", guest):
        entry = records.setdefault(int(seq, 16), {})
        require(event not in entry, "duplicate GPU event")
        entry[event] = (int(first, 16), int(second, 16))
    counts = {}
    program_states = []
    benchmark_batches = render_ns = 0
    pixels = partial = keyed = stretched = 0
    complete = bool(records)
    if full_run:
        # Dropping all four events for one submission must still fail.
        complete &= (len(records) <= DRAW_TRACE_LIMIT and
                     list(records) == list(range(1, len(records) + 1)))
    for tag, entry in records.items():
        if set(entry) != {b"submit", b"state", b"retired", b"matched"}:
            complete = False
            continue
        w, h = entry[b"submit"]
        flags, texels = entry[b"state"]
        # In the pinned AGX implementation this interval surrounds
        # game_render and its barrier. CPU comparison and presentation
        # are outside the interval. It is not a GPU utilization counter.
        ticks, hz = entry[b"retired"]
        require(hz > 0, "invalid draw clock")
        render_ns += ticks * 1_000_000_000 // hz
        total, changed = entry[b"matched"]
        require(0 < w <= 1280 and 0 < h <= 800 and total == w * h and changed <= total,
                "inconsistent GPU comparison dimensions")
        size = f"{w}x{h}"
        counts[size] = counts.get(size, 0) + 1
        pixels += total
        partial += int(0 < changed < total)
        if (w, h) == (128, 128) and changed:
            state = (flags, texels)
            if not program_states or state != program_states[-1]:
                program_states.append(state)
        # The two 16x16 textures use depth testing and texture replacement.
        if (w, h, texels) == (320, 240, 256) and flags & 0x27 == 0x27 and 0 < changed < total:
            benchmark_batches += 1
        # GXPDRAW uploads a 32x32 keyed sprite and an 8x32 opaque strip.
        # Their independent targets separate this work from the 3D samples.
        if changed and (w, h, flags, texels) in ((32, 32, 0x804821, 1024), (48, 48, 0x21, 256)):
            triangles, state = frames.get(tag, (1, flags))
            require(state == flags and triangles in (1, 2), "unexpected sprite batch")
            if w == 32:
                keyed += triangles
            else:
                stretched += triangles
    # Each extra HAL scene draws diffuse, replace, modulate and then
    # restores its fixed-function state. An earlier depth-tested scene
    # or a shader creation check alone cannot supply these transitions.
    sequence = [(0, 0), (0x21, 256), (1, 256), (0, 0)]
    return dict(all_draws_matched=complete, matched_by_target=counts,
                shader_sequence=program_states[-4:] == sequence,
                benchmark_batches=benchmark_batches, render_call_ns=render_ns,
                compared_draws=sum(counts.values()), compared_pixels=pixels,
                partial_coverage_draws=partial, keyed_draws=keyed, stretched_draws=stretched)


def benchmark_timing(guest, host, phases, offsets, timer, paired, clock_pairs):
    """Time just the OpenGL scene using the firmware counter and 30 accepted clears."""
    benchmark = None
    if timer.keys() == set(TIMER):
        ms = timer["fpshi"] * 10000 + timer["fpsmid"] * 100 + timer["fpslo"]
        clocks = re.findall(rb"\[GXPCLOCK\] (fpsbegin|fpsend) (\d+)\r?\n", guest)
        require(guest.count(b"[GXPCLOCK]") == len(clocks), "malformed clock samples")
        if ms and phases.get("bench") == 0:
            require([k for k, _ in clocks] == [b"fpsbegin", b"fpsend"] and
                    offsets.get("fpsbegin", -1) > offsets.get("d9frame", 0) and
                    offsets["fpsbegin"] < offsets.get("fpsend", 0) < offsets["bench"],
                    "missing or reordered clock samples")
            ns = int(clocks[1][1]) - int(clocks[0][1])
            require(ns > 0, "firmware clock did not advance")
            benchmark = dict(frames=30, elapsed_ms=ms, guest_fps=round(30000 / ms, 3),
                             firmware_elapsed_ns=ns, firmware_fps=round(30e9 / ns, 3),
                             resolution="320x240", reference_comparison=True)
            if host.get("frame_clock"):
                # 30 actual color clears yield 29 complete frame periods.
                # Both write-through markers are outside this interval.
                stamps = re.findall(rb"\[GXPFRAME\] (\d+) (\d+)\r?\n",
                                    guest[offsets["fpsbegin"]:offsets["fpsend"]])
                require(guest.count(b"[GXPFRAME]") == 30 and
                        [int(i) for i, _ in stamps] == list(range(30)),
                        "missing or reordered benchmark frames")
                times = [int(value) for _, value in stamps]
                gaps = [end - start for start, end in zip(times, times[1:])]
                require(int(clocks[0][1]) <= times[0] and times[-1] <= int(clocks[1][1])
                        and min(gaps) > 0, "invalid frame time")
                benchmark.update(frame_intervals_ns=gaps, frame_fps=round(29e9 / sum(gaps), 3),
                                 median_ms=round(sorted(gaps)[14] / 1e6, 3),
                                 slowest_ms=round(max(gaps) / 1e6, 3))
                if host.get("read_clock"):
                    reads = re.findall(rb"\[GXPREAD\] (\d+) (\d+) (\d+)\r?\n",
                                       guest[offsets["fpsbegin"]:offsets["fpsend"]])
                    require(guest.count(b"[GXPREAD]") == 30 and
                            [int(i) for i, _, _ in reads] == list(range(30)),
                            "missing or reordered readback")
                    parts = [0, 0, 0]
                    for i, (_, start, end) in enumerate(reads):
                        following = times[i+1] if i < 29 else int(clocks[1][1])
                        require(times[i] <= int(start) < int(end) <= following, "invalid readback")
                        if i < 29:  # Last frame has no following clear.
                            parts[0] += int(start) - times[i]
                            parts[1] += int(end) - int(start)
                            parts[2] += following - int(end)
                    benchmark["mean_frame_ms"] = dict(zip(
                        ("clear_to_first_read", "readback", "last_word_to_clear"),
                        (round(ns / 29e6, 3) for ns in parts)))
                if clock_pairs:
                    require(paired.keys() == set(CLEAR_CLOCKS) and
                            all(offsets["fpsend"] < offsets[k] < offsets["bench"]
                                for k in CLEAR_CLOCKS), "missing or misplaced guest clock pair")
                    wall_ms = sum(gaps) / 1e6
                    paired_ms = {"firmware": round(wall_ms, 3)}
                    for name in ("qpc", "tick"):
                        value = (paired[name + "hi"] * 10000 + paired[name + "mid"] * 100 +
                                 paired[name + "lo"])
                        paired_ms[name] = value
                        paired_ms[name + "_error"] = round(value - wall_ms, 3)
                    benchmark["clear_interval_ms"] = paired_ms
    return benchmark


def verify(run, stage):
    def load(name):
        return json.loads((run / name).read_bytes())

    edition = {"xp": "winxp", "2000": "win2k"}.get(stage["edition"])
    host = load("overlay.json")["host"]
    build, profile = load("manifest.json"), load("profile.json")
    require(edition and stage["desktop_check"] and stage["autostart"] and
            not stage["lease_check"] and not stage["smoke"] and
            build["device"] == "j516c" and host["target_guest"] == edition and
            host["offline"] and host["offline_pcnet_enabled"] and
            host["panel_ports"] and host["desktop_check"] and
            not host["uploads_enabled"] and not host["lab_join"] and not profile["xfer"]["inbox"],
            "expected a private offline J516c graphics exercise")
    require([v for k, v in build["defines"].items()
             if "_ANS_" in k or k.endswith("_ANS")] == ["FALSE"] * 5, "storage enabled")
    fd = digest(run / "mu.fd")
    require(build["firmware"]["sha256"] == fd == profile["mu"]["sha256"] ==
            load("validate.json")["combined_sha256"], "firmware digest mismatch")
    inputs = load("inputs.json")
    require(set(inputs) == {edition + ".hdd", edition + ".iso", "tpmtfw-j516c.bin"} and
            inputs[edition + ".hdd"] == stage["disk_sha256"] and
            inputs[edition + ".iso"] == stage["iso_sha256"] and
            all(digest(run / "serve" / k) == v for k, v in inputs.items()), "input mismatch")
    files = {k: stage[k] for k in ("disk_sha256", "GlassXP.zip", "GlassXP-graphics.zip")}
    if stage.get("desktop_service_sha256"):
        files["desktop_service_sha256"] = stage["desktop_service_sha256"]
    required = list(STAGES)
    if stage.get("observer_sha256"):
        require("desktop_service_sha256" not in files, "conflicting launch modes")
        files["observer_sha256"] = stage["observer_sha256"]
        required.extend(("observer", "shell"))
    if stage.get("interactive_checks"):
        require("observer_sha256" in files, "interactive checks need a logon observer")
        required.extend(("tray", "mode"))
    if stage.get("extended_graphics"):
        required.extend(("d8frame", "d9frame"))
    if stage.get("ps1_checks"):
        require(stage.get("extended_graphics"), "shader checks need both converters")
    if stage.get("benchmark_sha256"):
        require(stage.get("interactive_checks"), "benchmark requires user Startup")
        files["benchmark_sha256"] = stage["benchmark_sha256"]
        required.extend(("fpsbegin", "fpsend", "bench"))
    if stage.get("gestures"):
        require(stage.get("interactive_checks"), "gesture observer requires user Startup")
        required.extend(("touchready", "gestures"))
    if stage.get("game_sha256"):
        require(stage.get("interactive_checks"), "game check requires user Startup")
        require(stage.get("game_demo", 1) in (1, 2, 3), "unknown demo selection")
        files["game_launcher_sha256"] = stage["game_sha256"]["GXP/GXPGAME.EXE"]
        required.append("game")
    require(all(re.fullmatch("[a-f0-9]{64}", v) for v in files.values()), "invalid digest")
    serial = (run / "boot/guest-serial.bin").read_bytes()
    console = (run / "boot/console.log").read_bytes()
    start = b"[CSM] Starting x86/x86_64 guest"
    require(serial.count(start) == 1, "expected a single guest start")
    pre, _, guest = serial.partition(start)
    require(b"[GXP] RAM HDD ready, 3072 MiB, no USB HDD, offline volatile" in pre and
            b"[G9AGX] admitted 1 0 0" in pre and b"chip=0x6031 board=0x46 caps=0xB " in pre and
            b"[G9WIFI] radio ready" not in serial and b"[GXPEARLY]" not in serial,
            "unexpected firmware or probe")
    release = load("release.json")
    wake = max(console.rfind(b"CSM wake system"), console.rfind(b"CSM wake manual"))
    require(release["closed"] and release["off"] and not release["unconfirmed"] and
            (wake < 0 or console.rfind(b"fan release verified") > wake) and
            b"fan release unconfirmed" not in console and b"fan boost disarmed" not in console and
            (run / "session.log").read_text().strip().endswith("Live target: Mac15,9 0x6031 0x46"),
            "missing power handoff or proxy identity")
    guest, close, tail = guest.partition(b"[CSM-POWER] close ack=1")
    require(close and b"[G9AGX] power-off 0 " in tail, "incomplete shutdown")
    phases, samples, offsets = {}, {}, {}
    timer, seen, paired = {}, {}, {}
    mode = None
    for marker in re.finditer(rb"\[GXPDESK\] ([a-z][a-z0-9]*)=(\d{1,2})\r?\n", guest):
        key = marker[1].decode("ascii")
        require(key not in offsets, "duplicate stage data")
        offsets[key] = marker.start()
        if key in TIMER and "bench" in required:
            timer[key] = int(marker[2])
        elif key in CLEAR_CLOCKS and "bench" in required and stage.get("clock_pairs"):
            paired[key] = int(marker[2])
        elif key in GESTURES and "gestures" in required:
            require(int(marker[2]) == 1, "bad observation marker")
            seen[key] = True
        elif key in SAMPLES and ("observer_sha256" in files or "desktop_service_sha256" in files):
            samples[key] = int(marker[2])
        elif key == "resolution" and stage.get("interactive_checks"):
            require(int(marker[2]) < len(MODES), "unknown mode result")
            mode = MODES[int(marker[2])]
        else:
            require(key in (*required, "abort"), "mixed stage data")
            phases[key] = int(marker[2])
    require(guest.count(b"[GXPDESK]") == len(offsets), "malformed stage data")
    # NT caches writes, so stage markers can arrive out of order.
    faults = bool(re.search(rb"\[G9AGX\] (?:\S*failed|(?:z-)?mismatch|poll-error)|"
                            rb"\[G9PANEL\] (?:service-error|swap-\S+)|\[TD\] status=", serial))
    draws = compare_draws(guest, full_run=True)
    render = (draws["all_draws_matched"] and draws["partial_coverage_draws"] > 0 and
              draws["keyed_draws"] >= 2 and draws["stretched_draws"] >= 2 and
              {"64x64", "320x240", "128x128"} <= draws["matched_by_target"].keys())
    # In the interactive workflow GXPOBS flushes these specific markers
    # synchronously. Don't let earlier GL or D3D7 draws stand in for later APIs.
    isolated, shaders, timings = {}, {}, {}
    benchmark = None
    observation = None
    if "gestures" in required:
        observation = {key: key in seen for key in GESTURES}
        observation["passed"] = all(observation.values()) and phases.get("gestures") == 0
    if "bench" in required:
        benchmark = benchmark_timing(guest, host, phases, offsets, timer, paired, stage.get("clock_pairs"))
    scanout = None
    if host.get("scanout_workers"):
        active = re.findall(rb"\[GXPSCAN\] pcore=([a-fA-F0-9]+) online=1\r?\n", serial)
        parked = re.findall(rb"\[GXPSCAN\] parked=([a-fA-F0-9]+) jobs=(\d+)\r?\n", serial)
        stats = re.findall(rb"\[GXPSCAN\] scans=(\d+) row=(\d+) span=(\d+) ns=(\d+)\r?\n", serial)
        require(len(active) == len(set(active)) == host["scanout_workers"] and
                active == [cpu for cpu, _ in parked] and all(int(n) for _, n in parked) and
                len(stats) == 1 and b"[GXPSCAN] timeout" not in serial, "incomplete worker run")
        scans, row, span, ns = map(int, stats[0])
        require(0 < span <= row and scans and ns, "invalid scanout accounting")
        scanout = dict(workers=len(active), jobs=[int(n) for _, n in parked], parked=True,
                       shadow_scans=scans, full_row_pixels=row, copied_pixels=span, scan_ns=ns)
        if host.get("scanout_reference"):
            checks = re.findall(rb"\[GXPSCAN\] checked=(\d+) errors=(\d+)\r?\n", serial)
            require(len(checks) == 1 and int(checks[0][0]) > 0 and not int(checks[0][1]),
                    "missing scanout reference or incorrect scaled rows")
            scanout["reference_rows"] = int(checks[0][0])
    if stage.get("interactive_checks") or (stage.get("extended_graphics") and "desktop_service_sha256" in files):
        previous = "d3dframe"
        for key in ("d8frame", "d9frame", "bench", "game"):
            if key not in required:
                continue
            start_at, end_at = offsets.get(previous), offsets.get(key)
            if key == "bench":
                start_at, end_at = offsets.get("fpsbegin"), offsets.get("fpsend")
            seq = guest[start_at:end_at] if start_at is not None and end_at is not None else b""
            part = compare_draws(seq)
            isolated[key] = part["compared_draws"]
            guards = re.findall(rb"\[CSM-POWER\] [^\r\n]*?\bguard=(\d+)", seq)
            timings[key] = dict(render_call_ns=part["render_call_ns"], power_samples=len(guards),
                                nonzero_guard_samples=sum(int(value) != 0 for value in guards))
            render &= (part["all_draws_matched"] and part["partial_coverage_draws"] > 0 and
                       ("320x240" if key in ("game", "bench") else "128x128") in part["matched_by_target"])
            if key == "bench":
                render &= benchmark is not None and part["benchmark_batches"] >= 30
                if benchmark:
                    benchmark["matched_textured_batches"] = part["benchmark_batches"]
            if stage.get("ps1_checks") and key in ("d8frame", "d9frame"):
                render &= part["shader_sequence"]
                if part["shader_sequence"] and part["all_draws_matched"] and phases.get(key) == 0:
                    shaders[key] = ["diffuse", "texture", "modulate"]
            previous = key
    # Sequence and timing evidence only has meaning inside its own fences.
    del draws["shader_sequence"], draws["benchmark_batches"]
    cadence = re.search(rb"\[G9PANEL\] cadence-us 120 (\d+) ", pre)
    timing = bool(cadence and 960000 <= int(cadence[1]) <= 1040000 and
                  b"[G9PANEL] mode 3456 2234 120" in pre and b"[G9PANEL] active 1 120 0" in pre)
    initial = re.search(rb"\[G9PANEL\] restore-level (\d+) ", pre)
    feedback = [int(a) for a, b, c in re.findall(rb"\[G9PANEL\] brightness (\d+) (\d+) (\d+)", guest)
                if int(a) > 0 and (int(a) == int(b) or int(a)*1000 == int(c))]
    level = bool(initial and len(feedback) == 2 and abs(feedback[0]-feedback[1]) == 25 and
                 feedback[1] == int(initial[1]) and phases.get("level") == 0)
    return dict(edition=stage["edition"], target="j516c", firmware_sha256=fd, inputs=files,
                session_samples=samples, isolated_draws=isolated, tested_32bpp_mode=mode,
                benchmark=benchmark, gesture_observation=observation, scanout=scanout,
                game_demo=stage.get("game_demo", 1) if "game" in required else None,
                shader_probes=shaders, phase_timing=timings,
                missing=sorted(set(required) - phases.keys()),
                vbe_samples=sorted({x.decode("ascii") for x in
                                    re.findall(rb"\bVBE=(\d{3,4}x\d{3,4})\b", guest)}),
                serial_sha256=hashlib.sha256(serial).hexdigest(), phase_exit=phases,
                draw_trace_limit_reached=draws["compared_draws"] == DRAW_TRACE_LIMIT,
                hardware_fault=faults, panel_120_hz=timing, brightness_restored=level,
                brightness_feedback_nits=feedback[:4], **draws,
                cadence_120_intervals_us=int(cadence[1]) if cadence else None,
                power_released=True, storage_disabled=True,
                returned_to_proxy=True, offline=True, passed=bool(not faults and timing and level
                and (mode or not stage.get("interactive_checks"))
                and (not observation or observation["passed"])
                and render and phases==dict.fromkeys(required, 0)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("run", "stage_receipt", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    os.umask(0o077)
    result = verify(args.run, json.loads(args.stage_receipt.read_bytes()))
    with args.output.open("x") as out:
        json.dump(result, out, indent=2, sort_keys=True)
        out.write("\n")
    require(result["passed"], "desktop check incomplete or failed, see individual stages")


if __name__ == "__main__":
    main()
