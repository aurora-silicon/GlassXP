#!/usr/bin/env python3
"""Pure-Python PE32/PE32+ parser and NT5 (Win2k SP4 / XP SP3 x86 & XP x64 SP2 AMD64) checker.

Zero third-party dependencies. Parses:
- DOS/COFF/Optional headers and section tables
- Exact PE CheckSum (CheckSumMappedFile / MmLoadSystemImage algorithm)
- Export directory (named exports, ordinal-only exports, forwarded exports)
- Standard import directory (ILT with IAT fallback, named and ordinal imports)
- Delay-load import directory (both RVA and legacy VA descriptors)
- Base relocation directory (.reloc) block and type verification
- AMD64 Exception / Unwind directory (.pdata RUNTIME_FUNCTION + UNWIND_INFO)
- RT_VERSION / VS_FIXEDFILEINFO version resources
- Windows 2000 (NT 5.0 x86), Windows XP (NT 5.1 x86), and Windows XP x64 (NT 5.2 AMD64)
  loader and PE32+ ABI compatibility checks
"""

from __future__ import annotations

import array
import dataclasses
import hashlib
import pathlib
import re
import struct
import sys
from typing import Dict, List, Optional, Tuple

IMAGE_FILE_MACHINE_I386 = 0x014C
IMAGE_FILE_MACHINE_IA64 = 0x0200
IMAGE_FILE_MACHINE_AMD64 = 0x8664
IMAGE_FILE_MACHINE_ARM = 0x01C0
IMAGE_FILE_MACHINE_ARMNT = 0x01C4
IMAGE_FILE_MACHINE_ARM64 = 0xAA64

MACHINE_NAMES: Dict[int, str] = {
    0x0000: "UNKNOWN",
    IMAGE_FILE_MACHINE_I386: "I386 (x86)",
    IMAGE_FILE_MACHINE_IA64: "IA64",
    IMAGE_FILE_MACHINE_AMD64: "AMD64 (x64)",
    IMAGE_FILE_MACHINE_ARM: "ARM",
    IMAGE_FILE_MACHINE_ARMNT: "ARMNT",
    IMAGE_FILE_MACHINE_ARM64: "ARM64",
}

PE32_MAGIC = 0x010B
PE32_PLUS_MAGIC = 0x020B

# COFF Characteristics
IMAGE_FILE_RELOCS_STRIPPED = 0x0001
IMAGE_FILE_EXECUTABLE_IMAGE = 0x0002
IMAGE_FILE_LARGE_ADDRESS_AWARE = 0x0020
IMAGE_FILE_32BIT_MACHINE = 0x0100
IMAGE_FILE_DLL = 0x2000

# Section Characteristics
IMAGE_SCN_CNT_CODE = 0x00000020
IMAGE_SCN_MEM_DISCARDABLE = 0x02000000
IMAGE_SCN_MEM_EXECUTE = 0x20000000
IMAGE_SCN_MEM_READ = 0x40000000
IMAGE_SCN_MEM_WRITE = 0x80000000

# Base Relocation Types
IMAGE_REL_BASED_ABSOLUTE = 0
IMAGE_REL_BASED_HIGH = 1
IMAGE_REL_BASED_LOW = 2
IMAGE_REL_BASED_HIGHLOW = 3
IMAGE_REL_BASED_HIGHADJ = 4
IMAGE_REL_BASED_DIR64 = 10

RELOC_TYPE_NAMES: Dict[int, str] = {
    0: "ABSOLUTE",
    1: "HIGH",
    2: "LOW",
    3: "HIGHLOW",
    4: "HIGHADJ",
    5: "MIPS_JMPADDR",
    9: "IA64_IMM64",
    10: "DIR64",
}

# AMD64 UNWIND_INFO flags
UNW_FLAG_EHANDLER = 0x01
UNW_FLAG_UHANDLER = 0x02
UNW_FLAG_CHAININFO = 0x04

# Windows XP x64 (NT 5.2 AMD64) user-mode address space ceiling (8 TB minus guard)
XP_X64_MAX_USER_VA = 0x000007FFFFFE0000

# Subsystems
IMAGE_SUBSYSTEM_UNKNOWN = 0
IMAGE_SUBSYSTEM_NATIVE = 1
IMAGE_SUBSYSTEM_WINDOWS_GUI = 2
IMAGE_SUBSYSTEM_WINDOWS_CUI = 3
IMAGE_SUBSYSTEM_OS2_CUI = 5
IMAGE_SUBSYSTEM_POSIX_CUI = 7
IMAGE_SUBSYSTEM_NATIVE_WINDOWS = 8
IMAGE_SUBSYSTEM_WINDOWS_CE_GUI = 9
IMAGE_SUBSYSTEM_EFI_APPLICATION = 10
IMAGE_SUBSYSTEM_EFI_BOOT_SERVICE_DRIVER = 11
IMAGE_SUBSYSTEM_EFI_RUNTIME_DRIVER = 12
IMAGE_SUBSYSTEM_EFI_ROM = 13
IMAGE_SUBSYSTEM_XBOX = 14

SUBSYSTEM_NAMES: Dict[int, str] = {
    0: "UNKNOWN",
    1: "NATIVE",
    2: "WINDOWS_GUI",
    3: "WINDOWS_CUI",
    5: "OS2_CUI",
    7: "POSIX_CUI",
    8: "NATIVE_WINDOWS",
    9: "WINDOWS_CE_GUI",
    10: "EFI_APPLICATION",
    11: "EFI_BOOT_SERVICE_DRIVER",
    12: "EFI_RUNTIME_DRIVER",
    13: "EFI_ROM",
    14: "XBOX",
}

# DllCharacteristics
IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE = 0x0040
IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY = 0x0080
IMAGE_DLLCHARACTERISTICS_NX_COMPAT = 0x0100
IMAGE_DLLCHARACTERISTICS_NO_ISOLATION = 0x0200
IMAGE_DLLCHARACTERISTICS_NO_SEH = 0x0400
IMAGE_DLLCHARACTERISTICS_NO_BIND = 0x0800
IMAGE_DLLCHARACTERISTICS_WDM_DRIVER = 0x2000
IMAGE_DLLCHARACTERISTICS_TERMINAL_SERVER_AWARE = 0x8000

# Data directory indices
DIR_EXPORT = 0
DIR_IMPORT = 1
DIR_RESOURCE = 2
DIR_EXCEPTION = 3
DIR_SECURITY = 4
DIR_BASERELOC = 5
DIR_TLS = 9
DIR_DELAY_IMPORT = 13
DIR_COM_DESCRIPTOR = 14

RT_VERSION = 16
VS_FFI_SIGNATURE = 0xFEEF04BD

# User-mode DLLs that a kernel-mode .SYS (or NATIVE .DLL) driver must never import on NT5.
KNOWN_USERMODE_DLLS = frozenset({
    "KERNEL32.DLL",
    "KERNELBASE.DLL",
    "NTDLL.DLL",
    "USER32.DLL",
    "GDI32.DLL",
    "ADVAPI32.DLL",
    "MSVCRT.DLL",
    "UCRTBASE.DLL",
    "SHELL32.DLL",
    "OLE32.DLL",
    "OLEAUT32.DLL",
    "COMCTL32.DLL",
    "COMDLG32.DLL",
    "WS2_32.DLL",
    "WSOCK32.DLL",
    "SETUPAPI.DLL",
    "WINMM.DLL",
    "SHLWAPI.DLL",
    "RPCRT4.DLL",
    "CRYPT32.DLL",
    "SECUR32.DLL",
    "VERSION.DLL",
    "WININET.DLL",
    "IPHLPAPI.DLL",
    "NETAPI32.DLL",
    "USERENV.DLL",
    "PSAPI.DLL",
    "DBGHELP.DLL",
    "WOW64.DLL",
    "WOW64WIN.DLL",
    "WOW64CPU.DLL",
})

# Symbols that rely on table-driven .pdata / UNWIND_INFO on Windows x64 ABI
X64_SEH_REQUIRED_SYMBOLS = frozenset({
    "__C_specific_handler",
    "_C_specific_handler",
    "ProbeForRead",
    "ProbeForWrite",
    "MmProbeAndLockPages",
    "ExRaiseStatus",
    "ExRaiseAccessViolation",
    "ExRaiseDatatypeMisalignment",
})

# Regex detecting x86 __stdcall (_Foo@8) or __fastcall (@Foo@8) decorated names
X86_DECORATED_SYMBOL_RE = re.compile(r"^[_@][^@\s]+@\d+$")

