#!/usr/bin/env python3
"""Static PE32/NT5/kernel audit and E2E report generator for GlassXP graphics."""
import argparse
import hashlib
import json
import re
import subprocess
import sys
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
KERNEL_FPU_RE = re.compile(
    r"^(f[a-z0-9]+|wait|fwait|emms|movd|movq|pxor|p[a-z]+[bwdq]|"
    r"movap[sd]|movup[sd]|movs[sd]|adds[sd]|muls[sd]|divs[sd]|subs[sd])$",
    re.IGNORECASE,
)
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
        while idx < len(tokens) and tokens[idx].lower() in ("lock", "rep", "repz", "repe", "repnz", "repne", "data16", "addr16"):
            idx += 1
        if idx < len(tokens):
            mnemonics.append(tokens[idx].lower())
    return mnemonics


def audit_pe(
    path: Path,
    objdump: str,
    is_dll: bool,
    subsystem_text: str,
    expected_dll_imports: set[str],
) -> dict:
    hdr = run_cmd([objdump, "-p", str(path)])
    secs = run_cmd([objdump, "-h", str(path)])
    disasm = run_cmd([objdump, "-d", str(path)])

    if "file format pei-i386" not in hdr:
        raise AssertionError(f"{path.name}: not pei-i386")
    if not re.search(r"BaseOfData\s+0*[1-9a-fA-F]", hdr):
        raise AssertionError(f"{path.name}: zero BaseOfData")
    for field, val in (
        ("MajorOSystemVersion", "5"),
        ("MinorOSystemVersion", "0"),
        ("MajorSubsystemVersion", "5"),
        ("MinorSubsystemVersion", "0"),
    ):
        if not re.search(rf"{field}\s+{val}$", hdr, re.MULTILINE):
            raise AssertionError(f"{path.name}: expected {field} {val}")
    if subsystem_text not in hdr:
        raise AssertionError(f"{path.name}: expected subsystem {subsystem_text}")
    if FORBIDDEN_CRT_RE.search(hdr):
        raise AssertionError(f"{path.name}: forbidden CRT/libgcc import found")
    if FORBIDDEN_ISA_RE.search(disasm):
        raise AssertionError(f"{path.name}: non-i486/SSE/MMX instruction found")

    mnemonics = extract_mnemonics(disasm)
    bad_ports = [m for m in mnemonics if m in PORT_IO_MNEMONICS]
    if bad_ports:
        raise AssertionError(f"{path.name}: forbidden user-mode port I/O opcode(s): {sorted(set(bad_ports))}")

    imports = parse_imports(hdr)
    lower_dlls = {d.lower() for d in imports}
    expected_lower = {d.lower() for d in expected_dll_imports}
    if lower_dlls != expected_lower:
        raise AssertionError(
            f"{path.name}: unexpected import DLLs {sorted(imports)} != {sorted(expected_dll_imports)}"
        )

    for dll, syms in imports.items():
        bad_api = syms & POST_WIN2K_IMPORTS
        if bad_api:
            raise AssertionError(f"{path.name}: post-Win2000 import(s) from {dll}: {sorted(bad_api)}")

    exp_name, exports = parse_exports(hdr)
    if is_dll:
        if ".reloc" not in secs:
            raise AssertionError(f"{path.name}: missing .reloc section")
        if not exports:
            raise AssertionError(f"{path.name}: empty export table")
        decorated = [s for s in exports if "@" in s]
        if decorated:
            raise AssertionError(f"{path.name}: decorated @N export(s): {decorated[:5]}")
        if exp_name != path.name:
            raise AssertionError(f"{path.name}: PE export directory name {exp_name!r} != {path.name!r}")

    return {
        "file": path.name,
        "bytes": path.stat().st_size,
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "imports": {k: sorted(v) for k, v in sorted(imports.items())},
        "exports_count": len(exports),
        "exports": exports,
    }


