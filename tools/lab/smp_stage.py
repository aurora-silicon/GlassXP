#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Stage an offline Windows 2000 SP4 or XP SP3 x86 SMP boot copy.

Produces a private, disposable 3072 MiB FAT32 lab image with matching Service
Pack MP kernel (NTKRNLMP.EXE on 2000 or NTKRPAMP.EXE on XP) with
HALMPS.DLL (default, MPS multiprocessor with ACPI off)
or HALMACPI.DLL (opt-in, requires an ACPI-installed guest) selected via
BOOT.INI /kernel= and /hal=, while keeping the original boot entry and
unmodified system kernel/HAL intact.

Never mounts or modifies the input disk, never patches Microsoft binaries,
never alters licensing/activation state, and fails closed on any mismatch.
"""

from __future__ import annotations

import argparse
import array
import dataclasses
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from typing import Dict, List, Optional, Sequence, Tuple

sys.dont_write_bytecode = True

SIZE = 3072 << 20
FIRST = 63
FAT_OFFSET = FIRST * 512

IMAGE_FILE_MACHINE_I386 = 0x014C
IMAGE_FILE_DLL = 0x2000
IMAGE_FILE_UP_SYSTEM_ONLY = 0x4000
PE32_MAGIC = 0x010B
IMAGE_SUBSYSTEM_NATIVE = 1

DIR_EXPORT = 0
DIR_IMPORT = 1
DIR_RESOURCE = 2
DIR_BASERELOC = 5
DIR_LOAD_CONFIG = 10

RT_VERSION = 16
VS_FFI_SIGNATURE = 0xFEEF04BD

# Pinned English retail Windows 2000 Pro SP4 (ZRMPFPP_EN) and English volume
# Windows XP Pro SP3 (GRTMPVOL_EN) media metadata from docs/media.md.
EDITIONS: Dict[str, dict] = {
    "2000": {
        "guest_name": "win2k",
        "banner": b"Microsoft Windows 2000 Professional",
        "os_version": (5, 0),
        "build_prefix": (5, 0, 2195),
        "sp_label": "SP4",
        "sp_cab": "SP4.CAB",
        "sp_cab_disk_path": "WINNT/Driver Cache/i386/sp4.cab",
        "iso_sha256": "e3816f6e80b66ff686ead03eeafffe9daf020a5e4717b8bd4736b7c51733ba22",
        "sp_cab_sha256": "8f4f4e24813ebd380b23b33e28b97736e4558d4f08ec5a5aa2ea90190d84e3c8",
        "installed_kernel_ver": (5, 0, 2195, 6717),
        "installed_kernel_sha256": "80a8ccf2aa9dfb05408ac35d97fdb227c29f81cb329417eb1c43451f33b6271e",
        "mp_kernel": {
            "iso_path": "/I386/NTKRNLMP.EX_",
            "cab_name": "ntkrnlmp.exe",
            "dest_name": "NTKRNLMP.EXE",
            "orig_name": "ntkrnlmp.exe",
            "version": (5, 0, 2195, 6717),
            "sha256": "4b7dfd1c2ad3213eeab5d70edab865d0a9a4d60344aa15ce3d70c04eab2dd16f",
        },
        "hals": {
            "mps": {
                "iso_path": "/I386/HALMPS.DL_",
                "cab_name": "halmps.dll",
                "dest_name": "HALMPS.DLL",
                "orig_name": "halmps.dll",
                "menu_tag": "MPS SMP",
                "requires_acpi": False,
                "version": (5, 0, 2195, 6691),
                "sha256": "1a5d0ad6fc56a029980a634a6b3b275ce07afc0fd7816f517bf6258f6a0ca817",
            },
            "macpi": {
                "iso_path": "/I386/HALMACPI.DL_",
                "cab_name": "halmacpi.dll",
                "dest_name": "HALMACPI.DLL",
                "orig_name": "halmacpi.dll",
                "menu_tag": "ACPI SMP",
                "requires_acpi": True,
                "version": (5, 0, 2195, 6691),
                "sha256": "869542caf5780041f2f14d621c335d016155819d191440acc028bfe51eda8ca5",
            },
        },
        # Windows 2000 UP Setup strips x86 LOCK prefixes (0xF0 -> 0x90) on disk
        # in the LockPrefixTable of kernel32.dll, ntdll.dll, and win32k.sys.
        # Booting NTKRNLMP.EXE with >1 active CPU triggers STOP 0xC0000249
        # (STATUS_IMAGE_MP_UP_MISMATCH) unless unmodified SP4 copies from
        # HAL.INF [MP.CopyFiles] are restored.
        "mp_companions": {
            "kernel32.dll": {
                "cab_name": "kernel32.dll",
                "version": (5, 0, 2195, 6688),
                "sha256": "0dd366a7d74b47585979b496ebf918ff143c4df3ca40eb37e2d2d6d36b80cbad",
                "expected_locks": 5,
            },
            "ntdll.dll": {
                "cab_name": "ntdll.dll",
                "version": (5, 0, 2195, 6685),
                "sha256": "9ae83d1944415cdba067ae76ae554c5803a0135eace1240e7ebe3023c2101761",
                "expected_locks": 7,
            },
            "win32k.sys": {
                "cab_name": "win32k.sys",
                "version": (5, 0, 2195, 6708),
                "sha256": "f36bd8eb8251a3e5d22c539aa64636f4dc96e9f218b637f3253f667172b95c76",
                "expected_locks": 6,
            },
            "winsrv.dll": {
                "cab_name": "winsrv.dll",
                "version": (5, 0, 2195, 6699),
                "sha256": "26cf49582b821add92bdce047bb871303311af4d31894ac9b69d40c203f6e6a7",
                "expected_locks": 0,
            },
        },
        "verify_no_stripped_locks": (),
    },
    "xp": {
        "guest_name": "winxp",
        "banner": b"Microsoft Windows XP Professional",
        "os_version": (5, 1),
        "build_prefix": (5, 1, 2600),
        "sp_label": "SP3",
        "sp_cab": "SP3.CAB",
        "sp_cab_disk_path": "WINNT/Driver Cache/i386/sp3.cab",
        "iso_sha256": "fd8c8d42c1581e8767217fe800bfc0d5649c0ad20d754c927d6c763e446d1927",
        "sp_cab_sha256": "0342bd87770400b214003e18abb6026adec6d28943cb6e10582557377415256a",
        "installed_kernel_ver": (5, 1, 2600, 5512),
        "installed_kernel_sha256": "6005a1a1db35481612ef76856a609954990f058bfc42dfa7b0d43402bf3f3dcf",
        "mp_kernel": {
            "cab_name": "ntkrpamp.exe",
            "dest_name": "NTKRPAMP.EXE",
            "orig_name": "ntkrpamp.exe",
            "version": (5, 1, 2600, 5512),
            "sha256": "745f710fa3788db04e1f4370b75fee8b25bd64877fb2e4244a3c54eef061968e",
        },
        "hals": {
            "mps": {
                "iso_path": "/I386/HALMPS.DL_",
                "cab_name": "halmps.dll",
                "dest_name": "HALMPS.DLL",
                "orig_name": "halmps.dll",
                "menu_tag": "MPS SMP",
                "requires_acpi": False,
                "version": (5, 1, 2600, 5512),
                "sha256": "e5a6b1fcd1a82161e4c9915ce2489112dacce985dbb3bd20b934ce253f7db143",
            },
            "macpi": {
                "iso_path": "/I386/HALMACPI.DL_",
                "cab_name": "halmacpi.dll",
                "dest_name": "HALMACPI.DLL",
                "orig_name": "halmacpi.dll",
                "menu_tag": "ACPI SMP",
                "requires_acpi": True,
                "version": (5, 1, 2600, 5512),
                "sha256": "034f6e289d979189553f44b7cf92e4f5c7a761248d50e22c9dcde8313654b279",
            },
        },
        "mp_companions": {},
        "verify_no_stripped_locks": ("kernel32.dll", "ntdll.dll", "win32k.sys", "winsrv.dll"),
    },
}


class StageError(RuntimeError):
    """Fail-closed error during SMP staging or validation."""


@dataclasses.dataclass
class PEImage:
    label: str
    size: int
    sha256: str
    machine: int
    characteristics: int
    os_version: Tuple[int, int]
    subsystem: int
    stored_checksum: int
    computed_checksum: int
    checksum_valid: bool
    has_relocs: bool
    file_version: Optional[Tuple[int, int, int, int]]
    product_version: Optional[Tuple[int, int, int, int]]
    version_strings: Dict[str, str]
    export_dll_name: Optional[str]
    exports_by_name: Dict[str, int]
    imports: List[Tuple[str, str]]
    lock_prefix_total: int
    lock_prefix_f0: int
    lock_prefix_90: int

    @property
    def file_version_str(self) -> Optional[str]:
        if self.file_version is None:
            return None
        return ".".join(str(x) for x in self.file_version)

    @property
    def product_version_str(self) -> Optional[str]:
        if self.product_version is None:
            return None
        return ".".join(str(x) for x in self.product_version)

    def summary(self, filename: str) -> dict:
        return {
            "filename": filename,
            "size": self.size,
            "sha256": self.sha256,
            "file_version": self.file_version_str,
            "product_version": self.product_version_str,
            "original_filename": self.version_strings.get("OriginalFilename"),
            "checksum_valid": self.checksum_valid,
            "lock_prefixes": {
                "total": self.lock_prefix_total,
                "lock_0xf0": self.lock_prefix_f0,
                "nop_0x90": self.lock_prefix_90,
            },
        }


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        while True:
            chunk = stream.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def run_cmd(*args: str, data: Optional[bytes] = None, check: bool = True) -> subprocess.CompletedProcess:
    proc = subprocess.run(
        [str(a) for a in args],
        input=data,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if check and proc.returncode != 0:
        err = proc.stderr.decode("utf-8", errors="replace").strip()
        raise StageError(f"command failed ({args[0]} rc={proc.returncode}): {err or 'no stderr'}")
    return proc


def check_required_tools(need_xorriso: bool) -> None:
    tools = ["mtype", "mcopy", "mdir", "mattrib", "7z", "hivexsh"]
    if need_xorriso:
        tools.append("xorriso")
    missing = [t for t in tools if shutil.which(t) is None]
    if missing:
        raise StageError(f"missing required host tools: {', '.join(missing)}")


def compute_pe_checksum(data: bytes, checksum_offset: int) -> int:
    n = len(data)
    if n == 0:
        return 0
    padded = data + (b"\x00" if (n & 1) else b"")
    words = array.array("H")
    words.frombytes(padded)
    if sys.byteorder != "little":
        words.byteswap()
    total = sum(words)
    for pos in range(checksum_offset, checksum_offset + 4):
        if 0 <= pos < len(padded):
            shift = 8 if (pos & 1) else 0
            total -= padded[pos] << shift
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return (total + n) & 0xFFFFFFFF


def _read_c_string(data: bytes, offset: int, max_len: int = 512) -> Optional[str]:
    if offset < 0 or offset >= len(data):
        return None
    end = data.find(b"\x00", offset, min(len(data), offset + max_len))
    if end == -1:
        return None
    return data[offset:end].decode("ascii", errors="replace")


def _normalize_module(raw: str) -> str:
    cleaned = raw.strip().upper()
    if not cleaned:
        return ""
    if cleaned.endswith("."):
        return cleaned[:-1]
    if "." not in cleaned:
        return cleaned + ".DLL"
    return cleaned


def parse_pe32(data: bytes, label: str) -> PEImage:
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise StageError(f"{label}: missing MZ header")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew < 0x40 or e_lfanew + 24 > len(data) or data[e_lfanew : e_lfanew + 4] != b"PE\x00\x00":
        raise StageError(f"{label}: invalid PE header")

    machine, num_sections, _ts, _sp, _ns, opt_sz, chars = struct.unpack_from("<HHIIIHH", data, e_lfanew + 4)
    opt_off = e_lfanew + 24
    if opt_sz < 96 or opt_off + opt_sz > len(data):
        raise StageError(f"{label}: invalid PE32 optional header size")
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != PE32_MAGIC:
        raise StageError(f"{label}: expected PE32 (0x10B), got 0x{magic:04x}")

    image_base = struct.unpack_from("<I", data, opt_off + 28)[0]
    os_maj, os_min = struct.unpack_from("<HH", data, opt_off + 40)
    size_of_headers = struct.unpack_from("<I", data, opt_off + 60)[0]
    stored_csum = struct.unpack_from("<I", data, opt_off + 64)[0]
    subsys = struct.unpack_from("<H", data, opt_off + 68)[0]
    num_dirs = struct.unpack_from("<I", data, opt_off + 92)[0]
    dd_off = opt_off + 96
    max_dirs = min(num_dirs, 16, max(0, (opt_off + opt_sz - dd_off) // 8))
    dirs = [struct.unpack_from("<II", data, dd_off + i * 8) for i in range(max_dirs)]

    def get_dir(idx: int) -> Tuple[int, int]:
        return dirs[idx] if idx < len(dirs) else (0, 0)

    computed_csum = compute_pe_checksum(data, opt_off + 64)
    has_relocs = get_dir(DIR_BASERELOC)[0] != 0 and get_dir(DIR_BASERELOC)[1] > 0

    sec_off = opt_off + opt_sz
    if num_sections > 256 or sec_off + num_sections * 40 > len(data):
        raise StageError(f"{label}: invalid section table")
    sections: List[Tuple[int, int, int, int]] = []
    for i in range(num_sections):
        so = sec_off + i * 40
        vsz, va, rsz, ro = struct.unpack_from("<IIII", data, so + 8)
        sections.append((va, max(vsz, rsz), ro, rsz))

    def rva_to_off(rva: int) -> Optional[int]:
        if rva < 0:
            return None
        if rva < size_of_headers and rva < len(data):
            return rva
        for va, span, ro, rsz in sections:
            if span and va <= rva < va + span:
                delta = rva - va
                if delta < rsz and ro + delta < len(data):
                    return ro + delta
                return None
        return None

    # Parse RT_VERSION (VS_FIXEDFILEINFO + StringFileInfo tree)
    file_ver = None
    prod_ver = None
    ver_strings: Dict[str, str] = {}
    rsrc_rva, rsrc_sz = get_dir(DIR_RESOURCE)
    if rsrc_rva and rsrc_sz >= 16:
        rsrc_base = rva_to_off(rsrc_rva)
        if rsrc_base is not None:
            def read_dir(rel: int) -> List[Tuple[int, int]]:
                o = rsrc_base + rel
                if o < 0 or o + 16 > len(data):
                    return []
                _, _, _, _, nn, ni = struct.unpack_from("<IIHHHH", data, o)
                total = nn + ni
                if total > 4096 or o + 16 + total * 8 > len(data):
                    return []
                return [struct.unpack_from("<II", data, o + 16 + i * 8) for i in range(total)]

            ver_sub = next(
                (v & 0x7FFFFFFF for k, v in read_dir(0) if (k & 0x80000000) == 0 and k == RT_VERSION and (v & 0x80000000)),
                None,
            )
            lang_sub = (
                next((v & 0x7FFFFFFF for _, v in read_dir(ver_sub) if v & 0x80000000), None)
                if ver_sub is not None
                else None
            )
            de_rel = (
                next((v for _, v in read_dir(lang_sub) if not (v & 0x80000000)), None)
                if lang_sub is not None
                else None
            )
            if de_rel is not None and rsrc_base + de_rel + 16 <= len(data):
                brva, bsz, _, _ = struct.unpack_from("<IIII", data, rsrc_base + de_rel)
                boff = rva_to_off(brva)
                if boff is not None and bsz >= 52 and boff + bsz <= len(data):
                    blob = data[boff : boff + min(bsz, 65536)]
                    sig = struct.pack("<I", VS_FFI_SIGNATURE)
                    pos = 0
                    while True:
                        idx = blob.find(sig, pos)
                        if idx == -1 or idx + 52 > len(blob):
                            break
                        if idx % 4 == 0:
                            _, _, fv_ms, fv_ls, pv_ms, pv_ls = struct.unpack_from("<IIIIII", blob, idx)
                            file_ver = (
                                (fv_ms >> 16) & 0xFFFF,
                                fv_ms & 0xFFFF,
                                (fv_ls >> 16) & 0xFFFF,
                                fv_ls & 0xFFFF,
                            )
                            prod_ver = (
                                (pv_ms >> 16) & 0xFFFF,
                                pv_ms & 0xFFFF,
                                (pv_ls >> 16) & 0xFFFF,
                                pv_ls & 0xFFFF,
                            )
                            break
                        pos = idx + 1

                    def walk_ver(cur: int, end: int, depth: int = 0) -> None:
                        while cur + 6 <= end:
                            wlen, wval, wtype = struct.unpack_from("<HHH", blob, cur)
                            if wlen < 6 or cur + wlen > end:
                                break
                            kpos = cur + 6
                            kend = kpos
                            while kend + 1 < cur + wlen and blob[kend : kend + 2] != b"\x00\x00":
                                kend += 2
                            key = blob[kpos:kend].decode("utf-16le", errors="replace")
                            vpos = ((kend + 2) + 3) & ~3
                            if depth == 3 and wtype == 1:
                                vbytes = blob[vpos : min(cur + wlen, vpos + wval * 2)]
                                ver_strings[key] = vbytes.decode("utf-16le", errors="replace").rstrip("\x00")
                            else:
                                cpos = vpos
                                if depth == 0 and wval:
                                    cpos = (vpos + wval + 3) & ~3
                                walk_ver(cpos, cur + wlen, depth + 1)
                            cur = (cur + wlen + 3) & ~3

                    walk_ver(0, len(blob), 0)

    # Parse exports
    export_dll_name = None
    exports_by_name: Dict[str, int] = {}
    exp_rva, exp_sz = get_dir(DIR_EXPORT)
    if exp_rva and exp_sz >= 40:
        eo = rva_to_off(exp_rva)
        if eo is not None and eo + 40 <= len(data):
            _, _, _, _, name_rva, ord_base, n_funcs, n_names, af_rva, an_rva, ao_rva = struct.unpack_from(
                "<IIHHIIIIIII", data, eo
            )
            if name_rva:
                no = rva_to_off(name_rva)
                if no is not None:
                    export_dll_name = _read_c_string(data, no)
            if n_names <= 65536 and n_funcs <= 65536 and n_names:
                ano = rva_to_off(an_rva)
                aoo = rva_to_off(ao_rva)
                afo = rva_to_off(af_rva)
                if (
                    ano is not None
                    and aoo is not None
                    and afo is not None
                    and ano + n_names * 4 <= len(data)
                    and aoo + n_names * 2 <= len(data)
                    and afo + n_funcs * 4 <= len(data)
                ):
                    for i in range(n_names):
                        srva = struct.unpack_from("<I", data, ano + i * 4)[0]
                        fidx = struct.unpack_from("<H", data, aoo + i * 2)[0]
                        so = rva_to_off(srva)
                        if so is not None and fidx < n_funcs:
                            sname = _read_c_string(data, so)
                            if sname:
                                exports_by_name[sname] = ord_base + fidx

    # Parse imports
    imports: List[Tuple[str, str]] = []
    imp_rva, imp_sz = get_dir(DIR_IMPORT)
    if imp_rva and imp_sz >= 20:
        io = rva_to_off(imp_rva)
        if io is not None:
            cursor = io
            for _ in range(1024):
                if cursor + 20 > len(data):
                    break
                oft, _, _, nrva, ft = struct.unpack_from("<IIIII", data, cursor)
                cursor += 20
                if oft == 0 and nrva == 0 and ft == 0:
                    break
                if nrva == 0:
                    continue
                no = rva_to_off(nrva)
                raw_mod = _read_c_string(data, no) if no is not None else None
                if not raw_mod:
                    continue
                mod = _normalize_module(raw_mod)
                thunk_rva = oft if oft else ft
                to = rva_to_off(thunk_rva)
                if to is None:
                    continue
                tcur = to
                for _ in range(16384):
                    if tcur + 4 > len(data):
                        break
                    val = struct.unpack_from("<I", data, tcur)[0]
                    tcur += 4
                    if val == 0:
                        break
                    if val & 0x80000000:
                        imports.append((mod, f"#{val & 0xFFFF}"))
                    else:
                        ibo = rva_to_off(val)
                        if ibo is not None and ibo + 3 <= len(data):
                            sym = _read_c_string(data, ibo + 2)
                            if sym:
                                imports.append((mod, sym))

    # Parse IMAGE_LOAD_CONFIG_DIRECTORY32.LockPrefixTable (offset +0x20)
    lp_total = 0
    lp_f0 = 0
    lp_90 = 0
    lc_rva, lc_sz = get_dir(DIR_LOAD_CONFIG)
    if lc_rva and lc_sz >= 36:
        lco = rva_to_off(lc_rva)
        if lco is not None and lco + 36 <= len(data):
            lpt_va = struct.unpack_from("<I", data, lco + 32)[0]
            if lpt_va and lpt_va >= image_base:
                lpto = rva_to_off(lpt_va - image_base)
                if lpto is not None:
                    cur = lpto
                    while cur + 4 <= len(data) and lp_total < 256:
                        va = struct.unpack_from("<I", data, cur)[0]
                        cur += 4
                        if va == 0:
                            break
                        if va < image_base:
                            break
                        bo = rva_to_off(va - image_base)
                        if bo is not None and bo < len(data):
                            lp_total += 1
                            if data[bo] == 0xF0:
                                lp_f0 += 1
                            elif data[bo] == 0x90:
                                lp_90 += 1

    return PEImage(
        label=label,
        size=len(data),
        sha256=hashlib.sha256(data).hexdigest(),
        machine=machine,
        characteristics=chars,
        os_version=(os_maj, os_min),
        subsystem=subsys,
        stored_checksum=stored_csum,
        computed_checksum=computed_csum,
        checksum_valid=(stored_csum == computed_csum),
        has_relocs=has_relocs,
        file_version=file_ver,
        product_version=prod_ver,
        version_strings=ver_strings,
        export_dll_name=export_dll_name,
        exports_by_name=exports_by_name,
        imports=imports,
        lock_prefix_total=lp_total,
        lock_prefix_f0=lp_f0,
        lock_prefix_90=lp_90,
    )


def check_layout(path: Path) -> None:
    if path.is_symlink() or not path.is_file():
        raise StageError("expected a regular non-symlink disk image")
    st = path.stat()
    if st.st_size != SIZE or (st.st_mode & 0o222):
        raise StageError("expected a read-only 3072 MiB checkpoint image (chmod 400)")
    with path.open("rb") as disk:
        mbr = disk.read(512)
        disk.seek(FAT_OFFSET)
        vbr = disk.read(512)
    if (
        mbr[510:] != b"\x55\xaa"
        or mbr[446] != 128
        or mbr[450] not in (11, 12)
        or any(mbr[462:510])
        or vbr[510:] != b"\x55\xaa"
        or struct.unpack_from("<II", mbr, 454) != (FIRST, SIZE // 512 - FIRST)
        or struct.unpack_from("<H", vbr, 11)[0] != 512
        or struct.unpack_from("<II", vbr, 28) != (FIRST, SIZE // 512 - FIRST)
        or vbr[82:90] != b"FAT32   "
    ):
        raise StageError("unexpected partition table or FAT32 geometry")


def fat_read(vol: str, path: str) -> bytes:
    return run_cmd("mtype", "-i", vol, "::/" + path).stdout


def fat_write(vol: str, path: str, data: bytes) -> None:
    run_cmd("mcopy", "-o", "-i", vol, "-", "::/" + path, data=data)
    if fat_read(vol, path) != data:
        raise StageError(f"FAT readback mismatch for ::/{path}")


def fat_list_names(vol: str, directory: str) -> List[str]:
    out = run_cmd("mdir", "-a", "-b", "-i", vol, "::/" + directory).stdout.decode("latin1")
    names = []
    for line in out.splitlines():
        item = line.strip()
        if not item:
            continue
        item = item.rstrip("/")
        names.append(item.rsplit("/", 1)[-1].lower())
    return names


def fat_exists(vol: str, path: str) -> bool:
    proc = run_cmd("mdir", "-a", "-b", "-i", vol, "::/" + path, check=False)
    return proc.returncode == 0


def inspect_acpi_readiness(vol: str, work_dir: Path) -> dict:
    """Inspect whether the guest disk was installed with ACPI enabled."""
    acpi_sys_present = fat_exists(vol, "WINNT/system32/drivers/acpi.sys")
    hive = work_dir / "SYSTEM.ro"
    hive.write_bytes(fat_read(vol, "WINNT/system32/config/SYSTEM"))

    select_out = run_cmd("hivexsh", str(hive), data=b"cd Select\nlsval\n").stdout.decode("latin1")
    current_cs = None
    default_cs = None
    for line in select_out.splitlines():
        m = re.match(r'^"(Current|Default)"=dword:([0-9a-fA-F]{8})$', line.strip())
        if m:
            if m.group(1) == "Current":
                current_cs = int(m.group(2), 16)
            elif m.group(1) == "Default":
                default_cs = int(m.group(2), 16)
    if current_cs is None or current_cs != default_cs or not 1 <= current_cs <= 999:
        raise StageError(f"unexpected SYSTEM\\Select control set (Current={current_cs}, Default={default_cs})")
    cs_name = f"ControlSet{current_cs:03d}"

    acpi_start = None
    p_acpi = run_cmd("hivexsh", str(hive), data=f"cd {cs_name}\\Services\\ACPI\nlsval\n".encode("ascii"), check=False)
    if p_acpi.returncode == 0:
        for line in p_acpi.stdout.decode("latin1").splitlines():
            m = re.match(r'^"Start"=dword:([0-9a-fA-F]{8})$', line.strip())
            if m:
                acpi_start = int(m.group(1), 16)

    p_enum = run_cmd("hivexsh", str(hive), data=f"cd {cs_name}\\Enum\\ACPI_HAL\nls\n".encode("ascii"), check=False)
    acpi_hal_enum = p_enum.returncode == 0 and bool(p_enum.stdout.strip())

    hal_id = None
    p_hal = run_cmd(
        "hivexsh",
        str(hive),
        data=f"cd {cs_name}\\Control\\Class\\{{4D36E966-E325-11CE-BFC1-08002BE10318}}\\0000\nlsval\n".encode("ascii"),
        check=False,
    )
    if p_hal.returncode == 0:
        for line in p_hal.stdout.decode("latin1").splitlines():
            m = re.match(r'^"MatchingDeviceId"="([^"]+)"$', line.strip())
            if m:
                hal_id = m.group(1).lower()

    acpi_ready = bool(acpi_sys_present and acpi_start == 0 and acpi_hal_enum)
    return {
        "control_set": cs_name,
        "acpi_sys_present": acpi_sys_present,
        "acpi_service_start": acpi_start,
        "acpi_hal_enum_present": acpi_hal_enum,
        "installed_hal_id": hal_id,
        "acpi_ready": acpi_ready,
    }


def verify_kernel_or_hal(
    pe: PEImage,
    *,
    edition_cfg: dict,
    expected_orig_name: str,
    expected_version: Tuple[int, int, int, int],
    expected_sha256: str,
    is_dll: bool,
    expected_export_dll: str,
) -> None:
    if pe.machine != IMAGE_FILE_MACHINE_I386:
        raise StageError(f"{pe.label}: wrong machine 0x{pe.machine:04x} (expected x86 i386)")
    if pe.subsystem != IMAGE_SUBSYSTEM_NATIVE:
        raise StageError(f"{pe.label}: wrong subsystem {pe.subsystem} (expected NATIVE=1)")
    if pe.os_version != edition_cfg["os_version"]:
        raise StageError(f"{pe.label}: OS version {pe.os_version} does not match {edition_cfg['os_version']}")
    if not pe.checksum_valid:
        raise StageError(f"{pe.label}: invalid PE checksum (stored=0x{pe.stored_checksum:08x}, computed=0x{pe.computed_checksum:08x})")
    if not pe.has_relocs:
        raise StageError(f"{pe.label}: missing base relocations")
    if bool(pe.characteristics & IMAGE_FILE_DLL) != is_dll:
        raise StageError(f"{pe.label}: unexpected IMAGE_FILE_DLL flag")
    if pe.characteristics & IMAGE_FILE_UP_SYSTEM_ONLY:
        raise StageError(f"{pe.label}: marked IMAGE_FILE_UP_SYSTEM_ONLY")
    if pe.file_version != expected_version or pe.product_version != expected_version:
        raise StageError(
            f"{pe.label}: version mismatch (got file={pe.file_version} prod={pe.product_version}, expected {expected_version})"
        )
    orig = (pe.version_strings.get("OriginalFilename") or "").lower()
    if orig != expected_orig_name.lower():
        raise StageError(f"{pe.label}: OriginalFilename={orig!r} does not match {expected_orig_name!r}")
    exp_dll = (pe.export_dll_name or "").lower()
    if exp_dll != expected_export_dll.lower():
        raise StageError(f"{pe.label}: export DLL name {exp_dll!r} does not match {expected_export_dll!r}")
    if pe.sha256 != expected_sha256:
        raise StageError(f"{pe.label}: SHA-256 mismatch (got {pe.sha256}, expected {expected_sha256})")


def verify_cross_imports(kernel: PEImage, hal: PEImage) -> None:
    miss_hal = [sym for mod, sym in kernel.imports if mod == "HAL.DLL" and sym not in hal.exports_by_name]
    miss_krnl = [sym for mod, sym in hal.imports if mod == "NTOSKRNL.EXE" and sym not in kernel.exports_by_name]
    if miss_hal:
        raise StageError(f"{kernel.label} imports missing from {hal.label}: {', '.join(miss_hal[:8])}")
    if miss_krnl:
        raise StageError(f"{hal.label} imports missing from {kernel.label}: {', '.join(miss_krnl[:8])}")


def rewrite_boot_ini(
    original: bytes,
    *,
    edition: str,
    edition_cfg: dict,
    hal_cfg: dict,
    default_target: str,
    timeout: int,
    numproc: Optional[int],
) -> Tuple[bytes, str, str]:
    if len(original) > 8192 or b"\x00" in original:
        raise StageError("unexpected or oversized BOOT.INI")
    low = original.lower()
    if b"[boot loader]\r\n" not in low or b"[operating systems]\r\n" not in low:
        raise StageError("BOOT.INI missing standard CRLF sections")
    arc = b"multi(0)disk(0)rdisk(0)partition(1)\\WINNT"
    if b"default=" + arc.lower() + b"\r\n" not in low:
        raise StageError("BOOT.INI does not default to partition(1)\\WINNT")
    if b"/kernel=" in low:
        raise StageError("BOOT.INI already contains a /kernel= override")

    # Reject any pre-existing /hal= other than GlassXP's Standard PC GXPHAL.DLL
    for m in re.finditer(rb"(?i)/hal=([^\s\r\n]+)", original):
        if m.group(1).lower() != b"gxphal.dll":
            raise StageError(f"BOOT.INI already contains unsupported /hal={m.group(1).decode('latin1')}")

    lines = original.split(b"\r\n")
    arc_prefix = arc.lower() + b"="
    banner_prefix = (arc + b'="' + edition_cfg["banner"] + b'"').lower()

    all_winnt = [line for line in lines if line.lower().startswith(arc_prefix)]
    if len(all_winnt) != 1:
        raise StageError(f"expected exactly 1 WINNT entry in BOOT.INI, found {len(all_winnt)}")

    matches = [line for line in all_winnt if line.lower().startswith(banner_prefix)]
    if len(matches) != 1:
        raise StageError(f"expected exactly 1 {edition} BOOT.INI entry, found {len(matches)}")
    orig_entry = matches[0]

    timeout_updated, n_timeout = re.subn(
        rb"(?im)^timeout=[0-9]+\r$", f"timeout={timeout}\r".encode("ascii"), original
    )
    if n_timeout != 1:
        raise StageError("BOOT.INI missing or duplicate timeout=")

    label = edition_cfg["banner"] + f" ({hal_cfg['menu_tag']})".encode("ascii")
    switches: List[bytes] = []
    if edition == "xp":
        # Keep the installed DEP policy. The matching PAE MP kernel is in SP3.CAB.
        policy = re.findall(rb"(?i)(?:^|\s)(/noexecute=(?:optin|optout|alwayson))(?=\s|$)", orig_entry)
        if len(policy) != 1:
            raise StageError("expected one enabled DEP policy on the XP checkpoint")
        switches.extend([policy[0], b"/pae"])
    switches.extend(
        [
            b"/kernel=" + edition_cfg["mp_kernel"]["dest_name"].encode("ascii"),
            b"/hal=" + hal_cfg["dest_name"].encode("ascii"),
            b"/fastdetect",
            b"/sos",
            b"/bootlog",
        ]
    )
    if numproc is not None:
        switches.append(f"/numproc={numproc}".encode("ascii"))
    smp_entry = arc + b'="' + label + b'" ' + b" ".join(switches)

    lines = timeout_updated.split(b"\r\n")
    out_lines: List[bytes] = []
    replaced = False
    for line in lines:
        if not replaced and line == orig_entry:
            if default_target == "smp":
                out_lines.append(smp_entry)
                out_lines.append(orig_entry)
            else:
                out_lines.append(orig_entry)
                out_lines.append(smp_entry)
            replaced = True
        else:
            out_lines.append(line)
    if not replaced:
        raise StageError("failed to place SMP entry alongside original BOOT.INI entry")

    updated = b"\r\n".join(out_lines)
    if len(updated) > 8192:
        raise StageError("updated BOOT.INI exceeds 8192 bytes")
    return updated, smp_entry.decode("ascii"), orig_entry.decode("ascii")


def extract_from_iso(iso: Path, iso_path: str, work_dir: Path) -> bytes:
    tmp_file = work_dir / ("iso_" + Path(iso_path).name)
    run_cmd("xorriso", "-osirrox", "on", "-indev", str(iso), "-extract", iso_path, str(tmp_file))
    if iso_path.endswith("_"):
        return run_cmd("7z", "x", "-so", str(tmp_file)).stdout
    return tmp_file.read_bytes()


def extract_from_cab(cab_path: Path, member: str) -> bytes:
    data = run_cmd("7z", "x", "-so", str(cab_path), member).stdout
    if not data:
        raise StageError(f"empty extraction for {member} from {cab_path.name}")
    return data


def clone_or_copy(src: Path, dst: Path) -> None:
    if sys.platform == "darwin":
        proc = subprocess.run(["cp", "-c", str(src), str(dst)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if proc.returncode == 0:
            return
    shutil.copyfile(src, dst)


def validate_output_path(output: Path) -> Path:
    if output.exists() or output.is_symlink():
        raise StageError("output directory already exists or is a symlink")
    resolved = output.resolve()
    if "@@" in str(resolved):
        raise StageError("output path must not contain @@")
    if any((p / ".git").exists() for p in (resolved, *resolved.parents)):
        raise StageError("output directory must be outside any Git repository")
    return resolved


def build_parser() -> argparse.ArgumentParser:
    cli = argparse.ArgumentParser(
        description="Stage an offline Windows 2000 SP4 or XP SP3 x86 SMP boot copy.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    cli.add_argument("edition", choices=("2000", "xp"), help="Target NT 5 edition (2000=SP4, xp=SP3)")
    cli.add_argument("input_disk", type=Path, help="Read-only 3072 MiB FAT32 lab image (never modified)")
    cli.add_argument(
        "output",
        type=Path,
        nargs="?",
        help="New private output directory outside Git (omit only with --check-only)",
    )
    src = cli.add_mutually_exclusive_group(required=True)
    src.add_argument("--iso", type=Path, help="Pinned SP4/SP3 installation ISO (recommended)")
    src.add_argument(
        "--from-driver-cache",
        action="store_true",
        help="Extract verified SP4/SP3 binaries from WINNT/Driver Cache/i386/sp*.cab on the input disk",
    )
    cli.add_argument(
        "--hal",
        choices=("mps", "macpi"),
        default="mps",
        help="MP HAL profile: mps=HALMPS.DLL (default, ACPI off) or macpi=HALMACPI.DLL (ACPI-installed guests only)",
    )
    cli.add_argument(
        "--default",
        dest="default_target",
        choices=("smp", "original"),
        default="smp",
        help="Which BOOT.INI entry NTLDR boots by default (default: smp; original is always preserved)",
    )
    cli.add_argument(
        "--timeout",
        type=int,
        default=2,
        help="BOOT.INI menu timeout in seconds (0..30, default: 2)",
    )
    cli.add_argument(
        "--numproc",
        type=int,
        default=None,
        help="Optional /numproc=N switch on the SMP BOOT.INI entry (1..32)",
    )
    cli.add_argument(
        "--allow-non-acpi-macpi",
        action="store_true",
        help="Negative-control override: permit --hal macpi even when the guest disk has ACPI disabled",
    )
    cli.add_argument(
        "--check-only",
        action="store_true",
        help="Read-only preflight validation without creating a staged disk copy",
    )
    return cli


def main(argv: Optional[Sequence[str]] = None) -> int:
    cli = build_parser()
    args = cli.parse_args(argv)

    if not 0 <= args.timeout <= 30:
        cli.error("--timeout must be between 0 and 30")
    if args.numproc is not None and not 1 <= args.numproc <= 32:
        cli.error("--numproc must be between 1 and 32")
    if args.allow_non_acpi_macpi and args.hal != "macpi":
        cli.error("--allow-non-acpi-macpi requires --hal macpi")
    if not args.check_only and args.output is None:
        cli.error("output directory is required unless --check-only is set")
    if args.check_only and args.output is not None:
        cli.error("omit output directory when using --check-only")

    os.umask(0o077)
    check_required_tools(need_xorriso=bool(args.iso))

    ed_cfg = EDITIONS[args.edition]
    hal_cfg = ed_cfg["hals"][args.hal]
    krnl_cfg = ed_cfg["mp_kernel"]

    input_disk = args.input_disk
    if "@@" in str(input_disk.resolve()):
        raise StageError("input disk path must not contain @@")
    check_layout(input_disk)

    iso_path: Optional[Path] = None
    iso_sha256: Optional[str] = None
    if args.iso is not None:
        if args.iso.is_symlink() or not args.iso.is_file():
            raise StageError("ISO must be a regular non-symlink file")
        iso_path = args.iso.resolve()
        iso_sha256 = sha256_file(iso_path)
        if iso_sha256 != ed_cfg["iso_sha256"]:
            raise StageError(
                f"ISO SHA-256 mismatch for edition {args.edition} "
                f"(got {iso_sha256}, expected {ed_cfg['iso_sha256']})"
            )

    out_dir: Optional[Path] = None
    if not args.check_only:
        out_dir = validate_output_path(args.output)

    # Read-only preflight directly against the input disk before copying 3 GiB
    ro_vol = f"{input_disk.resolve()}@@{FAT_OFFSET}"
    with tempfile.TemporaryDirectory(prefix="smp_preflight_") as pre_tmp:
        pre_dir = Path(pre_tmp)
        os.chmod(pre_dir, 0o700)

        # 1. Verify installed kernel & HAL on input disk
        inst_krnl_bytes = fat_read(ro_vol, "WINNT/system32/ntoskrnl.exe")
        inst_hal_bytes = fat_read(ro_vol, "WINNT/system32/hal.dll")
        inst_krnl_pe = parse_pe32(inst_krnl_bytes, "disk:ntoskrnl.exe")
        inst_hal_pe = parse_pe32(inst_hal_bytes, "disk:hal.dll")

        verify_kernel_or_hal(
            inst_krnl_pe,
            edition_cfg=ed_cfg,
            expected_orig_name="ntoskrnl.exe",
            expected_version=ed_cfg["installed_kernel_ver"],
            expected_sha256=ed_cfg["installed_kernel_sha256"],
            is_dll=False,
            expected_export_dll="ntoskrnl.exe",
        )
        if (
            inst_hal_pe.machine != IMAGE_FILE_MACHINE_I386
            or inst_hal_pe.subsystem != IMAGE_SUBSYSTEM_NATIVE
            or inst_hal_pe.os_version != ed_cfg["os_version"]
            or not inst_hal_pe.checksum_valid
            or inst_hal_pe.file_version is None
            or inst_hal_pe.file_version[:3] != ed_cfg["build_prefix"]
        ):
            raise StageError("installed WINNT/system32/hal.dll does not match declared edition")

        # 2. Refuse to clobber existing MP kernel or target HAL on input disk
        sys32_listing = set(fat_list_names(ro_vol, "WINNT/system32"))
        if krnl_cfg["dest_name"].lower() in sys32_listing:
            raise StageError(f"WINNT/system32/{krnl_cfg['dest_name']} already exists on input disk")
        if hal_cfg["dest_name"].lower() in sys32_listing:
            raise StageError(f"WINNT/system32/{hal_cfg['dest_name']} already exists on input disk")

        # 3. Validate BOOT.INI and compute updated BOOT.INI (preserves original entry)
        orig_boot_ini = fat_read(ro_vol, "BOOT.INI")
        new_boot_ini, smp_entry_str, orig_entry_str = rewrite_boot_ini(
            orig_boot_ini,
            edition=args.edition,
            edition_cfg=ed_cfg,
            hal_cfg=hal_cfg,
            default_target=args.default_target,
            timeout=args.timeout,
            numproc=args.numproc,
        )

        # 4. Inspect ACPI readiness in SYSTEM hive and drivers/
        acpi_state = inspect_acpi_readiness(ro_vol, pre_dir)
        if hal_cfg["requires_acpi"] and not acpi_state["acpi_ready"] and not args.allow_non_acpi_macpi:
            raise StageError(
                "refusing --hal macpi on a non-ACPI guest disk "
                f"(acpi.sys={acpi_state['acpi_sys_present']}, "
                f"Services\\ACPI\\Start={acpi_state['acpi_service_start']}, "
                f"Enum\\ACPI_HAL={acpi_state['acpi_hal_enum_present']}, "
                f"installed_hal={acpi_state['installed_hal_id']}). "
                "Use --hal mps (preferred non-ACPI firmware path), supply an ACPI-installed "
                "checkpoint, or pass --allow-non-acpi-macpi only for negative-control testing."
            )

        # 5. Extract and verify SP-matched NTKRNLMP.EXE, HAL, and any Win2000 MP companions
        disk_sp_cab_present = fat_exists(ro_vol, ed_cfg["sp_cab_disk_path"])
        sp_cab_file = pre_dir / ed_cfg["sp_cab"]
        if iso_path is not None:
            sp_cab_bytes = extract_from_iso(iso_path, "/I386/" + ed_cfg["sp_cab"], pre_dir)
            sp_cab_file.write_bytes(sp_cab_bytes)
            sp_cab_sha256 = hashlib.sha256(sp_cab_bytes).hexdigest()
            if sp_cab_sha256 != ed_cfg["sp_cab_sha256"]:
                raise StageError(f"ISO /I386/{ed_cfg['sp_cab']} SHA-256 mismatch")
            if disk_sp_cab_present:
                disk_cab_sha = hashlib.sha256(fat_read(ro_vol, ed_cfg["sp_cab_disk_path"])).hexdigest()
                if disk_cab_sha != sp_cab_sha256:
                    raise StageError(
                        f"on-disk {ed_cfg['sp_cab_disk_path']} SHA-256 differs from ISO /I386/{ed_cfg['sp_cab']}"
                    )
            mp_krnl_bytes = extract_from_cab(sp_cab_file, krnl_cfg["cab_name"])
            mp_hal_bytes = extract_from_iso(iso_path, hal_cfg["iso_path"], pre_dir)
            # Cross-check direct /I386/*.??_ bytes match SP*.CAB member bytes
            if "iso_path" in krnl_cfg and mp_krnl_bytes != extract_from_iso(iso_path, krnl_cfg["iso_path"], pre_dir):
                raise StageError(f"ISO {krnl_cfg['iso_path']} differs from {ed_cfg['sp_cab']}:{krnl_cfg['cab_name']}")
            if mp_hal_bytes != extract_from_cab(sp_cab_file, hal_cfg["cab_name"]):
                raise StageError(f"ISO {hal_cfg['iso_path']} differs from {ed_cfg['sp_cab']}:{hal_cfg['cab_name']}")
            source_mode = "iso"
        else:
            if not disk_sp_cab_present:
                raise StageError(f"--from-driver-cache requested but {ed_cfg['sp_cab_disk_path']} is missing")
            sp_cab_bytes = fat_read(ro_vol, ed_cfg["sp_cab_disk_path"])
            sp_cab_file.write_bytes(sp_cab_bytes)
            sp_cab_sha256 = hashlib.sha256(sp_cab_bytes).hexdigest()
            if sp_cab_sha256 != ed_cfg["sp_cab_sha256"]:
                raise StageError(
                    f"on-disk {ed_cfg['sp_cab_disk_path']} SHA-256 mismatch "
                    f"(got {sp_cab_sha256}, expected {ed_cfg['sp_cab_sha256']})"
                )
            mp_krnl_bytes = extract_from_cab(sp_cab_file, krnl_cfg["cab_name"])
            mp_hal_bytes = extract_from_cab(sp_cab_file, hal_cfg["cab_name"])
            source_mode = "driver_cache"

        mp_krnl_pe = parse_pe32(mp_krnl_bytes, krnl_cfg["dest_name"])
        mp_hal_pe = parse_pe32(mp_hal_bytes, hal_cfg["dest_name"])

        verify_kernel_or_hal(
            mp_krnl_pe,
            edition_cfg=ed_cfg,
            expected_orig_name=krnl_cfg["orig_name"],
            expected_version=krnl_cfg["version"],
            expected_sha256=krnl_cfg["sha256"],
            is_dll=False,
            expected_export_dll="ntoskrnl.exe",
        )
        # Strict match between installed ntoskrnl.exe and staged NTKRNLMP.EXE
        if mp_krnl_pe.file_version != inst_krnl_pe.file_version or mp_krnl_pe.product_version != inst_krnl_pe.product_version:
            raise StageError(
                f"NTKRNLMP.EXE version {mp_krnl_pe.file_version_str} does not match installed "
                f"ntoskrnl.exe version {inst_krnl_pe.file_version_str}"
            )
        verify_kernel_or_hal(
            mp_hal_pe,
            edition_cfg=ed_cfg,
            expected_orig_name=hal_cfg["orig_name"],
            expected_version=hal_cfg["version"],
            expected_sha256=hal_cfg["sha256"],
            is_dll=True,
            expected_export_dll="hal.dll",
        )
        verify_cross_imports(mp_krnl_pe, mp_hal_pe)

        # 6. Check Windows 2000 SP4 UP-stripped LOCK-prefix companions (HAL.INF [MP.CopyFiles])
        companions_to_write: Dict[str, Tuple[bytes, dict]] = {}
        companion_audit: List[dict] = []
        for fname, ccfg in ed_cfg["mp_companions"].items():
            disk_bytes = fat_read(ro_vol, f"WINNT/system32/{fname}")
            disk_pe = parse_pe32(disk_bytes, f"disk:{fname}")
            if disk_pe.file_version != ccfg["version"] or disk_pe.product_version != ccfg["version"]:
                raise StageError(
                    f"installed WINNT/system32/{fname} version {disk_pe.file_version_str} "
                    f"does not match expected {ed_cfg['sp_label']} version {ccfg['version']}"
                )
            if not disk_pe.checksum_valid:
                raise StageError(f"installed WINNT/system32/{fname} has invalid PE checksum")
            sp_bytes = extract_from_cab(sp_cab_file, ccfg["cab_name"])
            sp_pe = parse_pe32(sp_bytes, f"{ed_cfg['sp_cab']}:{fname}")
            if (
                sp_pe.machine != IMAGE_FILE_MACHINE_I386
                or not sp_pe.checksum_valid
                or sp_pe.file_version != ccfg["version"]
                or sp_pe.product_version != ccfg["version"]
                or sp_pe.sha256 != ccfg["sha256"]
                or sp_pe.lock_prefix_total != ccfg["expected_locks"]
                or sp_pe.lock_prefix_f0 != ccfg["expected_locks"]
                or sp_pe.lock_prefix_90 != 0
            ):
                raise StageError(f"unmodified {ed_cfg['sp_cab']}:{fname} failed SP/LockPrefixTable verification")

            if disk_bytes == sp_bytes:
                companion_audit.append(
                    {
                        "filename": fname,
                        "action": "verified_unmodified",
                        "file_version": sp_pe.file_version_str,
                        "sha256": sp_pe.sha256,
                        "lock_0xf0": sp_pe.lock_prefix_f0,
                    }
                )
            elif disk_pe.lock_prefix_90 > 0 and disk_pe.lock_prefix_total == ccfg["expected_locks"]:
                rec = {
                    "filename": fname,
                    "action": "restored_unmodified_sp_from_cab",
                    "file_version": sp_pe.file_version_str,
                    "before_sha256": disk_pe.sha256,
                    "before_nop_0x90": disk_pe.lock_prefix_90,
                    "after_sha256": sp_pe.sha256,
                    "after_lock_0xf0": sp_pe.lock_prefix_f0,
                }
                companions_to_write[fname] = (sp_bytes, rec)
                companion_audit.append(rec)
            else:
                raise StageError(
                    f"installed WINNT/system32/{fname} differs unexpectedly from {ed_cfg['sp_cab']} "
                    f"(lock_0xf0={disk_pe.lock_prefix_f0}, nop_0x90={disk_pe.lock_prefix_90})"
                )

        # On XP SP3, verify core system binaries have no on-disk UP-stripped 0x90 lock prefixes
        for fname in ed_cfg["verify_no_stripped_locks"]:
            disk_pe = parse_pe32(fat_read(ro_vol, f"WINNT/system32/{fname}"), f"disk:{fname}")
            if not disk_pe.checksum_valid or disk_pe.lock_prefix_90 != 0:
                raise StageError(
                    f"installed WINNT/system32/{fname} has unexpected stripped lock prefixes "
                    f"(nop_0x90={disk_pe.lock_prefix_90}, checksum_valid={disk_pe.checksum_valid})"
                )

        # Record optional existing lab artifacts to verify preservation
        gxphal_sha = (
            hashlib.sha256(fat_read(ro_vol, "WINNT/system32/GXPHAL.DLL")).hexdigest()
            if "gxphal.dll" in sys32_listing
            else None
        )
        gxplab_path = "Documents and Settings/All Users/Start Menu/Programs/Startup/GXPLAB.CMD"
        gxplab_sha = (
            hashlib.sha256(fat_read(ro_vol, gxplab_path)).hexdigest()
            if fat_exists(ro_vol, gxplab_path)
            else None
        )
        gxpobs_sha = (
            hashlib.sha256(fat_read(ro_vol, "WINNT/system32/GXPOBS.EXE")).hexdigest()
            if "gxpobs.exe" in sys32_listing
            else None
        )

    if args.check_only:
        report = {
            "mode": "check_only",
            "edition": args.edition,
            "hal_profile": args.hal,
            "source_mode": source_mode,
            "iso_sha256": iso_sha256,
            "sp_cab_sha256": sp_cab_sha256,
            "acpi_disk_state": acpi_state,
            "installed_ntoskrnl": inst_krnl_pe.summary("ntoskrnl.exe"),
            "installed_hal": inst_hal_pe.summary("hal.dll"),
            "staged_kernel": mp_krnl_pe.summary(krnl_cfg["dest_name"]),
            "staged_hal": mp_hal_pe.summary(hal_cfg["dest_name"]),
            "mp_companions": companion_audit,
            "cross_imports_verified": True,
            "boot_ini_preview": {
                "default_target": args.default_target,
                "timeout": args.timeout,
                "numproc": args.numproc,
                "smp_entry": smp_entry_str,
                "original_entry": orig_entry_str,
            },
            "existing_lab_artifacts": {
                "gxphal_sha256": gxphal_sha,
                "gxpobs_sha256": gxpobs_sha,
                "startup_gxplab_sha256": gxplab_sha,
            },
        }
        print(json.dumps(report, indent=2, sort_keys=True))
        return 0

    assert out_dir is not None
    input_disk_sha256 = sha256_file(input_disk)
    out_dir.mkdir(mode=0o700)
    try:
        with tempfile.TemporaryDirectory(dir=out_dir) as tmp:
            work = Path(tmp)
            disk = work / "trial.raw"
            clone_or_copy(input_disk, disk)
            os.chmod(disk, 0o600)
            vol = f"{disk}@@{FAT_OFFSET}"

            # Stage unmodified SP-matched MP kernel and HAL alongside originals
            fat_write(vol, "WINNT/system32/" + krnl_cfg["dest_name"], mp_krnl_bytes)
            fat_write(vol, "WINNT/system32/" + hal_cfg["dest_name"], mp_hal_bytes)

            # Restore unmodified SP4 lock-prefix companions on Windows 2000 (and dllcache if present)
            for fname, (sp_bytes, rec) in companions_to_write.items():
                fat_write(vol, f"WINNT/system32/{fname}", sp_bytes)
                dllcache_path = f"WINNT/system32/dllcache/{fname}"
                if fat_exists(vol, dllcache_path):
                    fat_write(vol, dllcache_path, sp_bytes)
                    rec["dllcache_updated"] = True
                else:
                    rec["dllcache_updated"] = False

            # Update BOOT.INI with original entry preserved and +s +h +r restored
            run_cmd("mattrib", "-i", vol, "-s", "-h", "-r", "::/BOOT.INI")
            fat_write(vol, "BOOT.INI", new_boot_ini)
            run_cmd("mattrib", "-i", vol, "+s", "+h", "+r", "::/BOOT.INI")

            # Verify original system files and existing lab startup artifacts remain untouched
            if fat_read(vol, "WINNT/system32/ntoskrnl.exe") != inst_krnl_bytes:
                raise StageError("unexpected modification to original ntoskrnl.exe")
            if fat_read(vol, "WINNT/system32/hal.dll") != inst_hal_bytes:
                raise StageError("unexpected modification to original hal.dll")
            if gxphal_sha is not None and hashlib.sha256(fat_read(vol, "WINNT/system32/GXPHAL.DLL")).hexdigest() != gxphal_sha:
                raise StageError("unexpected modification to existing GXPHAL.DLL")
            if gxplab_sha is not None and hashlib.sha256(fat_read(vol, gxplab_path)).hexdigest() != gxplab_sha:
                raise StageError("unexpected modification to existing Startup GXPLAB.CMD")
            if gxpobs_sha is not None and hashlib.sha256(fat_read(vol, "WINNT/system32/GXPOBS.EXE")).hexdigest() != gxpobs_sha:
                raise StageError("unexpected modification to existing GXPOBS.EXE")
            if fat_read(vol, "BOOT.INI") != new_boot_ini:
                raise StageError("BOOT.INI final readback mismatch")

            os.chmod(disk, 0o400)
            check_layout(disk)
            out_disk_sha256 = sha256_file(disk)
            hdd_name = ed_cfg["guest_name"] + ".hdd"
            disk.rename(out_dir / hdd_name)

        receipt = {
            "edition": args.edition,
            "guest_name": ed_cfg["guest_name"],
            "hdd_filename": hdd_name,
            "hal_profile": args.hal,
            "source_mode": source_mode,
            "iso_sha256": iso_sha256,
            "sp_cab_sha256": sp_cab_sha256,
            "input_disk_sha256": input_disk_sha256,
            "disk_sha256": out_disk_sha256,
            "acpi_disk_state": acpi_state,
            "forced_non_acpi_macpi": bool(args.allow_non_acpi_macpi and not acpi_state["acpi_ready"]),
            "installed_ntoskrnl": inst_krnl_pe.summary("ntoskrnl.exe"),
            "installed_hal": inst_hal_pe.summary("hal.dll"),
            "staged_kernel": mp_krnl_pe.summary(krnl_cfg["dest_name"]),
            "staged_hal": mp_hal_pe.summary(hal_cfg["dest_name"]),
            "mp_companions": companion_audit,
            "cross_imports_verified": True,
            "original_kernel_preserved": True,
            "original_hal_preserved": True,
            "boot_ini": {
                "default_target": args.default_target,
                "timeout": args.timeout,
                "numproc": args.numproc,
                "original_entry_preserved": True,
                "smp_entry": smp_entry_str,
                "original_entry": orig_entry_str,
            },
            "preserved_lab_artifacts": {
                "gxphal_sha256": gxphal_sha,
                "gxpobs_sha256": gxpobs_sha,
                "startup_gxplab_sha256": gxplab_sha,
            },
        }
        receipt_path = out_dir / "receipt.json"
        receipt_path.write_text(json.dumps(receipt, indent=2, sort_keys=True) + "\n", encoding="ascii")
        os.chmod(receipt_path, 0o600)
        print(f"Verified {hdd_name} ({args.edition} {args.hal}) and receipt.json")
        return 0
    except Exception:
        shutil.rmtree(out_dir, ignore_errors=True)
        raise


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except StageError as exc:
        print(f"smp_stage.py: error: {exc}", file=sys.stderr)
        raise SystemExit(2)
