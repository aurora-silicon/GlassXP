#!/usr/bin/env python3
"""Static PE32/NT5/i486/ABI auditor and E2E report generator for GlassXP D3D9.DLL."""
import argparse
import hashlib
import json
import re
import subprocess
import tempfile
from pathlib import Path

FORBIDDEN_CRT_RE = re.compile(r"(msvcrt|crtdll|ucrt|vcruntime|libgcc)", re.IGNORECASE)
FORBIDDEN_ISA_RE = re.compile(
    r"\b(cmov[a-z]+|fcmov[a-z]+|fcomi[a-z]*|fucomi[a-z]*|rdtsc|cpuid|"
    r"cmpxchg8b|ud2|emms|sysenter|syscall|nopl|nopw|movd|movq|pxor|"
    r"xmm[0-7]|mm[0-7])\b",
    re.IGNORECASE,
)
PORT_IO_MNEMONICS = {
    "in", "out", "inb", "outb", "inw", "outw", "inl", "outl",
    "ins", "outs", "insb", "insw", "insl", "outsb", "outsw", "outsl",
}
POST_WIN2K_IMPORTS = {
    "AddVectoredExceptionHandler",
    "AttachConsole",
    "CreateActCtxA",
    "DecodePointer",
    "EncodePointer",
    "GetModuleHandleExA",
    "GetNativeSystemInfo",
    "GetTickCount64",
    "InitializeCriticalSectionEx",
    "IsWow64Process",
    "SetDllDirectoryA",
}


def run_cmd(cmd: list[str]) -> str:
    res = subprocess.run(cmd, check=True, text=True, capture_output=True)
    return res.stdout


def parse_imports(objdump_p: str) -> dict[str, set[str]]:
    imports: dict[str, set[str]] = {}
    cur_dll = None
    in_import = False
    for line in objdump_p.splitlines():
        if "The Import Tables" in line:
            in_import = True
            continue
        if in_import and ("The Export Tables" in line or "PE File Base Relocations" in line):
            in_import = False
            cur_dll = None
            continue
        if not in_import:
            continue
        m = re.search(r"DLL Name:\s*(\S+)", line)
        if m:
            cur_dll = m.group(1)
            imports.setdefault(cur_dll, set())
            continue
        if cur_dll:
            parts = line.strip().split()
            if len(parts) >= 4 and re.fullmatch(r"[0-9a-fA-F]+", parts[0]) and parts[1] == "<none>":
                imports[cur_dll].add(parts[3])
    return imports


def parse_exports(objdump_p: str) -> tuple[str | None, set[str]]:
    dll_name = None
    exports: set[str] = set()
    in_exp = False
    in_table = False
    for line in objdump_p.splitlines():
        if "The Export Tables" in line:
            in_exp = True
            continue
        if in_exp and line.startswith("PE File"):
            break
        if not in_exp:
            continue
        m_name = re.match(r"^Name\s+[0-9a-fA-F]+\s+(\S+)$", line.strip())
        if m_name:
            dll_name = m_name.group(1)
        if "[Ordinal/Name Pointer] Table" in line:
            in_table = True
            continue
        if in_table:
            if not line.strip():
                in_table = False
                continue
            m_sym = re.search(r"\+base\[\s*\d+\]\s+[0-9a-fA-F]+\s+(\S+)$", line.strip())
            if m_sym:
                exports.add(m_sym.group(1))
    return dll_name, exports


def extract_mnemonics(disasm: str) -> list[str]:
    mnemonics: list[str] = []
    for line in disasm.splitlines():
        parts = line.split("\t")
        if len(parts) < 3:
            continue
        tokens = parts[2].strip().split()
        if not tokens:
            continue
        idx = 0
        while idx < len(tokens) and tokens[idx].lower() in (
            "lock", "rep", "repz", "repe", "repnz", "repne", "data16", "addr16"
        ):
            idx += 1
        if idx < len(tokens):
            mnemonics.append(tokens[idx].lower())
    return mnemonics


