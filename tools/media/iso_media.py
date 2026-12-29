#!/usr/bin/env python3
"""Strictly whitelisted NT5 (Win2k SP4 / XP SP3 x86 & XP x64 SP2 AMD64) ISO9660 & CAB media reader.

Security invariants:
- Accepts ONLY regular ISO9660 files (verifies Primary Volume Descriptor 'CD001').
- Lists ONLY root directory entries (for OS/SP marker existence without reading contents)
  and top-level /I386/ (arch="x86") or /AMD64/ (arch="amd64") entries.
- Extracts ONLY files matching explicit whitelist categories under the selected arch dir:
  1. Needed PE binaries (.DL_, .DLL, .EX_, .EXE, .SY_, .SYS, .DR_, .DRV, .OC_, .OCX)
  2. Driver/Service Pack CABs (x86: SP4/SP3/SP2/SP1/DRIVER.CAB; amd64: SP2/SP1/DRIVER.CAB)
  3. TXTSETUP.SIF (text-mode storage/HAL/file-rename metadata)
  4. Whitelisted network (NET*.IN_/INF) and storage INFs (MSHDC, SCSI, PNPSCSI, etc.)
- Explicitly denies sensitive / non-vanilla files (WINNT.SIF, UNATTEND.*, SETUPP.INI,
  $OEM$, credentials, keys, answer files, docs, installs).
- Records every extracted ISO path in `extracted_iso_paths` for auditability.
"""

from __future__ import annotations

import dataclasses
import hashlib
import os
import pathlib
import re
import shutil
import stat
import struct
import subprocess
import tempfile
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple

from pe_audit import (
    IMAGE_FILE_MACHINE_AMD64,
    IMAGE_FILE_MACHINE_I386,
    PEInfo,
    parse_pe_bytes,
)

# Strict filename validation for top-level /I386/ entries (no traversal, spaces, or metachars)
SAFE_I386_NAME_RE = re.compile(r"^[A-Z0-9._$-]+$")

# Explicit denylist (defense in depth on top of allowlist)
DENIED_FILENAMES = frozenset({
    "WINNT.SIF",
    "UNATTEND.TXT",
    "UNATTEND.UDF",
    "SETUPP.INI",
    "EULA.TXT",
    "PIDGEN.DLL",
    "PIDGEN.DL_",
    "DPCDLL.DLL",
    "DPCDLL.DL_",
    "OEMBIOS.BIN",
    "OEMBIOS.BI_",
    "OEMBIOS.CAT",
    "OEMBIOS.CA_",
    "OEMBIOS.DAT",
    "OEMBIOS.DA_",
    "OEMBIOS.SIG",
    "OEMBIOS.SI_",
    "WPA.DBL",
})

DENIED_EXTENSIONS = frozenset({
    ".KEY",
    ".LIC",
    ".PEM",
    ".PFX",
    ".P12",
    ".CER",
    ".CRT",
    ".UDF",
    ".BAT",
    ".CMD",
    ".REG",
    ".VBS",
})

# Allowed PE binary extensions under /I386/ (uncompressed and single-file compressed)
ALLOWED_PE_EXTS = frozenset({
    ".DLL", ".DL_",
    ".EXE", ".EX_",
    ".SYS", ".SY_",
    ".DRV", ".DR_",
    ".OCX", ".OC_",
})

# Allowed driver/SP CAB archives in highest-to-lowest SP precedence order
CAB_PRECEDENCE: Tuple[str, ...] = (
    "SP4.CAB",
    "SP3.CAB",
    "SP2.CAB",
    "SP1.CAB",
    "DRIVER.CAB",
)
CAB_PRECEDENCE_BY_ARCH: Dict[str, Tuple[str, ...]] = {
    "x86": CAB_PRECEDENCE,
    "amd64": (
        "SP2.CAB",
        "SP1.CAB",
        "DRIVER.CAB",
    ),
}
ALLOWED_CABS = frozenset(CAB_PRECEDENCE)

# Allowed network INF prefix under /I386/
ALLOWED_NET_INF_RE = re.compile(r"^NET[A-Z0-9_-]*\.(INF|IN_)$")

# Allowed storage INF basenames (without extension) under /I386/
ALLOWED_STORAGE_INF_STEMS = frozenset({
    "MSHDC",
    "SCSI",
    "PNPSCSI",
    "SCSIDEV",
    "DISK",
    "CDROM",
    "FDC",
    "FLPYDISK",
    "USBSTOR",
    "SBP2",
    "VOLUME",
    "VOLSNAP",
    "MPIO",
    "ATAPI",
    "PCIIDE",
    "INTELIDE",
    "VIAIDE",
    "ALIIDE",
    "CMDIDE",
    "SISIDE",
    "TOSIDE",
})

ALLOWED_SIF_FILES = frozenset({"TXTSETUP.SIF"})

# Standard x86 multi-variant kernel & HAL aliases on NT5 media.
# Key: canonical runtime module name imported by drivers.
# Value: ordered tuple of physical filenames on NT5 media that install as that module.
BUILTIN_VARIANT_ALIASES: Dict[str, Tuple[str, ...]] = {
    "NTOSKRNL.EXE": (
        "NTOSKRNL.EXE",
        "NTKRNLMP.EXE",
        "NTKRNLPA.EXE",
        "NTKRPAMP.EXE",
    ),
    "HAL.DLL": (
        "HAL.DLL",
        "HALACPI.DLL",
        "HALAACPI.DLL",
        "HALMACPI.DLL",
        "HALAPIC.DLL",
        "HALMPS.DLL",
    ),
}

# Standard AMD64 NT 5.2 (Windows XP Professional x64 SP2) kernel & HAL aliases.
# AMD64 has UP + MP kernels (no PAE variants) and a single unified ACPI APIC HAL.DLL.
BUILTIN_VARIANT_ALIASES_BY_ARCH: Dict[str, Dict[str, Tuple[str, ...]]] = {
    "x86": BUILTIN_VARIANT_ALIASES,
    "amd64": {
        "NTOSKRNL.EXE": (
            "NTOSKRNL.EXE",
            "NTKRNLMP.EXE",
        ),
        "HAL.DLL": (
            "HAL.DLL",
        ),
    },
}

