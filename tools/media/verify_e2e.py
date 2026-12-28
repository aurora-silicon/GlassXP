#!/usr/bin/env python3
"""Repeatable end-to-end verification suite for GlassXP NT5 (i386 & AMD64) media audits.

Synthesizes spec-compliant ISO9660 Windows 2000 Pro SP4 (x86), Windows XP Pro SP3 (x86),
and Windows XP Pro x64 SP2 (AMD64) images (with real PE32/PE32+ exports, forwarded/ordinal
exports, VS_FIXEDFILEINFO, multi-variant kernel/HALs, .pdata/UNWIND_INFO, DIR64/HIGHLOW
relocations, MSZIP single-file and multi-file CABs, SZDD files, TXTSETUP.SIF, UTF-16LE/CP1252
network & storage INFs, and decoy sensitive files) and executes both `nt5_media_audit.py`
and `audit_x64.py` end-to-end across available ISO/CAB backends.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from typing import Dict, List, Optional, Sequence, Tuple

sys.dont_write_bytecode = True
SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from iso_media import WhitelistViolationError, WhitelistedNT5Media
from pe_audit import (
    IMAGE_FILE_32BIT_MACHINE,
    IMAGE_FILE_DLL,
    IMAGE_FILE_EXECUTABLE_IMAGE,
    IMAGE_FILE_LARGE_ADDRESS_AWARE,
    IMAGE_FILE_MACHINE_AMD64,
    IMAGE_FILE_MACHINE_I386,
    IMAGE_FILE_RELOCS_STRIPPED,
    IMAGE_REL_BASED_DIR64,
    IMAGE_REL_BASED_HIGHLOW,
    IMAGE_SUBSYSTEM_NATIVE,
    IMAGE_SUBSYSTEM_WINDOWS_CUI,
    compute_pe_checksum,
)


def align_up(val: int, align: int) -> int:
    return (val + align - 1) & ~(align - 1)


def make_mszip_cab(files: Sequence[Tuple[str, bytes]]) -> bytes:
    """Create a valid Microsoft Cabinet (MSCF) archive using MSZIP (CK + raw deflate)."""
    # Concatenate uncompressed payload in one folder (fine for synthetic payloads <= 32 KB total)
    stream = bytearray()
    offsets: List[Tuple[str, int, int]] = []
    for name, payload in files:
        offsets.append((name, len(stream), len(payload)))
        stream.extend(payload)

    blocks: List[Tuple[bytes, int]] = []
    pos = 0
    while pos < len(stream) or (len(stream) == 0 and not blocks):
        chunk = bytes(stream[pos : pos + 32768])
        pos += len(chunk)
        comp = zlib.compressobj(level=6, method=zlib.DEFLATED, wbits=-15)
        deflated = comp.compress(chunk) + comp.flush()
        blocks.append((b"CK" + deflated, len(chunk)))

    cffiles = bytearray()
    for name, uoff, sz in offsets:
        cffiles.extend(struct.pack("<IIHHHH", sz, uoff, 0, 0x3021, 0x0000, 0x20))
        cffiles.extend(name.encode("ascii") + b"\x00")

    coff_files = 36 + 8  # CFHEADER + 1 CFFOLDER
    coff_data = coff_files + len(cffiles)

    cfdatas = bytearray()
    for blk_data, cb_uncomp in blocks:
        cfdatas.extend(struct.pack("<IHH", 0, len(blk_data), cb_uncomp))
        cfdatas.extend(blk_data)

    cb_cabinet = coff_data + len(cfdatas)
    cfheader = struct.pack(
        "<4sIIIIIBBHHHHH",
        b"MSCF",
        0,
        cb_cabinet,
        0,
        coff_files,
        0,
        3,
        1,
        1,
        len(files),
        0,
        0,
        0,
    )
    cffolder = struct.pack("<IHH", coff_data, len(blocks), 1)  # typeCompress = 1 (MSZIP)
    return bytes(cfheader + cffolder + cffiles + cfdatas)


def make_szdd(payload: bytes, missing_char: bytes = b"L") -> bytes:
    """Create a valid legacy SZDD compressed payload (literal-encoded LZSS)."""
    out = bytearray(b"SZDD\x88\xf0\x27\x33A" + missing_char[:1])
    out.extend(struct.pack("<I", len(payload)))
    for i in range(0, len(payload), 8):
        chunk = payload[i : i + 8]
        flags = (1 << len(chunk)) - 1
        out.append(flags)
        out.extend(chunk)
    return bytes(out)


def build_version_rsrc_section(
    section_rva: int,
    file_ver: Tuple[int, int, int, int],
    prod_ver: Optional[Tuple[int, int, int, int]] = None,
) -> bytes:
    """Build a minimal valid .rsrc section containing RT_VERSION (16) -> VS_FIXEDFILEINFO."""
    pv = prod_ver or file_ver
    # Layout inside .rsrc:
    # 0x00: Level 1 dir (16 + 8 = 24) -> points to 0x18 (subdir)
    # 0x18: Level 2 dir (16 + 8 = 24) -> points to 0x30 (subdir)
    # 0x30: Level 3 dir (16 + 8 = 24) -> points to 0x48 (data entry)
    # 0x48: IMAGE_RESOURCE_DATA_ENTRY (16) -> points to RVA (section_rva + 0x58)
    # 0x58: VS_VERSIONINFO header + VS_FIXEDFILEINFO
    buf = bytearray()
    # Level 1 (Type = 16 RT_VERSION)
    buf.extend(struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1))
    buf.extend(struct.pack("<II", 16, 0x80000000 | 0x18))
    # Level 2 (ID = 1)
    buf.extend(struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1))
    buf.extend(struct.pack("<II", 1, 0x80000000 | 0x30))
    # Level 3 (Lang = 0x0409)
    buf.extend(struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1))
    buf.extend(struct.pack("<II", 0x0409, 0x48))

    fv_ms = (file_ver[0] << 16) | file_ver[1]
    fv_ls = (file_ver[2] << 16) | file_ver[3]
    pv_ms = (pv[0] << 16) | pv[1]
    pv_ls = (pv[2] << 16) | pv[3]
    key_utf16 = "VS_VERSION_INFO\x00".encode("utf-16le")
    # Header (6 bytes) + key (32 bytes) + 2 bytes pad -> 40 bytes (4-byte aligned)
    pad_len = (4 - ((6 + len(key_utf16)) % 4)) % 4
    ffi = struct.pack(
        "<13I",
        0xFEEF04BD,
        0x00010000,
        fv_ms,
        fv_ls,
        pv_ms,
        pv_ls,
        0x3F,
        0,
        0x40004,
        1,
        0,
        0,
        0,
    )
    ver_blob = struct.pack("<HHH", 6 + len(key_utf16) + pad_len + len(ffi), len(ffi), 0) + key_utf16 + (b"\x00" * pad_len) + ffi
    buf.extend(struct.pack("<IIII", section_rva + 0x58, len(ver_blob), 0, 0))
    buf.extend(ver_blob)
    return bytes(buf)


def build_synthetic_pe(
    *,
    dll_name: str = "SYNTH.DLL",
    machine: int = IMAGE_FILE_MACHINE_I386,
    pe32_plus: bool = False,
    characteristics: int = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE,
    dll_characteristics: int = 0,
    subsystem: int = IMAGE_SUBSYSTEM_WINDOWS_CUI,
    os_version: Tuple[int, int] = (5, 0),
    subsystem_version: Tuple[int, int] = (5, 0),
    file_version: Optional[Tuple[int, int, int, int]] = None,
    exports: Optional[Sequence[Tuple[Optional[str], int, Optional[str]]]] = None,
    # exports items: (name_or_None, ordinal, forwarder_or_None)
    imports: Optional[Dict[str, Sequence[object]]] = None,
    # imports: { "KERNEL32.DLL": ["ExitProcess", 42] }
    delay_imports: Optional[Dict[str, Sequence[object]]] = None,
    include_relocs: bool = True,
    reloc_type: Optional[int] = None,
    include_pdata: bool = False,
    unwind_version: int = 1,
    include_tls: bool = False,
    image_base_override: Optional[int] = None,
    valid_checksum: bool = True,
    force_zero_checksum: bool = False,
) -> bytes:
    """Build a minimal valid PE32 (or PE32+) binary in pure Python."""
    file_align = 0x200
    sec_align = 0x1000
    if image_base_override is not None:
        image_base = image_base_override
    elif pe32_plus:
        if subsystem == IMAGE_SUBSYSTEM_NATIVE:
            image_base = 0x0000000000010000
        elif characteristics & IMAGE_FILE_DLL:
            image_base = 0x0000000180000000
        else:
            image_base = 0x0000000140000000
    else:
        image_base = 0x00400000 if not (characteristics & IMAGE_FILE_DLL) else 0x10000000

    sections_data: List[Tuple[str, int, bytes, int]] = []  # (name, rva, raw_bytes, chars)
    data_dirs: List[Tuple[int, int]] = [(0, 0)] * 16

    next_rva = sec_align

    # 1. .text (minimal stub)
    text_rva = next_rva
    text_bytes = b"\x31\xC0\xC3"  # xor eax, eax; ret
    sections_data.append((".text", text_rva, text_bytes, 0x60000020))
    next_rva += align_up(max(len(text_bytes), 1), sec_align)

    # 2. .rdata (exports + imports + delay imports)
    if exports or imports or delay_imports:
        rdata_rva = next_rva
        rd = bytearray()

        def cur_rva() -> int:
            return rdata_rva + len(rd)

        def align4() -> None:
            while len(rd) % 4:
                rd.append(0)

        # Exports
        if exports:
            exp_start_off = len(rd)
            exp_dir_rva = cur_rva()
            rd.extend(b"\x00" * 40)  # placeholder IMAGE_EXPORT_DIRECTORY

            min_ord = min(o for _, o, _ in exports)
            max_ord = max(o for _, o, _ in exports)
            num_funcs = max_ord - min_ord + 1
            named_items = sorted([(n, o) for n, o, _ in exports if n is not None], key=lambda x: x[0])

            align4()
            dll_name_rva = cur_rva()
            rd.extend(dll_name.encode("ascii") + b"\x00")

            # Forwarder strings (placed INSIDE export directory span!)
            fwd_rvas: Dict[int, int] = {}
            for _n, o, fwd in exports:
                if fwd is not None:
                    fwd_rvas[o] = cur_rva()
                    rd.extend(fwd.encode("ascii") + b"\x00")

            # Export symbol name strings
            sym_name_rvas: List[int] = []
            for n, _o in named_items:
                sym_name_rvas.append(cur_rva())
                rd.extend(n.encode("ascii") + b"\x00")

            align4()
            funcs_rva = cur_rva()
            func_table = [0] * num_funcs
            for _n, o, fwd in exports:
                idx = o - min_ord
                if fwd is not None:
                    func_table[idx] = fwd_rvas[o]
                else:
                    func_table[idx] = text_rva
            for val in func_table:
                rd.extend(struct.pack("<I", val))

            names_rva = cur_rva() if named_items else 0
            for nrva in sym_name_rvas:
                rd.extend(struct.pack("<I", nrva))

            ords_rva = cur_rva() if named_items else 0
            for _n, o in named_items:
                rd.extend(struct.pack("<H", o - min_ord))

            align4()
            exp_size = len(rd) - exp_start_off
            struct.pack_into(
                "<IIHHIIIIIII",
                rd,
                exp_start_off,
                0,
                0,
                0,
                0,
                dll_name_rva,
                min_ord,
                num_funcs,
                len(named_items),
                funcs_rva,
                names_rva,
                ords_rva,
            )
            data_dirs[0] = (exp_dir_rva, exp_size)

        # Standard Imports (PE32 or PE32+)
        thunk_fmt = "<Q" if pe32_plus else "<I"
        ord_flag = 0x8000000000000000 if pe32_plus else 0x80000000
        if imports:
            align4()
            imp_dir_rva = cur_rva()
            imp_mods = list(imports.items())
            imp_desc_off = len(rd)
            rd.extend(b"\x00" * (20 * (len(imp_mods) + 1)))
            imp_dir_size = 20 * (len(imp_mods) + 1)

            for idx, (mod_name, syms) in enumerate(imp_mods):
                mod_name_rva = cur_rva()
                rd.extend(mod_name.encode("ascii") + b"\x00")
                align4()
                thunk_vals: List[int] = []
                for sym in syms:
                    if isinstance(sym, int):
                        thunk_vals.append(ord_flag | (sym & 0xFFFF))
                    else:
                        if len(rd) % 2:
                            rd.append(0)
                        ibn_rva = cur_rva()
                        rd.extend(struct.pack("<H", 0) + str(sym).encode("ascii") + b"\x00")
                        thunk_vals.append(ibn_rva)
                align4()
                ilt_rva = cur_rva()
                for tv in thunk_vals:
                    rd.extend(struct.pack(thunk_fmt, tv))
                rd.extend(struct.pack(thunk_fmt, 0))
                iat_rva = cur_rva()
                for tv in thunk_vals:
                    rd.extend(struct.pack(thunk_fmt, tv))
                rd.extend(struct.pack(thunk_fmt, 0))
                struct.pack_into("<IIIII", rd, imp_desc_off + idx * 20, ilt_rva, 0, 0, mod_name_rva, iat_rva)

            data_dirs[1] = (imp_dir_rva, imp_dir_size)

        # Delay-Load Imports (grAttrs=1 RVA format)
        if delay_imports:
            align4()
            del_dir_rva = cur_rva()
            del_mods = list(delay_imports.items())
            del_desc_off = len(rd)
            rd.extend(b"\x00" * (32 * (len(del_mods) + 1)))
            del_dir_size = 32 * (len(del_mods) + 1)

            for idx, (mod_name, syms) in enumerate(del_mods):
                mod_name_rva = cur_rva()
                rd.extend(mod_name.encode("ascii") + b"\x00")
                align4()
                thunk_vals = []
                for sym in syms:
                    if isinstance(sym, int):
                        thunk_vals.append(ord_flag | (sym & 0xFFFF))
                    else:
                        if len(rd) % 2:
                            rd.append(0)
                        ibn_rva = cur_rva()
                        rd.extend(struct.pack("<H", 0) + str(sym).encode("ascii") + b"\x00")
                        thunk_vals.append(ibn_rva)
                align4()
                pint_rva = cur_rva()
                for tv in thunk_vals:
                    rd.extend(struct.pack(thunk_fmt, tv))
                rd.extend(struct.pack(thunk_fmt, 0))
                struct.pack_into("<IIIIIIII", rd, del_desc_off + idx * 32, 1, mod_name_rva, 0, 0, pint_rva, 0, 0, 0)

            data_dirs[13] = (del_dir_rva, del_dir_size)

        sections_data.append((".rdata", rdata_rva, bytes(rd), 0x40000040))
        next_rva += align_up(max(len(rd), 1), sec_align)

    # 3. .rsrc (RT_VERSION)
    if file_version is not None:
        rsrc_rva = next_rva
        rsrc_bytes = build_version_rsrc_section(rsrc_rva, file_version)
        data_dirs[2] = (rsrc_rva, len(rsrc_bytes))
        sections_data.append((".rsrc", rsrc_rva, rsrc_bytes, 0x40000040))
        next_rva += align_up(max(len(rsrc_bytes), 1), sec_align)

    # 3b. .pdata + .xdata (AMD64 exception / unwind metadata)
    if include_pdata:
        xdata_rva = next_rva
        # Minimal UNWIND_INFO: version (low 3 bits), flags=0, prolog=0, codes=0, frame=0
        xdata_bytes = struct.pack("<BBBB", unwind_version & 0x07, 0, 0, 0)
        sections_data.append((".xdata", xdata_rva, xdata_bytes, 0x40000040))
        next_rva += align_up(max(len(xdata_bytes), 1), sec_align)

        pdata_rva = next_rva
        pdata_bytes = struct.pack("<III", text_rva, text_rva + len(text_bytes), xdata_rva)
        data_dirs[3] = (pdata_rva, len(pdata_bytes))
        sections_data.append((".pdata", pdata_rva, pdata_bytes, 0x40000040))
        next_rva += align_up(max(len(pdata_bytes), 1), sec_align)

    # 3c. .tls (optional static TLS directory for negative kernel tests)
    if include_tls:
        tls_rva = next_rva
        tls_bytes = b"\x00" * (40 if pe32_plus else 24)
        data_dirs[9] = (tls_rva, len(tls_bytes))
        sections_data.append((".tls", tls_rva, tls_bytes, 0xC0000040))
        next_rva += align_up(max(len(tls_bytes), 1), sec_align)

    # 4. .reloc
    if include_relocs:
        reloc_rva = next_rva
        eff_rtype = reloc_type if reloc_type is not None else (IMAGE_REL_BASED_DIR64 if pe32_plus else IMAGE_REL_BASED_HIGHLOW)
        entry0 = ((eff_rtype & 0xF) << 12) | 0
        reloc_bytes = struct.pack("<IIHH", text_rva, 12, entry0, 0)
        data_dirs[5] = (reloc_rva, len(reloc_bytes))
        sections_data.append((".reloc", reloc_rva, reloc_bytes, 0x42000040))
        next_rva += align_up(max(len(reloc_bytes), 1), sec_align)

    # Assemble DOS + PE headers
    e_lfanew = 0x80
    opt_size = 240 if pe32_plus else 224
    headers_unaligned = e_lfanew + 24 + opt_size + len(sections_data) * 40
    size_of_headers = align_up(headers_unaligned, file_align)
    size_of_image = next_rva

    pe = bytearray(size_of_headers)
    pe[0:2] = b"MZ"
    struct.pack_into("<I", pe, 0x3C, e_lfanew)
    pe[e_lfanew : e_lfanew + 4] = b"PE\x00\x00"
    struct.pack_into(
        "<HHIIIHH",
        pe,
        e_lfanew + 4,
        machine,
        len(sections_data),
        0,
        0,
        0,
        opt_size,
        characteristics,
    )

    opt_off = e_lfanew + 24
    if not pe32_plus:
        struct.pack_into("<HBBIIIIII", pe, opt_off, 0x010B, 6, 0, file_align, 0, 0, text_rva, text_rva, text_rva)
        struct.pack_into("<III", pe, opt_off + 28, image_base, sec_align, file_align)
        struct.pack_into(
            "<HHHHHH",
            pe,
            opt_off + 40,
            os_version[0],
            os_version[1],
            0,
            0,
            subsystem_version[0],
            subsystem_version[1],
        )
        struct.pack_into("<IIIHH", pe, opt_off + 56, size_of_image, size_of_headers, 0, subsystem, dll_characteristics)
        struct.pack_into("<IIIIII", pe, opt_off + 72, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
        dd_off = opt_off + 96
    else:
        struct.pack_into("<HBBIIIII", pe, opt_off, 0x020B, 14, 0, file_align, 0, 0, text_rva, text_rva)
        struct.pack_into("<QII", pe, opt_off + 24, image_base, sec_align, file_align)
        struct.pack_into(
            "<HHHHHH",
            pe,
            opt_off + 40,
            os_version[0],
            os_version[1],
            0,
            0,
            subsystem_version[0],
            subsystem_version[1],
        )
        struct.pack_into("<IIIHH", pe, opt_off + 56, size_of_image, size_of_headers, 0, subsystem, dll_characteristics)
        struct.pack_into("<QQQQII", pe, opt_off + 72, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
        dd_off = opt_off + 112

    for i, (drva, dsz) in enumerate(data_dirs):
        struct.pack_into("<II", pe, dd_off + i * 8, drva, dsz)

    # Write section headers and raw section bytes
    sec_hdr_off = opt_off + opt_size
    file_cursor = size_of_headers
    body = bytearray()
    for idx, (sname, srva, sbytes, schars) in enumerate(sections_data):
        raw_sz = align_up(len(sbytes), file_align)
        padded_sec = sbytes + (b"\x00" * (raw_sz - len(sbytes)))
        name_field = sname.encode("ascii")[:8].ljust(8, b"\x00")
        pe[sec_hdr_off + idx * 40 : sec_hdr_off + idx * 40 + 8] = name_field
        struct.pack_into(
            "<IIIIIIHHI",
            pe,
            sec_hdr_off + idx * 40 + 8,
            len(sbytes),
            srva,
            raw_sz,
            file_cursor,
            0,
            0,
            0,
            0,
            schars,
        )
        body.extend(padded_sec)
        file_cursor += raw_sz

    full = bytearray(pe + body)
    chk_off = opt_off + 64
    if not force_zero_checksum:
        chk = compute_pe_checksum(bytes(full), chk_off)
        if not valid_checksum:
            chk = (chk ^ 0x12345678) or 1
        struct.pack_into("<I", full, chk_off, chk)
    return bytes(full)


def build_synthetic_iso(
    target: str,
    dest_iso: pathlib.Path,
    staging_root: pathlib.Path,
) -> None:
    """Synthesize a realistic Windows 2000 Pro SP4 or XP Pro SP3 ISO9660 image."""
    src = staging_root / f"iso_src_{target}"
    i386 = src / "I386"
    i386.mkdir(parents=True)

    is_xp = target == "winxp"
    fv = (5, 1, 2600, 5512) if is_xp else (5, 0, 2195, 6717)
    vol_id = "GRTMPFPP_EN" if is_xp else "W2PFPP_EN"

    # Root OS/SP markers (contents intentionally sentinel — audit must NEVER read them)
    if is_xp:
        for m in ("WIN51", "WIN51IP", "WIN51IP.SP3"):
            (src / m).write_bytes(b"MARKER_DO_NOT_READ\r\n")
    else:
        for m in ("CDROM_NT.5", "CDROM_IP.5", "CDROMSP4.TST"):
            (src / m).write_bytes(b"MARKER_DO_NOT_READ\r\n")

    # Decoy sensitive files that MUST NEVER be read or extracted
    (i386 / "WINNT.SIF").write_text("[UserData]\nProductKey=FORBIDDEN_TEST_MARKER\n", encoding="ascii")
    (i386 / "UNATTEND.TXT").write_text("[GuiUnattended]\nAdminPassword=DECOY_SECRET\n", encoding="ascii")
    (i386 / "SETUPP.INI").write_text("[Pid]\nPid=DECOY\n", encoding="ascii")
    (i386 / "PIDGEN.DL_").write_bytes(b"DECOY_PIDGEN_NEVER_EXTRACT")
    (src / "$OEM$").mkdir()
    (src / "$OEM$" / "SECRET.TXT").write_text("OEM_SECRET_DO_NOT_READ\n", encoding="ascii")
    (src / "SUPPORT").mkdir()
    (src / "SUPPORT" / "README.TXT").write_text("SUPPORT_DO_NOT_READ\n", encoding="ascii")

    # Core PE media DLLs / Kernels / HALs
    ntdll_exports = [
        ("RtlAllocateHeap", 1, None),
        ("RtlFreeHeap", 2, None),
        ("NtClose", 3, None),
        (None, 42, None),  # Ordinal-only export for testing #42
    ]
    if is_xp:
        ntdll_exports.append(("RtlEncodePointer", 4, None))
    ntdll_pe = build_synthetic_pe(
        dll_name="NTDLL.DLL",
        characteristics=IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE | IMAGE_FILE_DLL,
        os_version=fv[:2],
        subsystem_version=fv[:2],
        file_version=fv,
        exports=ntdll_exports,
    )
    (i386 / "NTDLL.DL_").write_bytes(make_mszip_cab([("ntdll.dll", ntdll_pe)]))

    k32_exports = [
        ("ExitProcess", 1, None),
        ("GetStdHandle", 2, None),
        ("GetVersionExA", 3, None),
        ("WriteFile", 4, None),
        ("lstrcmpiA", 5, None),
        ("lstrlenA", 6, None),
        ("CreateFileA", 7, None),
        ("HeapAlloc", 8, "NTDLL.RtlAllocateHeap"),
        ("ForwardByOrd", 9, "NTDLL.#42"),
        ("BrokenFwd", 10, "NTDLL.DoesNotExist"),
        ("GetCurrentProcess", 12, None),
        ("GetModuleHandleA", 13, None),
        ("GetProcAddress", 14, None),
        ("GetSystemInfo", 15, None),
    ]
    if is_xp:
        k32_exports.append(("EncodePointer", 11, "NTDLL.RtlEncodePointer"))
    k32_pe = build_synthetic_pe(
        dll_name="KERNEL32.DLL",
        characteristics=IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE | IMAGE_FILE_DLL,
        os_version=fv[:2],
        subsystem_version=fv[:2],
        file_version=fv,
        exports=k32_exports,
    )
    (i386 / "KERNEL32.DL_").write_bytes(make_mszip_cab([("kernel32.dll", k32_pe)]))

    # Compress ADVAPI32.DL_ with legacy SZDD to test pure-Python SZDD decompression
    adv_pe = build_synthetic_pe(
        dll_name="ADVAPI32.DLL",
        characteristics=IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE | IMAGE_FILE_DLL,
        os_version=fv[:2],
        subsystem_version=fv[:2],
        file_version=fv,
        exports=[
            ("RegOpenKeyExA", 1, None),
            ("RegEnumKeyExA", 2, None),
            ("RegCloseKey", 3, None),
        ],
    )
    (i386 / "ADVAPI32.DL_").write_bytes(make_szdd(adv_pe, b"L"))

    # Multi-variant kernels (UP, MP, PAE, MP+PAE)
    kern_exports = [
        ("IoCreateDevice", 1, None),
        ("IoDeleteDevice", 2, None),
        ("IoCreateSymbolicLink", 3, None),
        ("ExAllocatePoolWithTag", 4, None),
        ("KeInitializeSpinLock", 5, None),
        ("IofCompleteRequest", 6, None),
    ]
    if is_xp:
        kern_exports.append(("ExFreePoolWithTag", 7, None))
    for kname, comp_name in [
        ("NTOSKRNL.EXE", "NTOSKRNL.EX_"),
        ("NTKRNLMP.EXE", "NTKRNLMP.EX_"),
        ("NTKRNLPA.EXE", "NTKRNLPA.EX_"),
        ("NTKRPAMP.EXE", "NTKRPAMP.EX_"),
    ]:
        kpe = build_synthetic_pe(
            dll_name=kname,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=fv[:2],
            subsystem_version=fv[:2],
            file_version=fv,
            exports=kern_exports,
        )
        (i386 / comp_name).write_bytes(make_mszip_cab([(kname.lower(), kpe)]))

    # Multi-variant HALs (HAL.DL_ lacks HalAcpiOnlyStub, while HALACPI/HALMACPI export it)
    hal_common = [
        ("KeRaiseIrql", 1, None),
        ("KeLowerIrql", 2, None),
        ("READ_PORT_UCHAR", 3, None),
        ("WRITE_PORT_UCHAR", 4, None),
    ]
    hal_std = build_synthetic_pe(
        dll_name="HAL.DLL",
        characteristics=IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE | IMAGE_FILE_DLL,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=fv[:2],
        subsystem_version=fv[:2],
        file_version=fv,
        exports=hal_common,
    )
    hal_acpi = build_synthetic_pe(
        dll_name="HAL.DLL",
        characteristics=IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE | IMAGE_FILE_DLL,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=fv[:2],
        subsystem_version=fv[:2],
        file_version=fv,
        exports=hal_common + [("HalAcpiOnlyStub", 5, None)],
    )
    (i386 / "HAL.DL_").write_bytes(make_mszip_cab([("hal.dll", hal_std)]))
    (i386 / "HALACPI.DL_").write_bytes(make_mszip_cab([("halacpi.dll", hal_acpi)]))
    (i386 / "HALMACPI.DL_").write_bytes(make_mszip_cab([("halmacpi.dll", hal_acpi)]))

    # DRIVER.CAB (older RTM ndis.sys) vs SP4.CAB / SP3.CAB (updated ndis.sys with extra export)
    rtm_ver = (5, 1, 2600, 0) if is_xp else (5, 0, 2195, 1)
    ndis_rtm = build_synthetic_pe(
        dll_name="NDIS.SYS",
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=fv[:2],
        subsystem_version=fv[:2],
        file_version=rtm_ver,
        exports=[("NdisMRegisterMiniport", 1, None)],
    )
    ndis_sp = build_synthetic_pe(
        dll_name="NDIS.SYS",
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=fv[:2],
        subsystem_version=fv[:2],
        file_version=fv,
        exports=[
            ("NdisMRegisterMiniport", 1, None),
            ("NdisMRegisterScatterGatherDma", 2, None),
        ],
    )
    dummy_drv = build_synthetic_pe(
        dll_name="DUMMY.SYS",
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=fv[:2],
        subsystem_version=fv[:2],
        file_version=fv,
    )
    (i386 / "DRIVER.CAB").write_bytes(
        make_mszip_cab([
            ("ndis.sys", ndis_rtm),
            ("e1000nt5.sys", dummy_drv),
            ("rtl8139.sys", dummy_drv),
            ("pcntpci5.sys", dummy_drv),
            ("atapi.sys", dummy_drv),
            ("pciide.sys", dummy_drv),
            ("intelide.sys", dummy_drv),
            ("symc810.sys", dummy_drv),
            ("usbstor.sys", dummy_drv),
        ])
    )
    sp_cab_name = "SP3.CAB" if is_xp else "SP4.CAB"
    (i386 / sp_cab_name).write_bytes(make_mszip_cab([("ndis.sys", ndis_sp)]))

    # TXTSETUP.SIF
    txtsetup = (
        "[SourceDisksFiles]\r\n"
        "halacpi.dll = 1,,,,,,,2,0,0,hal.dll\r\n"
        "halmacpi.dll = 1,,,,,,,2,0,0,hal.dll\r\n"
        "ntkrnlmp.exe = 1,,,,,,,2,0,0,ntoskrnl.exe\r\n"
        "\r\n"
        "[BootBusExtenders.Load]\r\n"
        "pciide = pciide.sys\r\n"
        "intelide = intelide.sys\r\n"
        "\r\n"
        "[SCSI.Load]\r\n"
        "atapi = atapi.sys,4\r\n"
        "symc810 = symc810.sys,4\r\n"
        "\r\n"
        "[SCSI]\r\n"
        'atapi = "IDE CD-ROM (ATAPI 1.2)/PCI IDE Controller"\r\n'
        'symc810 = "Symbios Logic C8100 PCI SCSI Host Adapter"\r\n'
        "\r\n"
        "[HardwareIdsDatabase]\r\n"
        'PCI\\CC_0101 = "pciide"\r\n'
        'PCI\\VEN_8086&DEV_7111 = "intelide"\r\n'
        'PCI\\VEN_1000&DEV_0001 = "symc810"\r\n'
    )
    (i386 / "TXTSETUP.SIF").write_bytes(txtsetup.encode("cp1252"))

    # Network INFs (CP1252, UTF-16LE with BOM, and a non-NIC NetTrans INF)
    net_e1000 = (
        "[Version]\r\n"
        'Signature="$Windows NT$"\r\n'
        "Class=Net\r\n"
        "ClassGUID={4d36e972-e325-11ce-bfc1-08002be10318}\r\n"
        "[Manufacturer]\r\n"
        "%V_INTEL%=Intel, NTx86\r\n"
        "[Intel.NTx86]\r\n"
        "%E1000.Desc% = E1000.ndi, PCI\\VEN_8086&DEV_100E ; inline comment\r\n"
        "[E1000.ndi.Services]\r\n"
        "AddService = E1000, 2, E1000.Svc\r\n"
        "[E1000.Svc]\r\n"
        "ServiceBinary = %12%\\e1000nt5.sys\r\n"
        "[Strings]\r\n"
        'V_INTEL="Intel"\r\n'
        'E1000.Desc="Intel(R) PRO/1000 MT; Synthetic Adapter"\r\n'
    )
    (i386 / "NETE1000.IN_").write_bytes(make_mszip_cab([("nete1000.inf", net_e1000.encode("cp1252"))]))

    net_rtl_u16 = (
        "[Version]\r\n"
        'Signature="$Windows NT$"\r\n'
        "Class=Net\r\n"
        "[Manufacturer]\r\n"
        "%V_RTL%=Realtek\r\n"
        "[Realtek]\r\n"
        "%RTL8139.Desc% = RTL8139.ndi, PCI\\VEN_10EC&DEV_8139\r\n"
        "[RTL8139.ndi.Services]\r\n"
        "AddService = RTL8139, 2, RTL.Svc\r\n"
        "[RTL.Svc]\r\n"
        "ServiceBinary = %12%\\rtl8139.sys\r\n"
        "[Strings]\r\n"
        'V_RTL="Realtek"\r\n'
        'RTL8139.Desc="Realtek RTL8139 Family PCI Fast Ethernet NIC"\r\n'
    ).encode("utf-16")  # includes BOM
    (i386 / "NETRTL.IN_").write_bytes(make_mszip_cab([("netrtl.inf", net_rtl_u16)]))

    net_tcpip = (
        "[Version]\r\n"
        'Signature="$Windows NT$"\r\n'
        "Class=NetTrans\r\n"
        "[Manufacturer]\r\n"
        "%MS%=MS\r\n"
        "[MS]\r\n"
        "%TCP%=TCP.ndi, MS_TCPIP\r\n"
        "[Strings]\r\n"
        'MS="Microsoft"\r\n'
        'TCP="Internet Protocol (TCP/IP)"\r\n'
    )
    (i386 / "NETTCPIP.IN_").write_bytes(make_mszip_cab([("nettcpip.inf", net_tcpip.encode("cp1252"))]))

    if is_xp:
        net_pcn = (
            "[Version]\r\n"
            'Signature="$Windows NT$"\r\n'
            "Class=Net\r\n"
            "[Manufacturer]\r\n"
            "%AMD%=AMD\r\n"
            "[AMD]\r\n"
            "%PCN%=PCN.ndi, PCI\\VEN_1022&DEV_2000\r\n"
            "[PCN.ndi.Services]\r\n"
            "AddService = PCNet, 2, PCN.Svc\r\n"
            "[PCN.Svc]\r\n"
            "ServiceBinary = %12%\\pcntpci5.sys\r\n"
            "[Strings]\r\n"
            'AMD="AMD"\r\n'
            'PCN="AMD PCNET Family PCI Ethernet Adapter"\r\n'
        )
        (i386 / "NETPCN.IN_").write_bytes(make_mszip_cab([("netpcn.inf", net_pcn.encode("cp1252"))]))

    # Storage INFs
    mshdc = (
        "[Version]\r\n"
        'Signature="$Windows NT$"\r\n'
        "Class=hdc\r\n"
        "DriverVer=07/01/2001,5.1.2600.0\r\n"
        "[Manufacturer]\r\n"
        "%MS%=MS_HDC\r\n"
        "[MS_HDC]\r\n"
        "%PCIIDE%=pciide_Inst, PCI\\CC_0101\r\n"
        "%PIIX4%=intelide_Inst, PCI\\VEN_8086&DEV_7111\r\n"
        "[pciide_Inst.Services]\r\n"
        "AddService = pciide, 2, pciide_Svc\r\n"
        "[pciide_Svc]\r\n"
        "ServiceBinary = %12%\\pciide.sys\r\n"
        "[intelide_Inst.Services]\r\n"
        "AddService = intelide, 2, intelide_Svc\r\n"
        "[intelide_Svc]\r\n"
        "ServiceBinary = %12%\\intelide.sys\r\n"
        "[Strings]\r\n"
        'MS="Microsoft"\r\n'
        'PCIIDE="Standard Dual Channel PCI IDE Controller"\r\n'
        'PIIX4="Intel 82371AB/EB PCI Bus Master IDE Controller"\r\n'
    )
    (i386 / "MSHDC.IN_").write_bytes(make_mszip_cab([("mshdc.inf", mshdc.encode("cp1252"))]))

    usbstor = (
        "[Version]\r\n"
        'Signature="$Windows NT$"\r\n'
        "Class=USB\r\n"
        "[Manufacturer]\r\n"
        "%MS%=Generic\r\n"
        "[Generic]\r\n"
        "%USBMSC%=USBSTOR_BULK, USB\\Class_08&SubClass_06&Prot_50\r\n"
        "[USBSTOR_BULK.Services]\r\n"
        "AddService = USBSTOR, 2, USBSTOR_Svc\r\n"
        "[USBSTOR_Svc]\r\n"
        "ServiceBinary = %12%\\usbstor.sys\r\n"
        "[Strings]\r\n"
        'MS="Compatible USB storage device"\r\n'
        'USBMSC="USB Mass Storage Device"\r\n'
    )
    (i386 / "USBSTOR.IN_").write_bytes(make_mszip_cab([("usbstor.inf", usbstor.encode("cp1252"))]))

    # Master ISO9660 + Joliet image via xorriso
    subprocess.run(
        [
            "xorriso",
            "-as", "mkisofs",
            "-J",
            "-iso-level", "1",
            "-V", vol_id,
            "-o", str(dest_iso),
            str(src),
        ],
        check=True,
        capture_output=True,
    )


def build_guest_fixtures(guest_dir: pathlib.Path) -> Dict[str, pathlib.Path]:
    """Create synthetic guest .EXE/.SYS/.DLL fixtures covering pass and failure modes."""
    guest_dir.mkdir(parents=True, exist_ok=True)
    paths: Dict[str, pathlib.Path] = {}

    # 1. Valid WDM .SYS driver (passes on both Win2000 SP4 and XP SP3; tests SP4/SP3 CAB override)
    p = guest_dir / "GOOD_WDM.SYS"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="GOOD_WDM.SYS",
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 0),
            subsystem_version=(5, 0),
            file_version=(1, 0, 0, 1),
            imports={
                "ntoskrnl.exe": ["IoCreateDevice", "ExAllocatePoolWithTag"],
                "HAL.dll": ["KeRaiseIrql", "READ_PORT_UCHAR"],
                "NDIS.SYS": ["NdisMRegisterScatterGatherDma"],
            },
            include_relocs=True,
            valid_checksum=True,
        )
    )
    paths["GOOD_WDM.SYS"] = p

    # 2. Valid sibling guest DLL + EXE using forwarded export, forwarded-to-ordinal, ordinal import, delay-load SZDD, sibling import
    sib = guest_dir / "GXPSIB.DLL"
    sib.write_bytes(
        build_synthetic_pe(
            dll_name="GXPSIB.DLL",
            characteristics=IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE | IMAGE_FILE_DLL,
            subsystem=IMAGE_SUBSYSTEM_WINDOWS_CUI,
            os_version=(4, 0),
            subsystem_version=(4, 0),
            exports=[("GxpSiblingHelper", 1, None)],
            imports={"KERNEL32.DLL": ["CreateFileA"]},
        )
    )
    paths["GXPSIB.DLL"] = sib

    app = guest_dir / "GOOD_APP.EXE"
    app.write_bytes(
        build_synthetic_pe(
            dll_name="GOOD_APP.EXE",
            subsystem=IMAGE_SUBSYSTEM_WINDOWS_CUI,
            os_version=(4, 0),
            subsystem_version=(4, 0),
            imports={
                "KERNEL32.DLL": ["ExitProcess", "HeapAlloc", "ForwardByOrd"],
                "NTDLL.DLL": [42],
                "GXPSIB.DLL": ["GxpSiblingHelper"],
            },
            delay_imports={
                "ADVAPI32.DLL": ["RegCloseKey"],
            },
        )
    )
    paths["GOOD_APP.EXE"] = app

    # 3. XP-only executable (Subsys 5.1, OS 5.1, EncodePointer -> passes XP, fails 2000)
    xp_only = guest_dir / "XP_ONLY.EXE"
    xp_only.write_bytes(
        build_synthetic_pe(
            dll_name="XP_ONLY.EXE",
            subsystem=IMAGE_SUBSYSTEM_WINDOWS_CUI,
            os_version=(5, 1),
            subsystem_version=(5, 1),
            imports={"KERNEL32.DLL": ["ExitProcess", "EncodePointer"]},
        )
    )
    paths["XP_ONLY.EXE"] = xp_only

    # 4. HAL variant mismatch driver (exports in HALACPI/HALMACPI but missing in HAL.DL_)
    bad_hal = guest_dir / "BAD_HAL_VAR.SYS"
    bad_hal.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_HAL_VAR.SYS",
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 0),
            subsystem_version=(5, 0),
            imports={"HAL.DLL": ["HalAcpiOnlyStub"]},
        )
    )
    paths["BAD_HAL_VAR.SYS"] = bad_hal

    # 5. Broken .SYS: zero checksum, stripped relocs, imports user-mode KERNEL32.DLL
    bad_sys = guest_dir / "BAD_CHECKSUM.SYS"
    bad_sys.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_CHECKSUM.SYS",
            characteristics=IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE | IMAGE_FILE_RELOCS_STRIPPED,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 0),
            subsystem_version=(5, 0),
            imports={"KERNEL32.DLL": ["ExitProcess"]},
            include_relocs=False,
            force_zero_checksum=True,
        )
    )
    paths["BAD_CHECKSUM.SYS"] = bad_sys

    # 6. Broken forwarder + case-mismatch import
    bad_fwd = guest_dir / "BAD_BROKEN_FWD.EXE"
    bad_fwd.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_BROKEN_FWD.EXE",
            subsystem=IMAGE_SUBSYSTEM_WINDOWS_CUI,
            os_version=(5, 0),
            subsystem_version=(5, 0),
            imports={"KERNEL32.DLL": ["BrokenFwd", "exitprocess"]},
        )
    )
    paths["BAD_BROKEN_FWD.EXE"] = bad_fwd

    # 7. AMD64 PE32+ Vista binary (must fail machine, format, and version checks)
    bad_x64 = guest_dir / "BAD_AMD64.EXE"
    bad_x64.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_AMD64.EXE",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=IMAGE_FILE_EXECUTABLE_IMAGE,
            subsystem=IMAGE_SUBSYSTEM_WINDOWS_CUI,
            os_version=(6, 0),
            subsystem_version=(6, 0),
            imports={"KERNEL32.DLL": ["ExitProcess"]},
        )
    )
    paths["BAD_AMD64.EXE"] = bad_x64

    return paths


def run_cli(args: Sequence[str]) -> subprocess.CompletedProcess:
    cmd = [sys.executable, str(SCRIPT_DIR / "nt5_media_audit.py"), *args]
    return subprocess.run(cmd, capture_output=True, text=True)


def run_cli_x64(args: Sequence[str]) -> subprocess.CompletedProcess:
    cmd = [sys.executable, str(SCRIPT_DIR / "audit_x64.py"), *args]
    return subprocess.run(cmd, capture_output=True, text=True)


def build_synthetic_iso_x64(dest_iso: pathlib.Path, staging_root: pathlib.Path) -> None:
    """Synthesize a realistic Windows XP Professional x64 SP2 (NT 5.2 AMD64) ISO9660 image."""
    src = staging_root / "iso_src_winxp_x64"
    amd64 = src / "AMD64"
    amd64.mkdir(parents=True)
    i386_wow = src / "I386"
    i386_wow.mkdir(parents=True)

    fv = (5, 2, 3790, 3959)
    rtm_fv = (5, 2, 3790, 1830)
    vol_id = "CRMPXVOL_EN"

    # Root markers (existence-only; never read)
    for m in ("WIN51", "WIN51AP", "WIN51AP.SP2"):
        (src / m).write_bytes(b"MARKER_DO_NOT_READ\r\n")

    # Decoy sensitive files inside /AMD64/, /I386/ WOW64, $OEM$, SUPPORT (must NEVER be read)
    (amd64 / "WINNT.SIF").write_text("[UserData]\nProductKey=FORBIDDEN_TEST_MARKER\n", encoding="ascii")
    (amd64 / "UNATTEND.TXT").write_text("[GuiUnattended]\nAdminPassword=DECOY_SECRET\n", encoding="ascii")
    (amd64 / "SETUPP.INI").write_text("[Pid]\nPid=DECOY\n", encoding="ascii")
    (amd64 / "PIDGEN.DL_").write_bytes(b"DECOY_PIDGEN_NEVER_EXTRACT")
    (i386_wow / "WKERNEL32.DL_").write_bytes(b"WOW64_I386_DO_NOT_READ")
    (i386_wow / "KERNEL32.DL_").write_bytes(b"WOW64_I386_DO_NOT_READ")
    (src / "$OEM$").mkdir()
    (src / "$OEM$" / "SECRET.TXT").write_text("OEM_SECRET_DO_NOT_READ\n", encoding="ascii")
    (src / "SUPPORT").mkdir()
    (src / "SUPPORT" / "README.TXT").write_text("SUPPORT_DO_NOT_READ\n", encoding="ascii")

    x64_dll_chars = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_LARGE_ADDRESS_AWARE | IMAGE_FILE_DLL
    x64_sys_chars = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_LARGE_ADDRESS_AWARE

    # Core AMD64 PE32+ OS binaries
    ntdll_pe = build_synthetic_pe(
        dll_name="NTDLL.DLL",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_dll_chars,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
        exports=[
            ("RtlAllocateHeap", 1, None),
            ("RtlFreeHeap", 2, None),
            ("NtClose", 3, None),
            (None, 42, None),
        ],
    )
    (amd64 / "NTDLL.DLL").write_bytes(ntdll_pe)

    k32_pe = build_synthetic_pe(
        dll_name="KERNEL32.DLL",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_dll_chars,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
        exports=[
            ("ExitProcess", 1, None),
            ("CreateFileA", 2, None),
            ("HeapAlloc", 3, "NTDLL.RtlAllocateHeap"),
            ("ForwardByOrd", 4, "NTDLL.#42"),
        ],
    )
    (amd64 / "KERNEL32.DL_").write_bytes(make_mszip_cab([("kernel32.dll", k32_pe)]))

    adv_pe = build_synthetic_pe(
        dll_name="ADVAPI32.DLL",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_dll_chars,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
        exports=[("RegCloseKey", 1, None)],
    )
    (amd64 / "ADVAPI32.DL_").write_bytes(make_szdd(adv_pe, b"L"))

    # AMD64 UP + MP kernels (UP has extra UpOnlyKernelStub to test UP/MP parity failure!)
    kern_common = [
        ("IoCreateDevice", 1, None),
        ("IoDeleteDevice", 2, None),
        ("ExAllocatePoolWithTag", 3, None),
        ("IofCompleteRequest", 4, None),
        ("KeAcquireSpinLockRaiseToDpc", 5, None),
        ("__C_specific_handler", 6, None),
        ("ProbeForRead", 7, None),
    ]
    ntos_up = build_synthetic_pe(
        dll_name="NTOSKRNL.EXE",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_sys_chars,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
        exports=kern_common + [("UpOnlyKernelStub", 8, None)],
    )
    ntos_mp = build_synthetic_pe(
        dll_name="NTKRNLMP.EXE",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_sys_chars,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
        exports=kern_common,
    )
    (amd64 / "NTOSKRNL.EX_").write_bytes(make_mszip_cab([("ntoskrnl.exe", ntos_up)]))
    (amd64 / "NTKRNLMP.EX_").write_bytes(make_mszip_cab([("ntkrnlmp.exe", ntos_mp)]))

    # AMD64 unified HAL.DLL (NO x86-only KeGetCurrentIrql / READ_PORT_ULONG!)
    hal_pe = build_synthetic_pe(
        dll_name="HAL.DLL",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_dll_chars,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
        exports=[
            ("KeQueryPerformanceCounter", 1, None),
            ("HalGetBusDataByOffset", 2, None),
            ("KeStallExecutionProcessor", 3, None),
        ],
    )
    (amd64 / "HAL.DL_").write_bytes(make_mszip_cab([("hal.dll", hal_pe)]))

    win32k_pe = build_synthetic_pe(
        dll_name="WIN32K.SYS",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_sys_chars,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
        exports=[("EngCreateDeviceSurface", 1, None), ("EngAssociateSurface", 2, None)],
    )
    (amd64 / "WIN32K.SY_").write_bytes(make_mszip_cab([("win32k.sys", win32k_pe)]))

    # DRIVER.CAB (RTM ndis.sys) vs SP2.CAB (SP2 ndis.sys)
    ndis_rtm = build_synthetic_pe(
        dll_name="NDIS.SYS",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_sys_chars,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=rtm_fv,
        include_pdata=True,
        exports=[("NdisMRegisterMiniport", 1, None)],
    )
    ndis_sp2 = build_synthetic_pe(
        dll_name="NDIS.SYS",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_sys_chars,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
        exports=[("NdisMRegisterMiniport", 1, None), ("NdisMRegisterScatterGatherDma", 2, None)],
    )
    dummy_x64 = build_synthetic_pe(
        dll_name="DUMMY64.SYS",
        machine=IMAGE_FILE_MACHINE_AMD64,
        pe32_plus=True,
        characteristics=x64_sys_chars,
        subsystem=IMAGE_SUBSYSTEM_NATIVE,
        os_version=(5, 2),
        subsystem_version=(5, 2),
        file_version=fv,
        include_pdata=True,
    )
    (amd64 / "DRIVER.CAB").write_bytes(
        make_mszip_cab([
            ("ndis.sys", ndis_rtm),
            ("e1000325.sys", dummy_x64),
            ("pciide.sys", dummy_x64),
            ("atapi.sys", dummy_x64),
            ("usbstor.sys", dummy_x64),
        ])
    )
    (amd64 / "SP2.CAB").write_bytes(make_mszip_cab([("ndis.sys", ndis_sp2)]))

    txtsetup = (
        "[SourceDisksFiles.amd64]\r\n"
        "ntkrnlmp.exe = 1,,,,,,,2,0,0,ntoskrnl.exe\r\n"
        "[Hal.Load]\r\n"
        "acpiapic_mp = hal.dll\r\n"
        "acpiapic_up = hal.dll\r\n"
        "[BootBusExtenders.Load]\r\n"
        "pciide = pciide.sys\r\n"
        "[SCSI.Load]\r\n"
        "atapi = atapi.sys,4\r\n"
        "[SCSI]\r\n"
        'atapi = "IDE CD-ROM (ATAPI 1.2)/PCI IDE Controller"\r\n'
        "[HardwareIdsDatabase]\r\n"
        'PCI\\CC_0101 = "pciide"\r\n'
    )
    (amd64 / "TXTSETUP.SIF").write_bytes(txtsetup.encode("cp1252"))

    # AMD64 Network INF with both NTx86 (must be skipped on amd64!) and NTamd64 sections
    net_inf = (
        "[Version]\r\n"
        'Signature="$Windows NT$"\r\n'
        "Class=Net\r\n"
        "ClassGUID={4d36e972-e325-11ce-bfc1-08002be10318}\r\n"
        "[Manufacturer]\r\n"
        "%V_INTEL%=Intel, NTx86, NTamd64\r\n"
        "[Intel.NTx86]\r\n"
        "%X86ONLY%=X86.ndi, PCI\\VEN_1022&DEV_2000\r\n"
        "[Intel.NTamd64]\r\n"
        "%E1000%=E1000.ndi, PCI\\VEN_8086&DEV_100E\r\n"
        "[E1000.ndi.NTamd64.Services]\r\n"
        "AddService = E1000, 2, E1000.Svc\r\n"
        "[E1000.Svc]\r\n"
        "ServiceBinary = %12%\\e1000325.sys\r\n"
        "[Strings]\r\n"
        'V_INTEL="Intel"\r\n'
        'X86ONLY="x86-only NIC"\r\n'
        'E1000="Intel PRO/1000 MT x64"\r\n'
    )
    (amd64 / "NETE1G3E.IN_").write_bytes(make_mszip_cab([("nete1g3e.inf", net_inf.encode("cp1252"))]))

    mshdc = (
        "[Version]\r\n"
        'Signature="$Windows NT$"\r\n'
        "Class=hdc\r\n"
        "[Manufacturer]\r\n"
        "%MS%=MS_HDC, NTamd64\r\n"
        "[MS_HDC.NTamd64]\r\n"
        "%PCIIDE%=pciide_Inst, PCI\\CC_0101\r\n"
        "[pciide_Inst.Services]\r\n"
        "AddService = pciide, 2, pciide_Svc\r\n"
        "[pciide_Svc]\r\n"
        "ServiceBinary = %12%\\pciide.sys\r\n"
        "[Strings]\r\n"
        'MS="Microsoft"\r\n'
        'PCIIDE="Standard Dual Channel PCI IDE Controller"\r\n'
    )
    (amd64 / "MSHDC.IN_").write_bytes(make_mszip_cab([("mshdc.inf", mshdc.encode("cp1252"))]))

    usbstor = (
        "[Version]\r\n"
        'Signature="$Windows NT$"\r\n'
        "Class=USB\r\n"
        "[Manufacturer]\r\n"
        "%MS%=Generic, NTamd64\r\n"
        "[Generic.NTamd64]\r\n"
        "%USBMSC%=USBSTOR_BULK, USB\\Class_08&SubClass_06&Prot_50\r\n"
        "[USBSTOR_BULK.Services]\r\n"
        "AddService = USBSTOR, 2, USBSTOR_Svc\r\n"
        "[USBSTOR_Svc]\r\n"
        "ServiceBinary = %12%\\usbstor.sys\r\n"
        "[Strings]\r\n"
        'MS="Compatible USB storage device"\r\n'
        'USBMSC="USB Mass Storage Device"\r\n'
    )
    (amd64 / "USBSTOR.IN_").write_bytes(make_mszip_cab([("usbstor.inf", usbstor.encode("cp1252"))]))

    subprocess.run(
        [
            "xorriso",
            "-as", "mkisofs",
            "-J",
            "-iso-level", "1",
            "-V", vol_id,
            "-o", str(dest_iso),
            str(src),
        ],
        check=True,
        capture_output=True,
    )


def build_x64_guest_fixtures(guest_dir: pathlib.Path) -> Dict[str, pathlib.Path]:
    """Create synthetic PE32+ AMD64 guest fixtures covering pass and ABI/import failure modes."""
    guest_dir.mkdir(parents=True, exist_ok=True)
    paths: Dict[str, pathlib.Path] = {}
    x64_exe = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_LARGE_ADDRESS_AWARE
    x64_dll = x64_exe | IMAGE_FILE_DLL

    # 1. Valid PE32+ WDM .SYS driver (DIR64 relocs, .pdata v1, SP2.CAB override, UP+MP NTOSKRNL, HAL)
    p = guest_dir / "GOOD_WDM64.SYS"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="GOOD_WDM64.SYS",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_relocs=True,
            reloc_type=IMAGE_REL_BASED_DIR64,
            include_pdata=True,
            unwind_version=1,
            imports={
                "NTOSKRNL.EXE": ["IoCreateDevice", "ExAllocatePoolWithTag", "KeAcquireSpinLockRaiseToDpc"],
                "HAL.DLL": ["KeQueryPerformanceCounter", "HalGetBusDataByOffset"],
                "NDIS.SYS": ["NdisMRegisterScatterGatherDma"],
            },
        )
    )
    paths["GOOD_WDM64.SYS"] = p

    # 2. Valid pure RIP-relative AMD64 .SYS (empty .reloc with RELOCS_STRIPPED clear, matching genuine XP x64 drivers)
    p = guest_dir / "GOOD_RIPREL64.SYS"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="GOOD_RIPREL64.SYS",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_relocs=False,
            include_pdata=True,
            unwind_version=1,
            imports={"NTOSKRNL.EXE": ["IoCreateDevice", "IofCompleteRequest"]},
        )
    )
    paths["GOOD_RIPREL64.SYS"] = p

    # 3. Valid NATIVE kernel GDI display .DLL (like FRAMEBUF.DLL)
    p = guest_dir / "GOOD_DISP64.DLL"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="GOOD_DISP64.DLL",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_dll,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_relocs=True,
            reloc_type=IMAGE_REL_BASED_DIR64,
            include_pdata=True,
            unwind_version=1,
            imports={"WIN32K.SYS": ["EngCreateDeviceSurface"]},
        )
    )
    paths["GOOD_DISP64.DLL"] = p

    # 4. Valid user-mode PE32+ sibling DLL + EXE (forwarded, ordinal, delay-load SZDD, sibling)
    sib = guest_dir / "GXPSIB64.DLL"
    sib.write_bytes(
        build_synthetic_pe(
            dll_name="GXPSIB64.DLL",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_dll,
            subsystem=IMAGE_SUBSYSTEM_WINDOWS_CUI,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_pdata=True,
            exports=[("GxpHelper64", 1, None)],
            imports={"KERNEL32.DLL": ["CreateFileA"]},
        )
    )
    paths["GXPSIB64.DLL"] = sib

    app = guest_dir / "GOOD_APP64.EXE"
    app.write_bytes(
        build_synthetic_pe(
            dll_name="GOOD_APP64.EXE",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe,
            subsystem=IMAGE_SUBSYSTEM_WINDOWS_CUI,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_pdata=True,
            imports={
                "KERNEL32.DLL": ["ExitProcess", "HeapAlloc", "ForwardByOrd"],
                "NTDLL.DLL": [42],
                "GXPSIB64.DLL": ["GxpHelper64"],
            },
            delay_imports={"ADVAPI32.DLL": ["RegCloseKey"]},
        )
    )
    paths["GOOD_APP64.EXE"] = app

    # 5. FAIL: 32-bit HIGHLOW relocation in AMD64 kernel driver
    p = guest_dir / "BAD_HIGHLOW64.SYS"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_HIGHLOW64.SYS",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_relocs=True,
            reloc_type=IMAGE_REL_BASED_HIGHLOW,
            include_pdata=True,
            imports={"NTOSKRNL.EXE": ["IoCreateDevice"]},
        )
    )
    paths["BAD_HIGHLOW64.SYS"] = p

    # 6. FAIL: UNWIND_INFO version 2 (Win8+ epilog unwind codes, unsupported on NT 5.2)
    p = guest_dir / "BAD_UNWINDV2.SYS"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_UNWINDV2.SYS",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_pdata=True,
            unwind_version=2,
            imports={"NTOSKRNL.EXE": ["IoCreateDevice"]},
        )
    )
    paths["BAD_UNWINDV2.SYS"] = p

    # 7. FAIL: SEH import (__C_specific_handler / ProbeForRead) with missing .pdata
    p = guest_dir / "BAD_SEH_NOPDATA.SYS"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_SEH_NOPDATA.SYS",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_pdata=False,
            imports={"NTOSKRNL.EXE": ["__C_specific_handler", "ProbeForRead"]},
        )
    )
    paths["BAD_SEH_NOPDATA.SYS"] = p

    # 8. FAIL: Kernel driver with delay-load import, static TLS, and RELOCS_STRIPPED
    p = guest_dir / "BAD_DELAY_TLS.SYS"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_DELAY_TLS.SYS",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe | IMAGE_FILE_RELOCS_STRIPPED,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_relocs=False,
            include_pdata=True,
            include_tls=True,
            imports={"NTOSKRNL.EXE": ["IoCreateDevice"]},
            delay_imports={"HAL.DLL": ["KeQueryPerformanceCounter"]},
        )
    )
    paths["BAD_DELAY_TLS.SYS"] = p

    # 9. FAIL: x86-decorated import, x86-only HAL exports, and UP/MP NTOSKRNL variant mismatch
    p = guest_dir / "BAD_X86_ABI_IMP.SYS"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_X86_ABI_IMP.SYS",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe,
            subsystem=IMAGE_SUBSYSTEM_NATIVE,
            os_version=(5, 2),
            subsystem_version=(5, 2),
            include_pdata=True,
            imports={
                "HAL.DLL": ["KeGetCurrentIrql", "READ_PORT_ULONG"],
                "NTOSKRNL.EXE": ["@IofCompleteRequest@8", "UpOnlyKernelStub"],
            },
        )
    )
    paths["BAD_X86_ABI_IMP.SYS"] = p

    # 10. FAIL: Vista+ (6.0) AMD64 EXE with >8 TB user ImageBase
    p = guest_dir / "BAD_VISTA64.EXE"
    p.write_bytes(
        build_synthetic_pe(
            dll_name="BAD_VISTA64.EXE",
            machine=IMAGE_FILE_MACHINE_AMD64,
            pe32_plus=True,
            characteristics=x64_exe,
            subsystem=IMAGE_SUBSYSTEM_WINDOWS_CUI,
            os_version=(6, 0),
            subsystem_version=(6, 0),
            image_base_override=0x00007FF700000000,
            include_pdata=True,
            imports={"KERNEL32.DLL": ["ExitProcess"]},
        )
    )
    paths["BAD_VISTA64.EXE"] = p

    return paths


def assert_true(cond: bool, msg: str, checks: List[dict]) -> None:
    checks.append({"check": msg, "passed": bool(cond)})
    if not cond:
        raise AssertionError(f"E2E assertion failed: {msg}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Repeatable E2E verifier for GlassXP NT5 (i386 & AMD64) media audits")
    parser.add_argument(
        "--artifact-dir",
        metavar="DIR",
        help="Optional directory to write verifiable E2E JSON/Markdown artifacts (default: temp dir only)",
    )
    parser.add_argument(
        "--w2k-iso",
        metavar="ISO",
        help="Optional path to a genuine original Windows 2000 Pro SP4 x86 ISO for live-media regression checks",
    )
    parser.add_argument(
        "--xp-iso",
        metavar="ISO",
        help="Optional path to a genuine original Windows XP Pro SP3 x86 ISO for live-media regression checks",
    )
    parser.add_argument(
        "--xp64-iso",
        metavar="ISO",
        help="Optional path to a genuine original Windows XP Professional x64 SP2 ISO for additional live-media E2E checks",
    )
    args = parser.parse_args()

    if not shutil.which("xorriso"):
        print("Error: xorriso is required to synthesize ISO9660 test fixtures.", file=sys.stderr)
        return 2

    checks: List[dict] = []
    available_iso_tools = [t for t in ("xorriso", "7zz", "7z", "bsdtar") if shutil.which(t)]
    available_cab_tools = [t for t in ("cabextract", "7zz", "7z", "bsdtar") if shutil.which(t)]

    with tempfile.TemporaryDirectory(prefix="glassxp_media_e2e_") as tmp:
        root = pathlib.Path(tmp)
        iso_2000 = root / "2000_synth.iso"
        iso_xp = root / "xp_synth.iso"
        build_synthetic_iso("win2000", iso_2000, root)
        build_synthetic_iso("winxp", iso_xp, root)

        guests = build_guest_fixtures(root / "guests")
        real_gxpbus = SCRIPT_DIR.parent.parent / "build" / "GXPBUS.EXE"

        # Test 1: Whitelist violation hard-block check
        with WhitelistedNT5Media(iso_2000, compute_iso_sha256=False) as m:
            blocked = False
            try:
                m.extract_i386_batch(["WINNT.SIF"])
            except WhitelistViolationError:
                blocked = True
            assert_true(blocked, "Direct WINNT.SIF extraction raises WhitelistViolationError", checks)

            blocked_pid = False
            try:
                m.extract_i386_batch(["PIDGEN.DL_"])
            except WhitelistViolationError:
                blocked_pid = True
            assert_true(blocked_pid, "Direct PIDGEN.DL_ extraction raises WhitelistViolationError", checks)

        # Test 2: Passing suite (GXPBUS.EXE if built + GOOD_WDM.SYS + GOOD_APP.EXE + GXPSIB.DLL) across BOTH ISOs
        pass_guests = [str(guests["GOOD_WDM.SYS"]), str(guests["GOOD_APP.EXE"]), str(guests["GXPSIB.DLL"])]
        if real_gxpbus.is_file():
            pass_guests.insert(0, str(real_gxpbus))

        pass_json = root / "pass_report.json"
        pass_md = root / "pass_report.md"
        res_pass = run_cli([
            "--w2k-iso", str(iso_2000),
            "--xp-iso", str(iso_xp),
            *[arg for g in pass_guests for arg in ("--guest", g)],
            "--json", str(pass_json),
            "--markdown", str(pass_md),
            "--verbose",
        ])
        assert_true(res_pass.returncode == 0, f"Passing suite exits 0 (rc={res_pass.returncode}, stderr={res_pass.stderr})", checks)
        rep = json.loads(pass_json.read_text(encoding="utf-8"))
        assert_true(rep["overall_passed"] is True, "Passing suite overall_passed == True", checks)

        # Verify OS/SP detection, whitelist audit trail, and network/storage inventories
        w2k_rep, xp_rep = rep["iso_audits"][0], rep["iso_audits"][1]
        assert_true(w2k_rep["identity"]["os_name"] == "Windows 2000" and w2k_rep["identity"]["service_pack"] == "SP4",
                    "Detected Windows 2000 SP4 accurately", checks)
        assert_true(xp_rep["identity"]["os_name"] == "Windows XP" and xp_rep["identity"]["service_pack"] == "SP3",
                    "Detected Windows XP SP3 accurately", checks)

        forbidden_tokens = ("WINNT.SIF", "UNATTEND", "SETUPP.INI", "PIDGEN", "$OEM$", "SUPPORT", "CDROM_NT", "WIN51")
        for iso_r in (w2k_rep, xp_rep):
            extracted = iso_r["whitelist_audit"]["extracted_iso_paths"]
            leaked = [p for p in extracted if any(tok in p.upper() for tok in forbidden_tokens)]
            assert_true(len(leaked) == 0, f"Zero forbidden files extracted from {iso_r['iso_name']} (leaked={leaked})", checks)
            assert_true(iso_r["whitelist_audit"]["non_whitelisted_entries_skipped"] >= 4,
                        f"Non-whitelisted /I386/ decoys skipped on {iso_r['iso_name']}", checks)

        # Verify SP4/SP3 CAB override picked SP4.CAB/SP3.CAB ndis.sys over DRIVER.CAB
        good_wdm_2k = [g for g in w2k_rep["guest_audits"] if g["guest_name"] == "GOOD_WDM.SYS"][0]
        ndis_mod = [m for m in good_wdm_2k["modules"] if m["module"] == "NDIS.SYS"][0]
        assert_true("SP4.CAB" in ndis_mod["variants"][0]["source"],
                    f"SP4.CAB overrode DRIVER.CAB for NDIS.SYS ({ndis_mod['variants'][0]['source']})", checks)

        # Verify forwarded, ordinal, delay-load SZDD, and guest sibling resolutions
        good_app_2k = [g for g in w2k_rep["guest_audits"] if g["guest_name"] == "GOOD_APP.EXE"][0]
        assert_true(good_app_2k["import_summary"]["forwarded"] == 2,
                    "GOOD_APP.EXE verified 2 forwarded exports (HeapAlloc + ForwardByOrd)", checks)
        assert_true(good_app_2k["import_summary"]["delay_load"] == 1,
                    "GOOD_APP.EXE verified 1 delay-load import from SZDD ADVAPI32.DL_", checks)
        assert_true(good_app_2k["import_summary"]["guest_sibling_resolved"] == 1,
                    "GOOD_APP.EXE resolved sibling guest DLL import (GXPSIB.DLL)", checks)

        # Verify Network PCI & Storage inventories (including UTF-16LE NETRTL.IN_ and skipping NetTrans)
        w2k_net = w2k_rep["network_pci_inventory"]
        xp_net = xp_rep["network_pci_inventory"]
        assert_true(w2k_net["unique_pci_ven_dev_count"] == 2 and w2k_net["non_nic_net_infs_skipped"] == 1,
                    "2000 network inventory found 8086:100E + UTF-16LE 10EC:8139 and skipped NetTrans", checks)
        assert_true(xp_net["unique_pci_ven_dev_count"] == 3,
                    "XP network inventory found 3 PCI NICs including 1022:2000", checks)
        w2k_sto = w2k_rep["storage_inventory"]
        notable_sto_map = {r["id"]: r for r in w2k_sto["notable_storage"]}
        assert_true(notable_sto_map["PCI\\CC_0101"]["txtsetup_boot_supported"] and notable_sto_map["PCI\\CC_0101"]["pnp_inf_supported"],
                    "Storage inventory detected PCI\\CC_0101 in both TXTSETUP.SIF and MSHDC.IN_", checks)
        assert_true(not notable_sto_map["PCI\\CC_0106"]["txtsetup_boot_supported"] and not notable_sto_map["PCI\\CC_0106"]["pnp_inf_supported"],
                    "Storage inventory confirmed AHCI (PCI\\CC_0106) absent on vanilla NT5", checks)
        assert_true(notable_sto_map["USB\\CLASS_08"]["pnp_inf_supported"],
                    "Storage inventory detected USB Mass Storage in USBSTOR.IN_", checks)

        # Test 3: XP_ONLY.EXE must FAIL on Win2000 and PASS on WinXP
        xp_only_json = root / "xp_only.json"
        res_xponly = run_cli([
            "--w2k-iso", str(iso_2000),
            "--xp-iso", str(iso_xp),
            "--guest", str(guests["XP_ONLY.EXE"]),
            "--no-inventory",
            "--no-iso-hash",
            "--json", str(xp_only_json),
        ])
        assert_true(res_xponly.returncode == 1, "XP_ONLY.EXE run exits 1 (fails 2000)", checks)
        xr = json.loads(xp_only_json.read_text(encoding="utf-8"))
        w2k_ga = xr["iso_audits"][0]["guest_audits"][0]
        xp_ga = xr["iso_audits"][1]["guest_audits"][0]
        w2k_codes = {f["code"] for f in w2k_ga["pe_findings"]}
        assert_true(not w2k_ga["passed"] and "SUBSYSTEM_VERSION_TOO_HIGH" in w2k_codes and "OS_VERSION_TOO_HIGH" in w2k_codes,
                    "XP_ONLY.EXE flagged SUBSYSTEM_VERSION_TOO_HIGH and OS_VERSION_TOO_HIGH on Win2000", checks)
        assert_true(any(fi["symbol"] == "EncodePointer" for fi in w2k_ga["failed_imports"]),
                    "XP_ONLY.EXE flagged missing EncodePointer on Win2000", checks)
        assert_true(xp_ga["passed"] is True, "XP_ONLY.EXE passed cleanly on WinXP SP3", checks)

        # Test 4: Negative failure modes (HAL variant mismatch, bad .SYS checksum/relocs/UM-import, broken forwarder/case, AMD64 PE32+)
        fail_json = root / "fail_modes.json"
        res_fail = run_cli([
            "--w2k-iso", str(iso_2000),
            "--guest", str(guests["BAD_HAL_VAR.SYS"]),
            "--guest", str(guests["BAD_CHECKSUM.SYS"]),
            "--guest", str(guests["BAD_BROKEN_FWD.EXE"]),
            "--guest", str(guests["BAD_AMD64.EXE"]),
            "--no-inventory",
            "--no-iso-hash",
            "--json", str(fail_json),
        ])
        assert_true(res_fail.returncode == 1, "Negative failure suite exits 1", checks)
        fr = json.loads(fail_json.read_text(encoding="utf-8"))
        by_name = {g["guest_name"]: g for g in fr["iso_audits"][0]["guest_audits"]}

        hal_fi = by_name["BAD_HAL_VAR.SYS"]["failed_imports"]
        assert_true(len(hal_fi) == 1 and hal_fi[0]["status"] == "variant_mismatch",
                    "BAD_HAL_VAR.SYS caught HAL variant_mismatch (present in HALACPI, missing in HAL.DL_)", checks)

        sys_codes = {f["code"] for f in by_name["BAD_CHECKSUM.SYS"]["pe_findings"]}
        assert_true(
            {"SYS_ZERO_CHECKSUM", "SYS_MISSING_RELOCS", "SYS_IMPORTS_USERMODE_DLL"}.issubset(sys_codes),
            f"BAD_CHECKSUM.SYS caught zero checksum, missing relocs, and user-mode import ({sorted(sys_codes)})",
            checks,
        )

        fwd_fis = {fi["symbol"]: fi for fi in by_name["BAD_BROKEN_FWD.EXE"]["failed_imports"]}
        assert_true("BrokenFwd" in fwd_fis and fwd_fis["BrokenFwd"]["status"] == "broken_forwarder",
                    "BAD_BROKEN_FWD.EXE caught broken forwarder chain", checks)
        assert_true(
            "exitprocess" in fwd_fis and "case mismatch" in (fwd_fis["exitprocess"]["variants"][0].get("hint") or ""),
            "BAD_BROKEN_FWD.EXE caught case-sensitive symbol mismatch with diagnostic hint",
            checks,
        )

        x64_codes = {f["code"] for f in by_name["BAD_AMD64.EXE"]["pe_findings"]}
        assert_true(
            {"UNSUPPORTED_MACHINE", "NOT_PE32", "SUBSYSTEM_VERSION_TOO_HIGH"}.issubset(x64_codes),
            f"BAD_AMD64.EXE caught machine, PE32+, and subsystem version errors ({sorted(x64_codes)})",
            checks,
        )

        # Test 5: Media target mismatch detection (XP ISO passed to --w2k-iso)
        res_mismatch = run_cli([
            "--w2k-iso", str(iso_xp),
            "--guest", str(guests["GOOD_WDM.SYS"]),
            "--no-inventory",
            "--no-iso-hash",
        ])
        assert_true(
            res_mismatch.returncode == 1 and "MEDIA_TARGET_MISMATCH" in res_mismatch.stdout,
            "Passing XP ISO to --w2k-iso fails with MEDIA_TARGET_MISMATCH",
            checks,
        )

        # Test 6: Portability across every available ISO and CAB backend on this host (i386)
        backend_matrix: List[dict] = []
        for itool in available_iso_tools:
            for ctool in available_cab_tools:
                r = run_cli([
                    "--iso-tool", itool,
                    "--cab-tool", ctool,
                    "--w2k-iso", str(iso_2000),
                    "--guest", str(guests["GOOD_WDM.SYS"]),
                    "--guest", str(guests["GOOD_APP.EXE"]),
                    "--guest", str(guests["GXPSIB.DLL"]),
                    "--no-inventory",
                    "--no-iso-hash",
                ])
                ok = r.returncode == 0
                backend_matrix.append({"arch": "x86", "iso_tool": itool, "cab_tool": ctool, "passed": ok})
                assert_true(ok, f"x86 backend combination iso={itool}, cab={ctool} passed cleanly", checks)

        # === AMD64 NT 5.2 (Windows XP Professional x64 SP2) E2E Suite ===
        iso_xp64 = root / "xp64_synth.iso"
        build_synthetic_iso_x64(iso_xp64, root)
        iso_xp64_sha1 = hashlib.sha1(iso_xp64.read_bytes()).hexdigest()
        x64_guests = build_x64_guest_fixtures(root / "guests_x64")

        # Test 7: AMD64 whitelist hard-block checks (WINNT.SIF, PIDGEN.DL_, /I386/ WOW64 isolation)
        with WhitelistedNT5Media(iso_xp64, compute_iso_sha256=False, arch="amd64") as m64:
            for denied in ("WINNT.SIF", "PIDGEN.DL_", "WKERNEL32.DL_"):
                blocked = False
                try:
                    m64.extract_media_batch([denied])
                except WhitelistViolationError:
                    blocked = True
                assert_true(blocked, f"AMD64 direct {denied} extraction raises WhitelistViolationError", checks)

        # Test 8: Passing AMD64 PE32+ suite (WDM .SYS, RIP-relative .SYS, NATIVE display .DLL, user EXE+DLL) with --strict-warnings & --expected-sha1
        x64_pass_json = root / "x64_pass_report.json"
        x64_pass_md = root / "x64_pass_report.md"
        res_x64_pass = run_cli_x64([
            "--xp64-iso", str(iso_xp64),
            "--expected-sha1", iso_xp64_sha1,
            "--guest", str(x64_guests["GOOD_WDM64.SYS"]),
            "--guest", str(x64_guests["GOOD_RIPREL64.SYS"]),
            "--guest", str(x64_guests["GOOD_DISP64.DLL"]),
            "--guest", str(x64_guests["GOOD_APP64.EXE"]),
            "--guest", str(x64_guests["GXPSIB64.DLL"]),
            "--strict-warnings",
            "--json", str(x64_pass_json),
            "--markdown", str(x64_pass_md),
            "--verbose",
        ])
        assert_true(
            res_x64_pass.returncode == 0,
            f"AMD64 passing suite (--strict-warnings) exits 0 (rc={res_x64_pass.returncode}, stderr={res_x64_pass.stderr})",
            checks,
        )
        rep64 = json.loads(x64_pass_json.read_text(encoding="utf-8"))
        iso64_r = rep64["iso_audits"][0]
        assert_true(
            iso64_r["identity"]["os_name"] == "Windows XP"
            and iso64_r["identity"]["edition"] == "Professional x64"
            and iso64_r["identity"]["service_pack"] == "SP2",
            "Detected Windows XP Professional x64 SP2 accurately",
            checks,
        )
        x64_extracted = iso64_r["whitelist_audit"]["extracted_iso_paths"]
        x64_leaked = [
            p for p in x64_extracted
            if any(tok in p.upper() for tok in ("WINNT.SIF", "UNATTEND", "SETUPP.INI", "PIDGEN", "$OEM$", "SUPPORT", "WIN51", "/I386/"))
        ]
        assert_true(len(x64_leaked) == 0, f"Zero forbidden or /I386/ files extracted in AMD64 audit (leaked={x64_leaked})", checks)
        wdm64 = [g for g in iso64_r["guest_audits"] if g["guest_name"] == "GOOD_WDM64.SYS"][0]
        ndis64 = [m for m in wdm64["modules"] if m["module"] == "NDIS.SYS"][0]
        assert_true("SP2.CAB" in ndis64["variants"][0]["source"], f"SP2.CAB overrode DRIVER.CAB on AMD64 ({ndis64['variants'][0]['source']})", checks)
        net64 = iso64_r["network_pci_inventory"]
        assert_true(
            net64["unique_pci_ven_dev_count"] == 1 and net64["unique_pci_ids"][0]["pci_id"] == "8086:100E",
            "AMD64 network inventory selected NTamd64 (8086:100E) and excluded NTx86-only (1022:2000)",
            checks,
        )
        sto64 = iso64_r["storage_inventory"]
        sto64_map = {r["id"]: r for r in sto64["notable_storage"]}
        assert_true(
            sto64_map["PCI\\CC_0101"]["txtsetup_boot_supported"] and sto64_map["PCI\\CC_0101"]["pnp_inf_supported"] and sto64_map["USB\\CLASS_08"]["pnp_inf_supported"],
            "AMD64 storage inventory detected NTamd64 IDE (TXTSETUP+INF) and USB Mass Storage",
            checks,
        )

        # Test 9: --drivers-only filter + --expected-sha1 mismatch detection
        drv_only_json = root / "x64_drv_only.json"
        res_drv_only = run_cli_x64([
            "--xp64-iso", str(iso_xp64),
            "--guest", str(x64_guests["GOOD_WDM64.SYS"]),
            "--guest", str(x64_guests["GOOD_DISP64.DLL"]),
            "--guest", str(x64_guests["GOOD_APP64.EXE"]),
            "--guest", str(x64_guests["GXPSIB64.DLL"]),
            "--drivers-only",
            "--no-inventory",
            "--no-iso-hash",
            "--json", str(drv_only_json),
        ])
        drv_names = [g["guest_name"] for g in json.loads(drv_only_json.read_text(encoding="utf-8"))["iso_audits"][0]["guest_audits"]]
        assert_true(
            res_drv_only.returncode == 0 and drv_names == ["GOOD_WDM64.SYS", "GOOD_DISP64.DLL"],
            f"--drivers-only filtered strictly to kernel-mode .SYS and NATIVE .DLL ({drv_names})",
            checks,
        )
        res_bad_sha = run_cli_x64([
            "--xp64-iso", str(iso_xp64),
            "--expected-sha1", "0" * 40,
            "--guest", str(x64_guests["GOOD_WDM64.SYS"]),
            "--no-inventory",
        ])
        assert_true(
            res_bad_sha.returncode == 1 and "ISO_SHA1_MISMATCH" in res_bad_sha.stdout,
            "audit_x64.py --expected-sha1 rejects mismatched ISO digest",
            checks,
        )

        # Test 10: AMD64 negative ABI & import failure modes
        x64_fail_json = root / "x64_fail_modes.json"
        res_x64_fail = run_cli_x64([
            "--xp64-iso", str(iso_xp64),
            "--guest", str(x64_guests["BAD_HIGHLOW64.SYS"]),
            "--guest", str(x64_guests["BAD_UNWINDV2.SYS"]),
            "--guest", str(x64_guests["BAD_SEH_NOPDATA.SYS"]),
            "--guest", str(x64_guests["BAD_DELAY_TLS.SYS"]),
            "--guest", str(x64_guests["BAD_X86_ABI_IMP.SYS"]),
            "--guest", str(x64_guests["BAD_VISTA64.EXE"]),
            "--no-inventory",
            "--no-iso-hash",
            "--json", str(x64_fail_json),
        ])
        assert_true(res_x64_fail.returncode == 1, "AMD64 negative failure suite exits 1", checks)
        fr64 = json.loads(x64_fail_json.read_text(encoding="utf-8"))
        by64 = {g["guest_name"]: g for g in fr64["iso_audits"][0]["guest_audits"]}

        assert_true(
            "AMD64_KERNEL_32BIT_RELOC" in {f["code"] for f in by64["BAD_HIGHLOW64.SYS"]["pe_findings"]},
            "BAD_HIGHLOW64.SYS caught 32-bit HIGHLOW relocation in AMD64 kernel driver",
            checks,
        )
        assert_true(
            "AMD64_UNSUPPORTED_UNWIND_VERSION" in {f["code"] for f in by64["BAD_UNWINDV2.SYS"]["pe_findings"]},
            "BAD_UNWINDV2.SYS caught Win8+ UNWIND_INFO version 2 on NT 5.2",
            checks,
        )
        assert_true(
            "AMD64_MISSING_PDATA_FOR_SEH" in {f["code"] for f in by64["BAD_SEH_NOPDATA.SYS"]["pe_findings"]},
            "BAD_SEH_NOPDATA.SYS caught SEH imports without .pdata",
            checks,
        )
        dt_codes = {f["code"] for f in by64["BAD_DELAY_TLS.SYS"]["pe_findings"]}
        assert_true(
            {"KERNEL_DELAY_IMPORT_UNSUPPORTED", "KERNEL_TLS_UNSUPPORTED", "SYS_RELOCS_STRIPPED"}.issubset(dt_codes),
            f"BAD_DELAY_TLS.SYS caught kernel delay-load, TLS, and RELOCS_STRIPPED ({sorted(dt_codes)})",
            checks,
        )
        x86_imp_codes = {f["code"] for f in by64["BAD_X86_ABI_IMP.SYS"]["pe_findings"]}
        x86_imp_fails = {(fi["module"], fi["symbol"]): fi for fi in by64["BAD_X86_ABI_IMP.SYS"]["failed_imports"]}
        assert_true(
            "AMD64_X86_DECORATED_IMPORT" in x86_imp_codes
            and ("HAL.DLL", "KeGetCurrentIrql") in x86_imp_fails
            and "CR8" in (x86_imp_fails[("HAL.DLL", "KeGetCurrentIrql")]["variants"][0].get("hint") or "")
            and ("NTOSKRNL.EXE", "UpOnlyKernelStub") in x86_imp_fails
            and x86_imp_fails[("NTOSKRNL.EXE", "UpOnlyKernelStub")]["status"] == "variant_mismatch",
            "BAD_X86_ABI_IMP.SYS caught x86-decorated import, x86-only HAL intrinsic + CR8 hint, and UP/MP NTOSKRNL variant_mismatch",
            checks,
        )
        v64_codes = {f["code"] for f in by64["BAD_VISTA64.EXE"]["pe_findings"]}
        assert_true(
            {"SUBSYSTEM_VERSION_TOO_HIGH", "OS_VERSION_TOO_HIGH", "AMD64_INVALID_USER_IMAGEBASE"}.issubset(v64_codes),
            f"BAD_VISTA64.EXE caught Vista 6.0 versions and >8 TB user ImageBase ({sorted(v64_codes)})",
            checks,
        )

        # Test 11: Cross-arch protection (xp64 ISO rejected by x86 nt5_media_audit.py; x86 ISO rejected by audit_x64.py)
        res_x64_in_x86 = run_cli(["--iso", str(iso_xp64), "--guest", str(guests["GOOD_APP.EXE"]), "--no-inventory", "--no-iso-hash"])
        assert_true(res_x64_in_x86.returncode != 0, "Passing XP x64 ISO to x86 nt5_media_audit.py fails safely", checks)
        res_x86_in_x64 = run_cli_x64(["--xp64-iso", str(iso_xp), "--guest", str(x64_guests["GOOD_WDM64.SYS"]), "--no-inventory", "--no-iso-hash"])
        assert_true(res_x86_in_x64.returncode == 2, "Passing x86 XP ISO to audit_x64.py exits 2 (missing /AMD64/)", checks)

        # Test 12: AMD64 portability across every available ISO and CAB backend on this host
        for itool in available_iso_tools:
            for ctool in available_cab_tools:
                r = run_cli_x64([
                    "--iso-tool", itool,
                    "--cab-tool", ctool,
                    "--xp64-iso", str(iso_xp64),
                    "--guest", str(x64_guests["GOOD_WDM64.SYS"]),
                    "--guest", str(x64_guests["GOOD_APP64.EXE"]),
                    "--guest", str(x64_guests["GXPSIB64.DLL"]),
                    "--no-inventory",
                    "--no-iso-hash",
                ])
                ok = r.returncode == 0
                backend_matrix.append({"arch": "amd64", "iso_tool": itool, "cab_tool": ctool, "passed": ok})
                assert_true(ok, f"amd64 backend combination iso={itool}, cab={ctool} passed cleanly", checks)

        # Test 13 (optional live media): audit actual build/ & build/x64 against real original ISOs if provided
        real_x64_dir = SCRIPT_DIR.parent.parent / "build" / "x64"
        real_build_dir = SCRIPT_DIR.parent.parent / "build"
        real_x64_audited = False
        real_x86_audited = False
        real_x64_json = root / "real_x64_audit.json"
        real_x86_json = root / "real_x86_audit.json"
        if args.xp64_iso and pathlib.Path(args.xp64_iso).expanduser().is_file() and real_x64_dir.is_dir():
            r_live = run_cli_x64([
                "--xp64-iso", str(pathlib.Path(args.xp64_iso).expanduser()),
                "--guest", str(real_x64_dir),
                "--no-inventory",
                "--json", str(real_x64_json),
            ])
            real_x64_audited = True
            assert_true(
                r_live.returncode == 0,
                f"Live XP x64 SP2 ISO audit of actual build/x64 binaries passed (rc={r_live.returncode})",
                checks,
            )
        live_x86_args: List[str] = []
        if args.w2k_iso and pathlib.Path(args.w2k_iso).expanduser().is_file():
            live_x86_args.extend(["--w2k-iso", str(pathlib.Path(args.w2k_iso).expanduser())])
        if args.xp_iso and pathlib.Path(args.xp_iso).expanduser().is_file():
            live_x86_args.extend(["--xp-iso", str(pathlib.Path(args.xp_iso).expanduser())])
        live_x86_guests = [
            p for p in (real_build_dir / "GXP.SYS", real_build_dir / "GXPBUS.EXE", real_build_dir / "display" / "gxpvbe.sys")
            if p.is_file()
        ]
        if live_x86_args and live_x86_guests:
            r_live32 = run_cli([
                *live_x86_args,
                *[arg for g in live_x86_guests for arg in ("--guest", str(g))],
                "--no-inventory",
                "--no-iso-hash",
                "--json", str(real_x86_json),
            ])
            real_x86_audited = True
            assert_true(
                r_live32.returncode == 0,
                f"Live i386 NT5 ISO regression audit of actual build/ binaries passed (rc={r_live32.returncode})",
                checks,
            )

        # Emit verifiable E2E summary artifact if requested
        e2e_summary = {
            "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "all_passed": all(c["passed"] for c in checks),
            "checks_total": len(checks),
            "checks_passed": sum(1 for c in checks if c["passed"]),
            "real_gxpbus_audited": real_gxpbus.is_file(),
            "real_x86_build_audited": real_x86_audited,
            "real_x64_build_audited": real_x64_audited,
            "backend_matrix": backend_matrix,
            "checks": checks,
        }
        if args.artifact_dir:
            art = pathlib.Path(args.artifact_dir).expanduser().resolve()
            art.mkdir(parents=True, exist_ok=True)
            (art / "e2e-summary.json").write_text(json.dumps(e2e_summary, indent=2) + "\n", encoding="utf-8")
            shutil.copy2(pass_json, art / "synthetic-pass-audit.json")
            shutil.copy2(pass_md, art / "synthetic-pass-audit.md")
            shutil.copy2(fail_json, art / "synthetic-fail-modes.json")
            shutil.copy2(x64_pass_json, art / "synthetic-x64-pass-audit.json")
            shutil.copy2(x64_pass_md, art / "synthetic-x64-pass-audit.md")
            shutil.copy2(x64_fail_json, art / "synthetic-x64-fail-modes.json")
            if real_x64_audited and real_x64_json.is_file():
                shutil.copy2(real_x64_json, art / "live-x64-build-audit.json")
            if real_x86_audited and real_x86_json.is_file():
                shutil.copy2(real_x86_json, art / "live-x86-build-audit.json")

        print(f"E2E Verification PASS: {e2e_summary['checks_passed']}/{e2e_summary['checks_total']} assertions passed.")
        print(f"  Real build/GXPBUS.EXE audited: {e2e_summary['real_gxpbus_audited']}")
        print(f"  Real build/ audited vs live Win2k/XP x86 ISOs: {e2e_summary['real_x86_build_audited']}")
        print(f"  Real build/x64 audited vs live XP x64 ISO: {e2e_summary['real_x64_build_audited']}")
        print(
            "  Backends verified: "
            + ", ".join(f"{b['arch']}:{b['iso_tool']}+{b['cab_tool']}" for b in backend_matrix)
        )
        if args.artifact_dir:
            print(f"  Artifacts written to: {pathlib.Path(args.artifact_dir).expanduser().resolve()}")
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
