#!/usr/bin/env python3
"""Portable NT 5.2 AMD64 (Windows XP Professional x64 SP2) media & PE32+ ABI audit.

Validates guest PE32+ (.SYS, .EXE, .DLL) binaries—especially AMD64 kernel drivers—
against genuine Microsoft Windows XP Professional x64 Edition SP2 ISO exports under
/AMD64/ (loose uncompressed/compressed .DL_/.SY_/.EX_ files plus SP2.CAB, SP1.CAB,
and DRIVER.CAB), verifies PE32+ / AMD64 NT 5.2 ABI invariants (.pdata RUNTIME_FUNCTION
and UNWIND_INFO v1, DIR64-only kernel base relocations, CheckSum, section/image layout,
no user-mode/delay-load/TLS imports in kernel drivers, no x86-decorated import names,
and multi-variant UP/MP NTOSKRNL.EXE + HAL.DLL export parity), and optionally
inventories inbox AMD64 PCI network adapter IDs and storage INF / TXTSETUP.SIF support.

Reads ONLY strictly whitelisted files under /AMD64/ on verified ISO9660 images.
Never reads /I386/ WOW64 files, product keys, credentials, answer files
(WINNT.SIF/UNATTEND.*), SETUPP.INI, $OEM$, or installed OS directories.
"""

from __future__ import annotations

import argparse
import datetime
import json
import pathlib
import platform
import sys
from typing import Dict, List, Optional, Sequence

