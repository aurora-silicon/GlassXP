#!/usr/bin/env python3
"""Build freestanding ARM64 EDK II-compatible G15C AGX static libraries by reference.

Reuses public upstream sources from AuroraSilicon/drivers/AppleAgxWddm/core
strictly by reference at build time (zero vendoring, zero source mutation),
compiles ARM64 COFF objects with Mu/CLANGPDB-compatible freestanding flags,
archives G9AgxG15c.lib + G9AgxG15cStandalone.lib, audits symbols/alignment/stack
frames, and runs a real ARM64 PE32+ UEFI closed-link via lld-link.
"""

from __future__ import annotations

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
GLASSXP_ROOT = HERE.parents[1]

UPSTREAM_SOURCES = (
    "agxw_g15_boot.c",
    "agxw_g15_job.c",
    "agxw_boot_common.c",
    "agxw_rtkit_common.c",
    "agxw_job_common.c",
    "agx_uat.c",
    "agxw_kernel_uat.c",
    "agxw_agx3_translate.c",
    "agxw_agx3_compute.c",
    "agxw_agx3_render.c",
    "agxw_agx3_sksm.c",
    "agxw_profile.c",
    "agxw_contract.c",
)

LOCAL_LIB_SOURCES = (
    "src/g9_agx_g15c_compat.c",
    "src/g9_agx_j516c_contract.c",
)

LIBC_COMPAT_SOURCE = "src/g9_agx_libc_compat.c"
EFI_PROBE_SOURCE = "src/g9_agx_efi_link_probe.c"

ALLOWED_LIB_UNDEFS = frozenset({"memcpy", "memmove", "memset", "memcmp"})

REQUIRED_EFI_MAP_SYMBOLS = (
    "EfiMain",
    "agxw_g15_boot_run",
    "agxw_g15_boot_poll",
    "agxw_g15_boot_poll_events",
    "agxw_g15_boot_publish_context",
    "agxw_g15_boot_replace_context",
    "agxw_g15_boot_redirect_context",
    "agxw_g15_boot_stop_retained",
    "agxw_g15_boot_gpu_off",
    "agxw_g15_boot_recover",
    "agxw_g15_boot_fault",
    "agxw_g15_job_open",
    "agxw_g15_job_open_compute",
    "agxw_g15_job_submit",
    "agxw_g15_job_submit_compute",
    "agxw_g15_job_flush_doorbell",
    "agxw_g15_job_service",
    "agxw_g15_job_recover",
    "agxw_g15_job_fail_stop",
    "agxw_g15_job_scrub",
    "agxw_g15_job_rebind_ex",
    "agxw_kernel_uat_init",
    "agxw_kernel_uat_configure_geometry",
    "agxw_kernel_uat_map_pages",
    "agxw_kernel_uat_unmap_pages",
    "agxw_kernel_uat_translate",
    "ntasi_agx_uat_pte_encode",
    "ntasi_agx_uat_user_protection",
    "agxw_profile_lookup",
    "agxw_profile_user_range",
    "g9_agx_j516c_validate_resources",
    "g9_agx_j516c_init_boot_config",
    "g9_agx_j516c_user_va_valid",
    "g9_agx_j516c_vdm_va_valid",
    "g9_agx_j516c_struct_sizes",
)

TARGET_CFLAGS = (
    "--target=aarch64-windows-msvc",
    "-std=c11",
    "-O2",
    "-fshort-wchar",
    "-ffreestanding",
    "-fno-builtin",
    "-fno-stack-protector",
    "-mno-stack-arg-probe",
    "-mstrict-align",
    "-ffunction-sections",
    "-fdata-sections",
    "-Wall",
    "-Wextra",
    "-Werror",
)


def resolve_tool(env_name: str, candidates: tuple[str, ...]) -> str:
    env_val = os.environ.get(env_name)
    if env_val:
        p = Path(env_val)
        if p.is_file() and os.access(p, os.X_OK):
            return str(p)
        found = shutil.which(env_val)
        if found:
            return found
        raise RuntimeError(f"{env_name}={env_val!r} is not executable")
    for cand in candidates:
        p = Path(cand)
        if p.is_absolute():
            if p.is_file() and os.access(p, os.X_OK):
                return str(p)
        else:
            found = shutil.which(cand)
            if found:
                return found
    raise RuntimeError(
        f"required tool for {env_name} not found (tried {', '.join(candidates)})"
    )