def audit_kernel_obj(obj_path: Path, cc32: str, objdump: str, nm: str, ddk_inc: str, gfx: Path) -> dict:
    disasm = run_cmd([objdump, "-d", str(obj_path)])
    if FORBIDDEN_ISA_RE.search(disasm):
        raise AssertionError("gpu_kernel.o: non-i486 instruction found")
    mnemonics = extract_mnemonics(disasm)
    fpu_ops = [m for m in mnemonics if KERNEL_FPU_RE.match(m)]
    if fpu_ops:
        raise AssertionError(f"gpu_kernel.o: forbidden kernel FPU/SIMD opcode(s): {sorted(set(fpu_ops))}")

    nm_out = run_cmd([nm, str(obj_path)])
    defined = set()
    undef = set()
    for line in nm_out.splitlines():
        parts = line.strip().split()
        if len(parts) == 2 and parts[0] == "U":
            undef.add(parts[1])
        elif len(parts) >= 3 and parts[1] in ("T", "D", "B", "R"):
            defined.add(parts[2])

    for req_def in ("_GxpGpu", "_GxpGpuClose"):
        if req_def not in defined:
            raise AssertionError(f"gpu_kernel.o: missing required symbol {req_def}")

    allowed_undef = {
        "__imp__KeGetCurrentIrql@0",
        "__imp__READ_PORT_ULONG@4",
        "__imp__WRITE_PORT_ULONG@8",
        "__imp__READ_PORT_BUFFER_ULONG@12",
        "__imp__WRITE_PORT_BUFFER_ULONG@12",
    }
    extra_undef = undef - allowed_undef
    if extra_undef:
        raise AssertionError(f"gpu_kernel.o: unexpected undefined symbol(s): {sorted(extra_undef)}")

    # Also verify parent-style standalone compile of gpu_kernel.c with the selected graphics tree.
    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        standalone_o = tmp_dir / "standalone_gpu_kernel.o"
        here = Path(__file__).resolve().parent
        run_cmd([
            cc32,
            f"-I{ddk_inc}", f"-I{gfx}",
            "-std=gnu99", "-Os", "-march=i486", "-mtune=i486",
            "-mno-sse", "-mno-mmx", "-msoft-float", "-mno-80387",
            "-Wall", "-Wextra", "-Werror",
            "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
            "-fno-tree-loop-distribute-patterns",
            "-c", str(here / "gpu_kernel.c"),
            "-o", str(standalone_o),
        ])
        stub_c = tmp_dir / "stub_driver.c"
        out_sys = tmp_dir / "linkcheck.sys"
        stub_c.write_text(
            "#include <ddk/ntddk.h>\n"
            "extern NTSTATUS GxpGpu(PVOID buffer, ULONG input, ULONG output, PULONG written);\n"
            "extern VOID GxpGpuClose(VOID);\n"
            "NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg) {\n"
            "    ULONG w = 0u;\n"
            "    (void)drv; (void)reg;\n"
            "    GxpGpuClose();\n"
            "    return GxpGpu(NULL, 0u, 0u, &w);\n"
            "}\n",
            encoding="utf-8",
        )
        run_cmd([
            cc32,
            f"-I{ddk_inc}", f"-I{gfx}",
            "-Os", "-march=i486", "-mtune=i486", "-mno-sse", "-mno-mmx",
            "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
            "-nostdlib", "-shared",
            "-Wl,--subsystem,native:5.0,--image-base,0x10000,--entry,_DriverEntry@8",
            "-Wl,--major-os-version,5,--minor-os-version,0",
            "-Wl,--major-subsystem-version,5,--minor-subsystem-version,0",
            "-Wl,--no-insert-timestamp",
            str(stub_c), str(standalone_o),
            "-o", str(out_sys),
            "-lntoskrnl", "-lhal",
        ])
        sys_hdr = run_cmd([objdump, "-p", str(out_sys)])
        if "(NT native)" not in sys_hdr:
            raise AssertionError("kernel linkcheck.sys: not NT native subsystem")
        sys_imports = parse_imports(sys_hdr)
        sys_dlls = {d.lower() for d in sys_imports}
        if not sys_dlls.issubset({"hal.dll", "ntoskrnl.exe"}):
            raise AssertionError(f"kernel linkcheck.sys: unexpected kernel imports {sorted(sys_imports)}")

    return {
        "file": obj_path.name,
        "bytes": obj_path.stat().st_size,
        "sha256": hashlib.sha256(obj_path.read_bytes()).hexdigest(),
        "defined_exports": sorted(s for s in defined if s in ("_GxpGpu", "_GxpGpuClose")),
        "hal_imports": sorted(undef),
        "native_sys_link_check": "PASS",
    }


def parse_def_symbols(def_path: Path) -> set[str]:
    syms: set[str] = set()
    for raw in def_path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith(";") or line.startswith("LIBRARY") or line.startswith("EXPORTS"):
            continue
        sym = line.split()[0].split("@")[0]
        syms.add(sym)
    return syms