sys.dont_write_bytecode = True
SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from iso_media import (
    MediaToolError,
    WhitelistViolationError,
    describe_whitelist_policy,
)
from nt5_media_audit import (
    audit_single_iso,
    discover_guest_binaries,
    print_console_summary,
    render_markdown_report,
)
from pe_audit import (
    IMAGE_SUBSYSTEM_NATIVE,
    PEInfo,
    parse_pe_file,
)


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description=(
            "Portable NT 5.2 AMD64 (Windows XP Professional x64 Edition SP2) whitelisted ISO media "
            "and PE32+ driver import/ABI audit. Uses only genuine OS exports under /AMD64/."
        ),
    )
    p.add_argument(
        "--xp64-iso",
        "--iso",
        dest="xp64_iso",
        action="append",
        default=[],
        metavar="ISO",
        help="Vanilla Windows XP Professional x64 Edition SP2 ISO (repeatable)",
    )
    p.add_argument(
        "--guest",
        action="append",
        default=[],
        metavar="PATH",
        help="Guest PE32+ .SYS/.EXE/.DLL file or directory (e.g. build/x64) to audit (repeatable)",
    )
    p.add_argument(
        "--drivers-only",
        action="store_true",
        help="Audit only kernel-mode binaries (.SYS and NATIVE-subsystem .DLL) from --guest paths",
    )
    p.add_argument(
        "--expected-sha1",
        metavar="HEX",
        help="Require the ISO SHA-1 digest to match this published hex value",
    )
    p.add_argument(
        "--expected-sha256",
        metavar="HEX",
        help="Require the ISO SHA-256 digest to match this published hex value",
    )
    p.add_argument("--inventory-net", action="store_true", help="Inventory inbox AMD64 PCI network IDs (/AMD64/NET*.IN_)")
    p.add_argument("--inventory-storage", action="store_true", help="Inventory inbox AMD64 storage INFs and TXTSETUP.SIF")
    p.add_argument("--no-inventory", action="store_true", help="Skip network and storage INF inventories (faster import/ABI check)")
    p.add_argument(
        "--iso-tool",
        choices=["auto", "xorriso", "7zz", "7z", "bsdtar"],
        default="auto",
        help="ISO extraction backend (default: auto)",
    )
    p.add_argument(
        "--cab-tool",
        choices=["auto", "cabextract", "7zz", "7z", "bsdtar"],
        default="auto",
        help="CAB decompression backend (default: auto)",
    )
    p.add_argument("--json", dest="json_out", metavar="PATH", help="Write full structured JSON audit report")
    p.add_argument("--markdown", dest="md_out", metavar="PATH", help="Write Markdown audit summary report")
    p.add_argument("--no-iso-hash", action="store_true", help="Skip SHA-1/SHA-256 hashing of full ISO files (ignored if --expected-sha* is set)")
    p.add_argument("--strict-warnings", action="store_true", help="Treat PE, ABI, and media warnings as audit failures")
    p.add_argument("--show-whitelist", action="store_true", help="Print the strict read-only /AMD64/ whitelist policy as JSON and exit")
    p.add_argument("--verbose", action="store_true", help="Show per-module resolution details and info findings")
    return p


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if args.show_whitelist:
        print(json.dumps(describe_whitelist_policy(arch="amd64"), indent=2))
        return 0

    iso_paths = [pathlib.Path(p).expanduser() for p in args.xp64_iso]
    if not iso_paths:
        parser.error("Provide at least one Windows XP Professional x64 SP2 ISO via --xp64-iso / --iso (or use --show-whitelist)")

    if args.no_inventory:
        run_net_inv = False
        run_storage_inv = False
    elif args.inventory_net or args.inventory_storage:
        run_net_inv = bool(args.inventory_net)
        run_storage_inv = bool(args.inventory_storage)
    else:
        run_net_inv = True
        run_storage_inv = True

    try:
        guest_paths = discover_guest_binaries(args.guest)
    except (FileNotFoundError, ValueError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 2

    if not guest_paths and not run_net_inv and not run_storage_inv:
        print("Error: Nothing to audit (specify --guest and/or leave inventory enabled).", file=sys.stderr)
        return 2

    guest_pes: List[PEInfo] = []
    sibling_guests: Dict[str, PEInfo] = {}
    for gp in guest_paths:
        pe = parse_pe_file(gp, parse_imports=True, parse_exports=True, parse_version=True, parse_abi=True)
        sibling_guests[gp.name.upper()] = pe
        if args.drivers_only:
            ext = gp.suffix.upper()
            is_driver = (ext == ".SYS") or (ext == ".DLL" and pe.subsystem == IMAGE_SUBSYSTEM_NATIVE)
            if not is_driver:
                continue
        guest_pes.append(pe)

    if args.guest and args.drivers_only and not guest_pes and not run_net_inv and not run_storage_inv:
        print("Error: --drivers-only matched zero kernel-mode binaries in the provided --guest paths.", file=sys.stderr)
        return 2

    iso_reports: List[dict] = []
    try:
        for iso_path in iso_paths:
            iso_reports.append(
                audit_single_iso(
                    iso_path=iso_path,
                    declared_target="winxp_x64",
                    guest_pes=guest_pes,
                    sibling_guests=sibling_guests,
                    run_net_inv=run_net_inv,
                    run_storage_inv=run_storage_inv,
                    iso_tool=args.iso_tool,
                    cab_tool=args.cab_tool,
                    strict_warnings=args.strict_warnings,
                    compute_iso_sha256=not args.no_iso_hash,
                    arch="amd64",
                    allowed_targets=("winxp_x64",),
                    expected_sha1=args.expected_sha1,
                    expected_sha256=args.expected_sha256,
                )
            )
    except (MediaToolError, WhitelistViolationError, OSError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 2

    overall_passed = all(r["passed"] for r in iso_reports)
    report = {
        "schema_version": 1,
        "architecture": "amd64",
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "host": {
            "system": platform.system(),
            "release": platform.release(),
            "machine": platform.machine(),
            "python": platform.python_version(),
        },
        "overall_passed": overall_passed,
        "whitelist_policy": describe_whitelist_policy(arch="amd64"),
        "iso_audits": iso_reports,
    }

    if args.json_out:
        out_p = pathlib.Path(args.json_out).expanduser()
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.md_out:
        md_p = pathlib.Path(args.md_out).expanduser()
        md_p.parent.mkdir(parents=True, exist_ok=True)
        md_p.write_text(
            render_markdown_report(report, title="NT 5.2 AMD64 (Windows XP Professional x64 SP2) Media & PE32+ Audit Report"),
            encoding="utf-8",
        )

    print_console_summary(
        report,
        verbose=args.verbose,
        title="NT 5.2 AMD64 (Windows XP x64 SP2) Media & PE32+ Audit",
    )
    return 0 if overall_passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