# Diagnostic-only ABI hints when an import is genuinely absent from AMD64 NT 5.2 OS exports
AMD64_MISSING_IMPORT_HINTS: Dict[Tuple[str, str], str] = {
    ("HAL.DLL", "KeGetCurrentIrql"): "x86-only HAL export; on AMD64 NT 5.2 IRQL is read inline from CR8 (__readcr8)",
    ("HAL.DLL", "KeRaiseIrql"): "x86-only HAL export; on AMD64 NT 5.2 IRQL is raised inline via CR8 (__writecr8) or NTOSKRNL!KfRaiseIrql",
    ("HAL.DLL", "KfRaiseIrql"): "x86-only HAL export; on AMD64 NT 5.2 KfRaiseIrql is exported by NTOSKRNL.EXE (or inlined via CR8)",
    ("HAL.DLL", "KeLowerIrql"): "x86-only HAL export; on AMD64 NT 5.2 KeLowerIrql is exported by NTOSKRNL.EXE (or inlined via CR8)",
    ("HAL.DLL", "KfLowerIrql"): "x86-only HAL export; on AMD64 NT 5.2 IRQL is lowered inline via CR8 (__writecr8) or NTOSKRNL!KeLowerIrql",
    ("HAL.DLL", "KfAcquireSpinLock"): "x86-only HAL fastcall export; on AMD64 NT 5.2 use NTOSKRNL!KeAcquireSpinLockRaiseToDpc",
    ("HAL.DLL", "KfReleaseSpinLock"): "x86-only HAL fastcall export; on AMD64 NT 5.2 use NTOSKRNL!KeReleaseSpinLock",
    ("HAL.DLL", "KeAcquireInStackQueuedSpinLock"): "on AMD64 NT 5.2 this is exported by NTOSKRNL.EXE, not HAL.DLL",
    ("HAL.DLL", "KeReleaseInStackQueuedSpinLock"): "on AMD64 NT 5.2 this is exported by NTOSKRNL.EXE, not HAL.DLL",
    ("HAL.DLL", "READ_PORT_UCHAR"): "x86-only HAL export; on AMD64 NT 5.2 port I/O uses inline in/out intrinsics (__inbyte)",
    ("HAL.DLL", "READ_PORT_USHORT"): "x86-only HAL export; on AMD64 NT 5.2 port I/O uses inline in/out intrinsics (__inword)",
    ("HAL.DLL", "READ_PORT_ULONG"): "x86-only HAL export; on AMD64 NT 5.2 port I/O uses inline in/out intrinsics (__indword)",
    ("HAL.DLL", "WRITE_PORT_UCHAR"): "x86-only HAL export; on AMD64 NT 5.2 port I/O uses inline in/out intrinsics (__outbyte)",
    ("HAL.DLL", "WRITE_PORT_USHORT"): "x86-only HAL export; on AMD64 NT 5.2 port I/O uses inline in/out intrinsics (__outword)",
    ("HAL.DLL", "WRITE_PORT_ULONG"): "x86-only HAL export; on AMD64 NT 5.2 port I/O uses inline in/out intrinsics (__outdword)",
    ("HAL.DLL", "READ_PORT_BUFFER_UCHAR"): "x86-only HAL export; on AMD64 NT 5.2 use inline __inbytestring intrinsic",
    ("HAL.DLL", "READ_PORT_BUFFER_USHORT"): "x86-only HAL export; on AMD64 NT 5.2 use inline __inwordstring intrinsic",
    ("HAL.DLL", "READ_PORT_BUFFER_ULONG"): "x86-only HAL export; on AMD64 NT 5.2 use inline __indwordstring intrinsic",
    ("HAL.DLL", "WRITE_PORT_BUFFER_UCHAR"): "x86-only HAL export; on AMD64 NT 5.2 use inline __outbytestring intrinsic",
    ("HAL.DLL", "WRITE_PORT_BUFFER_USHORT"): "x86-only HAL export; on AMD64 NT 5.2 use inline __outwordstring intrinsic",
    ("HAL.DLL", "WRITE_PORT_BUFFER_ULONG"): "x86-only HAL export; on AMD64 NT 5.2 use inline __outdwordstring intrinsic",
    ("NTOSKRNL.EXE", "KfAcquireSpinLock"): "x86-only fastcall export; on AMD64 NT 5.2 use KeAcquireSpinLockRaiseToDpc",
    ("NTOSKRNL.EXE", "KfReleaseSpinLock"): "x86-only fastcall export; on AMD64 NT 5.2 use KeReleaseSpinLock",
    ("NTOSKRNL.EXE", "KefAcquireSpinLockAtDpcLevel"): "x86-only fastcall export; on AMD64 NT 5.2 use KeAcquireSpinLockAtDpcLevel",
    ("NTOSKRNL.EXE", "KefReleaseSpinLockFromDpcLevel"): "x86-only fastcall export; on AMD64 NT 5.2 use KeReleaseSpinLockFromDpcLevel",
    ("NTOSKRNL.EXE", "InterlockedIncrement"): "on AMD64 NT 5.2 InterlockedIncrement is a compiler intrinsic (_InterlockedIncrement)",
    ("NTOSKRNL.EXE", "InterlockedDecrement"): "on AMD64 NT 5.2 InterlockedDecrement is a compiler intrinsic (_InterlockedDecrement)",
    ("NTOSKRNL.EXE", "InterlockedExchange"): "on AMD64 NT 5.2 InterlockedExchange is a compiler intrinsic (_InterlockedExchange)",
    ("NTOSKRNL.EXE", "InterlockedCompareExchange"): "on AMD64 NT 5.2 InterlockedCompareExchange is a compiler intrinsic (_InterlockedCompareExchange)",
    ("NTOSKRNL.EXE", "InterlockedExchangeAdd"): "on AMD64 NT 5.2 InterlockedExchangeAdd is a compiler intrinsic (_InterlockedExchangeAdd)",
}

TARGET_OS_LIMITS: Dict[str, Tuple[int, int]] = {
    "win2000": (5, 0),
    "winxp": (5, 1),
    "winxp_x64": (5, 2),
}

TARGET_OS_LABELS: Dict[str, str] = {
    "win2000": "Windows 2000 Professional SP4 (NT 5.0 x86)",
    "winxp": "Windows XP Professional SP3 (NT 5.1 x86)",
    "winxp_x64": "Windows XP Professional x64 Edition SP2 (NT 5.2 AMD64)",
}

TARGET_OS_ARCH: Dict[str, str] = {
    "win2000": "x86",
    "winxp": "x86",
    "winxp_x64": "amd64",
}


@dataclasses.dataclass
class PESection:
    name: str
    virtual_size: int
    virtual_address: int
    raw_size: int
    raw_offset: int
    characteristics: int


@dataclasses.dataclass
class PEImportEntry:
    module: str  # Normalized uppercase (with implicit .DLL if no dot)
    raw_module: str
    name: Optional[str]  # Case-sensitive export name, or None for ordinal import
    ordinal: Optional[int]
    hint: Optional[int]
    is_delay_load: bool = False

    def display_symbol(self) -> str:
        if self.name is not None:
            return self.name
        return f"#{self.ordinal}"


@dataclasses.dataclass
class PEExportEntry:
    ordinal: int
    name: Optional[str]  # Case-sensitive export name, or None if ordinal-only
    rva: int
    forwarder: Optional[str] = None
    forwarder_module: Optional[str] = None  # Uppercase base or full module name
    forwarder_has_ext: bool = False
    forwarder_symbol: Optional[str] = None
    forwarder_ordinal: Optional[int] = None


@dataclasses.dataclass
class PEVersionInfo:
    file_version: Tuple[int, int, int, int]
    product_version: Tuple[int, int, int, int]

    @property
    def file_version_str(self) -> str:
        return ".".join(str(x) for x in self.file_version)

    @property
    def product_version_str(self) -> str:
        return ".".join(str(x) for x in self.product_version)


@dataclasses.dataclass
class PECheckFinding:
    severity: str  # "error" | "warning" | "info"
    code: str
    message: str


@dataclasses.dataclass
class PEInfo:
    path: str
    size: int
    sha256: str
    valid_pe: bool = False
    parse_errors: List[str] = dataclasses.field(default_factory=list)
    machine: int = 0
    machine_name: str = "UNKNOWN"
    magic: int = 0
    is_pe32: bool = False
    is_pe32_plus: bool = False
    characteristics: int = 0
    dll_characteristics: int = 0
    timestamp: int = 0
    linker_version: Tuple[int, int] = (0, 0)
    os_version: Tuple[int, int] = (0, 0)
    image_version: Tuple[int, int] = (0, 0)
    subsystem_version: Tuple[int, int] = (0, 0)
    subsystem: int = 0
    subsystem_name: str = "UNKNOWN"
    image_base: int = 0
    entry_point_rva: int = 0
    size_of_image: int = 0
    size_of_headers: int = 0
    section_alignment: int = 0
    file_alignment: int = 0
    stored_checksum: int = 0
    computed_checksum: int = 0
    checksum_valid: bool = False
    has_relocs: bool = False
    has_clr: bool = False
    has_tls: bool = False
    has_security: bool = False
    has_exception_dir: bool = False
    has_delay_imports: bool = False
    exception_entry_count: int = 0
    exception_indirect_count: int = 0
    exception_unwind_versions: List[int] = dataclasses.field(default_factory=list)
    exception_errors: List[str] = dataclasses.field(default_factory=list)
    reloc_type_counts: Dict[int, int] = dataclasses.field(default_factory=dict)
    reloc_errors: List[str] = dataclasses.field(default_factory=list)
    writable_exec_sections: List[str] = dataclasses.field(default_factory=list)
    entry_point_section: Optional[str] = None
    entry_point_in_exec_section: bool = False
    section_layout_errors: List[str] = dataclasses.field(default_factory=list)
    sections: List[PESection] = dataclasses.field(default_factory=list)
    version_info: Optional[PEVersionInfo] = None
    imports: List[PEImportEntry] = dataclasses.field(default_factory=list)
    exports_by_name: Dict[str, PEExportEntry] = dataclasses.field(default_factory=dict)
    exports_by_ordinal: Dict[int, PEExportEntry] = dataclasses.field(default_factory=dict)
    exports_lower_index: Dict[str, List[str]] = dataclasses.field(default_factory=dict)
    export_dll_name: Optional[str] = None

    def to_summary_dict(self) -> dict:
        named_relocs = {
            RELOC_TYPE_NAMES.get(t, f"TYPE_{t}"): cnt
            for t, cnt in sorted(self.reloc_type_counts.items())
        }
        return {
            "path": self.path,
            "size": self.size,
            "sha256": self.sha256,
            "valid_pe": self.valid_pe,
            "parse_errors": list(self.parse_errors),
            "machine": f"0x{self.machine:04x}",
            "machine_name": self.machine_name,
            "format": "PE32" if self.is_pe32 else ("PE32+" if self.is_pe32_plus else f"0x{self.magic:04x}"),
            "characteristics": f"0x{self.characteristics:04x}",
            "dll_characteristics": f"0x{self.dll_characteristics:04x}",
            "timestamp": self.timestamp,
            "linker_version": f"{self.linker_version[0]}.{self.linker_version[1]}",
            "os_version": f"{self.os_version[0]}.{self.os_version[1]}",
            "image_version": f"{self.image_version[0]}.{self.image_version[1]}",
            "subsystem_version": f"{self.subsystem_version[0]}.{self.subsystem_version[1]}",
            "subsystem": self.subsystem,
            "subsystem_name": self.subsystem_name,
            "image_base": f"0x{self.image_base:016x}" if self.is_pe32_plus else f"0x{self.image_base:08x}",
            "entry_point_rva": f"0x{self.entry_point_rva:08x}",
            "entry_point_section": self.entry_point_section,
            "section_alignment": f"0x{self.section_alignment:x}",
            "file_alignment": f"0x{self.file_alignment:x}",
            "stored_checksum": f"0x{self.stored_checksum:08x}",
            "computed_checksum": f"0x{self.computed_checksum:08x}",
            "checksum_valid": self.checksum_valid,
            "has_relocs": self.has_relocs,
            "reloc_types": named_relocs,
            "has_exception_dir": self.has_exception_dir,
            "exception_entry_count": self.exception_entry_count,
            "exception_indirect_count": self.exception_indirect_count,
            "exception_unwind_versions": list(self.exception_unwind_versions),
            "has_clr": self.has_clr,
            "has_tls": self.has_tls,
            "has_security": self.has_security,
            "has_delay_imports": self.has_delay_imports,
            "writable_exec_sections": list(self.writable_exec_sections),
            "file_version": self.version_info.file_version_str if self.version_info else None,
            "product_version": self.version_info.product_version_str if self.version_info else None,
            "import_count": len(self.imports),
            "export_count": len(self.exports_by_ordinal),
        }


