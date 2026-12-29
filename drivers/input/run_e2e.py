#!/usr/bin/env python3
"""Host-automated E2E cross-build, NT 5.0 PE32 ABI audit, and desktop simulation for GlassXP input."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


INPUT_DIR = Path(__file__).resolve().parent
REPO_ROOT = INPUT_DIR.parent.parent


def sha256_file(path: Path) -> str:
    h = sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def run_cmd(cmd, cwd=None):
    res = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(map(str, cmd))}\n"
            f"STDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}"
        )
    return res.stdout


def git_head(repo: Path) -> str:
    try:
        return run_cmd(["git", "-C", str(repo), "rev-parse", "HEAD"]).strip()
    except RuntimeError:
        return "UNKNOWN"


def parse_pe_imports(objdump: str, exe: Path):
    out = run_cmd([objdump, "-p", str(exe)])
    dlls = {}
    cur = None
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("DLL Name:"):
            cur = s.split(":", 1)[1].strip()
            dlls[cur] = []
        elif cur:
            parts = s.split()
            if len(parts) == 4 and parts[1] == "<none>":
                dlls[cur].append(parts[3])
    return dlls


def build_and_verify_pe(make_dir: Path, out_dir: Path, name: str, objdump: str):
    p1 = out_dir / "build1" / name
    p2 = out_dir / "build2" / name
    run_cmd(["make", "-C", str(make_dir), f"OUT={p1}", "all", "verify"])
    run_cmd(["make", "-C", str(make_dir), f"OUT={p2}", "all", "verify"])
    h1 = sha256_file(p1)
    h2 = sha256_file(p2)
    if h1 != h2:
        raise RuntimeError(f"Non-reproducible build for {name}: {h1} != {h2}")
    imports = parse_pe_imports(objdump, p1)
    return {
        "binary": name,
        "size_bytes": p1.stat().st_size,
        "sha256": h1,
        "reproducible": True,
        "pe_target": "NT_5_0_PE32_I486_NO_CRT_NO_PORT_IO",
        "dlls": {k: sorted(v) for k, v in sorted(imports.items())},
        "total_imports": sum(len(v) for v in imports.values()),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work-dir", type=Path, help="Separate temp directory for outputs and evidence")
    parser.add_argument("--keep", action="store_true", help="Keep auto-created temp directory")
    parser.add_argument("--cc", default=os.environ.get("HOST_CC", "cc"), help="Host C compiler")
    parser.add_argument("--objdump", default=os.environ.get("OBJDUMP", "i686-w64-mingw32-objdump"))
    args = parser.parse_args()

    created_tmp = False
    if args.work_dir:
        work = args.work_dir.resolve()
        work.mkdir(parents=True, exist_ok=True)
    else:
        work = Path(tempfile.mkdtemp(prefix="glassxp-input-e2e-")).resolve()
        created_tmp = True

    try:
        pe_dir = work / "pe"
        if pe_dir.exists():
            shutil.rmtree(pe_dir)
        pe_input = build_and_verify_pe(INPUT_DIR, pe_dir, "GXPINPUT.EXE", args.objdump)

        sim_bin = work / "e2e_host_test"
        run_cmd([
            args.cc, "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror",
            str(INPUT_DIR / "e2e_host_test.c"), "-o", str(sim_bin),
        ])

        sim_dir = work / "sim"
        if sim_dir.exists():
            shutil.rmtree(sim_dir)
        sim_dir.mkdir(parents=True, exist_ok=True)
        sim_out = run_cmd([str(sim_bin), str(sim_dir)])
        sim_report = json.loads(sim_out.strip())
        if sim_report.get("result") != "PASS" or sim_report.get("failures") != 0:
            raise RuntimeError(f"Host E2E simulation failed: {sim_report}")

        compiler_ver = run_cmd(["i686-w64-mingw32-gcc", "--version"]).splitlines()[0].strip()

        evidence = {
            "suite": "glassxp-nt5-input-e2e",
            "result": "PASS",
            "qualification_level": "CROSS_BUILD_AND_HOST_SIMULATION_ONLY",
            "glassxp_commit": git_head(REPO_ROOT),
            "cross_compiler": compiler_ver,
            "pe_builds": {
                "GXPINPUT.EXE": pe_input,
            },
            "host_desktop_e2e": sim_report,
            "simulated_os_profiles": [
                "WIN2000_PRO_SP4_5_0_2195_3BYTE_PS2_FALLBACK_AND_REBOOT",
                "WIN2000_PRO_SP4_5_0_2195_NATIVE_PS2_AND_USB_WHEEL_NO_DOUBLE_SCROLL",
                "WINXP_PRO_SP3_5_1_2600_NATIVE_WHEEL_ATTACHCONSOLE_AND_3BYTE_FALLBACK",
                "GXP_BRIDGE_VALIDATION_DISCONNECT_RECONNECT_AND_ROBUSTNESS",
                "WIN2000_AND_WINXP_BOUNDED_PRIVACY_SAFE_OBSERVE_WIN32_INPUT_CHECK",
            ],
            "on_guest_verification": {
                "windows_2000_pro_sp4_x86": "UNVERIFIED_PENDING_DISPOSABLE_GUEST_RUN",
                "windows_xp_pro_sp3_x86": "UNVERIFIED_PENDING_DISPOSABLE_GUEST_RUN",
            },
        }
        report_path = work / "e2e-evidence.json"
        report_path.write_text(json.dumps(evidence, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        print(json.dumps(evidence, indent=2, sort_keys=True))
        print(f"Evidence written to: {report_path}", file=sys.stderr)
        return 0
    finally:
        if created_tmp and not args.keep:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