def resolve_tools() -> dict[str, str]:
    llvm_bin = "/opt/homebrew/opt/llvm/bin"
    return {
        "clang": resolve_tool("CLANG", (f"{llvm_bin}/clang", "clang")),
        "llvm_ar": resolve_tool("LLVM_AR", (f"{llvm_bin}/llvm-ar", "llvm-ar")),
        "llvm_nm": resolve_tool("LLVM_NM", (f"{llvm_bin}/llvm-nm", "llvm-nm")),
        "llvm_objdump": resolve_tool(
            "LLVM_OBJDUMP", (f"{llvm_bin}/llvm-objdump", "llvm-objdump")
        ),
        "llvm_readobj": resolve_tool(
            "LLVM_READOBJ", (f"{llvm_bin}/llvm-readobj", "llvm-readobj")
        ),
        "lld_link": resolve_tool(
            "LLD_LINK",
            ("/opt/homebrew/bin/lld-link", f"{llvm_bin}/lld-link", "lld-link"),
        ),
    }


def tool_version(path: str) -> str:
    res = subprocess.run([path, "--version"], capture_output=True, text=True)
    text = (res.stdout or res.stderr).strip()
    return text.splitlines()[0] if text else "unknown"


def file_sha256(path: Path) -> str:
    return sha256(path.read_bytes()).hexdigest()


def run_checked(cmd: list[str], *, input_text: str | None = None) -> str:
    res = subprocess.run(cmd, input=input_text, capture_output=True, text=True)
    if res.returncode != 0:
        detail = (res.stdout + "\n" + res.stderr).strip()
        raise RuntimeError(
            f"command failed (rc={res.returncode}): {' '.join(cmd)}\n{detail}"
        )
    return res.stdout


def parse_depfile(dep_path: Path) -> list[Path]:
    raw = dep_path.read_text(encoding="utf-8").replace("\\\n", " ")
    if ":" not in raw:
        return []
    rhs = raw.split(":", 1)[1]
    seen: set[Path] = set()
    out: list[Path] = []
    for tok in rhs.split():
        p = Path(tok).resolve()
        if p.is_file() and p not in seen:
            seen.add(p)
            out.append(p)
    return out


def compile_unit(
    clang: str,
    src: Path,
    obj: Path,
    dep: Path,
    core_dir: Path,
) -> list[Path]:
    cmd = [
        clang,
        *TARGET_CFLAGS,
        "-I",
        str(HERE / "include" / "freestanding"),
        "-I",
        str(HERE / "include"),
        "-I",
        str(core_dir),
        "-MMD",
        "-MF",
        str(dep),
        "-c",
        str(src),
        "-o",
        str(obj),
    ]
    run_checked(cmd)
    return parse_depfile(dep)