def main() -> int:
    here = Path(__file__).resolve().parent
    gxp_root = here.parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--core-dir", type=Path, default=here / "core")
    parser.add_argument("--cc32", required=True)
    parser.add_argument("--objdump", required=True)
    parser.add_argument("--nm", required=True)
    parser.add_argument("--ddk-inc", required=True)
    parser.add_argument("--run-e2e", type=Path)
    parser.add_argument("--run-stack-e2e", type=Path)
    parser.add_argument("--report-json", type=Path)
    args = parser.parse_args()

    bdir = args.build_dir
    if args.core_dir.is_symlink():
        raise AssertionError(f"Refusing symlink graphics core directory: {args.core_dir}")
    core_dir = args.core_dir.resolve(strict=True)
    if not core_dir.is_dir() or not core_dir.is_relative_to(gxp_root):
        raise AssertionError(f"Graphics core directory must be local inside GlassXP: {core_dir}")
    for entry in core_dir.rglob("*"):
        if entry.is_symlink():
            raise AssertionError(f"Refusing symlink inside graphics core: {entry}")

    # 1. Kernel object & native .sys link verification
    kernel_info = audit_kernel_obj(
        bdir / "gpu_kernel.o", args.cc32, args.objdump, args.nm, args.ddk_inc, core_dir
    )

    # 2. User-mode DLLs & EXEs
    gpu_info = audit_pe(bdir / "GXPGPU.DLL", args.objdump, True, "Windows GUI", {"GDI32.dll", "KERNEL32.dll"})
    g9gl_info = audit_pe(bdir / "G9XGL.DLL", args.objdump, True, "Windows GUI", {"GXPGPU.DLL", "GDI32.dll", "KERNEL32.dll", "USER32.dll"})
    ogl32_info = audit_pe(bdir / "OPENGL32.DLL", args.objdump, True, "Windows GUI", {"GXPGPU.DLL", "GDI32.dll", "KERNEL32.dll", "USER32.dll"})
    d3d_info = audit_pe(bdir / "G9XD3D.DLL", args.objdump, True, "Windows GUI", {"GXPGPU.DLL", "KERNEL32.dll"})
    ddraw_info = audit_pe(bdir / "DDRAW.DLL", args.objdump, True, "Windows GUI", {"GXPGPU.DLL", "GDI32.dll", "KERNEL32.dll", "USER32.dll"})
    probe_info = audit_pe(bdir / "GXPGPU.EXE", args.objdump, False, "Windows CUI", {"GDI32.dll", "KERNEL32.dll", "USER32.dll"})
    glchk_info = audit_pe(bdir / "GXPGLCHK.EXE", args.objdump, False, "Windows CUI", {"GDI32.dll", "KERNEL32.dll", "OPENGL32.DLL", "USER32.dll"})
    ddchk_info = audit_pe(bdir / "GXPDDCHK.EXE", args.objdump, False, "Windows CUI", {"DDRAW.DLL", "KERNEL32.dll", "USER32.dll"})

    # 3. Exact GXPGPU.DLL export parity against local drivers/graphics/core/g9xgpu.def
    expected_g9_exports = parse_def_symbols(core_dir / "g9xgpu.def")
    if gpu_info["exports"] != expected_g9_exports:
        raise AssertionError(
            f"GXPGPU.DLL exports drift from core/g9xgpu.def: "
            f"missing={sorted(expected_g9_exports - gpu_info['exports'])} "
            f"extra={sorted(gpu_info['exports'] - expected_g9_exports)}"
        )

    # 4. Cross-DLL import/export resolution
    for info in (g9gl_info, ogl32_info, d3d_info, ddraw_info):
        used = set(info["imports"].get("GXPGPU.DLL", []))
        missing = used - gpu_info["exports"]
        if missing:
            raise AssertionError(f"{info['file']}: unresolved GXPGPU.DLL import(s): {sorted(missing)}")

    # 5. OPENGL32.DLL specific checks (no private g9gl* leak, no circular GDI32 PF/Swap imports, all WGL bridge exports)
    leaked = [s for s in ogl32_info["exports"] if s.startswith("g9gl")]
    if leaked:
        raise AssertionError(f"OPENGL32.DLL leaked private exports: {leaked}")
    gdi_syms = set(ogl32_info["imports"].get("GDI32.dll", []))
    circular = gdi_syms & {"ChoosePixelFormat", "DescribePixelFormat", "GetPixelFormat", "SetPixelFormat", "SwapBuffers"}
    if circular:
        raise AssertionError(f"OPENGL32.DLL circular GDI32 imports: {sorted(circular)}")
    req_wgl = {
        "wglChoosePixelFormat", "wglDescribePixelFormat", "wglGetPixelFormat",
        "wglSetPixelFormat", "wglSwapBuffers", "wglSwapLayerBuffers",
        "wglCreateContext", "wglDeleteContext", "wglMakeCurrent",
        "wglGetCurrentContext", "wglGetCurrentDC", "wglGetProcAddress",
    }
    if not req_wgl.issubset(ogl32_info["exports"]):
        raise AssertionError(f"OPENGL32.DLL missing WGL exports: {sorted(req_wgl - ogl32_info['exports'])}")

    # GXPGLCHK.EXE OPENGL32 imports must all resolve against our OPENGL32.DLL
    glchk_ogl = set()
    for k, v in glchk_info["imports"].items():
        if k.lower() == "opengl32.dll":
            glchk_ogl = set(v)
    missing_ogl = glchk_ogl - ogl32_info["exports"]
    if missing_ogl:
        raise AssertionError(f"GXPGLCHK.EXE unresolved OPENGL32.DLL imports: {sorted(missing_ogl)}")

    # DDRAW.DLL version resource & GXPDDCHK.EXE imports
    ddraw_secs = run_cmd([args.objdump, "-h", str(bdir / "DDRAW.DLL")])
    if ".rsrc" not in ddraw_secs:
        raise AssertionError("DDRAW.DLL: missing .rsrc version section")
    ddchk_dd = set()
    for k, v in ddchk_info["imports"].items():
        if k.lower() == "ddraw.dll":
            ddchk_dd = set(v)
    missing_dd = ddchk_dd - ddraw_info["exports"]
    if missing_dd:
        raise AssertionError(f"GXPDDCHK.EXE unresolved DDRAW.DLL imports: {sorted(missing_dd)}")

    e2e_results = {}
    if args.run_e2e:
        out = run_cmd([str(args.run_e2e)])
        print(out.strip())
        e2e_results["transport_and_kernel_e2e"] = {
            "status": "PASS",
            "summary": [line for line in out.strip().splitlines() if line],
        }
    if args.run_stack_e2e:
        out = run_cmd([str(args.run_stack_e2e)])
        print(out.strip())
        e2e_results["frontend_stack_e2e"] = {
            "status": "PASS",
            "summary": [line for line in out.strip().splitlines() if line],
        }

    print(
        "Verified gpu_kernel.o (native NT5 link + zero FPU), "
        "5 NT5 DLLs (GXPGPU, G9XGL, OPENGL32, G9XD3D, DDRAW), and "
        "3 NT5 probes/checks (GXPGPU.EXE, GXPGLCHK.EXE, GXPDDCHK.EXE): "
        "PE32 subsystem 5.0, i486-only, zero CRT, zero user-mode port I/O."
    )

    if args.report_json:
        # An exported tree may be nested inside an unrelated checkout.
        # Keep provenance for dirty trees and exports without borrowing its HEAD.
        gxp_commit = None
        if (gxp_root / ".git").exists():
            gxp_commit = subprocess.check_output(
                ["git", "-C", str(gxp_root), "rev-parse", "HEAD"], text=True
            ).strip()
        sources = [gxp_root / "include/gxp.h", here / "Makefile"]
        for pattern in ("*.c", "*.h", "*.def", "*.py", "*.inc", "*.patch"):
            sources.extend(here.glob(pattern))
        core_sources = sorted(
            p for p in core_dir.rglob("*")
            if p.is_file() and p.name != ".DS_Store"
        )
        sources.extend(core_sources)
        gcc_ver = subprocess.check_output(
            [args.cc32, "--version"], text=True
        ).splitlines()[0]

        def sanitize(info: dict) -> dict:
            d = dict(info)
            d.pop("exports", None)
            return d

        report = {
            "schema": "glassxp-graphics-e2e-v1",
            "glassxp_commit": gxp_commit,
            "glassxp_source_sha256": {
                path.relative_to(gxp_root).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
                for path in sorted(sources)
            },
            "graphics_core_dir": core_dir.relative_to(gxp_root).as_posix(),
            "graphics_core_files": len([p for p in core_sources if p.name != "PROVENANCE.md"]),
            "toolchain": gcc_ver,
            "targets": ["Windows 2000 Pro SP4 x86 (NT 5.0)", "Windows XP Pro SP3 x86 (NT 5.1)"],
            "qualification": {
                "host_cross_build_and_static_audit": "PASS",
                "host_emulated_e2e_asan_ubsan": "PASS" if e2e_results else "NOT_RUN",
                "on_device_j516c_win2000_sp4": "UNTESTED",
                "on_device_j516c_winxp_sp3": "UNTESTED",
            },
            "kernel_backend": kernel_info,
            "binaries": [
                sanitize(x)
                for x in (
                    gpu_info, g9gl_info, ogl32_info, d3d_info, ddraw_info,
                    probe_info, glchk_info, ddchk_info,
                )
            ],
            "e2e_suites": e2e_results,
        }
        args.report_json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(f"Wrote verifiable E2E report: {args.report_json}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
