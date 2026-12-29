#!/usr/bin/env python3
"""End-to-end verifier for GlassXP Windows XP Professional x64 SP2 (NT 5.2 AMD64) drivers.

Validates:
1. Genuine PE32+ AMD64 NT 5.2 headers, checksums, DIR64 relocations, .pdata v1
   unwind tables, zero W+X sections, and zero timestamp via tools/media/pe_audit.py.
2. Strict NT 5.2 AMD64 per-driver import allowlists (zero CRT, zero user-mode
   DLLs in .SYS drivers, zero NDIS 6.x / Vista+ APIs).
3. Zero FPU/MMX/SSE/XMM instructions in Ring-0 kernel .SYS disassembly.
4. XP x64 INF syntax, pure ASCII, CRLF-only line endings, mandatory NTamd64
   decorations, explicit PCI IDs, and inbox recovery preservation.
5. Shared-source x86 Win2000/XP regression cross-compile of gxpnet_drv.c.
6. Reproducible deterministic SHA-256 rebuild check for all x64 drivers.

Writes a verifiable, privacy-safe JSON evidence report.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tools" / "media"))

from pe_audit import check_pe_compatibility, parse_pe_file  # noqa: E402

ALLOWED_GXP_SYS_IMPORTS = {
    "NTOSKRNL.EXE": {
        "IoCreateDevice",
        "IoCreateSymbolicLink",
        "IoDeleteDevice",
        "IoDeleteSymbolicLink",
        "IofCompleteRequest",
        "KeInitializeMutex",
        "KeReleaseMutex",
        "KeWaitForSingleObject",
        "MmMapIoSpace",
        "MmUnmapIoSpace",
        "RtlGetVersion",
        "SeCaptureSubjectContext",
        "SeReleaseSubjectContext",
        "SeTokenIsAdmin",
        "memcpy",
        "memset",
    },
}

ALLOWED_GXPLAB_SYS_IMPORTS = {
    "NTOSKRNL.EXE": ALLOWED_GXP_SYS_IMPORTS["NTOSKRNL.EXE"] | {
        "IoRegisterDriverReinitialization",
        "ZwClose",
        "ZwCreateFile",
        "ZwDeviceIoControlFile",
    },
}

ALLOWED_GXPNET_SYS_IMPORTS = {
    "HAL.DLL": {
        "KeStallExecutionProcessor",
    },
    "NDIS.SYS": {
        "NdisAcquireSpinLock",
        "NdisAllocateBuffer",
        "NdisAllocateBufferPool",
        "NdisAllocateMemoryWithTag",
        "NdisAllocatePacket",
        "NdisAllocatePacketPool",
        "NdisAllocateSpinLock",
        "NdisCloseConfiguration",
        "NdisDprAcquireSpinLock",
        "NdisDprReleaseSpinLock",
        "NdisFreeBuffer",
        "NdisFreeBufferPool",
        "NdisFreeMemory",
        "NdisFreePacket",
        "NdisFreePacketPool",
        "NdisFreeSpinLock",
        "NdisInitializeWrapper",
        "NdisMAllocateMapRegisters",
        "NdisMAllocateSharedMemory",
        "NdisMDeregisterAdapterShutdownHandler",
        "NdisMDeregisterInterrupt",
        "NdisMDeregisterIoPortRange",
        "NdisMFreeMapRegisters",
        "NdisMFreeSharedMemory",
        "NdisMIndicateStatus",
        "NdisMIndicateStatusComplete",
        "NdisMMapIoSpace",
        "NdisMQueryAdapterResources",
        "NdisMRegisterAdapterShutdownHandler",
        "NdisMRegisterInterrupt",
        "NdisMRegisterIoPortRange",
        "NdisMRegisterMiniport",
        "NdisMResetComplete",
        "NdisMSendComplete",
        "NdisMSetAttributesEx",
        "NdisMUnmapIoSpace",
        "NdisOpenConfiguration",
        "NdisQueryBufferSafe",
        "NdisReadNetworkAddress",
        "NdisReadPciSlotInformation",
        "NdisReleaseSpinLock",
        "NdisTerminateWrapper",
    },
}

ALLOWED_GXPVBE_SYS_IMPORTS = {
    "VIDEOPRT.SYS": {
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
    },
}

ALLOWED_GXPCTL_EXE_IMPORTS = {
    "ADVAPI32.DLL": {
        "CloseServiceHandle",
        "ControlService",
        "CreateServiceA",
        "DeleteService",
        "OpenSCManagerA",
        "OpenServiceA",
        "QueryServiceConfigA",
        "QueryServiceStatus",
        "StartServiceA",
    },
    "KERNEL32.DLL": {
        "CloseHandle",
        "CopyFileA",
        "CreateFileA",
        "DeleteFileA",
        "DeviceIoControl",
        "ExitProcess",
        "GetCommandLineW",
        "GetLastError",
        "GetModuleFileNameA",
        "GetStdHandle",
        "GetSystemDirectoryA",
        "GetSystemInfo",
        "GetVersionExA",
        "LocalFree",
        "ReadFile",
        "SetFileAttributesA",
        "Sleep",
        "WriteFile",
        "lstrcatA",
        "lstrcmpA",
        "lstrcmpiA",
        "lstrcmpiW",
        "lstrlenA",
    },
    "SHELL32.DLL": {"CommandLineToArgvW"},
    "USER32.DLL": {"CharNextA", "wvsprintfA"},
}

FORBIDDEN_KERNEL_SIMD_FPU_RE = re.compile(
    r"\b(xmm\d+|ymm\d+|zmm\d+|mm[0-7]|st\(\d+\)|"
    r"movap[sd]|movup[sd]|movdqa|movdqu|movs[sd]|pxor|por|pand|emms|"
    r"fld[a-z0-9]*|fst[a-z0-9]*|fadd[a-z0-9]*|fmul[a-z0-9]*|fdiv[a-z0-9]*)\b",
    re.IGNORECASE,
)


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise SystemExit(f"X64 VERIFY FAILED: {msg}")


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_kernel_disasm(objdump64: str, path: Path) -> None:
    dis = subprocess.check_output([objdump64, "-d", str(path)], text=True)
    bad = []
    for line in dis.splitlines():
        parts = line.split("\t")
        if len(parts) < 3:
            continue
        insn = parts[2].strip()
        if FORBIDDEN_KERNEL_SIMD_FPU_RE.search(insn):
            bad.append(insn)
    require(not bad, f"{path.name}: forbidden FPU/MMX/SSE instruction(s) in Ring-0 code: {bad[:5]}")


def audit_pe_x64(path: Path, role_ext: str, allowlist: dict[str, set[str]], objdump64: str | None) -> dict:
    require(path.is_file(), f"Missing artifact: {path.name}")
    pe = parse_pe_file(path)
    findings = check_pe_compatibility(pe, "winxp_x64", role_ext)
    bad_findings = [f for f in findings if f.severity in ("error", "warning")]
    require(
        not bad_findings,
        f"{path.name}: PE32+ NT 5.2 compatibility issues: "
        + "; ".join(f"{f.severity}:{f.code}:{f.message}" for f in bad_findings),
    )
    require(pe.timestamp == 0, f"{path.name}: non-zero PE timestamp {pe.timestamp} breaks determinism")
    require(pe.os_version == (5, 2), f"{path.name}: OS version {pe.os_version} != (5, 2)")
    require(pe.subsystem_version == (5, 2), f"{path.name}: SubsystemVersion {pe.subsystem_version} != (5, 2)")

    actual_imports: dict[str, set[str]] = {}
    for imp in pe.imports:
        require(imp.name is not None, f"{path.name}: unexpected ordinal import from {imp.module}")
        actual_imports.setdefault(imp.module, set()).add(imp.name)

    extra_mods = set(actual_imports.keys()) - set(allowlist.keys())
    require(not extra_mods, f"{path.name}: unexpected imported module(s): {sorted(extra_mods)}")
    for mod, syms in actual_imports.items():
        disallowed = syms - allowlist[mod]
        require(not disallowed, f"{path.name}: unapproved import(s) from {mod}: {sorted(disallowed)}")

    if role_ext == ".sys":
        require(pe.has_relocs, f"{path.name}: expected non-empty DIR64 .reloc directory")
        require(pe.has_exception_dir and pe.exception_unwind_versions == [1],
                f"{path.name}: expected AMD64 .pdata with UNWIND_INFO version 1")
        if objdump64:
            check_kernel_disasm(objdump64, path)

    return {
        "file": path.name,
        "size_bytes": pe.size,
        "sha256": pe.sha256,
        "format": "PE32+",
        "machine": f"0x{pe.machine:04x}",
        "os_version": f"{pe.os_version[0]}.{pe.os_version[1]}",
        "subsystem": f"{pe.subsystem_name}:{pe.subsystem_version[0]}.{pe.subsystem_version[1]}",
        "checksum": f"0x{pe.stored_checksum:08x}",
        "checksum_valid": pe.checksum_valid,
        "reloc_types": pe.to_summary_dict().get("reloc_types", {}),
        "pdata_entries": pe.exception_entry_count,
        "unwind_versions": pe.exception_unwind_versions,
        "imports": {k: sorted(v) for k, v in sorted(actual_imports.items())},
        "zero_fpu_sse": "PASS" if role_ext == ".sys" else "N/A",
    }


def parse_inf(raw: bytes) -> dict[str, list[str]]:
    sec: dict[str, list[str]] = {}
    cur = None
    for line in raw.decode("ascii").splitlines():
        line = line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            cur = sec.setdefault(line[1:-1].strip().lower(), [])
        elif cur is not None:
            cur.append(line.lower())
    return sec


def verify_inf_x64(src: Path, staged: Path, kind: str) -> dict:
    raw = src.read_bytes()
    require(raw == staged.read_bytes(), f"{staged.name} differs from {src}")
    require(raw.isascii(), f"{staged.name} must be pure ASCII")
    require(not re.search(rb"(?<!\r)\n|\r(?!\n)", raw), f"{staged.name} must use CRLF line endings")

    sec = parse_inf(raw)
    ver = sec.get("version", [])
    require('signature="$windows nt$"' in ver, f"{staged.name}: missing Signature=$Windows NT$")
    require(any(l.startswith("driverver=") for l in ver), f"{staged.name}: missing DriverVer")

    mfg = sec.get("manufacturer", [])
    require(len(mfg) == 1 and "ntamd64" in mfg[0], f"{staged.name}: [Manufacturer] must declare NTamd64")
    models = sec.get("aurora.mfg.ntamd64", [])
    require(bool(models), f"{staged.name}: missing [Aurora.Mfg.NTamd64] models section")

    if kind == "net":
        require("class=net" in ver, f"{staged.name}: missing Class=Net")
        require("classguid={4d36e972-e325-11ce-bfc1-08002be10318}" in ver, f"{staged.name}: wrong Net ClassGUID")
        require(any("pci\\ven_1022&dev_2000" in m for m in models), f"{staged.name}: missing PCnet 1022:2000 ID")
        require(any("pci\\ven_8086&dev_100e" in m for m in models), f"{staged.name}: missing e1000 8086:100E ID")
        require(not any("cc_0200" in l for lines in sec.values() for l in lines),
                f"{staged.name}: must not match generic PCI\\CC_0200")
        ddi = sec.get("gxpnet.ndi.ntamd64", [])
        require(any("characteristics" in l and "0x84" in l for l in ddi), f"{staged.name}: Characteristics != 0x84")
        require(any(re.match(r"^bustype\s*=\s*5$", l) for l in ddi), f"{staged.name}: BusType != 5")
        svc = sec.get("gxpnet.service", [])
        require(any(re.match(r"^servicebinary\s*=\s*%12%\\gxpnet\.sys$", l) for l in svc),
                f"{staged.name}: ServiceBinary mismatch")
        require(any(re.match(r"^loadordergroup\s*=\s*ndis$", l) for l in svc),
                f"{staged.name}: LoadOrderGroup != NDIS")
    elif kind == "display":
        require("class=display" in ver, f"{staged.name}: missing Class=Display")
        require("classguid={4d36e968-e325-11ce-bfc1-08002be10318}" in ver, f"{staged.name}: wrong Display ClassGUID")
        require(all("pci\\ven_1234&dev_1111" in m for m in models) and len(models) == 2,
                f"{staged.name}: expected 2 explicit PCI 1234:1111 models")
        require(not any("cc_0300" in l for lines in sec.values() for l in lines),
                f"{staged.name}: must not match generic PCI\\CC_0300")
        for forbidden in ("vga.sys", "vgasave.sys", "framebuf.dll", "display.inf", "safeboot"):
            require(not any(forbidden in l for lines in sec.values() for l in lines),
                    f"{staged.name}: must not overwrite or reference {forbidden}")
        sw = sec.get("gxpvbe_softwaredevicesettings", [])
        require(any("installeddisplaydrivers" in l and "framebuf" in l for l in sw),
                f"{staged.name}: must pair with inbox framebuf")

    return {
        "file": staged.name,
        "sha256": sha256_file(staged),
        "ascii_crlf": "PASS",
        "ntamd64_decorated": "PASS",
    }


def check_shared_source_x86_net(cc32: str) -> dict:
    """Verify gxpnet_drv.c compiles cleanly to PE32 i386 Win2000/XP NDIS 5.0/5.1."""
    libntos = subprocess.check_output([cc32, "-print-file-name=libntoskrnl.a"], text=True).strip()
    ddk32 = (Path(libntos).resolve().parent / ".." / "include" / "ddk").resolve()
    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        obj = tmp_dir / "gxpnet_x86.o"
        sys_out = tmp_dir / "gxpnet_x86.sys"
        subprocess.run(
            [
                cc32, "-isystem", str(ddk32), "-std=gnu11", "-Os",
                "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                "-ffreestanding", "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
                "-mno-sse", "-mno-mmx", "-msoft-float", "-mno-80387",
                "-fno-builtin", "-fno-tree-loop-distribute-patterns",
                "-march=i586", "-mpreferred-stack-boundary=2", "-mincoming-stack-boundary=2",
                "-D_X86_=1", "-D_WIN32_WINNT=0x0500", "-DNTDDI_WINVISTA=0x06000000",
                "-DNTDDI_VERSION=0x05000400", "-DWINVER=0x0500",
                "-c", str(ROOT / "drivers/network/gxpnet_drv.c"), "-o", str(obj),
            ],
            check=True,
        )
        subprocess.run(
            [
                cc32, "-nostdlib", "-s",
                "-Wl,--subsystem,native:5.0,--entry,_DriverEntry@8,--image-base,0x10000,"
                "--file-alignment,0x200,--section-alignment,0x1000,"
                "--major-os-version,5,--minor-os-version,0,"
                "--major-subsystem-version,5,--minor-subsystem-version,0,"
                "--enable-reloc-section,--disable-nxcompat,--disable-dynamicbase,"
                "--disable-tsaware,--no-insert-timestamp",
                "-o", str(sys_out), str(obj), "-lndis", "-lhal",
            ],
            check=True,
        )
        pe = parse_pe_file(sys_out)
        findings = [f for f in check_pe_compatibility(pe, "win2000", ".sys") if f.severity in ("error", "warning")]
        require(not findings, f"gxpnet_x86.sys Win2000 PE findings: {findings}")
        return {
            "status": "PASS",
            "format": "PE32",
            "machine": f"0x{pe.machine:04x}",
            "os_version": f"{pe.os_version[0]}.{pe.os_version[1]}",
            "checksum_valid": pe.checksum_valid,
            "sha256": pe.sha256,
        }


def check_deterministic_rebuild(out_dir: Path, expected_hashes: dict[str, str]) -> dict:
    """Rebuild x64-drivers in a clean temporary X64_OUT and confirm identical SHA-256."""
    with tempfile.TemporaryDirectory() as tmp:
        tmp_out = Path(tmp) / "x64"
        subprocess.run(
            ["make", "-f", str(ROOT / "tools/x64.mk"), f"X64_OUT={tmp_out}", "x64-drivers", "x64-early"],
            cwd=str(ROOT),
            check=True,
            stdout=subprocess.DEVNULL,
        )
        for name, exp in expected_hashes.items():
            got = sha256_file(tmp_out / name)
            require(got == exp, f"Non-deterministic rebuild for {name}: {got} != {exp}")
    return {"status": "PASS", "verified_files": sorted(expected_hashes.keys())}


def main() -> None:
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--out-dir", type=Path, required=True)
    cli.add_argument("--cc64", default="x86_64-w64-mingw32-gcc")
    cli.add_argument("--cc32", default="i686-w64-mingw32-gcc")
    cli.add_argument("--objdump64", default="x86_64-w64-mingw32-objdump")
    cli.add_argument("--ddk64", default="")
    cli.add_argument("--report", type=Path)
    args = cli.parse_args()

    out_dir = args.out_dir
    cc64_ver = subprocess.check_output([args.cc64, "--version"], text=True).splitlines()[0].strip()
    cc32_ver = subprocess.check_output([args.cc32, "--version"], text=True).splitlines()[0].strip()

    artifacts = {
        "GXP.SYS": audit_pe_x64(out_dir / "GXP.SYS", ".sys", ALLOWED_GXP_SYS_IMPORTS, args.objdump64),
        "gxpnet.sys": audit_pe_x64(out_dir / "gxpnet.sys", ".sys", ALLOWED_GXPNET_SYS_IMPORTS, args.objdump64),
        "gxpvbe.sys": audit_pe_x64(out_dir / "gxpvbe.sys", ".sys", ALLOWED_GXPVBE_SYS_IMPORTS, args.objdump64),
        "GXPCTL.EXE": audit_pe_x64(out_dir / "GXPCTL.EXE", ".exe", ALLOWED_GXPCTL_EXE_IMPORTS, None),
        "GXPLAB.SYS": audit_pe_x64(out_dir / "GXPLAB.SYS", ".sys", ALLOWED_GXPLAB_SYS_IMPORTS, args.objdump64),
    }

    infs = {
        "gxpnet.inf": verify_inf_x64(ROOT / "drivers/network/gxpnet.inf", out_dir / "gxpnet.inf", "net"),
        "gxpvbe.inf": verify_inf_x64(ROOT / "drivers/display/gxpvbe_x64.inf", out_dir / "gxpvbe.inf", "display"),
    }

    det = check_deterministic_rebuild(
        out_dir, {k: v["sha256"] for k, v in artifacts.items()}
    )
    x86_net_reg = check_shared_source_x86_net(args.cc32)

    report = {
        "target_os": "Windows XP Professional x64 Edition SP2 (NT 5.2.3790 AMD64)",
        "compilers": {"cc64": cc64_ver, "cc32": cc32_ver},
        "verification_scope": {
            "cross_build_pe32_plus": "PASS",
            "disasm_zero_fpu_sse": "PASS",
            "nt52_import_allowlist": "PASS",
            "inf_ntamd64_audit": "PASS",
            "deterministic_rebuild": det["status"],
            "shared_source_x86_net_regression": x86_net_reg["status"],
            "xp_x64_iso_export_audit": "SEPARATE_CHECK_TOOLS_MEDIA_AUDIT_X64",
            "live_guest_boot_install_traffic": "UNVERIFIED_BUILD_HOST_ONLY",
        },
        "artifacts": artifacts,
        "infs": infs,
        "shared_source_x86_net": x86_net_reg,
        "determinism": det,
    }

    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="ascii")

    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