def normalize_module_name(raw_name: str) -> str:
    """Normalize a PE imported module name per Windows loader rules."""
    cleaned = raw_name.strip().upper()
    if not cleaned:
        return ""
    if cleaned.endswith("."):
        return cleaned[:-1]
    if "." not in cleaned:
        return cleaned + ".DLL"
    return cleaned


def parse_forwarder_string(fwd: str) -> Tuple[Optional[str], bool, Optional[str], Optional[int]]:
    """Parse a PE forwarder string like 'NTDLL.RtlAllocateHeap' or 'NTDLL.#123'.

    Returns (module_upper, has_explicit_ext, symbol_name, ordinal).
    """
    dot = fwd.rfind(".")
    if dot <= 0 or dot == len(fwd) - 1:
        return None, False, None, None
    mod_part = fwd[:dot].strip().upper()
    sym_part = fwd[dot + 1 :].strip()
    if not mod_part or not sym_part:
        return None, False, None, None
    has_ext = "." in mod_part
    if sym_part.startswith("#"):
        try:
            ordinal = int(sym_part[1:], 10)
        except ValueError:
            return mod_part, has_ext, None, None
        return mod_part, has_ext, None, ordinal
    return mod_part, has_ext, sym_part, None


def compute_pe_checksum(data: bytes, checksum_offset: int) -> int:
    """Compute the standard Windows PE CheckSum (CheckSumMappedFile algorithm)."""
    n = len(data)
    if n == 0:
        return 0
    padded = data + (b"\x00" if (n & 1) else b"")
    arr = array.array("H")
    arr.frombytes(padded)
    if sys.byteorder != "little":
        arr.byteswap()
    total = sum(arr)
    # Subtract the 4 bytes of the CheckSum field (usually 2-byte aligned, handle any offset).
    for byte_pos in range(checksum_offset, checksum_offset + 4):
        if 0 <= byte_pos < len(padded):
            shift = 8 if (byte_pos & 1) else 0
            total -= padded[byte_pos] << shift
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return (total + n) & 0xFFFFFFFF


def _rva_to_offset(rva: int, sections: List[PESection], size_of_headers: int, file_len: int) -> Optional[int]:
    if rva < 0:
        return None
    if rva < size_of_headers and rva < file_len:
        return rva
    for sec in sections:
        span = max(sec.virtual_size, sec.raw_size)
        if span == 0:
            continue
        if sec.virtual_address <= rva < sec.virtual_address + span:
            delta = rva - sec.virtual_address
            if delta < sec.raw_size and sec.raw_offset + delta < file_len:
                return sec.raw_offset + delta
            return None
    return None


def _read_c_string(data: bytes, offset: int, max_len: int = 512) -> Optional[str]:
    if offset < 0 or offset >= len(data):
        return None
    end = data.find(b"\x00", offset, min(len(data), offset + max_len))
    if end == -1:
        return None
    return data[offset:end].decode("ascii", errors="replace")


def _parse_version_resource(
    data: bytes,
    rsrc_rva: int,
    rsrc_size: int,
    sections: List[PESection],
    size_of_headers: int,
) -> Optional[PEVersionInfo]:
    """Walk the 3-level PE Resource Directory for RT_VERSION (16) -> VS_FIXEDFILEINFO."""
    if rsrc_rva == 0 or rsrc_size < 16:
        return None
    rsrc_base = _rva_to_offset(rsrc_rva, sections, size_of_headers, len(data))
    if rsrc_base is None:
        return None

    def read_dir_entries(rel_offset: int) -> List[Tuple[int, int]]:
        off = rsrc_base + rel_offset
        if off < 0 or off + 16 > len(data):
            return []
        _, _, _, _, n_named, n_id = struct.unpack_from("<IIHHHH", data, off)
        total = n_named + n_id
        if total > 4096:
            return []
        entries = []
        cursor = off + 16
        for _ in range(total):
            if cursor + 8 > len(data):
                break
            name_or_id, data_or_subdir = struct.unpack_from("<II", data, cursor)
            entries.append((name_or_id, data_or_subdir))
            cursor += 8
        return entries

    # Level 1: Find Type == RT_VERSION (16), non-named entry (bit 31 clear)
    ver_subdir = None
    for name_or_id, data_or_subdir in read_dir_entries(0):
        if (name_or_id & 0x80000000) == 0 and name_or_id == RT_VERSION:
            if data_or_subdir & 0x80000000:
                ver_subdir = data_or_subdir & 0x7FFFFFFF
                break
    if ver_subdir is None:
        return None

    # Level 2: Resource Name/ID (take first subdir)
    lang_subdir = None
    for _, data_or_subdir in read_dir_entries(ver_subdir):
        if data_or_subdir & 0x80000000:
            lang_subdir = data_or_subdir & 0x7FFFFFFF
            break
    if lang_subdir is None:
        return None

    # Level 3: Language entry -> IMAGE_RESOURCE_DATA_ENTRY
    for _, data_entry_rel in read_dir_entries(lang_subdir):
        if data_entry_rel & 0x80000000:
            continue
        entry_off = rsrc_base + data_entry_rel
        if entry_off + 16 > len(data):
            continue
        blob_rva, blob_size, _, _ = struct.unpack_from("<IIII", data, entry_off)
        blob_off = _rva_to_offset(blob_rva, sections, size_of_headers, len(data))
        if blob_off is None or blob_size < 52 or blob_off + blob_size > len(data):
            continue
        blob = data[blob_off : blob_off + min(blob_size, 65536)]
        sig_bytes = struct.pack("<I", VS_FFI_SIGNATURE)
        pos = 0
        while True:
            idx = blob.find(sig_bytes, pos)
            if idx == -1 or idx + 52 > len(blob):
                break
            if (idx % 4) == 0:
                _, _, fv_ms, fv_ls, pv_ms, pv_ls = struct.unpack_from("<IIIIII", blob, idx)
                return PEVersionInfo(
                    file_version=(
                        (fv_ms >> 16) & 0xFFFF,
                        fv_ms & 0xFFFF,
                        (fv_ls >> 16) & 0xFFFF,
                        fv_ls & 0xFFFF,
                    ),
                    product_version=(
                        (pv_ms >> 16) & 0xFFFF,
                        pv_ms & 0xFFFF,
                        (pv_ls >> 16) & 0xFFFF,
                        pv_ls & 0xFFFF,
                    ),
                )
            pos = idx + 1
    return None