def audit_objects(
    tools: dict[str, str],
    lib_objs: list[Path],
    libc_obj: Path,
    out_dir: Path,
) -> tuple[dict, str]:
    all_objs = [*lib_objs, libc_obj]
    def_by_obj: dict[str, set[str]] = {}
    undef_by_obj: dict[str, set[str]] = {}

    comdat_any_by_obj: dict[str, set[str]] = {}

    for obj in all_objs:
        hdr = run_checked([tools["llvm_readobj"], "--file-headers", str(obj)])
        if "IMAGE_FILE_MACHINE_ARM64" not in hdr:
            raise RuntimeError(f"{obj.name} is not an ARM64 COFF object")

        # Identify COFF COMDAT IMAGE_COMDAT_SELECT_ANY sections (e.g., __xmm@*
        # constant pools emitted by Clang for aarch64-windows-msvc) so valid
        # mergeable COMDATs are distinguished from real duplicate definitions.
        sym_dump = run_checked([tools["llvm_readobj"], "--symbols", str(obj)])
        comdat_any_sections: set[int] = set()
        comdat_any_syms: set[str] = set()
        cur_name: str | None = None
        cur_sec: int | None = None
        cur_storage: str | None = None
        for line in sym_dump.splitlines():
            s = line.strip()
            if s == "Symbol {":
                cur_name = None
                cur_sec = None
                cur_storage = None
            elif s.startswith("Name: "):
                cur_name = s[len("Name: "):]
            elif s.startswith("Section: "):
                m_sec = re.search(r"\((\d+)\)$", s)
                cur_sec = int(m_sec.group(1)) if m_sec else None
            elif s.startswith("StorageClass: "):
                cur_storage = s[len("StorageClass: "):]
            elif s.startswith("Selection: Any") and cur_sec is not None:
                comdat_any_sections.add(cur_sec)
            elif s == "}":
                if (
                    cur_name
                    and cur_sec in comdat_any_sections
                    and cur_storage
                    and cur_storage.startswith("External")
                ):
                    comdat_any_syms.add(cur_name)
        comdat_any_by_obj[obj.name] = comdat_any_syms

        nm_out = run_checked([tools["llvm_nm"], "--no-sort", str(obj)])
        defs: set[str] = set()
        undefs: set[str] = set()
        for line in nm_out.splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[0] == "U":
                undefs.add(parts[1])
            elif len(parts) >= 3 and parts[1] in ("T", "D", "R", "B", "C"):
                defs.add(parts[2])
        def_by_obj[obj.name] = defs
        undef_by_obj[obj.name] = undefs

    # Duplicate definition check across all 16 library objects (excluding valid
    # COFF COMDAT IMAGE_COMDAT_SELECT_ANY constants verified above).
    seen: dict[str, str] = {}
    dups: list[str] = []
    comdat_merges: list[str] = []
    for obj in all_objs:
        for sym in sorted(def_by_obj[obj.name]):
            if sym in seen:
                prev_obj = seen[sym]
                if (
                    sym in comdat_any_by_obj[obj.name]
                    and sym in comdat_any_by_obj[prev_obj]
                ):
                    comdat_merges.append(f"{sym}: {prev_obj} + {obj.name}")
                else:
                    dups.append(f"{sym}: {prev_obj} and {obj.name}")
            seen[sym] = obj.name
    if dups:
        raise RuntimeError("duplicate symbols detected:\n" + "\n".join(dups))

    lib_defs = set().union(*(def_by_obj[o.name] for o in lib_objs))
    lib_undefs = sorted(
        set().union(*(undef_by_obj[o.name] for o in lib_objs)) - lib_defs
    )
    unexpected_lib = sorted(set(lib_undefs) - ALLOWED_LIB_UNDEFS)
    if unexpected_lib:
        raise RuntimeError(
            f"G9AgxG15c.lib has unexpected unresolved symbols: {unexpected_lib}"
        )

    standalone_defs = lib_defs | def_by_obj[libc_obj.name]
    standalone_undefs = sorted(
        (set().union(*(undef_by_obj[o.name] for o in all_objs))) - standalone_defs
    )
    if standalone_undefs:
        raise RuntimeError(
            f"G9AgxG15cStandalone.lib has unresolved symbols: {standalone_undefs}"
        )

    # Disassembly audit: reject unaligned 128-bit SIMD stores (stur qN) and
    # stack-probe calls (__chkstk), and measure per-function ARM64 stack frames.
    # Note: with -mstrict-align, Clang may legally emit stur xN/dN with an odd
    # displacement from a struct-interior pointer whose effective address is
    # statically 8-byte aligned (e.g., &(table->in_use) - 0x19 == &table->pa);
    # we therefore enforce -mstrict-align at compile time and explicitly reject
    # unaligned SIMD stores (stur qN) and stack-probe calls across all objects.
    unaligned_simd = re.compile(r"\bstur\s+q[0-9]+")
    chkstk_call = re.compile(r"\bbl\b.*__chkstk")

    codegen_violations: list[str] = []
    frames: list[dict] = []
    for obj in all_objs:
        dis = run_checked([tools["llvm_objdump"], "-d", str(obj)])
        cur_fn: str | None = None
        body: list[str] = []

        def flush_fn() -> None:
            if cur_fn is None:
                return
            joined = "\n".join(body)
            sz = sum(
                int(v, 0)
                for v in re.findall(
                    r"\bsub\s+sp,\s*sp,\s*#(0x[0-9a-fA-F]+|[0-9]+)", joined
                )
            )
            sz += sum(
                int(v, 0)
                for v in re.findall(
                    r"\[sp,\s*#-(0x[0-9a-fA-F]+|[0-9]+)\]!", joined
                )
            )
            frames.append({"object": obj.name, "function": cur_fn, "bytes": sz})

        for line in dis.splitlines():
            m_fn = re.match(r"^[0-9a-fA-F]+ <([^>]+)>:$", line)
            if m_fn:
                flush_fn()
                cur_fn = m_fn.group(1)
                body = []
                continue
            body.append(line)
            if unaligned_simd.search(line) is not None:
                codegen_violations.append(f"{obj.name}:{cur_fn}: {line.strip()}")
            if chkstk_call.search(line) is not None:
                codegen_violations.append(f"{obj.name}:{cur_fn}: {line.strip()}")
        flush_fn()

    if codegen_violations:
        raise RuntimeError(
            "disallowed ARM64 codegen detected:\n"
            + "\n".join(codegen_violations[:20])
        )

    frames.sort(key=lambda item: (-item["bytes"], item["object"], item["function"]))

    lines: list[str] = ["=== Per-Object Symbol Summary ==="]
    for obj in all_objs:
        u = sorted(undef_by_obj[obj.name])
        lines.append(
            f"\n[{obj.name}] ({obj.stat().st_size} bytes, "
            f"{len(def_by_obj[obj.name])} defined, {len(u)} undefined)"
        )
        for sym in u:
            lines.append(f"  U {sym}")
    lines.append("\n=== Unresolved Symbols (G9AgxG15c.lib: without libc compat) ===")
    for sym in lib_undefs:
        lines.append(f"  U {sym}")
    lines.append("\n=== Unresolved Symbols (G9AgxG15cStandalone.lib: with libc compat) ===")
    lines.append("  NONE" if not standalone_undefs else "\n".join(f"  U {s}" for s in standalone_undefs))
    lines.append("\n=== Duplicate Defined Symbols: NONE ===")
    sym_report = "\n".join(lines) + "\n"
    (out_dir / "symbols.txt").write_text(sym_report, encoding="utf-8")

    codegen = {
        "machine": "IMAGE_FILE_MACHINE_ARM64",
        "strict_align_violations": 0,
        "duplicate_symbols": 0,
        "comdat_any_merges": sorted(comdat_merges),
        "lib_unresolved": lib_undefs,
        "standalone_unresolved": standalone_undefs,
        "object_count": len(all_objs),
        "top_stack_frames": frames[:20],
        "g15_entry_stack_frames": [
            f
            for f in frames
            if f["function"]
            in {
                "agxw_g15_boot_run",
                "agxw_g15_job_open",
                "agxw_g15_job_open_compute",
                "agxw_g15_job_submit",
                "agxw_g15_job_submit_compute",
                "agxw_g15_job_service",
                "agxw_g15_job_recover",
                "open_common",
                "encode_ta_work",
                "encode_fs_work",
                "validate_render_cmd",
            }
        ],
    }
    (out_dir / "codegen_audit.json").write_text(
        json.dumps(codegen, indent=2) + "\n", encoding="utf-8"
    )
    return codegen, sym_report


