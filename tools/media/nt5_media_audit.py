#!/usr/bin/env python3
"""Portable NT5 x86 (Windows 2000 Professional SP4 & XP Professional SP3) media audit.

Checks actual PE imports of guest .EXE/.SYS/.DLL binaries against original vanilla
Windows 2000 SP4 and Windows XP SP3 ISO exports (including compressed .DL_/.SY_/.EX_
files, DRIVER.CAB/SP*.CAB archives, multi-variant NTOSKRNL/HAL binaries, ordinal
imports, delay-load imports, and forwarded export chains), verifies PE machine and
version compatibility, and optionally inventories inbox network PCI IDs and storage
INF / TXTSETUP.SIF support.

Reads ONLY strictly whitelisted files under /I386/ on verified ISO9660 images.
Never reads product keys, credentials, answer files (WINNT.SIF/UNATTEND.*), $OEM$,
or installed OS directories.
"""

from __future__ import annotations

import argparse
import datetime
import json
import pathlib
import platform
import sys
from typing import Dict, List, Optional, Sequence, Set, Tuple

# Ensure sibling modules in tools/media/ resolve regardless of caller CWD
# and avoid leaving untracked __pycache__/ bytecode in the repository tree.
sys.dont_write_bytecode = True
SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from inf_inventory import inventory_network_pci, inventory_storage_support
from iso_media import (
    DENIED_FILENAMES,
    MediaToolError,
    ResolvedMediaBinary,
    WhitelistViolationError,
    WhitelistedNT5Media,
    describe_whitelist_policy,
)
from pe_audit import (
    AMD64_MISSING_IMPORT_HINTS,
    PEExportEntry,
    PEImportEntry,
    PEInfo,
    TARGET_OS_LABELS,
    check_pe_compatibility,
    parse_pe_file,
)

GUEST_EXTENSIONS = frozenset({".EXE", ".SYS", ".DLL"})
MAX_FORWARDER_DEPTH = 16


def discover_guest_binaries(targets: Sequence[str]) -> List[pathlib.Path]:
    """Expand file/directory arguments into a sorted, deduplicated list of guest binaries."""
    found: List[pathlib.Path] = []
    seen: Set[pathlib.Path] = set()
    for raw in targets:
        p = pathlib.Path(raw).expanduser().resolve()
        if not p.exists():
            raise FileNotFoundError(f"Guest target does not exist: {raw}")
        if p.is_file():
            if p not in seen:
                seen.add(p)
                found.append(p)
        elif p.is_dir():
            for item in sorted(p.rglob("*")):
                if item.is_file() and item.suffix.upper() in GUEST_EXTENSIONS:
                    rp = item.resolve()
                    if rp not in seen:
                        seen.add(rp)
                        found.append(rp)
        else:
            raise ValueError(f"Guest target is neither a file nor directory: {raw}")
    return found


def _lookup_export(
    pe: PEInfo,
    symbol_name: Optional[str],
    ordinal: Optional[int],
) -> Tuple[Optional[PEExportEntry], Optional[str]]:
    """Look up an export by case-sensitive name or ordinal. Returns (entry, diagnostic_hint)."""
    if symbol_name is not None:
        exp = pe.exports_by_name.get(symbol_name)
        if exp is not None:
            return exp, None
        ci = pe.exports_lower_index.get(symbol_name.lower())
        if ci:
            return None, f"case mismatch: media exports {', '.join(ci)}"
        return None, None
    if ordinal is not None:
        return pe.exports_by_ordinal.get(ordinal), None
    return None, "empty import descriptor"


def _resolve_forwarder_module(
    media: WhitelistedNT5Media,
    fwd_mod_upper: str,
    has_ext: bool,
) -> Tuple[str, List[ResolvedMediaBinary]]:
    """Resolve a forwarder target module (handling implicit .DLL / .EXE / .SYS)."""
    if has_ext:
        return fwd_mod_upper, media.resolve_module_variants(fwd_mod_upper)
    for ext in (".DLL", ".EXE", ".SYS"):
        cand = fwd_mod_upper + ext
        variants = media.resolve_module_variants(cand)
        if variants:
            return cand, variants
    return fwd_mod_upper + ".DLL", []