def parse_pe_bytes(
    data: bytes,
    path_label: str = "<memory>",
    parse_imports: bool = True,
    parse_exports: bool = True,
    parse_version: bool = True,
    parse_abi: bool = True,
) -> PEInfo:
    """Parse a PE image from raw bytes."""
    info = PEInfo(
        path=path_label,
        size=len(data),
        sha256=hashlib.sha256(data).hexdigest(),
    )

    if len(data) < 0x40:
        info.parse_errors.append("File smaller than DOS header (64 bytes)")
        return info
    if data[0:2] != b"MZ":
        info.parse_errors.append(f"Missing MZ DOS signature (found {data[0:2]!r})")
        return info

    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew < 0x40 or e_lfanew + 24 > len(data):
        info.parse_errors.append(f"Invalid e_lfanew offset 0x{e_lfanew:x}")
        return info
    if data[e_lfanew : e_lfanew + 4] != b"PE\x00\x00":
        info.parse_errors.append(f"Missing PE signature at 0x{e_lfanew:x} (found {data[e_lfanew:e_lfanew+4]!r})")
        return info

    (
        machine,
        num_sections,
        timestamp,
        _sym_ptr,
        _num_syms,
        opt_header_size,
        characteristics,
    ) = struct.unpack_from("<HHIIIHH", data, e_lfanew + 4)

    info.machine = machine
    info.machine_name = MACHINE_NAMES.get(machine, f"UNKNOWN(0x{machine:04x})")
    info.timestamp = timestamp
    info.characteristics = characteristics

    opt_off = e_lfanew + 24
    if opt_header_size < 2 or opt_off + opt_header_size > len(data):
        info.parse_errors.append(f"Optional header out of bounds (size={opt_header_size})")
        return info

    magic = struct.unpack_from("<H", data, opt_off)[0]
    info.magic = magic
    if magic == PE32_MAGIC:
        info.is_pe32 = True
        min_opt = 96
        if opt_header_size < min_opt:
            info.parse_errors.append(f"PE32 optional header too small ({opt_header_size} < {min_opt})")
            return info
        linker_maj, linker_min = struct.unpack_from("<BB", data, opt_off + 2)
        entry_point_rva = struct.unpack_from("<I", data, opt_off + 16)[0]
        image_base, sec_align, file_align = struct.unpack_from("<III", data, opt_off + 28)
        os_maj, os_min, img_maj, img_min, sub_maj, sub_min = struct.unpack_from("<HHHHHH", data, opt_off + 40)
        size_of_image, size_of_headers, checksum, subsys, dll_chars = struct.unpack_from("<IIIHH", data, opt_off + 56)
        num_rva_and_sizes = struct.unpack_from("<I", data, opt_off + 92)[0]
        dd_off = opt_off + 96
        checksum_offset = opt_off + 64
        thunk_size = 4
        ordinal_flag = 0x80000000
    elif magic == PE32_PLUS_MAGIC:
        info.is_pe32_plus = True
        min_opt = 112
        if opt_header_size < min_opt:
            info.parse_errors.append(f"PE32+ optional header too small ({opt_header_size} < {min_opt})")
            return info
        linker_maj, linker_min = struct.unpack_from("<BB", data, opt_off + 2)
        entry_point_rva = struct.unpack_from("<I", data, opt_off + 16)[0]
        image_base = struct.unpack_from("<Q", data, opt_off + 24)[0]
        sec_align, file_align = struct.unpack_from("<II", data, opt_off + 32)
        os_maj, os_min, img_maj, img_min, sub_maj, sub_min = struct.unpack_from("<HHHHHH", data, opt_off + 40)
        size_of_image, size_of_headers, checksum, subsys, dll_chars = struct.unpack_from("<IIIHH", data, opt_off + 56)
        num_rva_and_sizes = struct.unpack_from("<I", data, opt_off + 108)[0]
        dd_off = opt_off + 112
        checksum_offset = opt_off + 64
        thunk_size = 8
        ordinal_flag = 0x8000000000000000
    else:
        info.parse_errors.append(f"Unsupported OptionalHeader magic 0x{magic:04x}")
        return info

    info.linker_version = (linker_maj, linker_min)
    info.entry_point_rva = entry_point_rva
    info.image_base = image_base
    info.section_alignment = sec_align
    info.file_alignment = file_align
    info.os_version = (os_maj, os_min)
    info.image_version = (img_maj, img_min)
    info.subsystem_version = (sub_maj, sub_min)
    info.size_of_image = size_of_image
    info.size_of_headers = size_of_headers
    info.stored_checksum = checksum
    info.subsystem = subsys
    info.subsystem_name = SUBSYSTEM_NAMES.get(subsys, f"UNKNOWN({subsys})")
    info.dll_characteristics = dll_chars

    info.computed_checksum = compute_pe_checksum(data, checksum_offset)
    info.checksum_valid = info.stored_checksum == info.computed_checksum

    # Data directories
    max_dirs = min(num_rva_and_sizes, 16, max(0, (opt_off + opt_header_size - dd_off) // 8))
    data_dirs: List[Tuple[int, int]] = []
    for i in range(max_dirs):
        rva, sz = struct.unpack_from("<II", data, dd_off + i * 8)
        data_dirs.append((rva, sz))

    def get_dir(idx: int) -> Tuple[int, int]:
        if idx < len(data_dirs):
            return data_dirs[idx]
        return (0, 0)

    info.has_relocs = get_dir(DIR_BASERELOC)[0] != 0 and get_dir(DIR_BASERELOC)[1] > 0
    info.has_clr = get_dir(DIR_COM_DESCRIPTOR)[0] != 0 and get_dir(DIR_COM_DESCRIPTOR)[1] > 0
    info.has_tls = get_dir(DIR_TLS)[0] != 0 and get_dir(DIR_TLS)[1] > 0
    info.has_security = get_dir(DIR_SECURITY)[0] != 0 and get_dir(DIR_SECURITY)[1] > 0
    info.has_exception_dir = get_dir(DIR_EXCEPTION)[0] != 0 and get_dir(DIR_EXCEPTION)[1] > 0
    info.has_delay_imports = get_dir(DIR_DELAY_IMPORT)[0] != 0 and get_dir(DIR_DELAY_IMPORT)[1] >= 32

    # Section headers
    sec_off = opt_off + opt_header_size
    if num_sections > 1024 or sec_off + num_sections * 40 > len(data):
        info.parse_errors.append(f"Section table out of bounds (num_sections={num_sections})")
        return info

    for i in range(num_sections):
        off = sec_off + i * 40
        raw_name = data[off : off + 8]
        name = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="replace")
        vsize, vaddr, rsize, roff, _, _, _, _, schars = struct.unpack_from("<IIIIIIHHI", data, off + 8)
        info.sections.append(PESection(name, vsize, vaddr, rsize, roff, schars))

    info.valid_pe = True

    if parse_abi:
        _inspect_section_abi(data, info)
        rel_rva, rel_sz = get_dir(DIR_BASERELOC)
        if rel_rva != 0 and rel_sz > 0:
            _parse_base_relocations(data, rel_rva, rel_sz, info)
        exc_rva, exc_sz = get_dir(DIR_EXCEPTION)
        if info.machine == IMAGE_FILE_MACHINE_AMD64 and exc_rva != 0 and exc_sz > 0:
            _parse_pdata_exceptions(data, exc_rva, exc_sz, info)

    if parse_version:
        rsrc_rva, rsrc_sz = get_dir(DIR_RESOURCE)
        info.version_info = _parse_version_resource(data, rsrc_rva, rsrc_sz, info.sections, size_of_headers)

    if parse_exports:
        exp_rva, exp_sz = get_dir(DIR_EXPORT)
        if exp_rva != 0 and exp_sz >= 40:
            _parse_exports(data, exp_rva, exp_sz, info)

    if parse_imports:
        imp_rva, imp_sz = get_dir(DIR_IMPORT)
        if imp_rva != 0 and imp_sz >= 20:
            _parse_imports(data, imp_rva, info, thunk_size, ordinal_flag)
        del_rva, del_sz = get_dir(DIR_DELAY_IMPORT)
        if del_rva != 0 and del_sz >= 32:
            _parse_delay_imports(data, del_rva, info, thunk_size, ordinal_flag)

    return info


def _inspect_section_abi(data: bytes, info: PEInfo) -> None:
    """Inspect section bounds, W+X flags, and entry point mapping."""
    file_len = len(data)
    prev_end_rva = 0
    for sec in info.sections:
        span = max(sec.virtual_size, sec.raw_size)
        if sec.raw_size > 0 and sec.raw_offset + sec.raw_size > file_len:
            info.section_layout_errors.append(
                f"Section {sec.name!r} raw range [0x{sec.raw_offset:x}, 0x{sec.raw_offset + sec.raw_size:x}) exceeds file size 0x{file_len:x}"
            )
        if span > 0 and sec.virtual_address + span > info.size_of_image:
            info.section_layout_errors.append(
                f"Section {sec.name!r} virtual range [0x{sec.virtual_address:x}, 0x{sec.virtual_address + span:x}) exceeds SizeOfImage 0x{info.size_of_image:x}"
            )
        if sec.virtual_address < prev_end_rva:
            info.section_layout_errors.append(
                f"Section {sec.name!r} at RVA 0x{sec.virtual_address:x} overlaps/precedes previous section end 0x{prev_end_rva:x}"
            )
        if span > 0:
            prev_end_rva = max(prev_end_rva, sec.virtual_address + span)
        if (sec.characteristics & IMAGE_SCN_MEM_WRITE) and (sec.characteristics & IMAGE_SCN_MEM_EXECUTE):
            # Genuine NT kernel drivers conventionally mark the discardable INIT section RWX+DISCARDABLE.
            is_discardable_init = (sec.name.upper() == "INIT") and bool(sec.characteristics & IMAGE_SCN_MEM_DISCARDABLE)
            if not is_discardable_init:
                info.writable_exec_sections.append(sec.name)
        if info.entry_point_rva and span > 0:
            if sec.virtual_address <= info.entry_point_rva < sec.virtual_address + span:
                info.entry_point_section = sec.name
                info.entry_point_in_exec_section = bool(
                    sec.characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_CNT_CODE)
                )


def _parse_base_relocations(data: bytes, reloc_rva: int, reloc_sz: int, info: PEInfo) -> None:
    """Parse IMAGE_BASE_RELOCATION blocks and validate relocation entry types and target RVAs."""
    off = _rva_to_offset(reloc_rva, info.sections, info.size_of_headers, len(data))
    if off is None or off + reloc_sz > len(data):
        info.reloc_errors.append(
            f"Base relocation directory (RVA=0x{reloc_rva:x}, size=0x{reloc_sz:x}) could not be mapped within file"
        )
        return

    cur = off
    end = off + reloc_sz
    block_idx = 0
    while cur < end:
        if cur + 8 > end:
            info.reloc_errors.append(f"Truncated relocation block header at offset 0x{cur - off:x}")
            break
        page_rva, blk_sz = struct.unpack_from("<II", data, cur)
        if blk_sz == 0 and page_rva == 0:
            # Trailing zero padding inside directory
            break
        if blk_sz < 8 or (blk_sz & 1) != 0:
            info.reloc_errors.append(
                f"Invalid relocation block #{block_idx} SizeOfBlock={blk_sz} (must be >= 8 and even)"
            )
            break
        if cur + blk_sz > end:
            info.reloc_errors.append(
                f"Relocation block #{block_idx} (SizeOfBlock=0x{blk_sz:x}) extends past directory end"
            )
            break
        count = (blk_sz - 8) // 2
        i = 0
        while i < count:
            raw_entry = struct.unpack_from("<H", data, cur + 8 + i * 2)[0]
            rtype = (raw_entry >> 12) & 0xF
            roff = raw_entry & 0xFFF
            info.reloc_type_counts[rtype] = info.reloc_type_counts.get(rtype, 0) + 1
            if rtype != IMAGE_REL_BASED_ABSOLUTE:
                target_rva = page_rva + roff
                if target_rva >= info.size_of_image:
                    if len(info.reloc_errors) < 10:
                        info.reloc_errors.append(
                            f"Relocation type {rtype} target RVA 0x{target_rva:x} >= SizeOfImage 0x{info.size_of_image:x}"
                        )
            if rtype == IMAGE_REL_BASED_HIGHADJ:
                i += 2  # consumes an extra 16-bit parameter slot
            else:
                i += 1
        cur += blk_sz
        block_idx += 1