def check_header_portability(clang: str, core_dir: Path) -> list[str]:
    probe = r"""
#include "g9_agx_platform.h"

int g9_agx_header_probe(void) {
    (void)agxw_g15_boot_run;
    (void)agxw_g15_boot_poll;
    (void)agxw_g15_boot_publish_context;
    (void)agxw_g15_boot_stop_retained;
    (void)agxw_g15_boot_gpu_off;
    (void)agxw_g15_job_open;
    (void)agxw_g15_job_submit;
    (void)agxw_g15_job_service;
    (void)agxw_kernel_uat_init;
    (void)ntasi_agx_uat_pte_encode;
    (void)g9_agx_j516c_validate_resources;
    (void)g9_agx_j516c_init_boot_config;
    return 0;
}
"""
    checks = [
        (
            "clang aarch64-windows-msvc -ffreestanding",
            [
                clang,
                *TARGET_CFLAGS,
                "-I",
                str(HERE / "include" / "freestanding"),
                "-I",
                str(HERE / "include"),
                "-I",
                str(core_dir),
                "-x",
                "c",
                "-fsyntax-only",
                "-",
            ],
        ),
        (
            "host clang -std=c11 (LP64 header check)",
            [
                clang,
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I",
                str(HERE / "include"),
                "-I",
                str(core_dir),
                "-x",
                "c",
                "-fsyntax-only",
                "-",
            ],
        ),
    ]
    passed: list[str] = []
    for label, cmd in checks:
        run_checked(cmd, input_text=probe)
        passed.append(label)
    return passed