def _resolve_export_chain(
    media: WhitelistedNT5Media,
    module_upper: str,
    symbol_name: Optional[str],
    ordinal: Optional[int],
    visited: Set[Tuple[str, str]],
    depth: int = 0,
) -> Tuple[bool, str, List[str], List[dict]]:
    """Resolve (module, symbol/ordinal) across all x86 variants of `module` and follow forwarders.

    Returns (ok, status_code, forwarder_chains, per_variant_results).
    """
    sym_key = symbol_name if symbol_name is not None else f"#{ordinal}"
    visit_key = (module_upper, sym_key)
    if depth > MAX_FORWARDER_DEPTH:
        return False, "forwarder_depth_exceeded", [], []
    if visit_key in visited:
        return False, "forwarder_cycle", [], []
    next_visited = set(visited)
    next_visited.add(visit_key)

    if module_upper in DENIED_FILENAMES:
        return False, "blocked_by_whitelist", [], []

    variants = media.resolve_module_variants(module_upper)
    if not variants:
        return False, "missing_module", [], []

    per_variant: List[dict] = []
    chains: List[str] = []
    ok_count = 0
    missing_count = 0
    broken_fwd_count = 0

    for var in variants:
        exp, hint = _lookup_export(var.pe, symbol_name, ordinal)
        if exp is None:
            missing_count += 1
            if hint is None and media.arch == "amd64" and symbol_name is not None:
                hint = AMD64_MISSING_IMPORT_HINTS.get((module_upper, symbol_name))
            per_variant.append({
                "variant": var.logical_name,
                "source": var.source_desc,
                "file_version": var.pe.version_info.file_version_str if var.pe.version_info else None,
                "status": "missing_symbol",
                "hint": hint,
            })
            continue

        if exp.forwarder:
            if not exp.forwarder_module or (exp.forwarder_symbol is None and exp.forwarder_ordinal is None):
                broken_fwd_count += 1
                per_variant.append({
                    "variant": var.logical_name,
                    "source": var.source_desc,
                    "status": "malformed_forwarder",
                    "forwarder": exp.forwarder,
                })
                continue
            tgt_mod, _tgt_vars = _resolve_forwarder_module(media, exp.forwarder_module, exp.forwarder_has_ext)
            fwd_ok, fwd_status, sub_chains, _ = _resolve_export_chain(
                media,
                tgt_mod,
                exp.forwarder_symbol,
                exp.forwarder_ordinal,
                next_visited,
                depth + 1,
            )
            hop = f"{var.logical_name}!{sym_key} -> {exp.forwarder}"
            if sub_chains:
                hop = f"{var.logical_name}!{sym_key} -> {sub_chains[0]}"
            if fwd_ok:
                ok_count += 1
                chains.append(hop)
                per_variant.append({
                    "variant": var.logical_name,
                    "source": var.source_desc,
                    "file_version": var.pe.version_info.file_version_str if var.pe.version_info else None,
                    "status": "ok_forwarded",
                    "ordinal": exp.ordinal,
                    "forwarder": exp.forwarder,
                    "chain": hop,
                })
            else:
                broken_fwd_count += 1
                per_variant.append({
                    "variant": var.logical_name,
                    "source": var.source_desc,
                    "status": f"broken_forwarder:{fwd_status}",
                    "forwarder": exp.forwarder,
                })
        else:
            ok_count += 1
            per_variant.append({
                "variant": var.logical_name,
                "source": var.source_desc,
                "file_version": var.pe.version_info.file_version_str if var.pe.version_info else None,
                "status": "ok",
                "ordinal": exp.ordinal,
            })

    if ok_count == len(variants):
        return True, ("ok_forwarded" if chains else "ok"), chains, per_variant
    if broken_fwd_count and missing_count == 0 and ok_count == 0:
        return False, "broken_forwarder", chains, per_variant
    if ok_count > 0:
        return False, "variant_mismatch", chains, per_variant
    return False, "missing_symbol", chains, per_variant