# Root-level OS/SP marker filenames checked by DIRECTORY LISTING EXISTENCE ONLY (never read!)
ROOT_MARKER_FILES = frozenset({
    "CDROM_NT.5",
    "CDROM_IP.5",
    "CDROM_IS.5",
    "CDROM_IA.5",
    "CDROMSP1.TST",
    "CDROMSP2.TST",
    "CDROMSP3.TST",
    "CDROMSP4.TST",
    "WIN51",
    "WIN51IP",
    "WIN51IC",
    "WIN51IA",
    "WIN51IS",
    "WIN51IP.SP1",
    "WIN51IP.SP2",
    "WIN51IP.SP3",
    "WIN51IC.SP1",
    "WIN51IC.SP2",
    "WIN51IC.SP3",
    "WIN51IA.SP1",
    "WIN51IA.SP2",
    "WIN51IS.SP1",
    "WIN51IS.SP2",
    "WIN51AP",
    "WIN51AP.SP1",
    "WIN51AP.SP2",
    "WIN51AA",
    "WIN51AA.SP1",
    "WIN51AA.SP2",
    "WIN51AS",
    "WIN51AS.SP1",
    "WIN51AS.SP2",
    "WIN51AD",
    "WIN51AD.SP1",
    "WIN51AD.SP2",
})

SZDD_MAGIC = b"SZDD\x88\xf0\x27\x33"
KWAJ_MAGIC = b"KWAJ\x88\xf0\x27\xd1"
MSCF_MAGIC = b"MSCF"


class WhitelistViolationError(PermissionError):
    """Raised if any code path attempts to read a non-whitelisted ISO entry."""


class MediaToolError(RuntimeError):
    """Raised when ISO/CAB extraction tools are missing or fail."""


def describe_whitelist_policy(arch: str = "x86") -> dict:
    """Return a structured, auditable description of the read-only whitelist policy."""
    if arch not in CAB_PRECEDENCE_BY_ARCH:
        raise ValueError(f"Unsupported architecture: {arch!r}")
    media_dir = "AMD64" if arch == "amd64" else "I386"
    extra_ignored = "/I386/ (WOW64), " if arch == "amd64" else ""
    allowed_key = "allowed_amd64_categories" if arch == "amd64" else "allowed_i386_categories"
    return {
        "architecture": arch,
        "media_directory": f"/{media_dir}/",
        "media_validation": "Regular ISO9660 image with Primary Volume Descriptor magic 'CD001' at 0x8001",
        "directory_listing_only": [
            "/ (root marker filename presence only; marker contents are NEVER read)",
            f"/{media_dir}/ (top-level entries only; {extra_ignored}subdirectories like $OEM$, DOCS, SUPPORT are ignored)",
        ],
        allowed_key: {
            "pe_binaries": sorted(ALLOWED_PE_EXTS),
            "driver_cabs": list(CAB_PRECEDENCE_BY_ARCH[arch]),
            "setup_manifest": sorted(ALLOWED_SIF_FILES),
            "network_infs": ALLOWED_NET_INF_RE.pattern,
            "storage_infs": [f"{stem}.(INF|IN_)" for stem in sorted(ALLOWED_STORAGE_INF_STEMS)],
        },
        "explicitly_denied_filenames": sorted(DENIED_FILENAMES),
        "explicitly_denied_extensions": sorted(DENIED_EXTENSIONS),
        "credentials_and_keys": "Never accessed; WINNT.SIF, UNATTEND.*, SETUPP.INI, OEMBIOS.*, PIDGEN.*, $OEM$ are blocked",
    }


def classify_media_filename(filename_upper: str, arch: str = "x86") -> Optional[str]:
    """Return whitelist category for a top-level /I386/ or /AMD64/ filename, or None if not allowed."""
    if not SAFE_I386_NAME_RE.match(filename_upper):
        return None
    if ".." in filename_upper or "/" in filename_upper or "\\" in filename_upper:
        return None
    if filename_upper in DENIED_FILENAMES:
        return None
    ext = pathlib.Path(filename_upper).suffix
    if ext in DENIED_EXTENSIONS:
        return None
    if filename_upper in ALLOWED_SIF_FILES:
        return "sif"
    if filename_upper in CAB_PRECEDENCE_BY_ARCH.get(arch, CAB_PRECEDENCE):
        return "cab"
    if ALLOWED_NET_INF_RE.match(filename_upper):
        return "net_inf"
    if ext in (".INF", ".IN_"):
        stem = pathlib.Path(filename_upper).stem
        if stem in ALLOWED_STORAGE_INF_STEMS:
            return "storage_inf"
        return None
    if ext in ALLOWED_PE_EXTS:
        return "pe"
    return None


def classify_i386_filename(filename_upper: str) -> Optional[str]:
    """Return whitelist category for a top-level /I386/ filename, or None if not allowed."""
    return classify_media_filename(filename_upper, arch="x86")


def compressed_i386_name(normal_name_upper: str) -> Optional[str]:
    """Convert e.g. 'KERNEL32.DLL' -> 'KERNEL32.DL_' (NT5 makecab naming convention)."""
    if "." not in normal_name_upper:
        return None
    stem, ext = normal_name_upper.rsplit(".", 1)
    if len(ext) == 3:
        return f"{stem}.{ext[:2]}_"
    if len(ext) in (1, 2):
        return f"{stem}.{ext}_"
    return None


def decompress_szdd(data: bytes) -> bytes:
    """Decompress legacy Microsoft SZDD (LZSS) compressed file in pure Python."""
    if len(data) < 14 or data[:8] != SZDD_MAGIC:
        raise MediaToolError("Invalid SZDD header")
    mode = data[8]
    if mode != ord("A"):
        raise MediaToolError(f"Unsupported SZDD compression mode 0x{mode:02x}")
    unpacked_size = struct.unpack_from("<I", data, 10)[0]
    window = bytearray([0x20] * 4096)
    win_pos = 4096 - 16
    out = bytearray()
    pos = 14
    end = len(data)

    while pos < end:
        flags = data[pos]
        pos += 1
        for bit in range(8):
            if pos >= end:
                break
            if flags & (1 << bit):
                b = data[pos]
                pos += 1
                out.append(b)
                window[win_pos] = b
                win_pos = (win_pos + 1) & 0xFFF
            else:
                if pos + 1 >= end:
                    pos = end
                    break
                b1 = data[pos]
                b2 = data[pos + 1]
                pos += 2
                match_pos = b1 | ((b2 & 0xF0) << 4)
                match_len = (b2 & 0x0F) + 3
                for _ in range(match_len):
                    b = window[match_pos & 0xFFF]
                    match_pos += 1
                    out.append(b)
                    window[win_pos] = b
                    win_pos = (win_pos + 1) & 0xFFF

    if unpacked_size and len(out) > unpacked_size:
        return bytes(out[:unpacked_size])
    return bytes(out)