def link_efi_probe(
    tools: dict[str, str],
    probe_obj: Path,
    standalone_lib: Path,
    out_dir: Path,
) -> dict:
    probe_dir = out_dir / "probe"
    probe_dir.mkdir(parents=True, exist_ok=True)
    efi_path = probe_dir / "g9_agx_link_probe.efi"
    map_path = probe_dir / "g9_agx_link_probe.map"

    run_checked(
        [
            tools["lld_link"],
            "/machine:arm64",
            "/subsystem:efi_application",
            "/entry:EfiMain",
            "/nodefaultlib",
            "/opt:ref",
            "/opt:icf",
            "/Brepro",
            f"/map:{map_path}",
            f"/out:{efi_path}",
            str(probe_obj),
            str(standalone_lib),
        ]
    )

    ro_out = run_checked(
        [
            tools["llvm_readobj"],
            "--file-headers",
            "--coff-imports",
            str(efi_path),
        ]
    )
    if "IMAGE_FILE_MACHINE_ARM64" not in ro_out:
        raise RuntimeError("EFI closed-link probe is not IMAGE_FILE_MACHINE_ARM64")
    if "IMAGE_SUBSYSTEM_EFI_APPLICATION" not in ro_out:
        raise RuntimeError("EFI closed-link probe is not IMAGE_SUBSYSTEM_EFI_APPLICATION")
    if "Import {" in ro_out:
        raise RuntimeError("EFI closed-link probe unexpectedly contains DLL imports")

    map_text = map_path.read_text(encoding="utf-8")
    present: list[str] = []
    missing: list[str] = []
    for sym in REQUIRED_EFI_MAP_SYMBOLS:
        if re.search(rf"(?<![A-Za-z0-9_]){re.escape(sym)}(?![A-Za-z0-9_])", map_text):
            present.append(sym)
        else:
            missing.append(sym)
    if missing:
        raise RuntimeError(
            f"EFI closed-link map missing required live symbols: {missing}"
        )

    return {
        "efi_path": str(efi_path),
        "efi_bytes": efi_path.stat().st_size,
        "efi_sha256": file_sha256(efi_path),
        "map_path": str(map_path),
        "machine": "IMAGE_FILE_MACHINE_ARM64",
        "subsystem": "IMAGE_SUBSYSTEM_EFI_APPLICATION",
        "imports": 0,
        "verified_live_symbols": present,
    }


