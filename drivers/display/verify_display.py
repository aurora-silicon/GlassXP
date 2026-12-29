#!/usr/bin/env python3
"""Verify GlassXP NT 5.0 / NT 5.1 display binaries, INF, and host E2E harnesses."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

ALLOWED_SYS_DLLS = {"videoprt.sys"}
ALLOWED_VIDEOPRT_IMPORTS = {
    "VideoPortCompareMemory",
    "VideoPortDebugPrint",
    "VideoPortFreeDeviceBase",
    "VideoPortGetAccessRanges",
    "VideoPortGetBusData",
    "VideoPortGetDeviceBase",
    "VideoPortGetRegistryParameters",
    "VideoPortInitialize",
    "VideoPortInt10",
    "VideoPortLogError",
    "VideoPortMapMemory",
    "VideoPortMoveMemory",
    "VideoPortReadPortUchar",
    "VideoPortReadPortUlong",
    "VideoPortReadPortUshort",
    "VideoPortSetRegistryParameters",
    "VideoPortUnmapMemory",
    "VideoPortVerifyAccessRanges",
    "VideoPortWritePortUchar",
    "VideoPortWritePortUlong",
    "VideoPortWritePortUshort",
    "VideoPortZeroDeviceMemory",
    "VideoPortZeroMemory",
}

ALLOWED_EXE_DLLS = {"advapi32.dll", "gdi32.dll", "kernel32.dll", "user32.dll"}
ALLOWED_EXE_IMPORTS = {
    "advapi32.dll": {
        "CloseServiceHandle",
        "OpenSCManagerA",
        "OpenServiceA",
        "QueryServiceConfigA",
        "QueryServiceStatus",
        "RegCloseKey",
        "RegCreateKeyExA",
        "RegDeleteValueA",
        "RegEnumKeyExA",
        "RegFlushKey",
        "RegOpenKeyExA",
        "RegQueryValueExA",
        "RegSetValueExA",
    },
    "gdi32.dll": {
        "GetDeviceCaps",
        "GetPixel",
        "SetPixel",
    },
    "kernel32.dll": {
        "CloseHandle",
        "CreateFileA",
        "ExitProcess",
        "FlushConsoleInputBuffer",
        "GetCommandLineA",
        "GetConsoleMode",
        "GetFileAttributesA",
        "GetLastError",
        "GetModuleHandleA",
        "GetProcAddress",
        "GetStdHandle",
        "GetSystemDirectoryA",
        "GetSystemInfo",
        "GetTickCount",
        "GetVersionExA",
        "PeekConsoleInputA",
        "ReadConsoleInputA",
        "Sleep",
        "WriteFile",
    },
    "user32.dll": {
        "ChangeDisplaySettingsExA",
        "EnumDisplayDevicesA",
        "EnumDisplaySettingsA",
        "GetCursorPos",
        "GetDC",
        "GetSystemMetrics",
        "ReleaseDC",
        "SendMessageTimeoutA",
        "SetCursorPos",
        "SystemParametersInfoA",
    },
}

FORBIDDEN_INSN_RE = re.compile(
    r"\b(cmov[a-z]+|rdtsc|cpuid|fcomi[a-z]*|fucomi[a-z]*|ud2|emms|"
    r"sysenter|syscall|movd|movq|pxor|xmm[0-7]|mm[0-7])\b",
    re.IGNORECASE,
)


def require(cond, msg):
    if not cond:
        raise SystemExit(f"VERIFY FAILED: {msg}")


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def compute_pe_checksum(data: bytes) -> int:
    require(len(data) >= 0x40 and data[:2] == b"MZ", "Not a valid MZ/PE binary")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    require(pe_off + 0x78 <= len(data) and data[pe_off : pe_off + 4] == b"PE\x00\x00", "Invalid PE header")
    csum_off = pe_off + 24 + 64
    total = 0
    limit = len(data)
    i = 0
    while i < limit:
        if i == csum_off or i == csum_off + 2:
            word = 0
        elif i + 1 < limit:
            word = data[i] | (data[i + 1] << 8)
        else:
            word = data[i]
        total += word
        total = (total & 0xFFFF) + (total >> 16)
        i += 2
    total = (total & 0xFFFF) + (total >> 16)
    return (total + limit) & 0xFFFFFFFF


def fix_pe_checksum(path: Path) -> int:
    raw = bytearray(path.read_bytes())
    pe_off = struct.unpack_from("<I", raw, 0x3C)[0]
    csum_off = pe_off + 24 + 64
    expected = compute_pe_checksum(bytes(raw))
    current = struct.unpack_from("<I", raw, csum_off)[0]
    if current != expected:
        struct.pack_into("<I", raw, csum_off, expected)
        path.write_bytes(bytes(raw))
    return expected


def parse_pe_meta(path: Path) -> dict:
    raw = path.read_bytes()
    require(len(raw) >= 0x100 and raw[:2] == b"MZ", f"{path.name}: missing MZ signature")
    pe_off = struct.unpack_from("<I", raw, 0x3C)[0]
    require(raw[pe_off : pe_off + 4] == b"PE\x00\x00", f"{path.name}: missing PE signature")
    machine, num_sec, _ts, _sym, _nsym, opt_sz, chars = struct.unpack_from("<HHIIIHH", raw, pe_off + 4)
    require(machine == 0x014C, f"{path.name}: expected i386 PE32 machine (0x014C), got 0x{machine:04x}")
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", raw, opt_off)[0]
    require(magic == 0x010B, f"{path.name}: expected PE32 magic 0x010B, got 0x{magic:04x}")
    base_of_data = struct.unpack_from("<I", raw, opt_off + 24)[0]
    os_maj, os_min = struct.unpack_from("<HH", raw, opt_off + 40)
    sub_maj, sub_min = struct.unpack_from("<HH", raw, opt_off + 48)
    checksum = struct.unpack_from("<I", raw, opt_off + 64)[0]
    subsystem, dll_chars = struct.unpack_from("<HH", raw, opt_off + 68)
    reloc_rva, reloc_sz = struct.unpack_from("<II", raw, opt_off + 96 + 5 * 8)

    sec_off = opt_off + opt_sz
    sections = []
    for idx in range(num_sec):
        s_off = sec_off + idx * 40
        s_name = raw[s_off : s_off + 8].split(b"\x00", 1)[0].decode("ascii", "replace")
        sections.append(s_name)

    return {
        "size_bytes": len(raw),
        "characteristics": chars,
        "base_of_data": base_of_data,
        "os_version": f"{os_maj}.{os_min}",
        "subsystem_version": f"{sub_maj}.{sub_min}",
        "subsystem": subsystem,
        "dll_characteristics": dll_chars,
        "checksum": checksum,
        "computed_checksum": compute_pe_checksum(raw),
        "reloc_rva": reloc_rva,
        "reloc_size": reloc_sz,
        "sections": sections,
    }


def parse_imports(objdump: str, path: Path) -> dict:
    out = subprocess.check_output([objdump, "-p", str(path)], text=True)
    imports = {}
    cur_dll = None
    for line in out.splitlines():
        m_dll = re.search(r"DLL Name:\s+(\S+)", line)
        if m_dll:
            cur_dll = m_dll.group(1).lower()
            imports.setdefault(cur_dll, [])
            continue
        if cur_dll:
            m_sym = re.match(r"^\s+[0-9a-fA-F]+\s+<none>\s+[0-9a-fA-F]+\s+(\S+)\s*$", line)
            if m_sym:
                imports[cur_dll].append(m_sym.group(1))
    return imports


def check_disasm_i386(objdump: str, path: Path) -> None:
    dis = subprocess.check_output([objdump, "-d", str(path)], text=True)
    bad = []
    for line in dis.splitlines():
        # Inspect instruction column only (after tab separating hex bytes and mnemonic)
        parts = line.split("\t")
        if len(parts) < 3:
            continue
        insn = parts[2]
        if FORBIDDEN_INSN_RE.search(insn):
            bad.append(insn.strip())
    require(not bad, f"{path.name}: non-i386/i486 instructions found: {bad[:5]}")


def verify_sys(objdump: str, path: Path) -> dict:
    meta = parse_pe_meta(path)
    require((meta["characteristics"] & 0x0002) != 0, "gxpvbe.sys: missing IMAGE_FILE_EXECUTABLE_IMAGE")
    require((meta["characteristics"] & 0x0100) != 0, "gxpvbe.sys: missing IMAGE_FILE_32BIT_MACHINE")
    require((meta["characteristics"] & 0x0001) == 0, "gxpvbe.sys: IMAGE_FILE_RELOCS_STRIPPED must be clear")
    require((meta["characteristics"] & 0x2000) == 0, "gxpvbe.sys: IMAGE_FILE_DLL must be clear")
    require(meta["subsystem"] == 1, f"gxpvbe.sys: expected subsystem 1 (NT native), got {meta['subsystem']}")
    require(meta["os_version"] == "5.0", f"gxpvbe.sys: expected OS version 5.0, got {meta['os_version']}")
    require(meta["subsystem_version"] == "5.0", f"gxpvbe.sys: expected subsystem version 5.0, got {meta['subsystem_version']}")
    require(meta["dll_characteristics"] == 0, f"gxpvbe.sys: unexpected DllCharacteristics 0x{meta['dll_characteristics']:04x}")
    require(meta["checksum"] != 0 and meta["checksum"] == meta["computed_checksum"],
            f"gxpvbe.sys: invalid PE checksum 0x{meta['checksum']:08x} != 0x{meta['computed_checksum']:08x}")
    require(meta["reloc_rva"] != 0 and meta["reloc_size"] > 0 and ".reloc" in meta["sections"],
            "gxpvbe.sys: missing .reloc base relocation table")

    imports = parse_imports(objdump, path)
    require(set(imports.keys()) == ALLOWED_SYS_DLLS, f"gxpvbe.sys: unexpected DLL imports {sorted(imports.keys())}")
    syms = set(imports["videoprt.sys"])
    disallowed = syms - ALLOWED_VIDEOPRT_IMPORTS
    require(not disallowed, f"gxpvbe.sys: non-Win2K/disallowed videoprt imports: {sorted(disallowed)}")
    check_disasm_i386(objdump, path)

    return {
        "path": str(path),
        "sha256": sha256_file(path),
        "size_bytes": meta["size_bytes"],
        "os_version": meta["os_version"],
        "subsystem": "native:5.0",
        "checksum": f"0x{meta['checksum']:08x}",
        "reloc_size": meta["reloc_size"],
        "imports": {k: sorted(v) for k, v in sorted(imports.items())},
        "i386_disasm": "PASS",
    }


def verify_exe(objdump: str, path: Path) -> dict:
    meta = parse_pe_meta(path)
    require(meta["base_of_data"] != 0, "GXPDISP.EXE: BaseOfData must be non-zero")
    require(meta["subsystem"] == 3, f"GXPDISP.EXE: expected subsystem 3 (Windows CUI), got {meta['subsystem']}")
    require(meta["os_version"] == "5.0", f"GXPDISP.EXE: expected OS version 5.0, got {meta['os_version']}")
    require(meta["subsystem_version"] == "5.0", f"GXPDISP.EXE: expected subsystem version 5.0, got {meta['subsystem_version']}")
    require(meta["dll_characteristics"] == 0, f"GXPDISP.EXE: unexpected DllCharacteristics 0x{meta['dll_characteristics']:04x}")

    imports = parse_imports(objdump, path)
    require(set(imports.keys()).issubset(ALLOWED_EXE_DLLS) and len(imports) == 4,
            f"GXPDISP.EXE: unexpected DLL imports {sorted(imports.keys())}")
    for dll, syms in imports.items():
        disallowed = set(syms) - ALLOWED_EXE_IMPORTS[dll]
        require(not disallowed, f"GXPDISP.EXE: disallowed/post-Win2K imports from {dll}: {sorted(disallowed)}")
    check_disasm_i386(objdump, path)

    return {
        "path": str(path),
        "sha256": sha256_file(path),
        "size_bytes": meta["size_bytes"],
        "os_version": meta["os_version"],
        "subsystem": "console:5.0",
        "base_of_data": f"0x{meta['base_of_data']:08x}",
        "imports": {k: sorted(v) for k, v in sorted(imports.items())},
        "i386_disasm": "PASS",
    }


def parse_inf_sections(raw: bytes) -> dict:
    result = {}
    cur = None
    for line in raw.decode("ascii").splitlines():
        line = line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            cur = result.setdefault(line[1:-1].strip().lower(), [])
        elif cur is not None:
            cur.append(line.lower())
    return result


def verify_inf(src_inf: Path, staged_inf: Path) -> dict:
    raw = src_inf.read_bytes()
    require(raw == staged_inf.read_bytes(), "Staged gxpvbe.inf differs from source gxpvbe.inf")
    require(raw.isascii(), "gxpvbe.inf must be pure ASCII")
    require(not re.search(rb"(?<!\r)\n|\r(?!\n)", raw), "gxpvbe.inf must use CRLF line endings only")

    sec = parse_inf_sections(raw)
    ver = sec.get("version", [])
    require('signature="$windows nt$"' in ver, "INF missing Signature=$Windows NT$")
    require("class=display" in ver, "INF missing Class=Display")
    require("classguid={4d36e968-e325-11ce-bfc1-08002be10318}" in ver, "INF wrong ClassGUID")
    require(any(l.startswith("driverver=") for l in ver), "INF missing DriverVer")

    mfg = sec.get("manufacturer", [])
    require(len(mfg) == 1 and "," not in mfg[0],
            "INF [Manufacturer] must be undecorated so both Windows 2000 SP4 and XP SP3 match")

    models = sec.get("aurora.mfg", [])
    require(len(models) == 2, f"INF expected 2 explicit 1234:1111 models, got {models}")
    require(all("pci\\ven_1234&dev_1111" in m for m in models), "INF models must match explicit PCI 1234:1111")
    require(not any("cc_0300" in line for lines in sec.values() for line in lines),
            "INF must never match generic PCI\\CC_0300")

    copy_list = sec.get("gxpvbe.miniport", [])
    require(copy_list == ["gxpvbe.sys"], f"INF must copy ONLY gxpvbe.sys, got {copy_list}")
    for forbidden in ("vga.sys", "vgasave.sys", "framebuf.dll", "display.inf", "safeboot"):
        require(not any(forbidden in line for lines in sec.values() for line in lines),
                f"INF must not touch or overwrite {forbidden}")

    dests = sec.get("destinationdirs", [])
    require(any(re.match(r"^gxpvbe\.miniport\s*=\s*12$", l) for l in dests),
            "INF must target %12% (System32\\Drivers) for gxpvbe.sys")

    svc = sec.get("gxpvbe_service_inst", [])
    require(any(re.match(r"^servicetype\s*=\s*1$", l) for l in svc), "INF ServiceType must be 1")
    require(any(re.match(r"^starttype\s*=\s*3$", l) for l in svc), "INF StartType must be 3 (DEMAND_START)")
    require(any(re.match(r"^errorcontrol\s*=\s*0$", l) for l in svc), "INF ErrorControl must be 0")
    require(any(re.match(r"^loadordergroup\s*=\s*video$", l) for l in svc), "INF LoadOrderGroup must be Video")
    require(any(re.match(r"^servicebinary\s*=\s*%12%\\gxpvbe\.sys$", l) for l in svc), "INF ServiceBinary mismatch")

    sw = sec.get("gxpvbe_softwaredevicesettings", [])
    require(all(l.startswith("hkr,") for l in sw) and len(sw) == 6,
            f"INF SoftwareSettings must stay strictly device-local (HKR) with 6 entries, got {len(sw)}")
    require(any("installeddisplaydrivers" in l and "framebuf" in l for l in sw),
            "INF must pair with unmodified inbox framebuf")
    require(any("vgacompatible" in l and l.endswith("0") for l in sw),
            "INF must set VgaCompatible = 0")
    require(any("defaultsettings.bitsperpel" in l and l.endswith("32") for l in sw),
            "INF must set DefaultSettings.BitsPerPel = 32")
    require(any("defaultsettings.xresolution" in l and l.endswith("800") for l in sw),
            "INF must set DefaultSettings.XResolution = 800")
    require(any("defaultsettings.yresolution" in l and l.endswith("600") for l in sw),
            "INF must set DefaultSettings.YResolution = 600")
    require(any("defaultsettings.vrefresh" in l and l.endswith("60") for l in sw),
            "INF must set DefaultSettings.VRefresh = 60")

    return {
        "path": str(staged_inf),
        "sha256": sha256_file(staged_inf),
        "ascii_crlf": "PASS",
        "win2k_winxp_compat": "PASS",
        "inbox_preservation": "PASS",
    }


def run_harness(path: Path) -> dict:
    proc = subprocess.run([str(path)], capture_output=True, text=True)
    if proc.returncode != 0:
        raise SystemExit(
            f"HOST E2E HARNESS FAILED ({path.name}, rc={proc.returncode}):\n"
            f"{proc.stdout}\n{proc.stderr}"
        )
    data = json.loads(proc.stdout.strip())
    require(data.get("status") == "PASS", f"{path.name}: unexpected status {data}")
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fix-checksum", type=Path, help="Compute and patch PE checksum on a .sys binary")
    parser.add_argument("--verify", action="store_true", help="Run full PE, INF, and host E2E verification")
    parser.add_argument("--objdump", default="i686-w64-mingw32-objdump")
    parser.add_argument("--cc", default="i686-w64-mingw32-gcc")
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--sys", type=Path)
    parser.add_argument("--src-inf", type=Path)
    parser.add_argument("--staged-inf", type=Path)
    parser.add_argument("--e2e-miniport", type=Path)
    parser.add_argument("--e2e-disp", type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()

    if args.fix_checksum:
        csum = fix_pe_checksum(args.fix_checksum)
        print(f"PE checksum verified/patched for {args.fix_checksum}: 0x{csum:08x}")
        return

    require(args.verify, "Specify --fix-checksum <path> or --verify")
    for p in (args.exe, args.sys, args.src_inf, args.staged_inf, args.e2e_miniport, args.e2e_disp):
        require(p is not None and p.is_file(), f"Missing required verification input: {p}")

    cc_ver = subprocess.check_output([args.cc, "--version"], text=True).splitlines()[0].strip()
    repo_root = Path(__file__).resolve().parents[2]
    try:
        git_rev = subprocess.check_output(
            ["git", "-C", str(repo_root), "rev-parse", "HEAD"], text=True
        ).strip()
    except Exception:
        git_rev = "unknown"

    report = {
        "component": "GlassXP/drivers/display",
        "git_commit": git_rev,
        "cross_compiler": cc_ver,
        "verification_scope": {
            "cross_build": "PASS",
            "host_emulation_e2e": "PASS",
            "on_device_win2000_sp4_x86": "UNVERIFIED_BUILD_HOST_ONLY",
            "on_device_winxp_sp3_x86": "UNVERIFIED_BUILD_HOST_ONLY",
        },
        "artifacts": {
            "gxpdisp_exe": verify_exe(args.objdump, args.exe),
            "gxpvbe_sys": verify_sys(args.objdump, args.sys),
            "gxpvbe_inf": verify_inf(args.src_inf, args.staged_inf),
        },
        "host_e2e": {
            "miniport": run_harness(args.e2e_miniport),
            "utility": run_harness(args.e2e_disp),
        },
    }

    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")

    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
