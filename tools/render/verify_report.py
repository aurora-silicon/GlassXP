#!/usr/bin/env python3
"""Deterministic report verifier and stock-vs-converter comparator for GXPDRAW.

Validates the self-verifying SHA-256 footer, schema invariants, per-probe
arithmetic consistency, software/missing/accelerated status discrimination,
and summary totals produced by GXPDRAW.EXE.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

VALID_STATUS = {
    "pass_accel",
    "pass_converter_sw",
    "pass_software",
    "fail_pixels",
    "unavailable",
    "error",
}
VALID_ORIGIN = {"app_local", "system", "other", "missing"}
VALID_CLASS = {"hardware", "converter", "software", "none"}
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
PROBE_RE = re.compile(r"^([0-9a-f]{6})/([0-9a-f]{6})/([0-9]+)/([0-9]+)/(pass|fail)$")


def parse_and_verify(raw: bytes, strict_pass: bool = False) -> dict:
    marker = b"\r\n[integrity]\r\n"
    idx = raw.rfind(marker)
    if idx < 0:
        if b"\n[integrity]\n" in raw:
            raise ValueError(
                "report uses LF instead of canonical CRLF; transfer report in binary mode"
            )
        raise ValueError("missing [integrity] footer")

    body = raw[:idx]
    footer = raw[idx + len(marker):].decode("ascii", errors="strict")

    expected_sha = None
    for line in footer.splitlines():
        if line.startswith("report_sha256="):
            expected_sha = line.split("=", 1)[1].strip()
    if not expected_sha or not SHA256_RE.match(expected_sha):
        raise ValueError("missing or malformed report_sha256")

    actual_sha = hashlib.sha256(body).hexdigest()
    if actual_sha != expected_sha:
        raise ValueError(
            f"report_sha256 mismatch: expected {expected_sha}, computed {actual_sha}"
        )

    header = {}
    sections = {}
    current = None
    for raw_line in body.decode("ascii", errors="strict").split("\r\n"):
        if not raw_line:
            continue
        if raw_line.startswith("[") and raw_line.endswith("]"):
            current = raw_line[1:-1]
            if current in sections:
                raise ValueError(f"duplicate section [{current}]")
            sections[current] = {}
            continue
        if "=" not in raw_line:
            raise ValueError(f"malformed line: {raw_line!r}")
        k, v = raw_line.split("=", 1)
        if current is None:
            header[k] = v
        else:
            if k in sections[current]:
                raise ValueError(f"duplicate key {k!r} in [{current}]")
            sections[current][k] = v

    if header.get("schema") != "gxpdraw-report-v1":
        raise ValueError(f"unsupported schema: {header.get('schema')!r}")
    if header.get("tool") != "GXPDRAW":
        raise ValueError(f"unexpected tool: {header.get('tool')!r}")
    if header.get("scene_width") != "128" or header.get("scene_height") != "128":
        raise ValueError("unexpected scene dimensions")
    if "environment" not in sections or "summary" not in sections:
        raise ValueError("missing [environment] or [summary] section")

    counts = {
        "pass_accel": 0,
        "pass_converter_sw": 0,
        "pass_software": 0,
        "fail_pixels": 0,
        "unavailable": 0,
        "error": 0,
    }
    app_local_modules = 0
    backends = {}

    for sec_name, kv in sections.items():
        if not sec_name.startswith("backend."):
            continue
        bid = sec_name[len("backend."):]
        status = kv.get("status", "")
        origin = kv.get("module_origin", "")
        rclass = kv.get("renderer_class", "")
        if status not in VALID_STATUS:
            raise ValueError(f"{bid}: invalid status {status!r}")
        if origin not in VALID_ORIGIN:
            raise ValueError(f"{bid}: invalid module_origin {origin!r}")
        if rclass not in VALID_CLASS:
            raise ValueError(f"{bid}: invalid renderer_class {rclass!r}")

        avail = int(kv.get("available", "-1"))
        pix_pass = int(kv.get("pixels_passed", "-1"))
        accel = int(kv.get("accelerated", "-1"))
        checks_passed = int(kv.get("checks_passed", "-1"))
        checks_total = int(kv.get("checks_total", "-1"))
        max_delta = int(kv.get("max_channel_delta", "-1"))

        is_pass_status = status in ("pass_accel", "pass_converter_sw", "pass_software")
        if pix_pass != (1 if is_pass_status else 0):
            raise ValueError(f"{bid}: pixels_passed inconsistent with status {status}")
        if accel != (1 if status == "pass_accel" else 0):
            raise ValueError(f"{bid}: accelerated inconsistent with status {status}")
        if status == "unavailable" and avail != 0:
            raise ValueError(f"{bid}: unavailable backend cannot have available={avail}")
        if is_pass_status and avail != 1:
            raise ValueError(f"{bid}: passing backend must have available=1")
        if status == "pass_converter_sw" and origin != "app_local":
            raise ValueError(f"{bid}: pass_converter_sw requires module_origin=app_local")
        if status == "pass_software" and origin == "app_local":
            raise ValueError(f"{bid}: app_local software pass must use pass_converter_sw")

        probes = {}
        passed_count = 0
        obs_max_delta = 0
        for k, v in kv.items():
            if not k.startswith("probe."):
                continue
            pname = k[len("probe."):]
            m = PROBE_RE.match(v)
            if not m:
                raise ValueError(f"{bid}: malformed probe {k}={v!r}")
            exp_hex, act_hex, d_str, t_str, verdict = m.groups()
            delta = int(d_str)
            tol = int(t_str)
            exp_r, exp_g, exp_b = int(exp_hex[0:2], 16), int(exp_hex[2:4], 16), int(exp_hex[4:6], 16)
            act_r, act_g, act_b = int(act_hex[0:2], 16), int(act_hex[2:4], 16), int(act_hex[4:6], 16)
            calc_delta = max(abs(exp_r - act_r), abs(exp_g - act_g), abs(exp_b - act_b))
            if calc_delta != delta:
                raise ValueError(
                    f"{bid}.{pname}: delta {delta} does not match RGB diff {calc_delta}"
                )
            if (verdict == "pass") and (delta > tol):
                raise ValueError(f"{bid}.{pname}: marked pass with delta {delta} > tol {tol}")
            if verdict == "pass":
                passed_count += 1
            if delta > obs_max_delta:
                obs_max_delta = delta
            probes[pname] = {
                "expected": exp_hex,
                "actual": act_hex,
                "delta": delta,
                "tol": tol,
                "passed": verdict == "pass",
            }

        if len(probes) != checks_total:
            raise ValueError(
                f"{bid}: checks_total={checks_total} != probe lines ({len(probes)})"
            )
        if passed_count != checks_passed:
            raise ValueError(
                f"{bid}: checks_passed={checks_passed} != passed probe lines ({passed_count})"
            )
        if obs_max_delta != max_delta:
            raise ValueError(
                f"{bid}: max_channel_delta={max_delta} != observed ({obs_max_delta})"
            )
        if is_pass_status and (checks_total == 0 or checks_passed != checks_total):
            raise ValueError(f"{bid}: passing status requires all probes to pass")
        if status == "fail_pixels" and (checks_total == 0 or checks_passed == checks_total):
            raise ValueError(f"{bid}: fail_pixels requires >=1 failed probe")

        counts[status] += 1
        if origin == "app_local":
            app_local_modules += 1

        backends[bid] = {
            "status": status,
            "available": bool(avail),
            "pixels_passed": bool(pix_pass),
            "accelerated": bool(accel),
            "renderer_class": rclass,
            "reason": kv.get("reason", ""),
            "module_name": kv.get("module_name", ""),
            "module_origin": origin,
            "module_sha256": kv.get("module_sha256", ""),
            "pixel_format": kv.get("pixel_format", ""),
            "checks_passed": checks_passed,
            "checks_total": checks_total,
            "max_channel_delta": max_delta,
            "canvas_sha256": kv.get("canvas_sha256", ""),
        }

    summary = sections["summary"]
    if int(summary.get("backends_run", "-1")) != len(backends):
        raise ValueError("summary.backends_run mismatch")
    for k, v in counts.items():
        if int(summary.get(k, "-1")) != v:
            raise ValueError(f"summary.{k} mismatch: expected {v}, got {summary.get(k)}")
    if int(summary.get("app_local_modules", "-1")) != app_local_modules:
        raise ValueError("summary.app_local_modules mismatch")

    if counts["fail_pixels"] > 0 or counts["error"] > 0:
        exp_verdict = "fail"
    elif counts["pass_accel"] > 0:
        exp_verdict = "accel_pass"
    elif counts["pass_converter_sw"] > 0:
        exp_verdict = "converter_sw_pass"
    elif counts["pass_software"] > 0:
        exp_verdict = "software_only"
    else:
        exp_verdict = "all_unavailable"

    if summary.get("overall_verdict") != exp_verdict:
        raise ValueError(
            f"summary.overall_verdict mismatch: expected {exp_verdict}, got {summary.get('overall_verdict')}"
        )

    if strict_pass and (counts["fail_pixels"] > 0 or counts["error"] > 0):
        raise ValueError("strict-pass failed: report contains pixel or runtime failures")

    env = sections["environment"]
    return {
        "schema": header["schema"],
        "integrity_ok": True,
        "report_sha256": actual_sha,
        "tool_sha256": header.get("tool_sha256", ""),
        "os": {
            "name": env.get("os_name", ""),
            "major": int(env.get("os_major", "0")),
            "minor": int(env.get("os_minor", "0")),
            "build": int(env.get("os_build", "0")),
            "csd": env.get("os_csd", ""),
            "desktop": f"{env.get('desktop_width', '0')}x{env.get('desktop_height', '0')}x{env.get('desktop_bpp', '0')}",
            "display_driver": env.get("display_driver", ""),
        },
        "overall_verdict": exp_verdict,
        "counts": counts,
        "app_local_modules": app_local_modules,
        "backends": backends,
    }


def compare_reports(base: dict, alt: dict) -> dict:
    all_ids = sorted(set(base["backends"]) | set(alt["backends"]))
    delta = {}
    for bid in all_ids:
        b = base["backends"].get(bid)
        a = alt["backends"].get(bid)
        delta[bid] = {
            "baseline_status": b["status"] if b else "absent",
            "candidate_status": a["status"] if a else "absent",
            "baseline_origin": b["module_origin"] if b else "absent",
            "candidate_origin": a["module_origin"] if a else "absent",
            "module_changed": (b["module_sha256"] if b else "") != (a["module_sha256"] if a else ""),
            "canvas_match": bool(
                b and a and b["canvas_sha256"] != "none" and b["canvas_sha256"] == a["canvas_sha256"]
            ),
            "promoted_to_accel": bool(
                a and a["status"] == "pass_accel" and (not b or b["status"] != "pass_accel")
            ),
            "regressed": bool(
                a and a["status"] in ("fail_pixels", "error")
                and (not b or b["status"] not in ("fail_pixels", "error"))
            ),
        }
    return {
        "baseline_sha256": base["report_sha256"],
        "candidate_sha256": alt["report_sha256"],
        "baseline_verdict": base["overall_verdict"],
        "candidate_verdict": alt["overall_verdict"],
        "backends": delta,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "reports",
        nargs="+",
        type=Path,
        help="Report file to verify, or BASELINE CANDIDATE reports to compare",
    )
    ap.add_argument(
        "--compare",
        action="store_true",
        help="Compare BASELINE report against CANDIDATE report (e.g. stock vs app-local converter)",
    )
    ap.add_argument(
        "--strict-pass",
        action="store_true",
        help="Exit non-zero if any backend has fail_pixels or error",
    )
    args = ap.parse_intermixed_args()

    if args.compare or len(args.reports) == 2:
        if len(args.reports) != 2:
            print("gxpdraw report verification failed: --compare requires BASELINE and CANDIDATE paths", file=sys.stderr)
            return 2
    elif len(args.reports) != 1:
        print("gxpdraw report verification failed: expected 1 report (or 2 with --compare)", file=sys.stderr)
        return 2

    try:
        base = parse_and_verify(args.reports[0].read_bytes(), strict_pass=args.strict_pass)
        if len(args.reports) == 2:
            alt = parse_and_verify(args.reports[1].read_bytes(), strict_pass=args.strict_pass)
            print(json.dumps(compare_reports(base, alt), indent=2))
        else:
            print(json.dumps(base, indent=2))
    except (OSError, UnicodeDecodeError, ValueError) as exc:
        print(f"gxpdraw report verification failed: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