def git_rev_parse(repo: Path) -> str | None:
    res = subprocess.run(
        ["git", "--no-optional-locks", "-C", str(repo), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
    )
    return res.stdout.strip() if res.returncode == 0 else None


def build(glass: Path, out: Path, force: bool = False) -> dict:
    glass = glass.resolve()
    core_dir = glass / "drivers" / "AppleAgxWddm" / "core"
    if not core_dir.is_dir():
        raise RuntimeError(f"missing upstream core directory: {core_dir}")

    out = out.resolve()
    for forbidden in (GLASSXP_ROOT, glass):
        if out == forbidden or out.is_relative_to(forbidden):
            raise RuntimeError(
                f"refusing output directory inside source/repo tree: {out}"
            )
    if out.exists():
        if not force:
            raise RuntimeError(
                f"output directory already exists (use --force or choose a fresh path): {out}"
            )
        shutil.rmtree(out)

    tools = resolve_tools()
    obj_dir = out / "obj"
    dep_dir = out / "deps"
    lib_dir = out / "lib"
    obj_dir.mkdir(parents=True)
    dep_dir.mkdir(parents=True)
    lib_dir.mkdir(parents=True)

    upstream_deps: set[Path] = set()
    lib_objs: list[Path] = []

    for name in UPSTREAM_SOURCES:
        src = core_dir / name
        if not src.is_file():
            raise RuntimeError(f"missing required upstream source: {src}")
        obj = obj_dir / (src.stem + ".obj")
        dep = dep_dir / (src.stem + ".d")
        deps = compile_unit(tools["clang"], src, obj, dep, core_dir)
        upstream_deps.update(p for p in deps if p.is_relative_to(glass))
        lib_objs.append(obj)

    for rel in LOCAL_LIB_SOURCES:
        src = HERE / rel
        obj = obj_dir / (src.stem + ".obj")
        dep = dep_dir / (src.stem + ".d")
        deps = compile_unit(tools["clang"], src, obj, dep, core_dir)
        upstream_deps.update(p for p in deps if p.is_relative_to(glass))
        lib_objs.append(obj)

    libc_src = HERE / LIBC_COMPAT_SOURCE
    libc_obj = obj_dir / (libc_src.stem + ".obj")
    compile_unit(tools["clang"], libc_src, libc_obj, dep_dir / (libc_src.stem + ".d"), core_dir)

    probe_src = HERE / EFI_PROBE_SOURCE
    probe_obj = obj_dir / (probe_src.stem + ".obj")
    compile_unit(tools["clang"], probe_src, probe_obj, dep_dir / (probe_src.stem + ".d"), core_dir)

    lib_path = lib_dir / "G9AgxG15c.lib"
    standalone_lib_path = lib_dir / "G9AgxG15cStandalone.lib"
    run_checked([tools["llvm_ar"], "rcs", str(lib_path), *(str(o) for o in lib_objs)])
    run_checked(
        [
            tools["llvm_ar"],
            "rcs",
            str(standalone_lib_path),
            *(str(o) for o in lib_objs),
            str(libc_obj),
        ]
    )

    codegen, _ = audit_objects(tools, lib_objs, libc_obj, out)
    header_checks = check_header_portability(tools["clang"], core_dir)
    efi_probe = link_efi_probe(tools, probe_obj, standalone_lib_path, out)

    manifest = {
        "schema": "g9-agx-g15c-build-v1",
        "target": "J516c (T6031, M3 Max, G15C, 26B123/26C60)",
        "abi": "aarch64-windows-msvc (EDK II CLANGPDB freestanding COFF)",
        "cflags": list(TARGET_CFLAGS),
        "tools": {k: {"path": v, "version": tool_version(v)} for k, v in tools.items()},
        "upstream": {
            "glass_root": str(glass),
            "core_dir": str(core_dir),
            "git_head": git_rev_parse(glass),
            "referenced_files": {
                str(p.relative_to(glass)): file_sha256(p)
                for p in sorted(upstream_deps)
            },
        },
        "artifacts": {
            "lib": {
                "path": str(lib_path),
                "bytes": lib_path.stat().st_size,
                "sha256": file_sha256(lib_path),
                "unresolved_symbols": codegen["lib_unresolved"],
            },
            "standalone_lib": {
                "path": str(standalone_lib_path),
                "bytes": standalone_lib_path.stat().st_size,
                "sha256": file_sha256(standalone_lib_path),
                "unresolved_symbols": codegen["standalone_unresolved"],
            },
            "efi_closed_link_probe": efi_probe,
        },
        "header_checks": header_checks,
        "codegen_audit": codegen,
    }
    (out / "manifest.json").write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
    )

    ev_files = sorted(
        p for p in out.rglob("*") if p.is_file() and p.name != "evidence.sha256"
    )
    (out / "evidence.sha256").write_text(
        "".join(f"{file_sha256(p)}  {p.relative_to(out)}\n" for p in ev_files),
        encoding="utf-8",
    )
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "glass",
        type=Path,
        help="path to AuroraSilicon checkout containing drivers/AppleAgxWddm/core",
    )
    parser.add_argument(
        "out",
        type=Path,
        help="fresh output directory outside GlassXP and AuroraSilicon",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="replace an existing output directory (still refused inside repo trees)",
    )
    args = parser.parse_args()
    os.umask(0o077)
    manifest = build(args.glass, args.out, force=args.force)
    lib_info = manifest["artifacts"]["lib"]
    st_info = manifest["artifacts"]["standalone_lib"]
    efi_info = manifest["artifacts"]["efi_closed_link_probe"]
    print(f"OK G9AgxG15c.lib: {lib_info['bytes']} B, undefs={lib_info['unresolved_symbols']}")
    print(f"OK G9AgxG15cStandalone.lib: {st_info['bytes']} B, undefs={st_info['unresolved_symbols']}")
    print(
        f"OK ARM64 EFI closed-link: {efi_info['efi_bytes']} B, "
        f"imports={efi_info['imports']}, "
        f"verified_symbols={len(efi_info['verified_live_symbols'])}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