def list_cab_members_fast(cab_path: pathlib.Path) -> Dict[str, str]:
    """Parse Microsoft CAB CFHEADER + CFFILE directory in pure Python.

    Returns mapping: UPPERCASE_BASENAME -> exact member name stored inside CAB.
    Never extracts payload data.
    """
    with cab_path.open("rb") as f:
        hdr = f.read(36)
        if len(hdr) < 36 or hdr[:4] != MSCF_MAGIC:
            raise MediaToolError(f"{cab_path.name} is not a valid MSCF cabinet")
        (
            _sig,
            _res1,
            _cb_cab,
            _res2,
            coff_files,
            _res3,
            _ver_min,
            _ver_maj,
            _c_folders,
            c_files,
            _flags,
            _set_id,
            _i_cab,
        ) = struct.unpack("<4sIIIIIBBHHHHH", hdr)
        f.seek(coff_files)
        members: Dict[str, str] = {}
        # Read directory table efficiently in chunks, refilling cleanly on boundary straddles
        dir_buf = f.read(min(16 * 1024 * 1024, max(131072, c_files * 64)))
        cursor = 0
        for _ in range(c_files):
            if cursor + 16 > len(dir_buf):
                f.seek(coff_files + cursor)
                dir_buf = f.read(4 * 1024 * 1024)
                coff_files += cursor
                cursor = 0
                if len(dir_buf) < 16:
                    break
            # CFFILE: cbFile(4), uoffFolderStart(4), iFolder(2), date(2), time(2), attribs(2), szName(nul)
            name_start = cursor + 16
            nul = dir_buf.find(b"\x00", name_start)
            if nul == -1:
                f.seek(coff_files + cursor)
                dir_buf = f.read(4 * 1024 * 1024)
                coff_files += cursor
                cursor = 0
                name_start = 16
                nul = dir_buf.find(b"\x00", name_start)
                if nul == -1:
                    break
            raw_name = dir_buf[name_start:nul].decode("cp1252", errors="replace")
            cursor = nul + 1
            # Reject traversal; normalize member basename
            norm = raw_name.replace("\\", "/")
            if ".." in norm.split("/"):
                continue
            base = norm.rsplit("/", 1)[-1].upper()
            if base and base not in DENIED_FILENAMES:
                members[base] = raw_name
        return members


def _chmod_writable_tree(path: pathlib.Path) -> None:
    """Ensure read-only files extracted from ISO9660 can be cleaned up cleanly."""
    if not path.exists():
        return
    for root, dirs, files in os.walk(path):
        try:
            os.chmod(root, stat.S_IRWXU)
        except OSError:
            pass
        for d in dirs:
            try:
                os.chmod(os.path.join(root, d), stat.S_IRWXU)
            except OSError:
                pass
        for fn in files:
            try:
                os.chmod(os.path.join(root, fn), stat.S_IRUSR | stat.S_IWUSR)
            except OSError:
                pass


def detect_iso_tool(preferred: str = "auto") -> str:
    order = ["xorriso", "7zz", "7z", "bsdtar"]
    if preferred != "auto":
        if shutil.which(preferred):
            return preferred
        raise MediaToolError(f"Requested ISO tool {preferred!r} was not found on PATH")
    for tool in order:
        if shutil.which(tool):
            return tool
    raise MediaToolError(f"No ISO extraction tool found on PATH (tried: {', '.join(order)})")


def detect_cab_tool(preferred: str = "auto") -> str:
    order = ["cabextract", "7zz", "7z", "bsdtar"]
    if preferred != "auto":
        if shutil.which(preferred):
            return preferred
        raise MediaToolError(f"Requested CAB tool {preferred!r} was not found on PATH")
    for tool in order:
        if shutil.which(tool):
            return tool
    raise MediaToolError(f"No CAB extraction tool found on PATH (tried: {', '.join(order)})")


def read_iso_pvd(iso_path: pathlib.Path) -> dict:
    """Validate ISO9660 Primary Volume Descriptor at sector 16 (offset 0x8000)."""
    if not iso_path.is_file():
        raise MediaToolError(f"ISO path is not a regular file: {iso_path}")
    size = iso_path.stat().st_size
    if size < 0x8800:
        raise MediaToolError(f"File too small to be a valid ISO9660 image ({size} bytes): {iso_path}")
    with iso_path.open("rb") as f:
        f.seek(0x8000)
        pvd = f.read(2048)
    if len(pvd) < 2048 or pvd[0] != 0x01 or pvd[1:6] != b"CD001":
        raise MediaToolError(f"Not a valid ISO9660 image (missing PVD 'CD001' at 0x8001): {iso_path}")
    system_id = pvd[8:40].decode("ascii", errors="replace").strip()
    volume_id = pvd[40:72].decode("ascii", errors="replace").strip()
    volume_set_id = pvd[190:318].decode("ascii", errors="replace").strip()
    publisher_id = pvd[318:446].decode("ascii", errors="replace").strip()
    preparer_id = pvd[446:574].decode("ascii", errors="replace").strip()
    return {
        "size": size,
        "system_id": system_id,
        "volume_id": volume_id,
        "volume_set_id": volume_set_id,
        "publisher_id": publisher_id,
        "preparer_id": preparer_id,
    }


def _hash_file(path: pathlib.Path) -> Tuple[str, str]:
    h1 = hashlib.sha1()
    h256 = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h1.update(chunk)
            h256.update(chunk)
    return h1.hexdigest(), h256.hexdigest()


def _sha256_file(path: pathlib.Path) -> str:
    return _hash_file(path)[1]


@dataclasses.dataclass
class ResolvedMediaBinary:
    logical_name: str  # e.g., KERNEL32.DLL or NTKRNLMP.EXE
    source_desc: str  # e.g., "I386/KERNEL32.DL_" or "I386/SP4.CAB:ndis.sys"
    pe: PEInfo
    all_candidates: List[str] = dataclasses.field(default_factory=list)


@dataclasses.dataclass
class OSIdentity:
    detected_target: Optional[str]  # "win2000" | "winxp" | "winxp_x64" | None
    os_name: str
    edition: str
    service_pack: str
    volume_id: str
    root_markers: List[str]
    ntoskrnl_version: Optional[str]
    kernel32_version: Optional[str]
    warnings: List[str] = dataclasses.field(default_factory=list)
    architecture: str = "x86"

    def to_dict(self) -> dict:
        return {
            "detected_target": self.detected_target,
            "architecture": self.architecture,
            "os_name": self.os_name,
            "edition": self.edition,
            "service_pack": self.service_pack,
            "volume_id": self.volume_id,
            "root_markers": list(self.root_markers),
            "ntoskrnl_version": self.ntoskrnl_version,
            "kernel32_version": self.kernel32_version,
            "warnings": list(self.warnings),
        }