def _parse_pdata_exceptions(data: bytes, exc_rva: int, exc_sz: int, info: PEInfo) -> None:
    """Parse AMD64 .pdata (RUNTIME_FUNCTION[]) and validate UNWIND_INFO structures."""
    if exc_sz % 12 != 0:
        info.exception_errors.append(
            f"AMD64 exception directory (.pdata) size 0x{exc_sz:x} ({exc_sz} bytes) is not a multiple of 12"
        )
    off = _rva_to_offset(exc_rva, info.sections, info.size_of_headers, len(data))
    if off is None or off + exc_sz > len(data):
        info.exception_errors.append(
            f"AMD64 exception directory (RVA=0x{exc_rva:x}, size=0x{exc_sz:x}) could not be mapped within file"
        )
        return

    entry_count = exc_sz // 12
    info.exception_entry_count = entry_count
    unwind_vers: set = set()
    prev_begin = -1
    max_errs = 16

    for idx in range(entry_count):
        begin_rva, end_rva, unwind_rva = struct.unpack_from("<III", data, off + idx * 12)
        if begin_rva == 0 and end_rva == 0 and unwind_rva == 0:
            continue
        if begin_rva >= end_rva or end_rva > info.size_of_image:
            if len(info.exception_errors) < max_errs:
                info.exception_errors.append(
                    f".pdata[{idx}] invalid function span [0x{begin_rva:x}, 0x{end_rva:x}) (SizeOfImage=0x{info.size_of_image:x})"
                )
            continue
        if begin_rva < prev_begin:
            if len(info.exception_errors) < max_errs:
                info.exception_errors.append(
                    f".pdata[{idx}] unsorted BeginAddress 0x{begin_rva:x} < previous 0x{prev_begin:x} (x64 binary search requires sorted .pdata)"
                )
        prev_begin = begin_rva

        # Follow RUNTIME_FUNCTION_INDIRECT (bit 0 set -> primary RUNTIME_FUNCTION in .pdata)
        cur_uw = unwind_rva
        hops = 0
        indirect_failed = False
        while cur_uw & 1:
            info.exception_indirect_count += 1
            hops += 1
            if hops > 4:
                if len(info.exception_errors) < max_errs:
                    info.exception_errors.append(f".pdata[{idx}] exceeded indirect RUNTIME_FUNCTION chain limit")
                indirect_failed = True
                break
            prim_rva = cur_uw & ~1
            prim_off = _rva_to_offset(prim_rva, info.sections, info.size_of_headers, len(data))
            if prim_off is None or prim_off + 12 > len(data):
                if len(info.exception_errors) < max_errs:
                    info.exception_errors.append(
                        f".pdata[{idx}] indirect primary RUNTIME_FUNCTION RVA 0x{prim_rva:x} unmapped"
                    )
                indirect_failed = True
                break
            _pb, _pe, cur_uw = struct.unpack_from("<III", data, prim_off)
        if indirect_failed:
            continue

        if cur_uw & 3:
            if len(info.exception_errors) < max_errs:
                info.exception_errors.append(
                    f".pdata[{idx}] UNWIND_INFO RVA 0x{cur_uw:x} is not 4-byte aligned"
                )
            continue
        uoff = _rva_to_offset(cur_uw, info.sections, info.size_of_headers, len(data))
        if uoff is None or uoff + 4 > len(data):
            if len(info.exception_errors) < max_errs:
                info.exception_errors.append(
                    f".pdata[{idx}] UNWIND_INFO RVA 0x{cur_uw:x} unmapped"
                )
            continue

        ver_flags, _prolog_sz, count_codes, _frame_reg_off = struct.unpack_from("<BBBB", data, uoff)
        ver = ver_flags & 0x07
        flags = (ver_flags >> 3) & 0x1F
        unwind_vers.add(ver)

        padded_codes = (count_codes + 1) & ~1
        tail_off = uoff + 4 + padded_codes * 2
        if tail_off > len(data):
            if len(info.exception_errors) < max_errs:
                info.exception_errors.append(
                    f".pdata[{idx}] UNWIND_INFO at 0x{cur_uw:x} codes ({count_codes}) extend past EOF"
                )
            continue

        has_handler = bool(flags & (UNW_FLAG_EHANDLER | UNW_FLAG_UHANDLER))
        has_chain = bool(flags & UNW_FLAG_CHAININFO)
        if has_handler and has_chain:
            if len(info.exception_errors) < max_errs:
                info.exception_errors.append(
                    f".pdata[{idx}] UNWIND_INFO at 0x{cur_uw:x} sets both CHAININFO and EHANDLER/UHANDLER"
                )
        elif has_handler:
            if tail_off + 4 > len(data):
                if len(info.exception_errors) < max_errs:
                    info.exception_errors.append(
                        f".pdata[{idx}] UNWIND_INFO at 0x{cur_uw:x} missing ExceptionHandler RVA"
                    )
            else:
                handler_rva = struct.unpack_from("<I", data, tail_off)[0]
                if handler_rva == 0 or handler_rva >= info.size_of_image:
                    if len(info.exception_errors) < max_errs:
                        info.exception_errors.append(
                            f".pdata[{idx}] UNWIND_INFO ExceptionHandler RVA 0x{handler_rva:x} outside image"
                        )
        elif has_chain:
            if tail_off + 12 > len(data):
                if len(info.exception_errors) < max_errs:
                    info.exception_errors.append(
                        f".pdata[{idx}] UNWIND_INFO at 0x{cur_uw:x} truncated chained RUNTIME_FUNCTION"
                    )

    info.exception_unwind_versions = sorted(unwind_vers)


def _parse_exports(data: bytes, exp_rva: int, exp_sz: int, info: PEInfo) -> None:
    off = _rva_to_offset(exp_rva, info.sections, info.size_of_headers, len(data))
    if off is None or off + 40 > len(data):
        info.parse_errors.append("Export directory RVA could not be mapped")
        return

    (
        _chars,
        _ts,
        _maj,
        _min,
        name_rva,
        ordinal_base,
        num_functions,
        num_names,
        addr_funcs_rva,
        addr_names_rva,
        addr_ords_rva,
    ) = struct.unpack_from("<IIHHIIIIIII", data, off)

    if name_rva:
        name_off = _rva_to_offset(name_rva, info.sections, info.size_of_headers, len(data))
        if name_off is not None:
            info.export_dll_name = _read_c_string(data, name_off)

    if num_functions > 131072 or num_names > 131072:
        info.parse_errors.append(f"Suspicious export table counts (funcs={num_functions}, names={num_names})")
        return

    funcs_off = _rva_to_offset(addr_funcs_rva, info.sections, info.size_of_headers, len(data)) if num_functions else None
    if num_functions and (funcs_off is None or funcs_off + num_functions * 4 > len(data)):
        info.parse_errors.append("Export AddressOfFunctions table out of bounds")
        return

    # Map function index -> PEExportEntry (skip unused RVA==0 slots)
    idx_to_entry: Dict[int, PEExportEntry] = {}
    for i in range(num_functions):
        func_rva = struct.unpack_from("<I", data, funcs_off + i * 4)[0]
        if func_rva == 0:
            continue
        ordinal = ordinal_base + i
        fwd_str = None
        fwd_mod = None
        fwd_has_ext = False
        fwd_sym = None
        fwd_ord = None
        if exp_rva <= func_rva < exp_rva + exp_sz:
            fwd_off = _rva_to_offset(func_rva, info.sections, info.size_of_headers, len(data))
            if fwd_off is not None:
                fwd_str = _read_c_string(data, fwd_off)
                if fwd_str:
                    fwd_mod, fwd_has_ext, fwd_sym, fwd_ord = parse_forwarder_string(fwd_str)
        entry = PEExportEntry(
            ordinal=ordinal,
            name=None,
            rva=func_rva,
            forwarder=fwd_str,
            forwarder_module=fwd_mod,
            forwarder_has_ext=fwd_has_ext,
            forwarder_symbol=fwd_sym,
            forwarder_ordinal=fwd_ord,
        )
        idx_to_entry[i] = entry
        info.exports_by_ordinal[ordinal] = entry

    if num_names:
        names_off = _rva_to_offset(addr_names_rva, info.sections, info.size_of_headers, len(data))
        ords_off = _rva_to_offset(addr_ords_rva, info.sections, info.size_of_headers, len(data))
        if (
            names_off is None
            or ords_off is None
            or names_off + num_names * 4 > len(data)
            or ords_off + num_names * 2 > len(data)
        ):
            info.parse_errors.append("Export name/ordinal tables out of bounds")
            return
        for j in range(num_names):
            sym_rva = struct.unpack_from("<I", data, names_off + j * 4)[0]
            func_idx = struct.unpack_from("<H", data, ords_off + j * 2)[0]
            sym_off = _rva_to_offset(sym_rva, info.sections, info.size_of_headers, len(data))
            if sym_off is None:
                continue
            sym_name = _read_c_string(data, sym_off)
            if not sym_name:
                continue
            entry = idx_to_entry.get(func_idx)
            if entry is None:
                continue
            # Multiple names can alias one ordinal; store distinct PEExportEntry per name while keeping ordinal map.
            if entry.name is None:
                entry.name = sym_name
                named_entry = entry
            else:
                named_entry = dataclasses.replace(entry, name=sym_name)
            info.exports_by_name[sym_name] = named_entry
            info.exports_lower_index.setdefault(sym_name.lower(), []).append(sym_name)


def _read_thunk_list(
    data: bytes,
    table_rva: int,
    raw_mod: str,
    info: PEInfo,
    thunk_size: int,
    ordinal_flag: int,
    is_delay_load: bool,
    va_base: int = 0,
) -> None:
    norm_mod = normalize_module_name(raw_mod)
    off = _rva_to_offset(table_rva, info.sections, info.size_of_headers, len(data))
    if off is None:
        info.parse_errors.append(f"Import thunk table RVA 0x{table_rva:x} for {raw_mod} unmapped")
        return
    fmt = "<I" if thunk_size == 4 else "<Q"
    cursor = off
    limit = 65536
    count = 0
    while cursor + thunk_size <= len(data) and count < limit:
        val = struct.unpack_from(fmt, data, cursor)[0]
        cursor += thunk_size
        count += 1
        if val == 0:
            break
        if val & ordinal_flag:
            info.imports.append(
                PEImportEntry(
                    module=norm_mod,
                    raw_module=raw_mod,
                    name=None,
                    ordinal=int(val & 0xFFFF),
                    hint=None,
                    is_delay_load=is_delay_load,
                )
            )
        else:
            name_rva = val - va_base if va_base and val >= va_base else val
            name_off = _rva_to_offset(int(name_rva), info.sections, info.size_of_headers, len(data))
            if name_off is None or name_off + 3 > len(data):
                info.parse_errors.append(f"Import-by-name RVA 0x{name_rva:x} for {raw_mod} unmapped")
                continue
            hint = struct.unpack_from("<H", data, name_off)[0]
            sym_name = _read_c_string(data, name_off + 2)
            if not sym_name:
                info.parse_errors.append(f"Empty import name at RVA 0x{name_rva:x} for {raw_mod}")
                continue
            info.imports.append(
                PEImportEntry(
                    module=norm_mod,
                    raw_module=raw_mod,
                    name=sym_name,
                    ordinal=None,
                    hint=hint,
                    is_delay_load=is_delay_load,
                )
            )