def audit_guest_against_media(
    guest_pe: PEInfo,
    target_os: str,
    media: WhitelistedNT5Media,
    sibling_guests: Dict[str, PEInfo],
    strict_warnings: bool = False,
) -> dict:
    """Audit a single parsed guest PE binary against target OS rules and media exports."""
    pe_findings = check_pe_compatibility(guest_pe, target_os)

    import_results: List[dict] = []
    module_summary: Dict[str, dict] = {}
    resolved_count = 0
    failed_count = 0
    forwarded_count = 0
    delay_load_count = 0
    sibling_resolved_count = 0

    for imp in guest_pe.imports:
        if imp.is_delay_load:
            delay_load_count += 1

        ok, status, chains, per_variant = _resolve_export_chain(
            media,
            imp.module,
            imp.name,
            imp.ordinal,
            visited=set(),
            depth=0,
        )

        sibling_source = None
        if not ok and status == "missing_module" and imp.module in sibling_guests:
            sib_pe = sibling_guests[imp.module]
            exp, hint = _lookup_export(sib_pe, imp.name, imp.ordinal)
            if exp is not None:
                if exp.forwarder and exp.forwarder_module:
                    tgt_mod, _ = _resolve_forwarder_module(media, exp.forwarder_module, exp.forwarder_has_ext)
                    fwd_ok, fwd_status, sub_chains, _ = _resolve_export_chain(
                        media, tgt_mod, exp.forwarder_symbol, exp.forwarder_ordinal, visited=set(), depth=1
                    )
                    if fwd_ok:
                        ok = True
                        status = "ok_guest_sibling_forwarded"
                        sibling_source = sib_pe.path
                        sibling_resolved_count += 1
                        chains = [f"{imp.module}!{imp.display_symbol()} -> {exp.forwarder}"] + sub_chains
                    else:
                        status = f"broken_sibling_forwarder:{fwd_status}"
                        sibling_source = sib_pe.path
                else:
                    ok = True
                    status = "ok_guest_sibling"
                    sibling_source = sib_pe.path
                    sibling_resolved_count += 1
            else:
                status = "missing_symbol_in_sibling"
                sibling_source = sib_pe.path
                per_variant = [{"variant": imp.module, "source": sib_pe.path, "status": "missing_symbol", "hint": hint}]

        if ok:
            resolved_count += 1
            if "forwarded" in status:
                forwarded_count += 1
        else:
            failed_count += 1

        mod_rec = module_summary.setdefault(
            imp.module,
            {
                "module": imp.module,
                "total_imports": 0,
                "resolved_imports": 0,
                "failed_imports": 0,
                "variants": [],
                "guest_sibling": sibling_source,
            },
        )
        mod_rec["total_imports"] += 1
        if ok:
            mod_rec["resolved_imports"] += 1
        else:
            mod_rec["failed_imports"] += 1
        if sibling_source:
            mod_rec["guest_sibling"] = sibling_source
        if per_variant and not mod_rec["variants"]:
            mod_rec["variants"] = [
                {
                    "variant": v.get("variant"),
                    "source": v.get("source"),
                    "file_version": v.get("file_version"),
                }
                for v in per_variant
            ]

        import_results.append({
            "module": imp.module,
            "raw_module": imp.raw_module,
            "symbol": imp.display_symbol(),
            "is_ordinal": imp.ordinal is not None,
            "is_delay_load": imp.is_delay_load,
            "ok": ok,
            "status": status,
            "forwarder_chains": chains,
            "guest_sibling": sibling_source,
            "variants": per_variant,
        })

    error_findings = [f for f in pe_findings if f.severity == "error"]
    warn_findings = [f for f in pe_findings if f.severity == "warning"]
    passed = (len(error_findings) == 0) and (failed_count == 0)
    if strict_warnings and warn_findings:
        passed = False

    return {
        "guest_path": guest_pe.path,
        "guest_name": pathlib.Path(guest_pe.path).name,
        "target_os": target_os,
        "passed": passed,
        "pe_summary": guest_pe.to_summary_dict(),
        "pe_findings": [
            {"severity": f.severity, "code": f.code, "message": f.message}
            for f in pe_findings
        ],
        "import_summary": {
            "total": len(guest_pe.imports),
            "resolved": resolved_count,
            "failed": failed_count,
            "forwarded": forwarded_count,
            "delay_load": delay_load_count,
            "guest_sibling_resolved": sibling_resolved_count,
        },
        "modules": [module_summary[k] for k in sorted(module_summary.keys())],
        "imports": import_results,
        "failed_imports": [r for r in import_results if not r["ok"]],
    }