def audit_d3d9(build_dir: Path, objdump: str, cc32: str) -> dict:
    dll_path = build_dir / "D3D9.DLL"
    gpu_path = build_dir / "GXPGPU.DLL"
    if not dll_path.is_file():
        raise AssertionError(f"missing {dll_path}")
    if not gpu_path.is_file():
        raise AssertionError(f"missing {gpu_path}")

    hdr = run_cmd([objdump, "-p", str(dll_path)])
    secs = run_cmd([objdump, "-h", str(dll_path)])
    disasm = run_cmd([objdump, "-d", str(dll_path)])

    if "file format pei-i386" not in hdr:
        raise AssertionError("D3D9.DLL: not pei-i386")
    if not re.search(r"BaseOfData\s+0*[1-9a-fA-F]", hdr):
        raise AssertionError("D3D9.DLL: zero BaseOfData")
    if not re.search(r"ImageBase\s+69700000$", hdr, re.MULTILINE):
        raise AssertionError("D3D9.DLL: expected ImageBase 69700000")
    for field, val in (
        ("MajorOSystemVersion", "5"),
        ("MinorOSystemVersion", "0"),
        ("MajorSubsystemVersion", "5"),
        ("MinorSubsystemVersion", "0"),
    ):
        if not re.search(rf"{field}\s+{val}$", hdr, re.MULTILINE):
            raise AssertionError(f"D3D9.DLL: expected {field} {val}")
    if "Windows GUI" not in hdr:
        raise AssertionError("D3D9.DLL: expected Windows GUI subsystem")
    if ".reloc" not in secs:
        raise AssertionError("D3D9.DLL: missing .reloc section")
    if FORBIDDEN_CRT_RE.search(hdr):
        raise AssertionError("D3D9.DLL: forbidden CRT/libgcc import found")
    if FORBIDDEN_ISA_RE.search(disasm):
        raise AssertionError("D3D9.DLL: non-i486/SSE/MMX instruction found")

    bad_ports = [m for m in extract_mnemonics(disasm) if m in PORT_IO_MNEMONICS]
    if bad_ports:
        raise AssertionError(f"D3D9.DLL: forbidden user-mode port I/O: {sorted(set(bad_ports))}")

    imports = parse_imports(hdr)
    allowed_dlls = {"gxpgpu.dll", "gdi32.dll", "user32.dll", "kernel32.dll"}
    lower_dlls = {d.lower() for d in imports}
    if not lower_dlls.issubset(allowed_dlls) or "gxpgpu.dll" not in lower_dlls:
        raise AssertionError(f"D3D9.DLL: unexpected import DLLs {sorted(imports)}")

    for dll, syms in imports.items():
        bad_api = syms & POST_WIN2K_IMPORTS
        if bad_api:
            raise AssertionError(f"D3D9.DLL: post-Win2000 import(s) from {dll}: {sorted(bad_api)}")

    # Verify every GXPGPU.DLL import exists in build/graphics/GXPGPU.DLL exports.
    gpu_hdr = run_cmd([objdump, "-p", str(gpu_path)])
    _, gpu_exports = parse_exports(gpu_hdr)
    used_gpu = set()
    for k, v in imports.items():
        if k.lower() == "gxpgpu.dll":
            used_gpu = set(v)
    missing_gpu = used_gpu - gpu_exports
    if missing_gpu:
        raise AssertionError(f"D3D9.DLL: unresolved GXPGPU.DLL imports: {sorted(missing_gpu)}")

    exp_name, exports = parse_exports(hdr)
    if exp_name != "D3D9.DLL":
        raise AssertionError(f"D3D9.DLL: export name {exp_name!r} != 'D3D9.DLL'")
    if "Direct3DCreate9" not in exports:
        raise AssertionError("D3D9.DLL: missing Direct3DCreate9 export")
    decorated = [s for s in exports if "@" in s]
    if decorated:
        raise AssertionError(f"D3D9.DLL: decorated exports found: {decorated}")

    # Verify unmodified tools/render/d3d9.c compiles cleanly against <d3d9.h> in private temp dir.
    gxp_root = Path(__file__).resolve().parents[2]
    render_dir = gxp_root / "tools" / "render"
    with tempfile.TemporaryDirectory() as tmp:
        out_o = Path(tmp) / "d3d9_client_check.o"
        run_cmd([
            cc32, "-Os", "-march=i386", "-mno-sse", "-mno-mmx",
            "-Wall", "-Wextra", "-Werror", "-ffreestanding",
            f"-I{render_dir}", "-c", str(render_dir / "d3d9.c"), "-o", str(out_o),
        ])

    return {
        "file": dll_path.name,
        "bytes": dll_path.stat().st_size,
        "sha256": hashlib.sha256(dll_path.read_bytes()).hexdigest(),
        "image_base": "0x69700000",
        "imports": {k: sorted(v) for k, v in sorted(imports.items())},
        "exports": sorted(exports),
    }


