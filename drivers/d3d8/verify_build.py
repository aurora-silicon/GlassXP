#!/usr/bin/env python3
"""Static PE32 / NT 5.0 / i486 / ABI audit for GlassXP D3D8.DLL."""
import argparse
import hashlib
import re
import subprocess
import sys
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
            break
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


def parse_def_symbols(def_path: Path) -> set[str]:
    syms: set[str] = set()
    for raw in def_path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith(";") or line.startswith("LIBRARY") or line.startswith("EXPORTS"):
            continue
        syms.add(line.split()[0].split("@")[0])
    return syms


def main() -> int:
    gxp_root = Path(__file__).resolve().parents[2]
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dll", type=Path, required=True)
    ap.add_argument("--core-dir", type=Path, default=gxp_root / "drivers" / "graphics" / "core")
    ap.add_argument("--objdump", required=True)
    args = ap.parse_args()

    if args.core_dir.is_symlink():
        raise AssertionError(f"Refusing symlink graphics core directory: {args.core_dir}")
    core_dir = args.core_dir.resolve(strict=True)
    if not core_dir.is_dir() or not core_dir.is_relative_to(gxp_root):
        raise AssertionError(f"Graphics core directory must be local inside GlassXP: {core_dir}")

    dll = args.dll
    if not dll.is_file():
        raise AssertionError(f"Missing DLL: {dll}")

    hdr = run_cmd([args.objdump, "-p", str(dll)])
    secs = run_cmd([args.objdump, "-h", str(dll)])
    disasm = run_cmd([args.objdump, "-d", str(dll)])

    if "file format pei-i386" not in hdr:
        raise AssertionError(f"{dll.name}: not pei-i386")
    if not re.search(r"BaseOfData\s+0*[1-9a-fA-F]", hdr):
        raise AssertionError(f"{dll.name}: zero BaseOfData")
    for field, val in (
        ("MajorOSystemVersion", "5"),
        ("MinorOSystemVersion", "0"),
        ("MajorSubsystemVersion", "5"),
        ("MinorSubsystemVersion", "0"),
    ):
        if not re.search(rf"{field}\s+{val}$", hdr, re.MULTILINE):
            raise AssertionError(f"{dll.name}: expected {field} {val}")
    if "Windows GUI" not in hdr:
        raise AssertionError(f"{dll.name}: expected Windows GUI subsystem")
    if FORBIDDEN_CRT_RE.search(hdr):
        raise AssertionError(f"{dll.name}: forbidden CRT/libgcc import found")
    if FORBIDDEN_ISA_RE.search(disasm):
        raise AssertionError(f"{dll.name}: non-i486/SSE/MMX instruction found")
    bad_ports = [m for m in extract_mnemonics(disasm) if m in PORT_IO_MNEMONICS]
    if bad_ports:
        raise AssertionError(f"{dll.name}: forbidden user-mode port I/O opcode(s): {sorted(set(bad_ports))}")

    for sec in (".reloc", ".rsrc"):
        if sec not in secs:
            raise AssertionError(f"{dll.name}: missing {sec} section")

    exp_name, exports = parse_exports(hdr)
    if exp_name != "D3D8.DLL":
        raise AssertionError(f"{dll.name}: export directory name {exp_name!r} != 'D3D8.DLL'")
    if exports != {"Direct3DCreate8"}:
        raise AssertionError(f"{dll.name}: unexpected export set {sorted(exports)} != ['Direct3DCreate8']")

    imports = parse_imports(hdr)
    allowed_dlls = {"gxpgpu.dll", "kernel32.dll", "user32.dll", "gdi32.dll"}
    actual_dlls = {d.lower() for d in imports}
    if not actual_dlls.issubset(allowed_dlls):
        raise AssertionError(f"{dll.name}: unexpected import DLLs {sorted(imports)}")
    if "gxpgpu.dll" not in actual_dlls:
        raise AssertionError(f"{dll.name}: missing GXPGPU.DLL import")

    for mod, syms in imports.items():
        bad = syms & POST_WIN2K_IMPORTS
        if bad:
            raise AssertionError(f"{dll.name}: post-Win2000 imports from {mod}: {sorted(bad)}")

    g9_def = core_dir / "g9xgpu.def"
    g9_exports = parse_def_symbols(g9_def)
    used_g9 = set(imports.get("GXPGPU.DLL", set()))
    missing_g9 = used_g9 - g9_exports
    if missing_g9:
        raise AssertionError(f"{dll.name}: unresolved GXPGPU.DLL imports: {sorted(missing_g9)}")

    # Run GlassXP's own PE compatibility auditor for both Windows 2000 SP4 and XP SP3.
    sys.path.insert(0, str(gxp_root / "tools"))
    from media.pe_audit import parse_pe_bytes, check_pe_compatibility

    raw = dll.read_bytes()
    pe = parse_pe_bytes(raw, dll.name)
    if pe.timestamp != 0:
        raise AssertionError(f"{dll.name}: non-zero PE timestamp {pe.timestamp}")
    for target in ("win2000", "winxp"):
        errs = [f.message for f in check_pe_compatibility(pe, target, ".dll") if f.severity == "error"]
        if errs:
            raise AssertionError(f"{dll.name}: pe_audit({target}) errors: {errs}")

    digest = hashlib.sha256(raw).hexdigest()
    print(f"Verified {dll.name}: {len(raw)} bytes, sha256={digest}")
    print(f"  Exports: {sorted(exports)}")
    print(f"  Imports: { {k: sorted(v) for k, v in sorted(imports.items())} }")
    print("  Audit: PE32 subsystem 5.0, Win2000+XP pe_audit PASS, i486-only, zero CRT, zero port I/O, .reloc+.rsrc OK.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