def audit_single_iso(
    iso_path: pathlib.Path,
    declared_target: Optional[str],
    guest_pes: Sequence[PEInfo],
    sibling_guests: Dict[str, PEInfo],
    run_net_inv: bool,
    run_storage_inv: bool,
    iso_tool: str,
    cab_tool: str,
    strict_warnings: bool,
    compute_iso_sha256: bool,
    arch: str = "x86",
    allowed_targets: Sequence[str] = ("win2000", "winxp"),
    expected_sha1: Optional[str] = None,
    expected_sha256: Optional[str] = None,
) -> dict:
    """Run complete whitelisted media audit on one vanilla NT5 ISO (x86 or AMD64)."""
    need_hash = compute_iso_sha256 or bool(expected_sha1) or bool(expected_sha256)
    with WhitelistedNT5Media(
        iso_path=iso_path,
        iso_tool=iso_tool,
        cab_tool=cab_tool,
        compute_iso_sha256=need_hash,
        arch=arch,
    ) as media:
        identity = media.detect_os_identity()
        media_errors: List[str] = []

        if expected_sha1 and media.iso_sha1 and media.iso_sha1.lower() != expected_sha1.strip().lower():
            media_errors.append(
                f"ISO_SHA1_MISMATCH: expected {expected_sha1.strip().lower()}, got {media.iso_sha1}"
            )
        if expected_sha256 and media.iso_sha256 and media.iso_sha256.lower() != expected_sha256.strip().lower():
            media_errors.append(
                f"ISO_SHA256_MISMATCH: expected {expected_sha256.strip().lower()}, got {media.iso_sha256}"
            )

        effective_target = declared_target or identity.detected_target
        if declared_target and identity.detected_target and declared_target != identity.detected_target:
            media_errors.append(
                f"MEDIA_TARGET_MISMATCH: ISO declared as {declared_target} but detected as "
                f"{identity.detected_target} ({identity.os_name} {identity.edition} {identity.service_pack})"
            )
        if effective_target not in allowed_targets:
            media_errors.append(
                f"UNKNOWN_TARGET_OS: Could not determine valid target ({', '.join(allowed_targets)}) for {iso_path.name}"
            )

        guest_reports: List[dict] = []
        if effective_target in allowed_targets:
            for gpe in guest_pes:
                guest_reports.append(
                    audit_guest_against_media(
                        guest_pe=gpe,
                        target_os=effective_target,
                        media=media,
                        sibling_guests=sibling_guests,
                        strict_warnings=strict_warnings,
                    )
                )

        net_inventory = inventory_network_pci(media) if run_net_inv else None
        storage_inventory = inventory_storage_support(media) if run_storage_inv else None

        all_guests_passed = all(g["passed"] for g in guest_reports)
        iso_passed = (len(media_errors) == 0) and all_guests_passed
        if strict_warnings and identity.warnings:
            iso_passed = False

        wl_audit = {
            "media_dir": f"/{media.media_dir_upper}/",
            "whitelisted_entries_indexed": len(media.whitelisted_entries),
            "non_whitelisted_entries_skipped": media.skipped_non_whitelisted_count,
            "extracted_iso_path_count": len(media.extracted_iso_paths),
            "extracted_iso_paths": list(media.extracted_iso_paths),
        }
        if arch == "x86":
            wl_audit["whitelisted_i386_entries_indexed"] = len(media.whitelisted_entries)
        else:
            wl_audit["whitelisted_amd64_entries_indexed"] = len(media.whitelisted_entries)

        return {
            "iso_name": iso_path.name,
            "iso_size": media.pvd["size"],
            "iso_sha1": media.iso_sha1,
            "iso_sha256": media.iso_sha256,
            "iso_tool": media.iso_tool,
            "cab_tool": media.cab_tool,
            "architecture": arch,
            "declared_target": declared_target,
            "effective_target": effective_target,
            "target_label": TARGET_OS_LABELS.get(effective_target or "", "Unknown"),
            "identity": identity.to_dict(),
            "media_errors": media_errors,
            "passed": iso_passed,
            "whitelist_audit": wl_audit,
            "guest_audits": guest_reports,
            "network_pci_inventory": net_inventory,
            "storage_inventory": storage_inventory,
        }


