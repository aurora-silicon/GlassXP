#!/usr/bin/env python3
"""Reproducible fetcher and verifier for GlassXP Windows 2000 SP4 / XP SP3 x86
conformance suites, benchmarks, diagnostics, and runtime prerequisites.

Never executes downloaded installers or binaries. Stores artifacts outside Git
with private permissions (umask 077, 0700 dirs, 0400 files) and enforces the
manifest size budget before downloading.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

DEFAULT_MANIFEST = Path(__file__).resolve().parent / "manifest.json"
USER_AGENT = "GlassXP-Benchmark-Tool/1.0"
SUSPICIOUS_NAME_RE = re.compile(
    r"(^|[/\\._ -])(crack|keygen|serial|keyfile|warez|loader[-_ ]?crack|patcher[-_ ]?crack)([/\\._ -]|$)",
    re.IGNORECASE,
)


def _is_inside_git_repo(path: Path) -> bool:
    cur = path.resolve()
    for candidate in (cur, *cur.parents):
        if (candidate / ".git").exists():
            return True
    return False


def _hash_file(path: Path) -> tuple[int, str, str, str]:
    md5 = hashlib.md5()
    sha1 = hashlib.sha1()
    sha256 = hashlib.sha256()
    total = 0
    with path.open("rb") as fh:
        while True:
            buf = fh.read(1024 * 1024)
            if not buf:
                break
            total += len(buf)
            md5.update(buf)
            sha1.update(buf)
            sha256.update(buf)
    return total, md5.hexdigest(), sha1.hexdigest(), sha256.hexdigest()


def _load_manifest(path: Path) -> dict[str, Any]:
    with path.open("r", encoding="utf-8") as fh:
        data = json.load(fh)
    if data.get("schema_version") != 1:
        raise ValueError(f"Unsupported manifest schema_version: {data.get('schema_version')!r}")
    return data


def _filter_entries(
    entries: list[dict[str, Any]],
    kinds: set[str] | None,
    categories: set[str] | None,
    ids: set[str] | None,
    os_target: str | None,
) -> list[dict[str, Any]]:
    selected = []
    for entry in entries:
        if kinds and entry.get("kind") not in kinds:
            continue
        if categories and entry.get("category") not in categories:
            continue
        if ids and entry.get("id") not in ids:
            continue
        if os_target:
            compat = entry.get("os_support", {})
            if compat.get(os_target) not in ("supported", "conditional"):
                continue
        selected.append(entry)
    return selected


def _index_local_caches(cache_dirs: list[Path]) -> dict[int, list[Path]]:
    by_size: dict[int, list[Path]] = {}
    for root in cache_dirs:
        if not root.exists():
            continue
        for dirpath, _, filenames in os.walk(root):
            for name in filenames:
                p = Path(dirpath) / name
                try:
                    st = p.stat()
                except OSError:
                    continue
                if stat.S_ISREG(st.st_mode):
                    by_size.setdefault(st.st_size, []).append(p)
    return by_size


def _audit_archive_readonly(path: Path) -> dict[str, Any]:
    """Read-only structural and filename-hygiene check. Never executes binaries."""
    suffix = path.suffix.lower()
    result: dict[str, Any] = {"format": suffix.lstrip("."), "checked": False, "ok": True, "warnings": []}

    if suffix == ".zip":
        try:
            with zipfile.ZipFile(path, "r") as zf:
                bad = zf.testzip()
                names = zf.namelist()
                result["checked"] = True
                result["member_count"] = len(names)
                if bad is not None:
                    result["ok"] = False
                    result["warnings"].append(f"Corrupt ZIP member: {bad}")
                bad_names = [n for n in names if SUSPICIOUS_NAME_RE.search(n)]
                if bad_names:
                    result["ok"] = False
                    result["warnings"].append(f"Suspicious filenames in ZIP: {bad_names[:5]}")
        except zipfile.BadZipFile as exc:
            result["checked"] = True
            result["ok"] = False
            result["warnings"].append(f"Invalid ZIP archive: {exc}")
        return result

    if suffix == ".iso":
        xorriso = shutil.which("xorriso")
        if xorriso:
            proc = subprocess.run(
                [xorriso, "-indev", str(path), "-find", "/"],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                check=False,
            )
            result["checked"] = True
            if proc.returncode != 0:
                result["ok"] = False
                result["warnings"].append(f"xorriso failed (rc={proc.returncode})")
            else:
                lines = [ln.strip().strip("'") for ln in proc.stdout.splitlines() if ln.strip()]
                result["member_count"] = len(lines)
                bad_names = [n for n in lines if SUSPICIOUS_NAME_RE.search(n)]
                if bad_names:
                    result["ok"] = False
                    result["warnings"].append(f"Suspicious filenames in ISO: {bad_names[:5]}")
        else:
            result["warnings"].append("xorriso unavailable; ISO directory listing skipped")
        return result

    if suffix in (".msi", ".exe", ".cab", ".7z"):
        # Check PE/OLE magic bytes without executing anything
        with path.open("rb") as fh:
            hdr = fh.read(8)
        result["checked"] = True
        if suffix == ".exe" and not hdr.startswith(b"MZ"):
            result["ok"] = False
            result["warnings"].append("Expected MZ header for .exe")
        elif suffix == ".msi" and hdr != b"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1":
            result["ok"] = False
            result["warnings"].append("Expected OLE compound header for .msi")
        return result

    return result


def _write_receipts(dest_root: Path, manifest: dict[str, Any], verified_rows: list[dict[str, Any]]) -> None:
    os.umask(0o077)
    sums_lines = [f"{r['sha256']}  {r['rel_path']}" for r in sorted(verified_rows, key=lambda x: x["rel_path"])]
    sums_path = dest_root / "SHA256SUMS"
    sums_path.write_text("\n".join(sums_lines) + "\n", encoding="utf-8")
    os.chmod(sums_path, 0o600)

    total_bytes = sum(r["bytes"] for r in verified_rows)
    budget = int(manifest["budget_bytes"])
    report = {
        "schema_version": 1,
        "generated_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "manifest_version": manifest.get("manifest_version"),
        "verified_files": len(verified_rows),
        "total_bytes": total_bytes,
        "budget_bytes": budget,
        "within_budget": total_bytes <= budget,
        "all_passed": all(r["ok"] for r in verified_rows),
        "files": verified_rows,
    }
    ver_path = dest_root / "VERIFICATION.json"
    ver_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    os.chmod(ver_path, 0o600)


def cmd_summary(args: argparse.Namespace) -> int:
    manifest = _load_manifest(Path(args.manifest))
    entries = _filter_entries(
        manifest["entries"],
        set(args.kind) if args.kind else None,
        set(args.category) if args.category else None,
        set(args.id) if args.id else None,
        args.os_target,
    )
    total = sum(int(e["bytes"]) for e in entries)
    budget = int(manifest["budget_bytes"])
    print(f"Manifest: {manifest.get('name')} (v{manifest.get('manifest_version')})")
    print(f"Selected entries: {len(entries)} / {len(manifest['entries'])}")
    print(f"Total payload size: {total:,} bytes ({total / (1024**3):.3f} GiB / {budget / (1024**3):.3f} GiB budget)")
    by_kind: dict[str, list[dict[str, Any]]] = {}
    for e in entries:
        by_kind.setdefault(e["kind"], []).append(e)
    for kind, rows in sorted(by_kind.items()):
        kbytes = sum(int(r["bytes"]) for r in rows)
        print(f"  - {kind:14s}: {len(rows):2d} files, {kbytes / (1024**2):8.2f} MiB")
    print(f"Metadata-only / blocked references: {len(manifest.get('metadata_only_and_blockers', []))}")
    return 0


def cmd_check_metadata(args: argparse.Namespace) -> int:
    manifest = _load_manifest(Path(args.manifest))
    entries = _filter_entries(
        manifest["entries"],
        set(args.kind) if args.kind else None,
        set(args.category) if args.category else None,
        set(args.id) if args.id else None,
        args.os_target,
    )
    unique_items = sorted({e["archive_item"] for e in entries})
    meta_by_item: dict[str, dict[str, Any]] = {}
    errors: list[str] = []

    def _fetch_meta(item: str) -> tuple[str, dict[str, Any]]:
        url = f"https://archive.org/metadata/{urllib.parse.quote(item)}"
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(req, timeout=30) as resp:
            return item, json.loads(resp.read().decode("utf-8"))

    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        futs = {pool.submit(_fetch_meta, it): it for it in unique_items}
        for fut in concurrent.futures.as_completed(futs):
            it = futs[fut]
            try:
                _, data = fut.result()
                meta_by_item[it] = data
            except Exception as exc:
                errors.append(f"Item {it}: metadata fetch failed: {exc}")

    checked = 0
    for e in entries:
        item = e["archive_item"]
        if item not in meta_by_item:
            continue
        files = meta_by_item[item].get("files", [])
        match = next((f for f in files if f.get("name") == e["archive_file"]), None)
        if not match:
            errors.append(f"{e['id']}: file {e['archive_file']!r} missing from Archive.org item {item}")
            continue
        checked += 1
        r_size = int(match.get("size", -1))
        r_md5 = match.get("md5", "")
        r_sha1 = match.get("sha1", "")
        if r_size != int(e["bytes"]) or r_md5 != e["md5"] or r_sha1 != e["sha1"]:
            errors.append(
                f"{e['id']}: remote metadata drift (size {r_size} vs {e['bytes']}, "
                f"md5 {r_md5} vs {e['md5']}, sha1 {r_sha1} vs {e['sha1']})"
            )

    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        print(f"Metadata check FAILED ({len(errors)} errors across {checked} checked entries).", file=sys.stderr)
        return 1

    print(f"Metadata check PASSED: {checked} files across {len(unique_items)} Archive.org items match pinned metadata.")
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    manifest = _load_manifest(Path(args.manifest))
    dest_root = Path(args.dest_dir)
    if not dest_root.is_dir():
        print(f"ERROR: Destination directory does not exist: {dest_root}", file=sys.stderr)
        return 1

    entries = _filter_entries(
        manifest["entries"],
        set(args.kind) if args.kind else None,
        set(args.category) if args.category else None,
        set(args.id) if args.id else None,
        args.os_target,
    )

    budget = int(manifest["budget_bytes"])
    rows: list[dict[str, Any]] = []
    failures = 0
    total_bytes = 0

    root_mode = stat.S_IMODE(dest_root.stat().st_mode)
    if root_mode & 0o077:
        print(f"WARNING: {dest_root} permissions are {oct(root_mode)}; expected private 0o700.", file=sys.stderr)

    for e in entries:
        path = dest_root / e["rel_path"]
        if not path.is_file():
            print(f"FAIL [MISSING] {e['id']}: {e['rel_path']}", file=sys.stderr)
            failures += 1
            rows.append({"id": e["id"], "rel_path": e["rel_path"], "bytes": 0, "sha256": "", "ok": False, "error": "missing"})
            continue

        sz, md5, sha1, sha256 = _hash_file(path)
        total_bytes += sz
        ok = (
            sz == int(e["bytes"])
            and md5 == e["md5"]
            and sha1 == e["sha1"]
            and sha256 == e["sha256"]
        )
        audit = _audit_archive_readonly(path) if ok and not args.skip_archive_check else {"checked": False, "ok": True, "warnings": []}
        if not audit["ok"]:
            ok = False

        if not ok:
            failures += 1
            print(
                f"FAIL [VERIFY ] {e['id']}: size={sz}/{e['bytes']} md5_ok={md5 == e['md5']} "
                f"sha1_ok={sha1 == e['sha1']} sha256_ok={sha256 == e['sha256']} audit={audit}",
                file=sys.stderr,
            )
        else:
            print(f"PASS {e['id']:32s} {sz / 1048576:7.2f} MiB  sha256={sha256[:16]}...")

        rows.append({
            "id": e["id"],
            "rel_path": e["rel_path"],
            "bytes": sz,
            "md5": md5,
            "sha1": sha1,
            "sha256": sha256,
            "ok": ok,
            "archive_audit": audit,
        })

    if total_bytes > budget:
        failures += 1
        print(f"FAIL [BUDGET ] Total verified size {total_bytes:,} exceeds budget {budget:,}", file=sys.stderr)

    if args.write_receipts:
        _write_receipts(dest_root, manifest, rows)
        print(f"Wrote SHA256SUMS and VERIFICATION.json in {dest_root}")

    if failures:
        print(f"Verification FAILED: {failures} failure(s).", file=sys.stderr)
        return 1

    print(
        f"Verification PASSED: {len(rows)} files, {total_bytes:,} bytes "
        f"({total_bytes / (1024**3):.3f} GiB <= {budget / (1024**3):.3f} GiB budget)."
    )
    return 0


def cmd_fetch(args: argparse.Namespace) -> int:
    manifest = _load_manifest(Path(args.manifest))
    dest_root = Path(args.dest_dir)
    if _is_inside_git_repo(dest_root) and not args.allow_git_dir:
        print(
            f"ERROR: Refusing to store third-party downloads inside a Git repository: {dest_root}\n"
            "Choose a private directory outside Git (or pass --allow-git-dir to override).",
            file=sys.stderr,
        )
        return 2

    entries = _filter_entries(
        manifest["entries"],
        set(args.kind) if args.kind else None,
        set(args.category) if args.category else None,
        set(args.id) if args.id else None,
        args.os_target,
    )
    planned_bytes = sum(int(e["bytes"]) for e in entries)
    budget = int(manifest["budget_bytes"])
    if planned_bytes > budget:
        print(f"ERROR: Planned size {planned_bytes:,} exceeds budget {budget:,}.", file=sys.stderr)
        return 1

    if args.dry_run:
        print(f"DRY RUN: Would acquire {len(entries)} files ({planned_bytes / (1024**3):.3f} GiB) into {dest_root}")
        for e in entries:
            print(f"  {e['id']:32s} {int(e['bytes'])/1048576:7.2f} MiB  {e['download_url']}")
        return 0

    os.umask(0o077)
    dest_root.mkdir(parents=True, exist_ok=True)
    os.chmod(dest_root, 0o700)

    cache_index = _index_local_caches([Path(p) for p in (args.local_cache or [])])

    def _fetch_one(e: dict[str, Any]) -> tuple[str, str]:
        dest = dest_root / e["rel_path"]
        dest.parent.mkdir(parents=True, exist_ok=True)
        os.chmod(dest.parent, 0o700)

        exp_size = int(e["bytes"])
        if dest.is_file():
            sz, md5, sha1, sha256 = _hash_file(dest)
            if sz == exp_size and md5 == e["md5"] and sha1 == e["sha1"] and sha256 == e["sha256"]:
                os.chmod(dest, 0o400)
                return e["id"], "existing"

        # Check local cache for exact hash match
        for cand in cache_index.get(exp_size, []):
            sz, md5, sha1, sha256 = _hash_file(cand)
            if sz == exp_size and md5 == e["md5"] and sha1 == e["sha1"] and sha256 == e["sha256"]:
                tmp = dest.with_suffix(dest.suffix + ".tmp")
                shutil.copy2(cand, tmp)
                tmp.replace(dest)
                os.chmod(dest, 0o400)
                return e["id"], "reused-cache"

        url = e["download_url"]
        tmp = dest.with_suffix(dest.suffix + ".part")
        last_err: Exception | None = None
        for attempt in range(1, args.retries + 1):
            try:
                req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
                md5_h = hashlib.md5()
                sha1_h = hashlib.sha1()
                sha256_h = hashlib.sha256()
                got = 0
                with urllib.request.urlopen(req, timeout=120) as resp, tmp.open("wb") as out:
                    while True:
                        buf = resp.read(1024 * 1024)
                        if not buf:
                            break
                        out.write(buf)
                        got += len(buf)
                        md5_h.update(buf)
                        sha1_h.update(buf)
                        sha256_h.update(buf)
                if (
                    got != exp_size
                    or md5_h.hexdigest() != e["md5"]
                    or sha1_h.hexdigest() != e["sha1"]
                    or sha256_h.hexdigest() != e["sha256"]
                ):
                    raise ValueError(
                        f"Integrity mismatch for {e['id']}: got size={got} md5={md5_h.hexdigest()} "
                        f"sha1={sha1_h.hexdigest()} sha256={sha256_h.hexdigest()}"
                    )
                tmp.replace(dest)
                os.chmod(dest, 0o400)
                return e["id"], "downloaded"
            except Exception as exc:
                last_err = exc
                if tmp.exists():
                    tmp.unlink()
                print(f"RETRY {attempt}/{args.retries} {e['id']}: {exc}", file=sys.stderr)
        raise RuntimeError(f"Failed to fetch {e['id']}: {last_err}")

    failures = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        futs = {pool.submit(_fetch_one, e): e for e in entries}
        for fut in concurrent.futures.as_completed(futs):
            e = futs[fut]
            try:
                eid, how = fut.result()
                print(f"[{how:12s}] {eid}")
            except Exception as exc:
                failures += 1
                print(f"[FAILED      ] {e['id']}: {exc}", file=sys.stderr)

    if failures:
        return 1

    if args.write_receipts:
        verify_args = argparse.Namespace(
            manifest=args.manifest,
            dest_dir=args.dest_dir,
            kind=args.kind,
            category=args.category,
            id=args.id,
            os_target=args.os_target,
            skip_archive_check=False,
            write_receipts=True,
        )
        return cmd_verify(verify_args)
    return 0


def _add_filter_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--manifest", default=str(DEFAULT_MANIFEST), help="Path to manifest.json")
    parser.add_argument("--kind", action="append", help="Filter by kind (conformance, benchmark, diagnostic, prerequisite)")
    parser.add_argument("--category", action="append", help="Filter by category")
    parser.add_argument("--id", action="append", help="Filter by entry id")
    parser.add_argument("--os-target", choices=["win2000_sp4", "winxp_sp3"], help="Filter to entries applicable to target OS")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Fetch and verify GlassXP Archive.org benchmark and conformance assets.")
    sub = parser.add_subparsers(dest="command", required=True)

    p_sum = sub.add_parser("summary", help="Print manifest summary and budget accounting")
    _add_filter_args(p_sum)
    p_sum.set_defaults(func=cmd_summary)

    p_meta = sub.add_parser("check-metadata", help="Validate pinned manifest entries against live Archive.org metadata")
    _add_filter_args(p_meta)
    p_meta.add_argument("--jobs", type=int, default=6, help="Concurrent metadata queries")
    p_meta.set_defaults(func=cmd_check_metadata)

    p_ver = sub.add_parser("verify", help="Verify local downloaded directory against manifest hashes and archive integrity")
    _add_filter_args(p_ver)
    p_ver.add_argument("dest_dir", help="Local private directory containing fetched files")
    p_ver.add_argument("--skip-archive-check", action="store_true", help="Skip read-only ZIP/ISO/header inspection")
    p_ver.add_argument("--write-receipts", action="store_true", help="Write SHA256SUMS and VERIFICATION.json in dest_dir")
    p_ver.set_defaults(func=cmd_verify)

    p_fetch = sub.add_parser("fetch", help="Download missing files from Archive.org (optionally reusing a local cache)")
    _add_filter_args(p_fetch)
    p_fetch.add_argument("dest_dir", help="Local private directory outside Git")
    p_fetch.add_argument("--local-cache", action="append", help="Optional local directory to scan for hash-identical files first")
    p_fetch.add_argument("--jobs", type=int, default=4, help="Concurrent download workers")
    p_fetch.add_argument("--retries", type=int, default=3, help="Download retries per file")
    p_fetch.add_argument("--dry-run", action="store_true", help="Show planned downloads without writing files")
    p_fetch.add_argument("--write-receipts", action="store_true", help="Run full verification and write receipts after fetch")
    p_fetch.add_argument("--allow-git-dir", action="store_true", help="Override safety check refusing paths inside Git")
    p_fetch.set_defaults(func=cmd_fetch)

    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