def _parse_imports(data: bytes, imp_rva: int, info: PEInfo, thunk_size: int, ordinal_flag: int) -> None:
    off = _rva_to_offset(imp_rva, info.sections, info.size_of_headers, len(data))
    if off is None:
        info.parse_errors.append("Import directory RVA could not be mapped")
        return
    cursor = off
    for _ in range(4096):
        if cursor + 20 > len(data):
            break
        orig_first_thunk, _ts, _fwd_chain, name_rva, first_thunk = struct.unpack_from("<IIIII", data, cursor)
        cursor += 20
        if orig_first_thunk == 0 and name_rva == 0 and first_thunk == 0:
            break
        if name_rva == 0:
            continue
        name_off = _rva_to_offset(name_rva, info.sections, info.size_of_headers, len(data))
        if name_off is None:
            info.parse_errors.append(f"Import DLL name RVA 0x{name_rva:x} unmapped")
            continue
        raw_mod = _read_c_string(data, name_off)
        if not raw_mod:
            continue
        thunk_rva = orig_first_thunk if orig_first_thunk != 0 else first_thunk
        if thunk_rva == 0:
            continue
        _read_thunk_list(data, thunk_rva, raw_mod, info, thunk_size, ordinal_flag, is_delay_load=False)


def _parse_delay_imports(data: bytes, del_rva: int, info: PEInfo, thunk_size: int, ordinal_flag: int) -> None:
    off = _rva_to_offset(del_rva, info.sections, info.size_of_headers, len(data))
    if off is None:
        return
    cursor = off
    for _ in range(1024):
        if cursor + 32 > len(data):
            break
        gr_attrs, sz_name, _phmod, _piat, pint, _pbound, _punload, _ts = struct.unpack_from("<IIIIIIII", data, cursor)
        cursor += 32
        if gr_attrs == 0 and sz_name == 0 and pint == 0:
            break
        if sz_name == 0 or pint == 0:
            continue
        is_rva = (gr_attrs & 1) != 0
        va_base = 0 if is_rva else info.image_base
        name_rva = sz_name if is_rva else (sz_name - info.image_base)
        int_rva = pint if is_rva else (pint - info.image_base)
        if name_rva < 0 or int_rva < 0:
            continue
        name_off = _rva_to_offset(name_rva, info.sections, info.size_of_headers, len(data))
        if name_off is None:
            continue
        raw_mod = _read_c_string(data, name_off)
        if not raw_mod:
            continue
        _read_thunk_list(data, int_rva, raw_mod, info, thunk_size, ordinal_flag, is_delay_load=True, va_base=va_base)


def parse_pe_file(
    path: pathlib.Path,
    parse_imports: bool = True,
    parse_exports: bool = True,
    parse_version: bool = True,
    parse_abi: bool = True,
) -> PEInfo:
    data = path.read_bytes()
    return parse_pe_bytes(
        data,
        path_label=str(path),
        parse_imports=parse_imports,
        parse_exports=parse_exports,
        parse_version=parse_version,
        parse_abi=parse_abi,
    )


def _is_power_of_two(n: int) -> bool:
    return n > 0 and (n & (n - 1)) == 0


def check_pe_compatibility(pe: PEInfo, target_os: str, role_ext: Optional[str] = None) -> List[PECheckFinding]:
    """Validate PE machine, format, versions, checksum, relocs, and NT5 x86 or AMD64 loader/ABI rules."""
    findings: List[PECheckFinding] = []
    if target_os not in TARGET_OS_LIMITS:
        raise ValueError(f"Unsupported target_os: {target_os!r}")
    arch = TARGET_OS_ARCH[target_os]
    max_ver = TARGET_OS_LIMITS[target_os]
    max_ver_str = f"{max_ver[0]}.{max_ver[1]}"

    if not pe.valid_pe:
        findings.append(
            PECheckFinding(
                "error",
                "INVALID_PE",
                f"Not a valid PE image: {'; '.join(pe.parse_errors) or 'parse failure'}",
            )
        )
        return findings

    for err in pe.parse_errors:
        findings.append(PECheckFinding("error", "PE_PARSE_ERROR", err))

    if arch == "amd64":
        return _check_pe_compatibility_amd64(pe, target_os, max_ver, max_ver_str, role_ext, findings)

    # Machine & PE32 format checks (NT 5.0 / 5.1 x86)
    if pe.machine != IMAGE_FILE_MACHINE_I386:
        findings.append(
            PECheckFinding(
                "error",
                "UNSUPPORTED_MACHINE",
                f"Machine is {pe.machine_name} (0x{pe.machine:04x}); NT5 x86 requires I386 (0x014c)",
            )
        )
    if not pe.is_pe32:
        findings.append(
            PECheckFinding(
                "error",
                "NOT_PE32",
                f"OptionalHeader magic is 0x{pe.magic:04x}; NT5 x86 requires PE32 (0x010b)",
            )
        )
    if not (pe.characteristics & IMAGE_FILE_EXECUTABLE_IMAGE):
        findings.append(
            PECheckFinding(
                "error",
                "NOT_EXECUTABLE_IMAGE",
                "COFF IMAGE_FILE_EXECUTABLE_IMAGE (0x0002) characteristic is not set",
            )
        )
    if pe.is_pe32 and not (pe.characteristics & IMAGE_FILE_32BIT_MACHINE):
        findings.append(
            PECheckFinding(
                "warning",
                "MISSING_32BIT_FLAG",
                "COFF IMAGE_FILE_32BIT_MACHINE (0x0100) is not set on PE32 binary",
            )
        )

    # Version checks (critical for Win2000 5.0 vs WinXP 5.1)
    if pe.subsystem_version > max_ver:
        findings.append(
            PECheckFinding(
                "error",
                "SUBSYSTEM_VERSION_TOO_HIGH",
                (
                    f"SubsystemVersion {pe.subsystem_version[0]}.{pe.subsystem_version[1]} exceeds "
                    f"{target_os} maximum {max_ver_str}; NT loader rejects binaries with newer subsystem versions"
                ),
            )
        )
    if pe.os_version > max_ver:
        findings.append(
            PECheckFinding(
                "error",
                "OS_VERSION_TOO_HIGH",
                (
                    f"OperatingSystemVersion {pe.os_version[0]}.{pe.os_version[1]} exceeds "
                    f"{target_os} maximum {max_ver_str}"
                ),
            )
        )
    if pe.subsystem in (IMAGE_SUBSYSTEM_WINDOWS_GUI, IMAGE_SUBSYSTEM_WINDOWS_CUI) and pe.subsystem_version < (3, 10):
        findings.append(
            PECheckFinding(
                "error",
                "SUBSYSTEM_VERSION_TOO_LOW",
                (
                    f"Win32 SubsystemVersion {pe.subsystem_version[0]}.{pe.subsystem_version[1]} "
                    "is below NT minimum 3.10"
                ),
            )
        )

    # Vanilla Win2000/XP do not ship .NET CLR
    if pe.has_clr:
        findings.append(
            PECheckFinding(
                "error",
                "CLR_NOT_INBOX",
                "Image contains a CLR/.NET COM descriptor; vanilla Windows 2000 SP4 and XP SP3 do not include .NET",
            )
        )

    ext = (role_ext or pathlib.Path(pe.path).suffix).upper()
    if ext == ".SYS":
        if pe.subsystem != IMAGE_SUBSYSTEM_NATIVE:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_NOT_NATIVE_SUBSYSTEM",
                    f"Kernel driver (.SYS) has Subsystem={pe.subsystem_name} ({pe.subsystem}); expected NATIVE (1)",
                )
            )
        if pe.stored_checksum == 0:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_ZERO_CHECKSUM",
                    "Kernel driver (.SYS) PE CheckSum is 0; NT5 MmLoadSystemImage requires a valid checksum",
                )
            )
        elif not pe.checksum_valid:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_BAD_CHECKSUM",
                    (
                        f"Kernel driver (.SYS) PE CheckSum mismatch: stored 0x{pe.stored_checksum:08x}, "
                        f"computed 0x{pe.computed_checksum:08x}"
                    ),
                )
            )
        if (pe.characteristics & IMAGE_FILE_RELOCS_STRIPPED) or not pe.has_relocs:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_MISSING_RELOCS",
                    "Kernel driver (.SYS) has RELOCS_STRIPPED or empty Base Relocation directory; kernel images must be relocatable",
                )
            )
        imported_mods = sorted({imp.module for imp in pe.imports})
        bad_um = [m for m in imported_mods if m in KNOWN_USERMODE_DLLS]
        if bad_um:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_IMPORTS_USERMODE_DLL",
                    f"Kernel driver (.SYS) imports user-mode module(s): {', '.join(bad_um)}",
                )
            )
        if pe.dll_characteristics & IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY:
            findings.append(
                PECheckFinding(
                    "warning",
                    "SYS_FORCE_INTEGRITY",
                    "IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY is Vista+ and unnecessary on NT5",
                )
            )
    elif ext == ".EXE":
        if pe.characteristics & IMAGE_FILE_DLL:
            findings.append(
                PECheckFinding(
                    "error",
                    "EXE_HAS_DLL_FLAG",
                    "Executable (.EXE) has IMAGE_FILE_DLL (0x2000) characteristic set",
                )
            )
        if pe.subsystem not in (IMAGE_SUBSYSTEM_NATIVE, IMAGE_SUBSYSTEM_WINDOWS_GUI, IMAGE_SUBSYSTEM_WINDOWS_CUI):
            findings.append(
                PECheckFinding(
                    "error",
                    "EXE_UNSUPPORTED_SUBSYSTEM",
                    f"Executable (.EXE) uses Subsystem={pe.subsystem_name} ({pe.subsystem}), not NATIVE/GUI/CUI",
                )
            )
        if pe.subsystem == IMAGE_SUBSYSTEM_NATIVE:
            non_ntdll = sorted({imp.module for imp in pe.imports if imp.module != "NTDLL.DLL"})
            if non_ntdll:
                findings.append(
                    PECheckFinding(
                        "error",
                        "NATIVE_EXE_NON_NTDLL_IMPORT",
                        f"Native-subsystem executable imports non-NTDLL module(s): {', '.join(non_ntdll)}",
                    )
                )
        if pe.stored_checksum != 0 and not pe.checksum_valid:
            findings.append(
                PECheckFinding(
                    "warning",
                    "EXE_BAD_CHECKSUM",
                    f"Non-zero PE CheckSum mismatch: stored 0x{pe.stored_checksum:08x}, computed 0x{pe.computed_checksum:08x}",
                )
            )
    elif ext == ".DLL":
        if not (pe.characteristics & IMAGE_FILE_DLL):
            findings.append(
                PECheckFinding(
                    "error",
                    "DLL_MISSING_FLAG",
                    "DLL lacks IMAGE_FILE_DLL (0x2000) characteristic",
                )
            )
        if pe.characteristics & IMAGE_FILE_RELOCS_STRIPPED:
            findings.append(
                PECheckFinding(
                    "warning",
                    "DLL_RELOCS_STRIPPED",
                    "DLL has IMAGE_FILE_RELOCS_STRIPPED; address collisions will prevent loading",
                )
            )
        if pe.has_tls:
            findings.append(
                PECheckFinding(
                    "warning",
                    "DLL_IMPLICIT_TLS",
                    "DLL contains an implicit TLS directory; NT5 LoadLibrary does not reliably allocate implicit TLS slots",
                )
            )
        if pe.stored_checksum != 0 and not pe.checksum_valid:
            findings.append(
                PECheckFinding(
                    "warning",
                    "DLL_BAD_CHECKSUM",
                    f"Non-zero PE CheckSum mismatch: stored 0x{pe.stored_checksum:08x}, computed 0x{pe.computed_checksum:08x}",
                )
            )

    if pe.dll_characteristics & IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE:
        findings.append(
            PECheckFinding(
                "info",
                "DYNAMIC_BASE_IGNORED_NT5",
                "IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE (ASLR) is ignored by NT5 (Vista+)",
            )
        )
    if target_os == "win2000" and (pe.dll_characteristics & IMAGE_DLLCHARACTERISTICS_NX_COMPAT):
        findings.append(
            PECheckFinding(
                "info",
                "NX_COMPAT_IGNORED_W2K",
                "IMAGE_DLLCHARACTERISTICS_NX_COMPAT is ignored on Windows 2000 (XP SP2+)",
            )
        )

    return findings


