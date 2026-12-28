#!/usr/bin/env python3
"""End-to-end verification for GlassXP NT5 DCP panel driver and GXPPANEL.EXE.

Runs:
1. Pure-Python NT5 PE32 compatibility audit (Win2000 SP4 + WinXP SP3) on
   GXPPANEL.EXE and optionally the linked GXP.SYS bridge driver.
2. Host-compiled verbatim E2E suite (with ASan/UBSan when supported) exercising
   gxppanel.c -> simulated NT5 bridge -> panel_kernel.c -> strict DXP1 port
   emulator across all failure modes (P01..P15, U01..U12).
3. Emits a verifiable, repeatable JSON report artifact with zero host paths.
"""

from __future__ import annotations

import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools/media"))
from pe_audit import check_pe_compatibility, parse_pe_bytes


def audit_pe(path: Path, role_ext: str) -> dict:
    data = path.read_bytes()
    pe = parse_pe_bytes(data, path.name)
    w2k_errs = [
        f.message for f in check_pe_compatibility(pe, "win2000", role_ext) if f.severity == "error"
    ]
    wxp_errs = [
        f.message for f in check_pe_compatibility(pe, "winxp", role_ext) if f.severity == "error"
    ]
    if w2k_errs or wxp_errs:
        raise RuntimeError(f"PE compatibility error in {path.name}: w2k={w2k_errs} wxp={wxp_errs}")
    if pe.timestamp != 0:
        raise RuntimeError(f"Non-zero PE timestamp in {path.name}: {pe.timestamp}")
    if role_ext == ".sys" and not pe.checksum_valid:
        raise RuntimeError(f"Invalid PE checksum in {path.name}")
    imports = sorted(f"{imp.module}!{imp.display_symbol()}" for imp in pe.imports)
    return {
        "name": path.name,
        "size": len(data),
        "sha256": sha256(data).hexdigest(),
        "machine": f"0x{pe.machine:04x}",
        "subsystem": pe.subsystem_name,
        "os_version": f"{pe.os_version[0]}.{pe.os_version[1]}",
        "subsystem_version": f"{pe.subsystem_version[0]}.{pe.subsystem_version[1]}",
        "checksum_valid": pe.checksum_valid,
        "has_relocs": pe.has_relocs,
        "timestamp": pe.timestamp,
        "imports": imports,
        "win2000_sp4_ok": True,
        "winxp_sp3_ok": True,
    }


def compile_host_e2e(host_cc: str, work_dir: Path) -> tuple[Path, list[str]]:
    exe = work_dir / "panel_e2e_host"
    base_cmd = [
        host_cc,
        "-std=c99",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-DGXP_PANEL_HOST_TEST",
        "-I" + str(HERE / "test_inc"),
        "-I" + str(HERE),
        str(HERE / "e2e_host_test.c"),
        str(HERE / "panel_kernel.c"),
        str(HERE / "gxppanel.c"),
        "-o",
        str(exe),
    ]
    san_flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    try:
        subprocess.run([base_cmd[0], *san_flags, *base_cmd[1:]], check=True, capture_output=True)
        return exe, san_flags
    except subprocess.CalledProcessError:
        subprocess.run(base_cmd, check=True)
        return exe, []


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--binary", type=Path, required=True, help="Path to built GXPPANEL.EXE")
    ap.add_argument("--bridge-sys", type=Path, help="Optional path to built GXP.SYS")
    ap.add_argument("--host-cc", default="cc", help="Host C compiler")
    ap.add_argument("--work-dir", type=Path, required=True, help="Private temporary working directory")
    ap.add_argument("--report", type=Path, help="Optional path to write JSON verification artifact")
    args = ap.parse_args()

    args.work_dir.mkdir(parents=True, exist_ok=True)
    user_audit = audit_pe(args.binary, ".exe")
    bridge_audit = audit_pe(args.bridge_sys, ".sys") if args.bridge_sys else None

    exe, san_flags = compile_host_e2e(args.host_cc, args.work_dir)
    host_json = args.work_dir / "host_e2e.json"
    tmp_out = args.work_dir / "panel_out_test.txt"
    subprocess.run(
        [str(exe), "--report", str(host_json), "--tmp-out", str(tmp_out)],
        check=True,
    )
    host_result = json.loads(host_json.read_text(encoding="utf-8"))
    if not host_result.get("passed"):
        raise RuntimeError(f"Host E2E suite failed: {host_result}")

    artifact = {
        "schema": "glassxp.panel.verify.v1",
        "gxppanel_pe": user_audit,
        "bridge_sys_pe": bridge_audit,
        "host_sanitizers": san_flags,
        "host_e2e": host_result,
        "passed": True,
    }
    text = json.dumps(artifact, indent=2, sort_keys=True) + "\n"
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(text, encoding="utf-8")
    print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