class WhitelistedNT5Media:
    """Read-only, strictly whitelisted interface to a vanilla NT5 (x86 or AMD64) ISO."""

    def __init__(
        self,
        iso_path: pathlib.Path,
        iso_tool: str = "auto",
        cab_tool: str = "auto",
        compute_iso_sha256: bool = True,
        arch: str = "x86",
    ) -> None:
        if arch not in CAB_PRECEDENCE_BY_ARCH:
            raise ValueError(f"Unsupported architecture: {arch!r}")
        self.arch = arch
        self.media_dir_upper = "AMD64" if arch == "amd64" else "I386"
        self.expected_machine = IMAGE_FILE_MACHINE_AMD64 if arch == "amd64" else IMAGE_FILE_MACHINE_I386
        self.cab_precedence = CAB_PRECEDENCE_BY_ARCH[arch]
        self.variant_aliases = BUILTIN_VARIANT_ALIASES_BY_ARCH[arch]

        self.iso_path = iso_path.resolve()
        self.pvd = read_iso_pvd(self.iso_path)
        if compute_iso_sha256:
            self.iso_sha1, self.iso_sha256 = _hash_file(self.iso_path)
        else:
            self.iso_sha1 = None
            self.iso_sha256 = None
        self.iso_tool = detect_iso_tool(iso_tool)
        self.cab_tool = detect_cab_tool(cab_tool)

        self._tmpdir = pathlib.Path(tempfile.mkdtemp(prefix=f"glassxp_nt5_{arch}_audit_"))
        os.chmod(self._tmpdir, stat.S_IRWXU)

        # Directory index (populated via listing only — no file contents read)
        self.root_entries_upper: Set[str] = set()
        self.media_dir_name: Optional[str] = None
        self.i386_dir_name: Optional[str] = None  # backwards-compatible alias
        # UPPERCASE_FILENAME -> (exact_iso_path, whitelist_category)
        self.whitelisted_entries: Dict[str, Tuple[str, str]] = {}
        self.whitelisted_i386 = self.whitelisted_entries  # backwards-compatible alias
        self.skipped_non_whitelisted_count: int = 0

        # Audit trail of every ISO path actually extracted
        self.extracted_iso_paths: List[str] = []
        self._extracted_iso_set: Set[str] = set()

        # Local caches inside private tmpdir
        self._raw_i386_cache: Dict[str, pathlib.Path] = {}
        self._cab_member_index: Dict[str, Dict[str, str]] = {}
        self._cab_extracted_cache: Dict[Tuple[str, str], pathlib.Path] = {}
        self._pe_cache: Dict[str, Optional[ResolvedMediaBinary]] = {}
        self._txtsetup_text: Optional[str] = None
        self.txtsetup_renames: Dict[str, List[str]] = {}  # target_upper -> [source_upper...]

        self._index_iso_directories()

    def close(self) -> None:
        _chmod_writable_tree(self._tmpdir)
        shutil.rmtree(self._tmpdir, ignore_errors=True)

    def __enter__(self) -> "WhitelistedNT5Media":
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        self.close()

    def _index_iso_directories(self) -> None:
        """List ONLY root and /I386/ (or /AMD64/) entries without reading any file data."""
        raw_paths = self._backend_list_top2()
        for raw in raw_paths:
            norm = raw.strip()
            if not norm:
                continue
            # Strip ISO9660 version suffix like ;1
            norm_no_ver = re.sub(r";\d+$", "", norm)
            # Normalize leading slash
            if not norm_no_ver.startswith("/"):
                norm_no_ver = "/" + norm_no_ver
            parts = [p for p in norm_no_ver.split("/") if p]
            if len(parts) == 1:
                up = parts[0].upper()
                self.root_entries_upper.add(up)
                if up == self.media_dir_upper and self.media_dir_name is None:
                    self.media_dir_name = parts[0]
                    if self.arch == "x86":
                        self.i386_dir_name = parts[0]
            elif len(parts) == 2 and parts[0].upper() == self.media_dir_upper:
                if self.media_dir_name is None:
                    self.media_dir_name = parts[0]
                    if self.arch == "x86":
                        self.i386_dir_name = parts[0]
                fname_up = parts[1].upper()
                cat = classify_media_filename(fname_up, arch=self.arch)
                if cat is not None:
                    # Preserve the exact ISO path needed by the extraction backend
                    exact_path = raw.strip()
                    if self.iso_tool == "xorriso" and not exact_path.startswith("/"):
                        exact_path = "/" + exact_path
                    self.whitelisted_entries[fname_up] = (exact_path, cat)
                else:
                    self.skipped_non_whitelisted_count += 1

        if self.media_dir_name is None or not self.whitelisted_entries:
            raise MediaToolError(
                f"ISO {self.iso_path.name} does not appear to contain an {self.arch} /{self.media_dir_upper}/ tree "
                f"(Volume ID: {self.pvd['volume_id']!r})"
            )

    def _backend_list_top2(self) -> List[str]:
        if self.iso_tool == "xorriso":
            cmd = [
                "xorriso",
                "-report_about", "SORRY",
                "-indev", str(self.iso_path),
                "-find", "/", "-maxdepth", "2",
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0 and not res.stdout:
                raise MediaToolError(f"xorriso listing failed ({res.returncode}): {res.stderr.strip()}")
            paths = []
            for line in res.stdout.splitlines():
                s = line.strip()
                if s.startswith("'") and s.endswith("'"):
                    s = s[1:-1]
                if s and s != "/":
                    paths.append(s)
            return paths

        if self.iso_tool in ("7zz", "7z"):
            cmd = [self.iso_tool, "l", "-slt", str(self.iso_path)]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                raise MediaToolError(f"{self.iso_tool} listing failed ({res.returncode}): {res.stderr.strip()}")
            paths = []
            for line in res.stdout.splitlines():
                if line.startswith("Path = "):
                    p = line[7:].strip().replace("\\", "/")
                    if p and p != str(self.iso_path):
                        paths.append(p)
            return paths

        if self.iso_tool == "bsdtar":
            cmd = ["bsdtar", "-tf", str(self.iso_path)]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                raise MediaToolError(f"bsdtar listing failed ({res.returncode}): {res.stderr.strip()}")
            return [line.strip().lstrip("./") for line in res.stdout.splitlines() if line.strip()]

        raise MediaToolError(f"Unsupported ISO tool: {self.iso_tool}")

    def _assert_whitelisted(self, filename_upper: str) -> str:
        """Verify filename_upper is in the /{media_dir}/ whitelist and return exact ISO path."""
        cat = classify_media_filename(filename_upper, arch=self.arch)
        if cat is None or filename_upper not in self.whitelisted_entries:
            raise WhitelistViolationError(
                f"Blocked non-whitelisted ISO file request: /{self.media_dir_upper}/{filename_upper}"
            )
        exact_iso_path, _ = self.whitelisted_entries[filename_upper]
        return exact_iso_path

    def extract_media_batch(self, filenames_upper: Iterable[str]) -> Dict[str, pathlib.Path]:
        """Extract one or more strictly whitelisted /I386/ or /AMD64/ files into private temp cache."""
        result: Dict[str, pathlib.Path] = {}
        to_extract: List[Tuple[str, str, pathlib.Path]] = []
        raw_dir = self._tmpdir / f"{self.media_dir_upper.lower()}_raw"
        raw_dir.mkdir(exist_ok=True)

        seen: Set[str] = set()
        for fn in filenames_upper:
            fn_up = fn.upper()
            if fn_up in seen:
                continue
            seen.add(fn_up)
            if fn_up in self._raw_i386_cache:
                result[fn_up] = self._raw_i386_cache[fn_up]
                continue
            exact_iso_path = self._assert_whitelisted(fn_up)
            dest = raw_dir / fn_up
            to_extract.append((fn_up, exact_iso_path, dest))

        if not to_extract:
            return result

        # Record audit trail BEFORE extraction
        for _fn_up, exact_iso_path, _dest in to_extract:
            if exact_iso_path not in self._extracted_iso_set:
                self._extracted_iso_set.add(exact_iso_path)
                self.extracted_iso_paths.append(exact_iso_path)

        # Process in batches of 80 to stay far below ARG_MAX
        batch_size = 80
        for i in range(0, len(to_extract), batch_size):
            chunk = to_extract[i : i + batch_size]
            self._backend_extract_i386_chunk(chunk, raw_dir)
            for fn_up, _exact, dest in chunk:
                if not dest.is_file():
                    raise MediaToolError(f"Expected extracted file missing: {fn_up}")
                try:
                    os.chmod(dest, stat.S_IRUSR | stat.S_IWUSR)
                except OSError:
                    pass
                self._raw_i386_cache[fn_up] = dest
                result[fn_up] = dest

        return result

    def extract_i386_batch(self, filenames_upper: Iterable[str]) -> Dict[str, pathlib.Path]:
        """Backwards-compatible alias for extract_media_batch()."""
        return self.extract_media_batch(filenames_upper)

    def _backend_extract_i386_chunk(
        self,
        chunk: List[Tuple[str, str, pathlib.Path]],
        raw_dir: pathlib.Path,
    ) -> None:
        if self.iso_tool == "xorriso":
            cmd = [
                "xorriso",
                "-report_about", "SORRY",
                "-osirrox", "on:auto_chmod_on",
                "-indev", str(self.iso_path),
            ]
            for _fn_up, exact_iso_path, dest in chunk:
                iso_arg = exact_iso_path if exact_iso_path.startswith("/") else "/" + exact_iso_path
                cmd.extend(["-extract", iso_arg, str(dest)])
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                raise MediaToolError(f"xorriso extraction failed ({res.returncode}): {res.stderr.strip()}")
            return

        if self.iso_tool in ("7zz", "7z"):
            stage = pathlib.Path(tempfile.mkdtemp(prefix="7z_iso_", dir=self._tmpdir))
            try:
                exact_paths = [exact.lstrip("/") for _fn_up, exact, _dest in chunk]
                cmd = [self.iso_tool, "e", "-y", f"-o{stage}", str(self.iso_path), "--", *exact_paths]
                res = subprocess.run(cmd, capture_output=True, text=True)
                if res.returncode != 0:
                    raise MediaToolError(f"{self.iso_tool} ISO extraction failed ({res.returncode}): {res.stderr.strip()}")
                extracted_map = {p.name.upper(): p for p in stage.iterdir() if p.is_file()}
                for fn_up, _exact, dest in chunk:
                    src = extracted_map.get(fn_up)
                    if src is None:
                        # Strip possible ;1 suffix
                        for k, v in extracted_map.items():
                            if re.sub(r";\d+$", "", k) == fn_up:
                                src = v
                                break
                    if src is not None:
                        shutil.move(str(src), str(dest))
            finally:
                _chmod_writable_tree(stage)
                shutil.rmtree(stage, ignore_errors=True)
            return

        if self.iso_tool == "bsdtar":
            stage = pathlib.Path(tempfile.mkdtemp(prefix="bsdtar_iso_", dir=self._tmpdir))
            try:
                exact_paths = [exact.lstrip("/") for _fn_up, exact, _dest in chunk]
                cmd = ["bsdtar", "-xf", str(self.iso_path), "-C", str(stage), *exact_paths]
                res = subprocess.run(cmd, capture_output=True, text=True)
                if res.returncode != 0:
                    raise MediaToolError(f"bsdtar ISO extraction failed ({res.returncode}): {res.stderr.strip()}")
                extracted_map: Dict[str, pathlib.Path] = {}
                for p in stage.rglob("*"):
                    if p.is_file():
                        extracted_map[re.sub(r";\d+$", "", p.name.upper())] = p
                for fn_up, _exact, dest in chunk:
                    src = extracted_map.get(fn_up)
                    if src is not None:
                        shutil.move(str(src), str(dest))
            finally:
                _chmod_writable_tree(stage)
                shutil.rmtree(stage, ignore_errors=True)
            return

        raise MediaToolError(f"Unsupported ISO tool: {self.iso_tool}")

    def decompress_single_file(self, raw_path: pathlib.Path) -> bytes:
        """Decompress a single /I386/ file (MSCF CAB, SZDD, or already uncompressed)."""
        data = raw_path.read_bytes()
        if len(data) >= 4 and data[:4] == MSCF_MAGIC:
            out_dir = pathlib.Path(tempfile.mkdtemp(prefix="cab1_", dir=self._tmpdir))
            try:
                extracted = self._extract_from_cab(raw_path, member_names=None, out_dir=out_dir)
                if not extracted:
                    raise MediaToolError(f"CAB extraction yielded no files for {raw_path.name}")
                return extracted[0].read_bytes()
            finally:
                _chmod_writable_tree(out_dir)
                shutil.rmtree(out_dir, ignore_errors=True)
        if len(data) >= 14 and data[:8] == SZDD_MAGIC:
            return decompress_szdd(data)
        if len(data) >= 8 and data[:8] == KWAJ_MAGIC:
            raise MediaToolError(f"Unsupported KWAJ compression in {raw_path.name}")
        return data

    def _extract_from_cab(
        self,
        cab_path: pathlib.Path,
        member_names: Optional[Sequence[str]],
        out_dir: pathlib.Path,
    ) -> List[pathlib.Path]:
        if self.cab_tool == "cabextract":
            cmd = ["cabextract", "-q", "-L", "-d", str(out_dir)]
            if member_names:
                for m in member_names:
                    cmd.extend(["-F", m])
            cmd.append(str(cab_path))
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                raise MediaToolError(f"cabextract failed on {cab_path.name}: {res.stderr.strip()}")
        elif self.cab_tool in ("7zz", "7z"):
            cmd = [self.cab_tool, "e", "-y", f"-o{out_dir}", str(cab_path)]
            if member_names:
                cmd.append("--")
                cmd.extend(member_names)
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                raise MediaToolError(f"{self.cab_tool} CAB extract failed on {cab_path.name}: {res.stderr.strip()}")
        elif self.cab_tool == "bsdtar":
            cmd = ["bsdtar", "-xf", str(cab_path), "-C", str(out_dir)]
            if member_names:
                cmd.extend(member_names)
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                raise MediaToolError(f"bsdtar CAB extract failed on {cab_path.name}: {res.stderr.strip()}")
        else:
            raise MediaToolError(f"Unsupported CAB tool: {self.cab_tool}")

        files = [p for p in out_dir.rglob("*") if p.is_file()]
        return sorted(files)

    def ensure_cab_indices(self) -> Dict[str, Dict[str, str]]:
        """Extract whitelisted SP*.CAB / DRIVER.CAB and index their member tables (fast header parse)."""
        present_cabs = [c for c in self.cab_precedence if c in self.whitelisted_entries]
        missing = [c for c in present_cabs if c not in self._cab_member_index]
        if missing:
            extracted = self.extract_media_batch(missing)
            for cab_name, cab_path in extracted.items():
                self._cab_member_index[cab_name] = list_cab_members_fast(cab_path)
        return self._cab_member_index

    def extract_cab_member(self, cab_name_upper: str, member_upper: str) -> Optional[pathlib.Path]:
        """Extract a single specific whitelisted member from a whitelisted CAB."""
        self.ensure_cab_indices()
        if cab_name_upper not in self._cab_member_index:
            return None
        members = self._cab_member_index[cab_name_upper]
        exact_member = members.get(member_upper)
        if exact_member is None:
            return None
        cache_key = (cab_name_upper, member_upper)
        if cache_key in self._cab_extracted_cache:
            return self._cab_extracted_cache[cache_key]
        cab_path = self._raw_i386_cache[cab_name_upper]
        out_dir = self._tmpdir / f"cab_{cab_name_upper.replace('.', '_')}"
        out_dir.mkdir(exist_ok=True)
        # Extract into isolated per-file subdir to avoid any case collision
        slot = pathlib.Path(tempfile.mkdtemp(prefix="m_", dir=out_dir))
        files = self._extract_from_cab(cab_path, [exact_member], slot)
        for p in files:
            if p.name.upper() == member_upper:
                self._cab_extracted_cache[cache_key] = p
                return p
        if len(files) == 1:
            self._cab_extracted_cache[cache_key] = files[0]
            return files[0]
        return None

    def read_txtsetup_sif(self) -> Optional[str]:
        """Read and cache whitelisted /{media_dir}/TXTSETUP.SIF (decompressed if needed)."""
        if self._txtsetup_text is not None:
            return self._txtsetup_text
        if "TXTSETUP.SIF" not in self.whitelisted_entries:
            return None
        raw = self.extract_media_batch(["TXTSETUP.SIF"])["TXTSETUP.SIF"]
        data = self.decompress_single_file(raw)
        if data.startswith(b"\xff\xfe") or data.startswith(b"\xfe\xff"):
            text = data.decode("utf-16", errors="replace")
        else:
            text = data.decode("cp1252", errors="replace")
        self._txtsetup_text = text
        self._parse_txtsetup_renames(text)
        return text

    def _parse_txtsetup_renames(self, text: str) -> None:
        """Discover renamed installed binaries from [SourceDisksFiles] / [SourceDisksFiles.<arch>]."""
        allowed_secs = (
            ("SOURCEDISKSFILES", "SOURCEDISKSFILES.AMD64")
            if self.arch == "amd64"
            else ("SOURCEDISKSFILES", "SOURCEDISKSFILES.X86")
        )
        in_section = False
        for raw_line in text.splitlines():
            line = raw_line.split(";", 1)[0].strip()
            if not line:
                continue
            if line.startswith("[") and line.endswith("]"):
                sec = line[1:-1].strip().upper()
                in_section = sec in allowed_secs
                continue
            if not in_section or "=" not in line:
                continue
            lhs, rhs = line.split("=", 1)
            src_name = lhs.strip().upper()
            fields = [f.strip() for f in rhs.split(",")]
            # Standard TXTSETUP.SIF SourceDisksFiles column 10 (0-based) is installed target filename.
            if len(fields) >= 11 and fields[10]:
                target_name = fields[10].strip().strip('"').upper()
                if target_name and target_name != src_name:
                    lst = self.txtsetup_renames.setdefault(target_name, [])
                    if src_name not in lst:
                        lst.append(src_name)

    def has_binary_anywhere(self, filename_upper: str, check_cabs: bool = True) -> Optional[str]:
        """Quick check (no payload extraction of PEs) for whether a binary exists in /{media_dir}/ or CABs."""
        fn = filename_upper.upper()
        comp = compressed_i386_name(fn)
        if fn in self.whitelisted_entries:
            return f"{self.media_dir_upper}/{fn}"
        if comp and comp in self.whitelisted_entries:
            return f"{self.media_dir_upper}/{comp}"
        if check_cabs:
            indices = self.ensure_cab_indices()
            for cab in self.cab_precedence:
                if cab in indices and fn in indices[cab]:
                    return f"{self.media_dir_upper}/{cab}:{indices[cab][fn]}"
        return None

    def resolve_physical_binary(self, filename_upper: str) -> Optional[ResolvedMediaBinary]:
        """Extract and parse a single physical PE binary from /{media_dir}/ or SP*/DRIVER CABs.

        Handles SP*/DRIVER CAB precedence AND compares PE FileVersion when a binary exists both
        loose and inside a Service Pack CAB so the actual shipped SP binary is selected.
        In amd64 mode, only PE32+ AMD64 binaries are accepted as genuine OS export providers.
        """
        fn = filename_upper.upper()
        if fn in self._pe_cache:
            return self._pe_cache[fn]
        if classify_media_filename(fn, arch=self.arch) != "pe":
            self._pe_cache[fn] = None
            return None

        candidates: List[Tuple[int, str, bytes]] = []  # (priority_rank, source_desc, raw_pe_bytes)
        all_sources: List[str] = []

        # 1. Loose /{media_dir}/ (uncompressed or compressed .XX_)
        loose_key = None
        comp = compressed_i386_name(fn)
        if fn in self.whitelisted_entries:
            loose_key = fn
        elif comp and comp in self.whitelisted_entries:
            loose_key = comp

        if loose_key is not None:
            raw_path = self.extract_media_batch([loose_key])[loose_key]
            pe_bytes = self.decompress_single_file(raw_path)
            src_desc = f"{self.media_dir_upper}/{loose_key}"
            all_sources.append(src_desc)
            candidates.append((100, src_desc, pe_bytes))

        # 2. Check whitelisted SP*.CAB / DRIVER.CAB (only extract highest-precedence CAB hit!)
        indices = self.ensure_cab_indices()
        highest_cab: Optional[Tuple[int, str]] = None
        for idx, cab in enumerate(self.cab_precedence):
            if cab in indices and fn in indices[cab]:
                cab_src = f"{self.media_dir_upper}/{cab}:{indices[cab][fn]}"
                all_sources.append(cab_src)
                if highest_cab is None:
                    highest_cab = (95 - idx, cab)

        if highest_cab is not None:
            rank, cab = highest_cab
            extracted_member = self.extract_cab_member(cab, fn)
            if extracted_member is not None:
                pe_bytes = extracted_member.read_bytes()
                candidates.append((rank, f"{self.media_dir_upper}/{cab}:{indices[cab][fn]}", pe_bytes))

        if not candidates:
            self._pe_cache[fn] = None
            return None

        parsed: List[Tuple[Tuple[int, int, int, int], int, str, PEInfo]] = []
        for rank, src_desc, pe_bytes in candidates:
            pe = parse_pe_bytes(
                pe_bytes,
                path_label=src_desc,
                parse_imports=False,
                parse_exports=True,
                parse_version=True,
                parse_abi=False,
            )
            if not pe.valid_pe:
                continue
            if self.arch == "amd64" and (pe.machine != IMAGE_FILE_MACHINE_AMD64 or not pe.is_pe32_plus):
                continue
            fv = pe.version_info.file_version if pe.version_info else (0, 0, 0, 0)
            parsed.append((fv, rank, src_desc, pe))

        if not parsed:
            self._pe_cache[fn] = None
            return None

        # Choose highest FileVersion first; break ties by precedence rank (loose slipstreamed > SP* > DRIVER)
        parsed.sort(key=lambda item: (item[0], item[1]), reverse=True)
        _, _, best_src, best_pe = parsed[0]
        resolved = ResolvedMediaBinary(
            logical_name=fn,
            source_desc=best_src,
            pe=best_pe,
            all_candidates=all_sources,
        )
        self._pe_cache[fn] = resolved
        return resolved

    def resolve_module_variants(self, module_name_upper: str) -> List[ResolvedMediaBinary]:
        """Resolve a logical imported module name (e.g. HAL.DLL, NTOSKRNL.EXE, KERNEL32.DLL)
        to all applicable physical binaries for `self.arch` on the ISO.
        """
        mod = module_name_upper.upper()
        self.read_txtsetup_sif()  # populates txtsetup_renames once

        variant_names: List[str] = []
        if mod in self.variant_aliases:
            variant_names.extend(self.variant_aliases[mod])
        else:
            variant_names.append(mod)

        # Also add any arch-matched rename mappings discovered in TXTSETUP.SIF
        for src in self.txtsetup_renames.get(mod, []):
            if mod == "HAL.DLL" and src not in self.variant_aliases.get("HAL.DLL", ()):
                continue
            if src not in variant_names:
                variant_names.append(src)

        results: List[ResolvedMediaBinary] = []
        for phys in variant_names:
            bin_obj = self.resolve_physical_binary(phys)
            if bin_obj is not None:
                results.append(bin_obj)

        # Fallback: if HAL.DLL had none of the built-in names, try any TXTSETUP.SIF rename
        if not results and mod in self.txtsetup_renames:
            for src in self.txtsetup_renames[mod]:
                bin_obj = self.resolve_physical_binary(src)
                if bin_obj is not None:
                    results.append(bin_obj)

        return results

    def detect_os_identity(self) -> OSIdentity:
        """Identify OS, Edition, and Service Pack using PVD, root marker presence, and PE versions."""
        markers = sorted(self.root_entries_upper & ROOT_MARKER_FILES)
        ntos = self.resolve_physical_binary("NTOSKRNL.EXE")
        k32 = self.resolve_physical_binary("KERNEL32.DLL")
        ntos_ver = ntos.pe.version_info.file_version if (ntos and ntos.pe.version_info) else None
        k32_ver = k32.pe.version_info.file_version if (k32 and k32.pe.version_info) else None
        ntos_ver_str = ntos.pe.version_info.file_version_str if (ntos and ntos.pe.version_info) else None
        k32_ver_str = k32.pe.version_info.file_version_str if (k32 and k32.pe.version_info) else None

        warnings: List[str] = []
        detected_target: Optional[str] = None
        os_name = "Unknown NT5 Media"
        edition = "Unknown"
        sp = "Unknown"

        ver = ntos_ver or k32_ver
        has_amd64_markers = any(
            m in markers for m in ("WIN51AP", "WIN51AP.SP1", "WIN51AP.SP2", "WIN51AS", "WIN51AA", "WIN51AD")
        )

        if self.arch == "amd64":
            if "WIN51AP" in markers or (ver and ver[:2] == (5, 2) and not any(m in markers for m in ("WIN51AS", "WIN51AA", "WIN51AD"))):
                detected_target = "winxp_x64"
                os_name = "Windows XP"
                edition = "Professional x64" if "WIN51AP" in markers else "Unknown NT 5.2 x64 (no WIN51AP marker)"
                if "WIN51AP" not in markers:
                    warnings.append("Missing Windows XP Professional x64 root marker (WIN51AP)")
                if "WIN51AP.SP2" in markers or "SP2.CAB" in self.whitelisted_entries:
                    sp = "SP2"
                elif "WIN51AP.SP1" in markers or "SP1.CAB" in self.whitelisted_entries:
                    sp = "SP1"
                    warnings.append("Expected Windows XP Professional x64 SP2, detected SP1")
                elif ver and ver[:3] == (5, 2, 3790) and ver[3] >= 3959:
                    sp = "SP2 (inferred from PE build >= 5.2.3790.3959)"
                else:
                    sp = "RTM (or unmarked SP)"
                    warnings.append("No SP2 marker (WIN51AP.SP2 / SP2.CAB) detected")
            elif any(m in markers for m in ("WIN51AS", "WIN51AA", "WIN51AD")):
                os_name = "Windows Server 2003 x64"
                if "WIN51AS" in markers:
                    edition = "Standard x64"
                elif "WIN51AA" in markers:
                    edition = "Enterprise x64"
                else:
                    edition = "Datacenter x64"
                if any(m in markers for m in ("WIN51AS.SP2", "WIN51AA.SP2", "WIN51AD.SP2")) or "SP2.CAB" in self.whitelisted_entries:
                    sp = "SP2"
                elif any(m in markers for m in ("WIN51AS.SP1", "WIN51AA.SP1", "WIN51AD.SP1")) or "SP1.CAB" in self.whitelisted_entries:
                    sp = "SP1"
                else:
                    sp = "RTM"
                warnings.append(
                    f"Detected Windows Server 2003 {edition} (NT 5.2 AMD64), not Windows XP Professional x64 Edition (WIN51AP)"
                )
            else:
                warnings.append("Could not definitively identify Windows XP Professional x64 SP2 (NT 5.2 AMD64) from markers/PE versions")

            if ntos is None:
                warnings.append("Could not resolve AMD64 NTOSKRNL.EXE in /AMD64/ or SP*/DRIVER CABs")
            elif ntos.pe.machine != IMAGE_FILE_MACHINE_AMD64 or not ntos.pe.is_pe32_plus:
                warnings.append(f"NTOSKRNL.EXE is not AMD64 PE32+ (machine={ntos.pe.machine_name})")
            if k32 is None:
                warnings.append("Could not resolve AMD64 KERNEL32.DLL in /AMD64/ or SP*/DRIVER CABs")
            elif k32.pe.machine != IMAGE_FILE_MACHINE_AMD64 or not k32.pe.is_pe32_plus:
                warnings.append(f"KERNEL32.DLL is not AMD64 PE32+ (machine={k32.pe.machine_name})")
        else:
            if "CDROM_NT.5" in markers or (ver and ver[:2] == (5, 0)):
                detected_target = "win2000"
                os_name = "Windows 2000"
                if "CDROM_IP.5" in markers:
                    edition = "Professional"
                elif "CDROM_IS.5" in markers:
                    edition = "Server"
                    warnings.append("Detected Windows 2000 Server marker (CDROM_IS.5), not Professional")
                elif "CDROM_IA.5" in markers:
                    edition = "Advanced Server"
                    warnings.append("Detected Windows 2000 Advanced Server marker (CDROM_IA.5), not Professional")
                else:
                    edition = "Unknown (no CDROM_IP.5 marker)"
                if "CDROMSP4.TST" in markers or "SP4.CAB" in self.whitelisted_entries:
                    sp = "SP4"
                elif "CDROMSP3.TST" in markers or "SP3.CAB" in self.whitelisted_entries:
                    sp = "SP3"
                    warnings.append("Expected Windows 2000 SP4, detected SP3")
                elif "CDROMSP2.TST" in markers or "SP2.CAB" in self.whitelisted_entries:
                    sp = "SP2"
                    warnings.append("Expected Windows 2000 SP4, detected SP2")
                elif "CDROMSP1.TST" in markers or "SP1.CAB" in self.whitelisted_entries:
                    sp = "SP1"
                    warnings.append("Expected Windows 2000 SP4, detected SP1")
                else:
                    sp = "RTM (or unmarked SP)"
                    warnings.append("No SP4 marker (CDROMSP4.TST / SP4.CAB) detected")
            elif has_amd64_markers or (ver and ver[:2] == (5, 2)):
                os_name = "Windows XP x64 / Server 2003 (NT 5.2)"
                edition = "Professional x64" if "WIN51AP" in markers else "NT 5.2"
                sp = "SP2" if ("WIN51AP.SP2" in markers or "SP2.CAB" in self.whitelisted_entries) else "Unknown"
                warnings.append(
                    "Detected NT 5.2 / AMD64 media; use tools/media/audit_x64.py for Windows XP Professional x64 SP2"
                )
            elif "WIN51" in markers or (ver and ver[:2] == (5, 1)):
                detected_target = "winxp"
                os_name = "Windows XP"
                if "WIN51IP" in markers:
                    edition = "Professional"
                elif "WIN51IC" in markers:
                    edition = "Home"
                    warnings.append("Detected Windows XP Home marker (WIN51IC), not Professional")
                else:
                    edition = "Unknown (no WIN51IP marker)"
                if "WIN51IP.SP3" in markers or "WIN51IC.SP3" in markers or "SP3.CAB" in self.whitelisted_entries:
                    sp = "SP3"
                elif "WIN51IP.SP2" in markers or "WIN51IC.SP2" in markers or "SP2.CAB" in self.whitelisted_entries:
                    sp = "SP2"
                    warnings.append("Expected Windows XP SP3, detected SP2")
                elif "WIN51IP.SP1" in markers or "WIN51IC.SP1" in markers or "SP1.CAB" in self.whitelisted_entries:
                    sp = "SP1"
                    warnings.append("Expected Windows XP SP3, detected SP1")
                elif ver and ver[:3] == (5, 1, 2600) and ver[3] >= 5512:
                    sp = "SP3 (inferred from PE build >= 5.1.2600.5512)"
                else:
                    sp = "RTM (or unmarked SP)"
                    warnings.append("No SP3 marker (WIN51IP.SP3 / SP3.CAB) detected")
            else:
                warnings.append("Could not definitively identify Windows 2000 SP4 or Windows XP SP3 from markers/PE versions")

            if ntos and ntos.pe.machine != IMAGE_FILE_MACHINE_I386:
                warnings.append(f"NTOSKRNL.EXE is not x86 (machine={ntos.pe.machine_name})")
            if k32 and k32.pe.machine != IMAGE_FILE_MACHINE_I386:
                warnings.append(f"KERNEL32.DLL is not x86 (machine={k32.pe.machine_name})")

        return OSIdentity(
            detected_target=detected_target,
            os_name=os_name,
            edition=edition,
            service_pack=sp,
            volume_id=self.pvd["volume_id"],
            root_markers=markers,
            ntoskrnl_version=ntos_ver_str,
            kernel32_version=k32_ver_str,
            warnings=warnings,
            architecture=self.arch,
        )

    def get_whitelisted_infs(self, category: str) -> List[str]:
        """Return sorted list of /{media_dir}/ filenames belonging to 'net_inf' or 'storage_inf'."""
        return sorted(fn for fn, (_exact, cat) in self.whitelisted_entries.items() if cat == category)

    def read_whitelisted_inf_texts(self, filenames_upper: Sequence[str]) -> Dict[str, str]:
        """Batch-extract and decompress whitelisted INFs into decoded text."""
        if not filenames_upper:
            return {}
        raw_map = self.extract_media_batch(filenames_upper)
        texts: Dict[str, str] = {}
        for fn_up, raw_path in raw_map.items():
            data = self.decompress_single_file(raw_path)
            if data.startswith(b"\xff\xfe") or data.startswith(b"\xfe\xff"):
                texts[fn_up] = data.decode("utf-16", errors="replace")
            else:
                texts[fn_up] = data.decode("cp1252", errors="replace")
        return texts