def _check_pe_compatibility_amd64(
    pe: PEInfo,
    target_os: str,
    max_ver: Tuple[int, int],
    max_ver_str: str,
    role_ext: Optional[str],
    findings: List[PECheckFinding],
) -> List[PECheckFinding]:
    """Validate PE32+ / AMD64 NT 5.2 (Windows XP Professional x64 SP2) loader and ABI rules."""
    # Machine & PE32+ container checks
    if pe.machine != IMAGE_FILE_MACHINE_AMD64:
        findings.append(
            PECheckFinding(
                "error",
                "UNSUPPORTED_MACHINE",
                f"Machine is {pe.machine_name} (0x{pe.machine:04x}); NT 5.2 x64 requires AMD64 (0x8664)",
            )
        )
    if not pe.is_pe32_plus:
        findings.append(
            PECheckFinding(
                "error",
                "NOT_PE32_PLUS",
                f"OptionalHeader magic is 0x{pe.magic:04x}; NT 5.2 x64 requires PE32+ (0x020b)",
            )
        )
    if not (pe.characteristics & IMAGE_FILE_EXECUTABLE_IMAGE):
        findings.append(
            PECheckFinding(
                "error",
                "NOT_EXECUTABLE_IMAGE",
                "COFF IMAGE_FILE_EXECUTABLE_IMAGE (0x0002) characteristic is not set",
            )
        )
    if pe.characteristics & IMAGE_FILE_32BIT_MACHINE:
        findings.append(
            PECheckFinding(
                "error",
                "UNEXPECTED_32BIT_FLAG",
                "COFF IMAGE_FILE_32BIT_MACHINE (0x0100) must not be set on an AMD64 PE32+ image",
            )
        )
    if not (pe.characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE):
        findings.append(
            PECheckFinding(
                "warning",
                "MISSING_LARGE_ADDRESS_AWARE",
                "COFF IMAGE_FILE_LARGE_ADDRESS_AWARE (0x0020) is unset; genuine AMD64 NT 5.2 images set it",
            )
        )

    # NT 5.2 OS & Subsystem version checks
    if pe.subsystem_version > max_ver:
        findings.append(
            PECheckFinding(
                "error",
                "SUBSYSTEM_VERSION_TOO_HIGH",
                (
                    f"SubsystemVersion {pe.subsystem_version[0]}.{pe.subsystem_version[1]} exceeds "
                    f"{target_os} maximum {max_ver_str}; NT 5.2 loader rejects Vista+ (6.0+) subsystem versions"
                ),
            )
        )
    if pe.os_version > max_ver:
        findings.append(
            PECheckFinding(
                "error",
                "OS_VERSION_TOO_HIGH",
                (
                    f"OperatingSystemVersion {pe.os_version[0]}.{pe.os_version[1]} exceeds "
                    f"{target_os} maximum {max_ver_str}"
                ),
            )
        )
    if pe.subsystem in (IMAGE_SUBSYSTEM_WINDOWS_GUI, IMAGE_SUBSYSTEM_WINDOWS_CUI):
        if pe.subsystem_version < (4, 0):
            findings.append(
                PECheckFinding(
                    "error",
                    "SUBSYSTEM_VERSION_TOO_LOW",
                    (
                        f"AMD64 Win32 SubsystemVersion {pe.subsystem_version[0]}.{pe.subsystem_version[1]} "
                        "is below minimum 4.0"
                    ),
                )
            )
        elif pe.subsystem_version < (5, 2):
            findings.append(
                PECheckFinding(
                    "info",
                    "SUBSYSTEM_VERSION_PRE_52",
                    (
                        f"SubsystemVersion is {pe.subsystem_version[0]}.{pe.subsystem_version[1]}; "
                        "native XP x64 SP2 binaries typically use 5.2"
                    ),
                )
            )

    # Image alignment & section layout integrity
    if pe.size_of_headers == 0 or pe.size_of_headers >= pe.size_of_image:
        findings.append(
            PECheckFinding(
                "error",
                "INVALID_IMAGE_LAYOUT",
                f"Invalid SizeOfHeaders (0x{pe.size_of_headers:x}) vs SizeOfImage (0x{pe.size_of_image:x})",
            )
        )
    if not _is_power_of_two(pe.file_alignment) or pe.file_alignment < 0x20 or pe.file_alignment > 0x10000:
        findings.append(
            PECheckFinding(
                "error",
                "INVALID_ALIGNMENT",
                f"FileAlignment 0x{pe.file_alignment:x} is not a valid power of two in [0x20, 0x10000]",
            )
        )
    elif not _is_power_of_two(pe.section_alignment) or pe.section_alignment < pe.file_alignment:
        findings.append(
            PECheckFinding(
                "error",
                "INVALID_ALIGNMENT",
                f"SectionAlignment 0x{pe.section_alignment:x} invalid relative to FileAlignment 0x{pe.file_alignment:x}",
            )
        )
    for lerr in pe.section_layout_errors:
        findings.append(PECheckFinding("error", "INVALID_SECTION_BOUNDS", lerr))

    # Vanilla XP x64 SP2 does not ship .NET CLR
    if pe.has_clr:
        findings.append(
            PECheckFinding(
                "error",
                "CLR_NOT_INBOX",
                "Image contains a CLR/.NET COM descriptor; vanilla Windows XP x64 SP2 does not include .NET",
            )
        )

    # Check for x86-decorated import names (@Foo@8 / _Foo@8) — never valid on AMD64 ABI
    x86_deco_imports = sorted({
        f"{imp.module}!{imp.name}"
        for imp in pe.imports
        if imp.name is not None and X86_DECORATED_SYMBOL_RE.match(imp.name)
    })
    if x86_deco_imports:
        findings.append(
            PECheckFinding(
                "error",
                "AMD64_X86_DECORATED_IMPORT",
                f"AMD64 PE32+ image imports x86-decorated (__stdcall/__fastcall) symbol(s): {', '.join(x86_deco_imports[:8])}",
            )
        )

    # Base relocation table structural integrity
    for rerr in pe.reloc_errors:
        findings.append(PECheckFinding("error", "AMD64_MALFORMED_RELOCS", rerr))

    # AMD64 .pdata / UNWIND_INFO ABI verification
    for eerr in pe.exception_errors:
        findings.append(PECheckFinding("error", "AMD64_MALFORMED_PDATA", eerr))
    bad_uw_vers = [v for v in pe.exception_unwind_versions if v != 1]
    if bad_uw_vers:
        findings.append(
            PECheckFinding(
                "error",
                "AMD64_UNSUPPORTED_UNWIND_VERSION",
                (
                    f"AMD64 UNWIND_INFO version(s) {bad_uw_vers} unsupported on NT 5.2; "
                    "Windows XP x64 SP2 requires UNWIND_INFO version 1 (version 2 is Windows 8+)"
                ),
            )
        )

    ext = (role_ext or pathlib.Path(pe.path).suffix).upper()
    is_kernel_mode = (ext == ".SYS") or (ext == ".DLL" and pe.subsystem == IMAGE_SUBSYSTEM_NATIVE)
    imported_syms = {imp.name for imp in pe.imports if imp.name is not None}
    seh_syms = sorted(imported_syms & X64_SEH_REQUIRED_SYMBOLS)

    if not pe.has_exception_dir:
        if seh_syms:
            findings.append(
                PECheckFinding(
                    "error",
                    "AMD64_MISSING_PDATA_FOR_SEH",
                    (
                        f"AMD64 image imports SEH/unwind-dependent API(s) ({', '.join(seh_syms)}) "
                        "but has no .pdata exception directory; x64 exception handling will fail"
                    ),
                )
            )
        elif pe.entry_point_rva != 0:
            findings.append(
                PECheckFinding(
                    "warning",
                    "AMD64_MISSING_PDATA",
                    "AMD64 image has no .pdata exception/unwind directory; stack unwinding and SEH require .pdata on x64",
                )
            )

    if pe.writable_exec_sections:
        findings.append(
            PECheckFinding(
                "warning",
                "AMD64_WX_SECTION",
                f"Section(s) marked both WRITABLE and EXECUTABLE (W+X): {', '.join(pe.writable_exec_sections)}",
            )
        )

    if is_kernel_mode:
        if ext == ".SYS" and pe.subsystem != IMAGE_SUBSYSTEM_NATIVE:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_NOT_NATIVE_SUBSYSTEM",
                    f"Kernel driver (.SYS) has Subsystem={pe.subsystem_name} ({pe.subsystem}); expected NATIVE (1)",
                )
            )
        if ext == ".DLL" and not (pe.characteristics & IMAGE_FILE_DLL):
            findings.append(
                PECheckFinding(
                    "error",
                    "DLL_MISSING_FLAG",
                    "Kernel-mode NATIVE .DLL lacks IMAGE_FILE_DLL (0x2000) characteristic",
                )
            )
        if pe.stored_checksum == 0:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_ZERO_CHECKSUM",
                    "Kernel image PE CheckSum is 0; NT 5.2 MmLoadSystemImage requires a valid non-zero checksum",
                )
            )
        elif not pe.checksum_valid:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_BAD_CHECKSUM",
                    (
                        f"Kernel image PE CheckSum mismatch: stored 0x{pe.stored_checksum:08x}, "
                        f"computed 0x{pe.computed_checksum:08x}"
                    ),
                )
            )
        if pe.characteristics & IMAGE_FILE_RELOCS_STRIPPED:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_RELOCS_STRIPPED",
                    "Kernel image has IMAGE_FILE_RELOCS_STRIPPED (0x0001); kernel drivers must remain relocatable",
                )
            )
        elif not pe.has_relocs:
            findings.append(
                PECheckFinding(
                    "info",
                    "AMD64_NO_RELOC_ENTRIES",
                    "Kernel image has empty .reloc directory with RELOCS_STRIPPED clear (valid for pure RIP-relative AMD64 drivers)",
                )
            )
        # Validate PE32+ kernel relocation types: kernel modules load above 4 GB (0xFFFFF800...),
        # so 32-bit HIGHLOW/HIGH/LOW relocations truncate 64-bit kernel virtual addresses!
        bad_32_relocs = [
            f"{RELOC_TYPE_NAMES.get(t, str(t))}({cnt})"
            for t, cnt in sorted(pe.reloc_type_counts.items())
            if t in (IMAGE_REL_BASED_HIGH, IMAGE_REL_BASED_LOW, IMAGE_REL_BASED_HIGHLOW, IMAGE_REL_BASED_HIGHADJ)
        ]
        if bad_32_relocs:
            findings.append(
                PECheckFinding(
                    "error",
                    "AMD64_KERNEL_32BIT_RELOC",
                    (
                        f"AMD64 kernel image contains 32-bit base relocation(s) {', '.join(bad_32_relocs)}; "
                        "NT 5.2 x64 loads kernel drivers above 4 GB where only DIR64 (10) / ABSOLUTE (0) relocations are valid"
                    ),
                )
            )
        other_bad_relocs = [
            f"{RELOC_TYPE_NAMES.get(t, f'TYPE_{t}')}({cnt})"
            for t, cnt in sorted(pe.reloc_type_counts.items())
            if t not in (
                IMAGE_REL_BASED_ABSOLUTE,
                IMAGE_REL_BASED_DIR64,
                IMAGE_REL_BASED_HIGH,
                IMAGE_REL_BASED_LOW,
                IMAGE_REL_BASED_HIGHLOW,
                IMAGE_REL_BASED_HIGHADJ,
            )
        ]
        if other_bad_relocs:
            findings.append(
                PECheckFinding(
                    "error",
                    "AMD64_UNSUPPORTED_RELOC_TYPE",
                    f"AMD64 kernel image contains non-AMD64 base relocation type(s): {', '.join(other_bad_relocs)}",
                )
            )
        if pe.has_delay_imports:
            findings.append(
                PECheckFinding(
                    "error",
                    "KERNEL_DELAY_IMPORT_UNSUPPORTED",
                    "Kernel image contains a delay-load import directory; NT kernel loader does not support delay-load imports",
                )
            )
        if pe.has_tls:
            findings.append(
                PECheckFinding(
                    "error",
                    "KERNEL_TLS_UNSUPPORTED",
                    "Kernel image contains a static TLS directory; NT kernel loader does not support TLS in drivers",
                )
            )
        if pe.entry_point_rva == 0:
            findings.append(
                PECheckFinding(
                    "error",
                    "KERNEL_MISSING_ENTRYPOINT",
                    "Kernel driver has AddressOfEntryPoint == 0; DriverEntry / DrvEnableDriver entry point is required",
                )
            )
        elif not pe.entry_point_in_exec_section:
            findings.append(
                PECheckFinding(
                    "error",
                    "ENTRYPOINT_NOT_EXECUTABLE",
                    f"EntryPoint RVA 0x{pe.entry_point_rva:x} does not map into an executable section (section={pe.entry_point_section!r})",
                )
            )
        if (pe.image_base & 0xFFF) != 0:
            findings.append(
                PECheckFinding(
                    "error",
                    "INVALID_IMAGE_BASE_ALIGNMENT",
                    f"Kernel ImageBase 0x{pe.image_base:016x} is not 4 KB page-aligned",
                )
            )
        imported_mods = sorted({imp.module for imp in pe.imports})
        bad_um = [m for m in imported_mods if m in KNOWN_USERMODE_DLLS]
        if bad_um:
            findings.append(
                PECheckFinding(
                    "error",
                    "SYS_IMPORTS_USERMODE_DLL",
                    f"Kernel driver imports user-mode module(s): {', '.join(bad_um)}",
                )
            )
        if pe.dll_characteristics & IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY:
            findings.append(
                PECheckFinding(
                    "warning",
                    "SYS_FORCE_INTEGRITY",
                    "IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY is Vista+ KMCS and unnecessary on XP x64 SP2",
                )
            )
    elif ext == ".EXE":
        if pe.characteristics & IMAGE_FILE_DLL:
            findings.append(
                PECheckFinding(
                    "error",
                    "EXE_HAS_DLL_FLAG",
                    "Executable (.EXE) has IMAGE_FILE_DLL (0x2000) characteristic set",
                )
            )
        if pe.subsystem not in (IMAGE_SUBSYSTEM_NATIVE, IMAGE_SUBSYSTEM_WINDOWS_GUI, IMAGE_SUBSYSTEM_WINDOWS_CUI):
            findings.append(
                PECheckFinding(
                    "error",
                    "EXE_UNSUPPORTED_SUBSYSTEM",
                    f"Executable (.EXE) uses Subsystem={pe.subsystem_name} ({pe.subsystem}), not NATIVE/GUI/CUI",
                )
            )
        if pe.subsystem == IMAGE_SUBSYSTEM_NATIVE:
            non_ntdll = sorted({imp.module for imp in pe.imports if imp.module != "NTDLL.DLL"})
            if non_ntdll:
                findings.append(
                    PECheckFinding(
                        "error",
                        "NATIVE_EXE_NON_NTDLL_IMPORT",
                        f"Native-subsystem executable imports non-NTDLL module(s): {', '.join(non_ntdll)}",
                    )
                )
        if (pe.image_base & 0xFFFF) != 0 or pe.image_base >= XP_X64_MAX_USER_VA:
            findings.append(
                PECheckFinding(
                    "error",
                    "AMD64_INVALID_USER_IMAGEBASE",
                    f"User-mode .EXE ImageBase 0x{pe.image_base:016x} is not 64 KB aligned within XP x64 8 TB user VA space",
                )
            )
        if pe.entry_point_rva != 0 and not pe.entry_point_in_exec_section:
            findings.append(
                PECheckFinding(
                    "error",
                    "ENTRYPOINT_NOT_EXECUTABLE",
                    f"EntryPoint RVA 0x{pe.entry_point_rva:x} does not map into an executable section (section={pe.entry_point_section!r})",
                )
            )
        if pe.stored_checksum != 0 and not pe.checksum_valid:
            findings.append(
                PECheckFinding(
                    "warning",
                    "EXE_BAD_CHECKSUM",
                    f"Non-zero PE CheckSum mismatch: stored 0x{pe.stored_checksum:08x}, computed 0x{pe.computed_checksum:08x}",
                )
            )
    elif ext == ".DLL":
        if not (pe.characteristics & IMAGE_FILE_DLL):
            findings.append(
                PECheckFinding(
                    "error",
                    "DLL_MISSING_FLAG",
                    "DLL lacks IMAGE_FILE_DLL (0x2000) characteristic",
                )
            )
        if (pe.image_base & 0xFFFF) != 0 or pe.image_base >= XP_X64_MAX_USER_VA:
            findings.append(
                PECheckFinding(
                    "error",
                    "AMD64_INVALID_USER_IMAGEBASE",
                    f"User-mode .DLL ImageBase 0x{pe.image_base:016x} is not 64 KB aligned within XP x64 8 TB user VA space",
                )
            )
        if pe.characteristics & IMAGE_FILE_RELOCS_STRIPPED:
            findings.append(
                PECheckFinding(
                    "warning",
                    "DLL_RELOCS_STRIPPED",
                    "DLL has IMAGE_FILE_RELOCS_STRIPPED; address collisions will prevent loading",
                )
            )
        if pe.image_base >= 0x100000000 and pe.reloc_type_counts.get(IMAGE_REL_BASED_HIGHLOW, 0) > 0:
            findings.append(
                PECheckFinding(
                    "warning",
                    "AMD64_HIGHLOW_ABOVE_4GB",
                    "AMD64 DLL with ImageBase >= 4 GB contains 32-bit HIGHLOW relocations",
                )
            )
        if pe.has_tls:
            findings.append(
                PECheckFinding(
                    "warning",
                    "DLL_IMPLICIT_TLS",
                    "DLL contains an implicit TLS directory; NT5 LoadLibrary does not reliably allocate implicit TLS slots",
                )
            )
        if pe.stored_checksum != 0 and not pe.checksum_valid:
            findings.append(
                PECheckFinding(
                    "warning",
                    "DLL_BAD_CHECKSUM",
                    f"Non-zero PE CheckSum mismatch: stored 0x{pe.stored_checksum:08x}, computed 0x{pe.computed_checksum:08x}",
                )
            )

    if pe.dll_characteristics & IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE:
        findings.append(
            PECheckFinding(
                "info",
                "DYNAMIC_BASE_IGNORED_NT5",
                "IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE (ASLR) is ignored by NT 5.2 (Vista+)",
            )
        )

    return findings