def render_markdown_report(report: dict, title: str = "NT5 x86 Media Audit Report") -> str:
    """Render a concise, verifiable Markdown report from the JSON audit payload."""
    lines: List[str] = []
    lines.append(f"# {title}")
    lines.append("")
    lines.append(f"- **Timestamp (UTC)**: `{report['timestamp_utc']}`")
    lines.append(f"- **Host**: `{report['host']['system']} {report['host']['machine']}` / Python `{report['host']['python']}`")
    lines.append(f"- **Overall Result**: `{'PASS' if report['overall_passed'] else 'FAIL'}`")
    lines.append("")

    for iso_rep in report["iso_audits"]:
        ident = iso_rep["identity"]
        lines.append(f"## ISO: `{iso_rep['iso_name']}` ({'PASS' if iso_rep['passed'] else 'FAIL'})")
        lines.append("")
        lines.append(f"- **Target**: {iso_rep['target_label']} (`{iso_rep['effective_target']}`)")
        lines.append(f"- **Detected Media**: {ident['os_name']} {ident['edition']} {ident['service_pack']}")
        lines.append(f"- **Volume ID**: `{ident['volume_id']}`")
        if iso_rep.get("iso_sha1"):
            lines.append(f"- **ISO SHA-1**: `{iso_rep['iso_sha1']}`")
        if iso_rep["iso_sha256"]:
            lines.append(f"- **ISO SHA-256**: `{iso_rep['iso_sha256']}`")
        lines.append(f"- **Tools**: ISO=`{iso_rep['iso_tool']}`, CAB=`{iso_rep['cab_tool']}`")
        lines.append(f"- **Root Markers (existence-only)**: `{', '.join(ident['root_markers']) or 'none'}`")
        lines.append(
            f"- **Core Versions**: `NTOSKRNL.EXE={ident['ntoskrnl_version'] or 'n/a'}`, "
            f"`KERNEL32.DLL={ident['kernel32_version'] or 'n/a'}`"
        )
        wl = iso_rep["whitelist_audit"]
        mdir = wl.get("media_dir", "/I386/")
        indexed = wl.get("whitelisted_entries_indexed", wl.get("whitelisted_i386_entries_indexed", 0))
        lines.append(
            f"- **Whitelist Audit**: extracted `{wl['extracted_iso_path_count']}` whitelisted `{mdir}` files "
            f"(`{indexed}` indexed, `{wl['non_whitelisted_entries_skipped']}` non-whitelisted skipped)"
        )
        if iso_rep["media_errors"]:
            lines.append("- **Media Errors**:")
            for err in iso_rep["media_errors"]:
                lines.append(f"  - `{err}`")
        if ident["warnings"]:
            lines.append("- **Media Warnings**:")
            for w in ident["warnings"]:
                lines.append(f"  - {w}")
        lines.append("")

        if iso_rep["guest_audits"]:
            is_x64 = iso_rep.get("architecture") == "amd64"
            lines.append("### Guest PE Audits")
            lines.append("")
            if is_x64:
                lines.append("| Guest | Result | Machine / Format | Subsystem | OS / Subsys Ver | CheckSum | .pdata / Relocs | Imports |")
                lines.append("| --- | --- | --- | --- | --- | --- | --- | --- |")
            else:
                lines.append("| Guest | Result | Machine / Format | Subsystem | OS / Subsys Ver | CheckSum | Imports |")
                lines.append("| --- | --- | --- | --- | --- | --- | --- |")
            for ga in iso_rep["guest_audits"]:
                ps = ga["pe_summary"]
                ims = ga["import_summary"]
                chk = "valid" if ps["checksum_valid"] else f"mismatch ({ps['stored_checksum']})"
                if ps["stored_checksum"] == "0x00000000":
                    chk = "0 (unset)"
                if is_x64:
                    pdata_desc = (
                        f"{ps.get('exception_entry_count', 0)} (v{','.join(str(v) for v in ps.get('exception_unwind_versions', [])) or '?'})"
                        if ps.get("has_exception_dir")
                        else "none"
                    )
                    rel_types = ps.get("reloc_types") or {}
                    rel_desc = ",".join(f"{k}:{v}" for k, v in rel_types.items()) or "none"
                    lines.append(
                        f"| `{ga['guest_name']}` | `{'PASS' if ga['passed'] else 'FAIL'}` | "
                        f"{ps['machine_name']} / {ps['format']} | {ps['subsystem_name']} | "
                        f"{ps['os_version']} / {ps['subsystem_version']} | {chk} | "
                        f"{pdata_desc} / {rel_desc} | "
                        f"{ims['resolved']}/{ims['total']} ok ({ims['failed']} fail) |"
                    )
                else:
                    lines.append(
                        f"| `{ga['guest_name']}` | `{'PASS' if ga['passed'] else 'FAIL'}` | "
                        f"{ps['machine_name']} / {ps['format']} | {ps['subsystem_name']} | "
                        f"{ps['os_version']} / {ps['subsystem_version']} | {chk} | "
                        f"{ims['resolved']}/{ims['total']} ok ({ims['failed']} fail) |"
                    )
            lines.append("")

            for ga in iso_rep["guest_audits"]:
                if ga["pe_findings"] or ga["failed_imports"]:
                    lines.append(f"#### Details for `{ga['guest_name']}`")
                    lines.append("")
                    for f in ga["pe_findings"]:
                        lines.append(f"- **[{f['severity'].upper()}] `{f['code']}`**: {f['message']}")
                    for fi in ga["failed_imports"]:
                        extra = ""
                        if fi["status"] == "variant_mismatch":
                            missing_vars = [v["variant"] for v in fi["variants"] if v["status"] != "ok" and v["status"] != "ok_forwarded"]
                            extra = f" (missing in: {', '.join(missing_vars)})"
                        elif fi["variants"] and fi["variants"][0].get("hint"):
                            extra = f" ({fi['variants'][0]['hint']})"
                        delay_tag = " [delay-load]" if fi["is_delay_load"] else ""
                        lines.append(
                            f"- **[IMPORT FAIL] `{fi['module']}!{fi['symbol']}`{delay_tag}**: `{fi['status']}`{extra}"
                        )
                    lines.append("")

        net = iso_rep["network_pci_inventory"]
        if net is not None:
            lines.append("### Inbox Network PCI ID Inventory")
            lines.append("")
            lines.append(
                f"- Scanned `{net['net_infs_scanned']}` whitelisted `NET*.IN_` files "
                f"(`{net['nic_infs_with_pci_ids']}` NIC INFs with PCI IDs, "
                f"`{net['unique_pci_ven_dev_count']}` unique `VEN:DEV` pairs, "
                f"`{net['total_pci_model_entries']}` total PCI model entries)."
            )
            lines.append("")
            lines.append("| PCI ID | Device | Inbox | INF(s) | Driver(s) |")
            lines.append("| --- | --- | --- | --- | --- |")
            for row in net["notable_nics"]:
                lines.append(
                    f"| `{row['pci_id']}` | {row['label']} | `{'YES' if row['inbox_supported'] else 'NO'}` | "
                    f"{', '.join(row['infs']) or '-'} | {', '.join(row['drivers']) or '-'} |"
                )
            lines.append("")

        sto = iso_rep["storage_inventory"]
        if sto is not None:
            lines.append("### Inbox Storage INF & TXTSETUP.SIF Inventory")
            lines.append("")
            lines.append(
                f"- `TXTSETUP.SIF`: `{sto['txtsetup_scsi_driver_count']}` `[SCSI.Load]` drivers, "
                f"`{sto['txtsetup_storage_hwid_count']}` boot storage hardware IDs."
            )
            lines.append(
                f"- Whitelisted Storage INFs: `{sto['storage_infs_scanned']}` INFs scanned, "
                f"`{sto['total_storage_inf_entries']}` storage PnP entries, "
                f"`{sto['unique_inf_pci_id_count']}` unique PCI storage `VEN:DEV` pairs."
            )
            lines.append("")
            lines.append("| Storage ID / Class | Description | TXTSETUP Boot | PnP INF | INF(s) |")
            lines.append("| --- | --- | --- | --- | --- |")
            for row in sto["notable_storage"]:
                lines.append(
                    f"| `{row['id']}` | {row['label']} | "
                    f"`{'YES' if row['txtsetup_boot_supported'] else 'NO'}` | "
                    f"`{'YES' if row['pnp_inf_supported'] else 'NO'}` | "
                    f"{', '.join(row['infs']) or '-'} |"
                )
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def print_console_summary(report: dict, verbose: bool = False, title: str = "NT5 x86 Media Audit") -> None:
    print(f"{title} — Overall: {'PASS' if report['overall_passed'] else 'FAIL'}")
    print(f"Host: {report['host']['system']} {report['host']['machine']} / Python {report['host']['python']}")
    for iso_rep in report["iso_audits"]:
        ident = iso_rep["identity"]
        wl = iso_rep["whitelist_audit"]
        mdir = wl.get("media_dir", "/I386/")
        indexed = wl.get("whitelisted_entries_indexed", wl.get("whitelisted_i386_entries_indexed", 0))
        print("")
        print(f"=== ISO: {iso_rep['iso_name']} [{'PASS' if iso_rep['passed'] else 'FAIL'}] ===")
        print(
            f"  Detected: {ident['os_name']} {ident['edition']} {ident['service_pack']} "
            f"(target={iso_rep['effective_target']}, VolumeID={ident['volume_id']!r})"
        )
        print(
            f"  Core PEs: NTOSKRNL={ident['ntoskrnl_version'] or 'n/a'}, "
            f"KERNEL32={ident['kernel32_version'] or 'n/a'} | "
            f"Tools: iso={iso_rep['iso_tool']}, cab={iso_rep['cab_tool']}"
        )
        print(
            f"  Whitelist: {wl['extracted_iso_path_count']} {mdir} files extracted "
            f"({indexed} whitelisted indexed, "
            f"{wl['non_whitelisted_entries_skipped']} non-whitelisted skipped)"
        )
        for err in iso_rep["media_errors"]:
            print(f"  [MEDIA ERROR] {err}")
        for w in ident["warnings"]:
            print(f"  [MEDIA WARN]  {w}")

        is_x64 = iso_rep.get("architecture") == "amd64"
        for ga in iso_rep["guest_audits"]:
            ps = ga["pe_summary"]
            ims = ga["import_summary"]
            status_tag = "PASS" if ga["passed"] else "FAIL"
            abi_extra = ""
            if is_x64:
                rel_types = ps.get("reloc_types") or {}
                rel_s = ",".join(f"{k}:{v}" for k, v in rel_types.items()) or "none"
                pdata_s = (
                    f"{ps.get('exception_entry_count', 0)}(v{','.join(str(v) for v in ps.get('exception_unwind_versions', [])) or '?'})"
                    if ps.get("has_exception_dir")
                    else "none"
                )
                abi_extra = f" pdata={pdata_s} relocs={rel_s}"
            print(
                f"  Guest {ga['guest_name']}: {status_tag} | {ps['machine_name']} {ps['format']} "
                f"{ps['subsystem_name']} os={ps['os_version']} subsys={ps['subsystem_version']} "
                f"chk={'ok' if ps['checksum_valid'] else ps['stored_checksum']}{abi_extra} | "
                f"imports={ims['resolved']}/{ims['total']} ok"
                + (f" ({ims['forwarded']} fwd)" if ims["forwarded"] else "")
                + (f" ({ims['delay_load']} delay)" if ims["delay_load"] else "")
                + (f" ({ims['guest_sibling_resolved']} sibling)" if ims["guest_sibling_resolved"] else "")
            )
            for f in ga["pe_findings"]:
                if f["severity"] != "info" or verbose:
                    print(f"    [{f['severity'].upper()}] {f['code']}: {f['message']}")
            for fi in ga["failed_imports"]:
                detail = fi["status"]
                if fi["status"] == "variant_mismatch":
                    miss = [v["variant"] for v in fi["variants"] if v["status"] not in ("ok", "ok_forwarded")]
                    detail += f" (missing in {', '.join(miss)})"
                elif fi["variants"] and fi["variants"][0].get("hint"):
                    detail += f" ({fi['variants'][0]['hint']})"
                dtag = " [delay-load]" if fi["is_delay_load"] else ""
                print(f"    [IMPORT FAIL] {fi['module']}!{fi['symbol']}{dtag}: {detail}")
            if verbose:
                for m in ga["modules"]:
                    vars_desc = ", ".join(
                        f"{v['variant']}@{v['source']}" for v in m["variants"]
                    ) or (f"guest_sibling:{m['guest_sibling']}" if m["guest_sibling"] else "NOT_FOUND")
                    print(
                        f"    [MOD] {m['module']}: {m['resolved_imports']}/{m['total_imports']} ok -> {vars_desc}"
                    )

        net = iso_rep["network_pci_inventory"]
        if net is not None:
            inbox_notable = [r["pci_id"] for r in net["notable_nics"] if r["inbox_supported"]]
            print(
                f"  Network PCI Inventory: {net['unique_pci_ven_dev_count']} unique VEN:DEV "
                f"({net['total_pci_model_entries']} entries across {net['nic_infs_with_pci_ids']} NIC INFs)"
            )
            print(f"    Notable inbox NICs: {', '.join(inbox_notable) or 'none'}")

        sto = iso_rep["storage_inventory"]
        if sto is not None:
            boot_ok = [r["id"] for r in sto["notable_storage"] if r["txtsetup_boot_supported"]]
            pnp_ok = [r["id"] for r in sto["notable_storage"] if r["pnp_inf_supported"]]
            print(
                f"  Storage Inventory: TXTSETUP={sto['txtsetup_scsi_driver_count']} SCSI drivers / "
                f"{sto['txtsetup_storage_hwid_count']} boot HWIDs | "
                f"INFs={sto['storage_infs_scanned']} scanned ({sto['unique_inf_pci_id_count']} unique PCI IDs)"
            )
            print(f"    Notable boot (TXTSETUP): {', '.join(boot_ok) or 'none'}")
            print(f"    Notable PnP (INF):       {', '.join(pnp_ok) or 'none'}")


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description=(
            "Portable NT5 x86 (Windows 2000 Pro SP4 & XP Pro SP3) whitelisted ISO media audit: "
            "verifies PE machine/version/checksum and actual PE imports against original media exports, "
            "and inventories inbox network PCI IDs and storage INF support."
        ),
    )
    p.add_argument("--w2k-iso", action="append", default=[], metavar="ISO", help="Vanilla Windows 2000 Pro SP4 x86 ISO")
    p.add_argument("--xp-iso", action="append", default=[], metavar="ISO", help="Vanilla Windows XP Pro SP3 x86 ISO")
    p.add_argument("--iso", action="append", default=[], metavar="ISO", help="Vanilla NT5 x86 ISO (auto-detect 2000 vs XP)")
    p.add_argument(
        "--guest",
        action="append",
        default=[],
        metavar="PATH",
        help="Guest .EXE/.SYS/.DLL file or directory to audit (repeatable)",
    )
    p.add_argument("--inventory-net", action="store_true", help="Inventory inbox PCI network IDs (NET*.IN_)")
    p.add_argument("--inventory-storage", action="store_true", help="Inventory inbox storage INFs and TXTSETUP.SIF")
    p.add_argument("--no-inventory", action="store_true", help="Skip network and storage INF inventories (faster import-only check)")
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
    p.add_argument("--no-iso-hash", action="store_true", help="Skip SHA-256 hashing of full ISO files")
    p.add_argument("--strict-warnings", action="store_true", help="Treat PE and media warnings as audit failures")
    p.add_argument("--show-whitelist", action="store_true", help="Print the strict read-only whitelist policy as JSON and exit")
    p.add_argument("--verbose", action="store_true", help="Show per-module resolution details and info findings")
    return p


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if args.show_whitelist:
        print(json.dumps(describe_whitelist_policy(), indent=2))
        return 0

    iso_specs: List[Tuple[pathlib.Path, Optional[str]]] = []
    for p in args.w2k_iso:
        iso_specs.append((pathlib.Path(p).expanduser(), "win2000"))
    for p in args.xp_iso:
        iso_specs.append((pathlib.Path(p).expanduser(), "winxp"))
    for p in args.iso:
        iso_specs.append((pathlib.Path(p).expanduser(), None))

    if not iso_specs:
        parser.error("Provide at least one ISO via --w2k-iso, --xp-iso, or --iso (or use --show-whitelist)")

    # Default inventory behavior: enabled unless --no-inventory, or selectively enabled if specific flags given.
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
        pe = parse_pe_file(gp, parse_imports=True, parse_exports=True, parse_version=True)
        guest_pes.append(pe)
        sibling_guests[gp.name.upper()] = pe

    iso_reports: List[dict] = []
    try:
        for iso_path, declared_target in iso_specs:
            iso_reports.append(
                audit_single_iso(
                    iso_path=iso_path,
                    declared_target=declared_target,
                    guest_pes=guest_pes,
                    sibling_guests=sibling_guests,
                    run_net_inv=run_net_inv,
                    run_storage_inv=run_storage_inv,
                    iso_tool=args.iso_tool,
                    cab_tool=args.cab_tool,
                    strict_warnings=args.strict_warnings,
                    compute_iso_sha256=not args.no_iso_hash,
                )
            )
    except (MediaToolError, WhitelistViolationError, OSError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 2

    overall_passed = all(r["passed"] for r in iso_reports)
    report = {
        "schema_version": 1,
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "host": {
            "system": platform.system(),
            "release": platform.release(),
            "machine": platform.machine(),
            "python": platform.python_version(),
        },
        "overall_passed": overall_passed,
        "whitelist_policy": describe_whitelist_policy(),
        "iso_audits": iso_reports,
    }

    if args.json_out:
        out_p = pathlib.Path(args.json_out).expanduser()
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.md_out:
        md_p = pathlib.Path(args.md_out).expanduser()
        md_p.parent.mkdir(parents=True, exist_ok=True)
        md_p.write_text(render_markdown_report(report), encoding="utf-8")

    print_console_summary(report, verbose=args.verbose)
    return 0 if overall_passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