def main() -> int:
    here = Path(__file__).resolve().parent
    gxp_root = here.parents[1]
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--build-dir", type=Path, required=True)
    ap.add_argument("--core-dir", type=Path, default=gxp_root / "drivers" / "graphics" / "core")
    ap.add_argument("--cc32", required=True)
    ap.add_argument("--objdump", required=True)
    ap.add_argument("--run-e2e", type=Path)
    ap.add_argument("--report-json", type=Path)
    args = ap.parse_args()

    if args.core_dir.is_symlink():
        raise AssertionError(f"Refusing symlink graphics core directory: {args.core_dir}")
    core_dir = args.core_dir.resolve(strict=True)
    if not core_dir.is_dir() or not core_dir.is_relative_to(gxp_root):
        raise AssertionError(f"Graphics core directory must be local inside GlassXP: {core_dir}")

    info = audit_d3d9(args.build_dir, args.objdump, args.cc32)
    e2e_summary: list[str] = []
    if args.run_e2e:
        out = run_cmd([str(args.run_e2e)])
        print(out.strip())
        e2e_summary = [line for line in out.strip().splitlines() if line]

    print(
        f"Verified {info['file']} ({info['bytes']} bytes, base {info['image_base']}, "
        f"{len(info['exports'])} exports): PE32 subsystem 5.0, i486-only, "
        f"zero CRT, zero user-mode port I/O, all GXPGPU.DLL imports resolved."
    )

    if args.report_json:
        gcc_ver = subprocess.check_output([args.cc32, "--version"], text=True).splitlines()[0]
        core_headers = [
            core_dir / rel for rel in (
                "protocol.h", "draw_types.h", "geometry.h", "geometry_light.h",
                "g9xgpu.h", "sampling.h", "sample_math.h", "lighting_math.h",
                "state.h", "raster.h", "render.h", "d3d/g9xd3d_pipe.h",
            )
        ]
        sources = [gxp_root / "drivers/graphics/gxp_ps1.h", gxp_root / "tools/render/d3d9.c",
                   here / "Makefile", here / "d3d9.def", here / "d3d9.c", here / "d3d9_host_shim.h",
                   here / "host_e2e.c", here / "verify_d3d9.py", here / "README.md",
                   *core_headers]
        report = {
            "schema": "glassxp-d3d9-e2e-v1",
            "graphics_core_dir": core_dir.relative_to(gxp_root).as_posix(),
            "toolchain": gcc_ver,
            "targets": ["Windows 2000 Pro SP4 x86 (NT 5.0)", "Windows XP Pro SP3 x86 (NT 5.1)"],
            "qualification": {
                "host_cross_build_and_static_audit": "PASS",
                "host_emulated_e2e_asan_ubsan": "PASS" if e2e_summary else "NOT_RUN",
                "on_device_j516c_win2000_sp4": "UNTESTED",
                "on_device_j516c_winxp_sp3": "UNTESTED",
            },
            "source_sha256": {
                p.relative_to(gxp_root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                for p in sorted(sources) if p.is_file()
            },
            "binary": info,
            "e2e_summary": e2e_summary,
        }
        args.report_json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
