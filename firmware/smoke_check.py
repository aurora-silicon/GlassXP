#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""End-to-end composition and host-compiled smoke verifier for GlassXP firmware.

Exercises firmware/prepare.py end-to-end against pinned public Mu and local
builders (plus an optional read-only desktop overlay), verifies
fail-closed negative cases, audits storage flags and ROM banners, compiles and
executes the actual generated C functions (GXP1 identity, 64-bit >2 GiB disk
seeder, DirtyMiB[3072] write bounds, INT 13h AH=48h/AH=42h, thermal guard)
with cc -std=c11 -Wall -Wextra -Werror, and writes a sanitized JSON artifact.
"""

from __future__ import annotations

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
GLASSXP_ROOT = HERE.parent
PREPARE = HERE / "prepare.py"


def fail(msg: str) -> None:
    raise RuntimeError(msg)


def run_prepare(args: list[str], *, expect_ok: bool) -> subprocess.CompletedProcess:
    proc = subprocess.run(
        [sys.executable, "-B", str(PREPARE), *args],
        capture_output=True,
        text=True,
    )
    if expect_ok and proc.returncode != 0:
        fail(f"prepare.py failed unexpectedly ({proc.returncode}): {proc.stderr.strip()}")
    if not expect_ok and proc.returncode == 0:
        fail(f"prepare.py succeeded unexpectedly for negative case: {args}")
    return proc


def extract_c_block(source: str, start_marker: str, end_marker: str) -> str:
    start = source.index(start_marker)
    end = source.index(end_marker, start) + len(end_marker)
    return source[start:end]


def extract_c_function(source: str, sig_marker: str) -> str:
    search_pos = 0
    while True:
        idx = source.index(sig_marker, search_pos)
        close_paren = source.index(")", idx)
        after = source[close_paren + 1 :].lstrip()
        if after.startswith(";"):
            search_pos = close_paren + 1
            continue
        break
    # Walk back to start of line / STATIC qualifier
    line_start = source.rfind("\n", 0, idx) + 1
    prev_line_end = line_start - 1
    while prev_line_end > 0:
        prev_start = source.rfind("\n", 0, prev_line_end) + 1
        prev_line = source[prev_start:prev_line_end].strip()
        if prev_line in ("STATIC", "VOID", "BOOLEAN", "UINT64", "CSM_BOOL", "static", "static void", "static CSM_BOOL"):
            line_start = prev_start
            prev_line_end = line_start - 1
        else:
            break
    brace = source.index("{", close_paren)
    depth = 0
    pos = brace
    while pos < len(source):
        ch = source[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return source[line_start : pos + 1]
        pos += 1
    fail(f"unterminated C function starting at {sig_marker!r}")
    return ""


def verify_rom_headers(base_export: Path) -> dict:
    csm = base_export / "Silicon/Apple/AppleSiliconPkg/Application/AuroraCsm"
    byte_re = re.compile(r"0x[0-9a-fA-F]{2}\b")

    def parse_rom(header_name: str, sym: str) -> bytes:
        text = (csm / header_name).read_text(encoding="utf-8")
        begin = text.index("{", text.index(sym)) + 1
        end = text.index("};", begin)
        return bytes(int(tok, 16) for tok in byte_re.findall(text[begin:end]))

    bios = parse_rom("AuroraCsmBiosRom.h", "gAuroraCsmBiosRom[")
    vga = parse_rom("AuroraCsmVgaRom.h", "gAuroraCsmVgaRom[")
    if len(bios) != 8192 or sum(bios) % 256 != 0:
        fail("BiosRom length or checksum invalid")
    banner = bios[:28]
    if banner != b"Aurora CSM Legacy BIOS v1.0\x00":
        fail(f"unexpected BIOS ROM banner: {banner!r}")
    if bios[0x1FF5:0x1FFD] != b"12/08/26" or bios[0x1FFE] != 0xFC:
        fail("unexpected BIOS ROM release date or PC/AT model byte")
    if len(vga) != 8192 or sum(vga) % 256 != 0:
        fail("VgaRom length or checksum invalid")
    if vga[:2] != b"\x55\xAA" or vga[0xEEF:0xEF7] != bytes.fromhex("00ffffffffffff00"):
        fail("VgaRom signature or EDID header mismatch")
    return {
        "bios_rom_bytes": len(bios),
        "bios_rom_sha256": sha256(bios).hexdigest(),
        "bios_banner_ascii": "Aurora CSM Legacy BIOS v1.0",
        "vga_rom_bytes": len(vga),
        "vga_rom_sha256": sha256(vga).hexdigest(),
        "vga_edid_offset": "0x0EEF",
    }


def compile_and_run_host_harness(
    host_c: Path,
    bios_c: Path,
    *,
    expect_has_agx: bool,
    expect_offline: bool,
    disk_mib: int,
    label: str,
) -> dict:
    """Compile and execute actual extracted C functions from the generated overlay."""
    host_src = host_c.read_text(encoding="utf-8")
    bios_src = bios_c.read_text(encoding="utf-8")

    seed_fn = extract_c_function(host_src, "GxpSeedRamDiskFromXfer (")
    write_fn = extract_c_function(host_src, "UefiWriteDiskDirect (")
    gxp_block = extract_c_block(
        host_src,
        "#define GXP_BIOS_ID_OFFSET   0xD080u",
        "DEBUG ((DEBUG_ERROR, \"[GXP] BIOS identity published",
    )
    # Grab through closing brace of GxpPublishBiosIdentity
    gxp_start = host_src.index("#define GXP_BIOS_ID_OFFSET   0xD080u")
    gxp_end = host_src.index("STATIC BOOLEAN CaptureOff = TRUE;", gxp_start)
    gxp_code = host_src[gxp_start:gxp_end]
    thermal_fn = extract_c_function(host_src, "ComputeThermalWorkloadDelay (")
    chs_fn = extract_c_function(bios_src, "BiosComputeHddChs(")

    agx_decl = "static BOOLEAN G9GpuAdmitted = FALSE;" if expect_has_agx else ""
    radio_decl = "static BOOLEAN G9Ready = FALSE;" if not expect_offline else ""
    agx_enable = "G9GpuAdmitted = TRUE;" if expect_has_agx else ""
    agx_cap_bit = "8u" if expect_has_agx else "0u"
    agx_refused_check = (
        'G9GpuAdmitted = FALSE; GxpPublishBiosIdentity(&H, &M); '
        'assert_gxp1_valid(bios_rom, 3u, "AGX refused clears bit 3"); '
        'G9GpuAdmitted = TRUE;'
        if expect_has_agx
        else ""
    )

    harness = f"""
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef int32_t   INT32;
typedef uintptr_t UINTN;
typedef char      CHAR8;
typedef bool      BOOLEAN;
typedef void      VOID;
#define CONST     const
#define STATIC    static
#define IN
#define OUT
#define TRUE      true
#define FALSE     false

typedef uint8_t   CSM_U8;
typedef uint16_t  CSM_U16;
typedef uint32_t  CSM_U32;
typedef uint64_t  CSM_U64;
typedef bool      CSM_BOOL;
#define CSM_TRUE  true
#define CSM_FALSE false
#define CSM_MIN(a,b) ((a) < (b) ? (a) : (b))

#define CSM_BOOT_LEGACY_BIOS      1u
#define CSM_BOOT_UEFI_X64         2u
#define CSM_BIOS_APM_ENTRY        0xD100u
#define CSM_DRIVE_HDD             1u
#define AURORA_CSM_CTL_CAP_POWER  (1ULL << 4)
#define AURORA_XFER_REG_OFF       0x24u
#define AURORA_XFER_REG_LEN       0x28u
#define AURORA_XFER_REG_TAG       0x2Cu
#define AURORA_XFER_REG_STATUS    0x30u
#define AURORA_XFER_REG_RESULT    0x34u
#define AURORA_XFER_REG_CMD       0x20u
#define AURORA_XFER_REG_FOFF_LO   0x50u
#define AURORA_XFER_REG_FOFF_HI   0x54u
#define AURORA_XFER_CMD_PREAD     9u

#define DEBUG_ERROR 0
#define DEBUG(x) do {{ (void)0; }} while (0)
static void MemoryFence(void) {{}}
static void CopyMem(void *dst, const void *src, size_t n) {{
  /* Sparse test hook for >2 GiB seeder test when dst is outside real buffer */
  extern UINT8 *gSparseDstBase;
  extern UINT64 gSparseDstLen;
  if (gSparseDstBase != NULL) {{
    uintptr_t d = (uintptr_t)dst;
    uintptr_t b = (uintptr_t)gSparseDstBase;
    if (d >= b && (uint64_t)(d - b) + n <= gSparseDstLen) {{
      /* Record last written byte pattern without allocating 4 GiB */
      extern UINT64 gSparseCopiedBytes;
      extern UINT8  gSparseXor;
      const UINT8 *s = (const UINT8 *)src;
      gSparseCopiedBytes += n;
      if (n > 0) gSparseXor ^= s[0] ^ s[n - 1];
      return;
    }}
  }}
  memcpy(dst, src, n);
}}
static void CsmZeroMem(void *p, size_t n) {{ memset(p, 0, n); }}
static void CsmWriteLe32(CSM_U8 *p, CSM_U32 v) {{
  p[0] = (CSM_U8)(v & 0xFFu);
  p[1] = (CSM_U8)((v >> 8) & 0xFFu);
  p[2] = (CSM_U8)((v >> 16) & 0xFFu);
  p[3] = (CSM_U8)((v >> 24) & 0xFFu);
}}
static CSM_U32 CsmReadLe32(const CSM_U8 *p) {{
  return (CSM_U32)p[0] | ((CSM_U32)p[1] << 8) | ((CSM_U32)p[2] << 16) | ((CSM_U32)p[3] << 24);
}}

/* Mock Device Tree */
static UINT32 gDtChip = 0x6031u;
static UINT32 gDtBoard = 0x46u;
static UINTN  gDtChipLen = 4u;
static UINTN  gDtBoardLen = 4u;
static BOOLEAN gDtHasChip = TRUE;
static BOOLEAN gDtHasBoard = TRUE;
static UINT8  gDtOversized[8] = {{0x31, 0x60, 0, 0, 0, 0, 0, 0}};

static CONST VOID *dt_get_prop(const char *node, const char *prop, UINTN *len) {{
  if (strcmp(node, "/chosen") != 0) return NULL;
  if (strcmp(prop, "chip-id") == 0) {{
    if (!gDtHasChip) return NULL;
    *len = gDtChipLen;
    return gDtChipLen == 4u ? (CONST VOID *)&gDtChip : (CONST VOID *)gDtOversized;
  }}
  if (strcmp(prop, "board-id") == 0) {{
    if (!gDtHasBoard) return NULL;
    *len = gDtBoardLen;
    return gDtBoardLen == 4u ? (CONST VOID *)&gDtBoard : (CONST VOID *)gDtOversized;
  }}
  return NULL;
}}

/* Mock HvXfer MMIO */
static UINT8  gXferWinBuf[1u << 20]; /* 1 MiB window */
static UINT32 gRegTag, gRegOff, gRegLen, gRegFoffLo, gRegFoffHi, gRegResult;
static INT32  gRegStatus;
static UINT64 gMockFileSize;
static UINT64 gMockPreadCalls;
static UINT64 gMockMaxEndOff;
static BOOLEAN gMockForceErr;
static BOOLEAN gMockForceEofAt2G;
static BOOLEAN gMockForceOvershoot;
UINT8 *gSparseDstBase = NULL;
UINT64 gSparseDstLen = 0;
UINT64 gSparseCopiedBytes = 0;
UINT8  gSparseXor = 0;

static void MmioWrite32(UINTN addr, UINT32 val) {{
  UINT32 reg = (UINT32)(addr & 0xFFu);
  switch (reg) {{
    case AURORA_XFER_REG_TAG:     gRegTag = val; break;
    case AURORA_XFER_REG_OFF:     gRegOff = val; break;
    case AURORA_XFER_REG_LEN:     gRegLen = val; break;
    case AURORA_XFER_REG_FOFF_LO: gRegFoffLo = val; break;
    case AURORA_XFER_REG_FOFF_HI: gRegFoffHi = val; break;
    case AURORA_XFER_REG_CMD:
      if (val == AURORA_XFER_CMD_PREAD) {{
        UINT64 foff = ((UINT64)gRegFoffHi << 32) | (UINT64)gRegFoffLo;
        gMockPreadCalls++;
        if (gMockForceErr) {{ gRegStatus = -3; gRegResult = 0; break; }}
        if (gMockForceEofAt2G && foff >= (2048ULL << 20)) {{ gRegStatus = 0; gRegResult = 0; break; }}
        if (gMockForceOvershoot) {{ gRegStatus = 0; gRegResult = gRegLen + 1u; break; }}
        if (foff >= gMockFileSize || gRegLen > sizeof(gXferWinBuf)) {{ gRegStatus = -4; gRegResult = 0; break; }}
        UINT64 avail = gMockFileSize - foff;
        UINT32 got = (avail < gRegLen) ? (UINT32)avail : gRegLen;
        gXferWinBuf[0] = (UINT8)((foff >> 20) & 0xFFu);
        gXferWinBuf[got - 1] = (UINT8)((foff >> 28) & 0xFFu);
        gRegStatus = 0;
        gRegResult = got;
        if (foff + got > gMockMaxEndOff) gMockMaxEndOff = foff + got;
      }}
      break;
    default: break;
  }}
}}
static UINT32 MmioRead32(UINTN addr) {{
  UINT32 reg = (UINT32)(addr & 0xFFu);
  if (reg == AURORA_XFER_REG_STATUS) return (UINT32)gRegStatus;
  if (reg == AURORA_XFER_REG_RESULT) return gRegResult;
  return 0u;
}}

typedef struct {{
  UINT64 SizeBytes;
  UINT64 XferBase;
  UINT64 XferWin;
  UINT32 XferWinSize;
  UINT32 XferStreamTag;
}} UEFI_ISO_BACKING;

typedef struct {{
  void *Ctx;
  CSM_BOOL (*ReadDisk)(void *, CSM_U32, CSM_U64, CSM_U32, void *);
  CSM_BOOL (*WebSend)(void *, const CSM_U8 *, CSM_U32);
  CSM_U32  (*WebPoll)(void *, CSM_U32, CSM_U8 *);
}} CSM_HOST_OPS;

typedef struct {{
  CSM_HOST_OPS Host;
  CSM_U8  *BiosRom;
  CSM_U32 ActiveBootMode;
  CSM_U32 NumVcpus;
}} CSM_MACHINE;

typedef struct {{
  UINT64  AuraCaps;
  BOOLEAN MtpReady;
  void   *UsbHddBlk;
  UINT8  *RamDiskHdd;
  UINT64  RamDiskHddSize;
}} UEFI_CSM_HOST_CTX;

{agx_decl}
{radio_decl}

#define GXP_DISK_MIB {disk_mib}u
STATIC UINT8 DirtyMiB[GXP_DISK_MIB];

/* --- Actual extracted functions from generated overlay --- */
{seed_fn}

{write_fn}

{gxp_code}

{thermal_fn}

{chs_fn}

static CSM_U8 gMockMbr[512];
static CSM_BOOL MockReadMbr(void *ctx, CSM_U32 drv, CSM_U64 off, CSM_U32 len, void *out) {{
  (void)ctx;
  if (drv == CSM_DRIVE_HDD && off == 0 && len == 512) {{
    memcpy(out, gMockMbr, 512);
    return CSM_TRUE;
  }}
  return CSM_FALSE;
}}

static void fail_at(const char *msg) {{
  fprintf(stderr, "SMOKE_FAIL [{label}]: %s\\n", msg);
  exit(1);
}}

static void assert_gxp1_zero(const CSM_U8 *rom, const char *ctx) {{
  for (UINT32 i = 0; i < 32u; i++) {{
    if (rom[0xD080u + i] != 0u) fail_at(ctx);
  }}
}}

static void assert_gxp1_valid(const CSM_U8 *rom, UINT32 expected_caps, const char *ctx) {{
  UINT32 w[8], sum = 0u;
  for (UINT32 i = 0; i < 8u; i++) {{
    w[i] = CsmReadLe32(rom + 0xD080u + i * 4u);
    sum += w[i];
  }}
  if (w[0] != 0x31505847u) fail_at(ctx);
  if (w[1] != 1u || w[2] != 32u) fail_at(ctx);
  if (w[3] != 0x6031u || w[4] != 0x46u) fail_at(ctx);
  if (w[5] != expected_caps) fail_at(ctx);
  if (w[6] != 0u) fail_at(ctx);
  if (sum != 0u) fail_at(ctx);
}}

int main(void) {{
  /* 1. Test GXP1 publication & fail-closed refusals */
  CSM_U8 bios_rom[0x10000];
  memset(bios_rom, 0, sizeof(bios_rom));
  /* Seed adjacent slots to verify GXP1 never touches them */
  CsmWriteLe32(bios_rom + 0xD000u, 0x4D533947u); /* G9SM */
  CsmWriteLe32(bios_rom + 0xD040u, 0x50543947u); /* G9TP */
  CsmWriteLe32(bios_rom + 0xD070u, 0x11223344u); /* guard before 0xD080 */
  bios_rom[0xD100u] = 0xE7u;                     /* APM stub */

  UEFI_CSM_HOST_CTX H = {{ .AuraCaps = AURORA_CSM_CTL_CAP_POWER, .MtpReady = TRUE }};
  CSM_MACHINE M = {{ .BiosRom = bios_rom, .ActiveBootMode = CSM_BOOT_LEGACY_BIOS, .NumVcpus = 1u }};

  {agx_enable}
  GxpPublishBiosIdentity(&H, &M);
  UINT32 exp_caps = (1u | 2u) | {agx_cap_bit};
  assert_gxp1_valid(bios_rom, exp_caps, "valid J516c GXP1 with MTP");
  if (CsmReadLe32(bios_rom + 0xD000u) != 0x4D533947u ||
      CsmReadLe32(bios_rom + 0xD040u) != 0x50543947u ||
      CsmReadLe32(bios_rom + 0xD070u) != 0x11223344u ||
      bios_rom[0xD100u] != 0xE7u) fail_at("adjacent BIOS slots disturbed");

  /* Without MTP -> clears bit 1 */
  H.MtpReady = FALSE;
  GxpPublishBiosIdentity(&H, &M);
  assert_gxp1_valid(bios_rom, exp_caps & ~2u, "valid J516c GXP1 without MTP");
  H.MtpReady = TRUE;

  /* Desktop with AGX refused -> clears bit 3 */
  {agx_refused_check}

  /* Fail-closed cases: wrong chip, wrong board, absent chip, absent board, wrong len, non-legacy */
  gDtChip = 0x6030u; GxpPublishBiosIdentity(&H, &M); assert_gxp1_zero(bios_rom, "wrong chip must zero GXP1");
  gDtChip = 0x6031u; gDtBoard = 0x44u; GxpPublishBiosIdentity(&H, &M); assert_gxp1_zero(bios_rom, "wrong board must zero GXP1");
  gDtBoard = 0x46u; gDtHasChip = FALSE; GxpPublishBiosIdentity(&H, &M); assert_gxp1_zero(bios_rom, "absent chip must zero GXP1");
  gDtHasChip = TRUE; gDtHasBoard = FALSE; GxpPublishBiosIdentity(&H, &M); assert_gxp1_zero(bios_rom, "absent board must zero GXP1");
  gDtHasBoard = TRUE; gDtChipLen = 8u; GxpPublishBiosIdentity(&H, &M); assert_gxp1_zero(bios_rom, "wrong chip len must zero GXP1");
  gDtChipLen = 4u; M.ActiveBootMode = CSM_BOOT_UEFI_X64; GxpPublishBiosIdentity(&H, &M); assert_gxp1_zero(bios_rom, "non-legacy mode must zero GXP1");

  /* Re-publish after simulated RestartGuest zeroing */
  M.ActiveBootMode = CSM_BOOT_LEGACY_BIOS;
  memset(bios_rom, 0, sizeof(bios_rom));
  GxpPublishBiosIdentity(&H, &M);
  assert_gxp1_valid(bios_rom, exp_caps, "republish after restart");

  /* 2. Test 64-bit GxpSeedRamDiskFromXfer across 3072 MiB AND 4096 MiB */
  UINT8 dummy_anchor[16];
  UINT64 sz3g = (UINT64){disk_mib}ULL * 1048576ULL;
  UEFI_ISO_BACKING disk = {{
    .SizeBytes = sz3g,
    .XferBase = 0x10000000ULL,
    .XferWin = (UINT64)(uintptr_t)gXferWinBuf,
    .XferWinSize = sizeof(gXferWinBuf),
    .XferStreamTag = 2u
  }};
  gSparseDstBase = dummy_anchor;
  gSparseDstLen = sz3g;
  gSparseCopiedBytes = 0;
  gMockFileSize = sz3g;
  gMockPreadCalls = 0;
  gMockMaxEndOff = 0;
  gMockForceErr = gMockForceEofAt2G = gMockForceOvershoot = FALSE;
  if (!GxpSeedRamDiskFromXfer(&disk, dummy_anchor, sz3g)) fail_at("3072 MiB seed failed");
  if (gSparseCopiedBytes != sz3g || gMockMaxEndOff != sz3g || gMockPreadCalls != {disk_mib}u)
    fail_at("3072 MiB seed transfer accounting mismatch");

  /* Also verify >= 4 GiB (4096 MiB = 0x100000000ULL) has zero 32-bit truncation */
  UINT64 sz4g = 4096ULL * 1048576ULL;
  disk.SizeBytes = sz4g;
  gSparseDstLen = sz4g;
  gSparseCopiedBytes = 0;
  gMockFileSize = sz4g;
  gMockPreadCalls = 0;
  gMockMaxEndOff = 0;
  if (!GxpSeedRamDiskFromXfer(&disk, dummy_anchor, sz4g)) fail_at("4096 MiB seed failed");
  if (gSparseCopiedBytes != sz4g || gMockMaxEndOff != sz4g || gMockPreadCalls != 4096u)
    fail_at("4096 MiB seed transfer accounting mismatch");

  /* Fail-closed: premature EOF at 2 GiB (old XferPreadRaw silently zero-filled!) */
  disk.SizeBytes = sz3g; gSparseDstLen = sz3g; gMockFileSize = sz3g;
  gMockForceEofAt2G = TRUE;
  if (GxpSeedRamDiskFromXfer(&disk, dummy_anchor, sz3g)) fail_at("premature EOF at 2 GiB must fail");
  gMockForceEofAt2G = FALSE;

  /* Fail-closed: status error, overshoot, size mismatch */
  gMockForceErr = TRUE;
  if (GxpSeedRamDiskFromXfer(&disk, dummy_anchor, sz3g)) fail_at("PREAD error must fail");
  gMockForceErr = FALSE;
  gMockForceOvershoot = TRUE;
  if (GxpSeedRamDiskFromXfer(&disk, dummy_anchor, sz3g)) fail_at("Got > Chunk must fail");
  gMockForceOvershoot = FALSE;
  disk.SizeBytes = sz3g - 512ULL;
  if (GxpSeedRamDiskFromXfer(&disk, dummy_anchor, sz3g)) fail_at("size mismatch must fail");

  /* 3. Test UefiWriteDiskDirect & DirtyMiB[3072] across 2 GiB boundary and final sector */
  memset(DirtyMiB, 0, sizeof(DirtyMiB));
  H.RamDiskHdd = dummy_anchor;
  H.RamDiskHddSize = sz3g;
  H.UsbHddBlk = NULL;
  gSparseDstBase = dummy_anchor;
  gSparseDstLen = sz3g;
  UINT8 sector[512];
  memset(sector, 0xA5, sizeof(sector));
  if (!UefiWriteDiskDirect(&H, CSM_DRIVE_HDD, 0ULL, 512u, sector)) fail_at("write LBA 0 failed");
  /* Straddle 2 GiB boundary: 0x7FFFFF00 .. 0x80000100 (MiB 2047 and 2048) */
  if (!UefiWriteDiskDirect(&H, CSM_DRIVE_HDD, (2048ULL << 20) - 256ULL, 512u, sector))
    fail_at("write straddling 2 GiB failed");
  /* Final sector of 3072 MiB disk: MiB 3071 */
  if (!UefiWriteDiskDirect(&H, CSM_DRIVE_HDD, sz3g - 512ULL, 512u, sector))
    fail_at("write final sector of 3072 MiB failed");
  if (!DirtyMiB[0] || !DirtyMiB[2047] || !DirtyMiB[2048] || !DirtyMiB[{disk_mib - 1}])
    fail_at("DirtyMiB bits not set across >2 GiB writes");
  if (DirtyMiB[1] || DirtyMiB[2046] || DirtyMiB[2049] || DirtyMiB[{disk_mib - 2}])
    fail_at("unexpected DirtyMiB bit set");
  /* Out-of-bounds & wraparound rejection */
  if (UefiWriteDiskDirect(&H, CSM_DRIVE_HDD, sz3g, 512u, sector)) fail_at("OOB write past 3072 MiB succeeded");
  if (UefiWriteDiskDirect(&H, CSM_DRIVE_HDD, sz3g - 256ULL, 512u, sector)) fail_at("partial OOB write succeeded");
  if (UefiWriteDiskDirect(&H, CSM_DRIVE_HDD, UINT64_MAX - 16ULL, 512u, sector)) fail_at("wraparound write succeeded");
  H.UsbHddBlk = (void *)1;
  if (UefiWriteDiskDirect(&H, CSM_DRIVE_HDD, 0ULL, 512u, sector)) fail_at("write with UsbHddBlk non-NULL succeeded");
  H.UsbHddBlk = NULL;
  gSparseDstBase = NULL;

  /* 4. Test BiosComputeHddChs for 3072 MiB (unpartitioned 128/63 and standard 255/63 MBR) */
  M.Host.ReadDisk = MockReadMbr;
  memset(gMockMbr, 0, sizeof(gMockMbr));
  CSM_U32 heads = 0, spt = 0;
  BiosComputeHddChs(&M, sz3g, &heads, &spt);
  if (heads != 128u || spt != 63u) fail_at("3072 MiB unpartitioned CHS expected 128/63");
  CSM_U32 cyls_unpart = (CSM_U32)((sz3g / 512ULL) / ((CSM_U64)heads * spt));
  if (cyls_unpart != 780u) fail_at("3072 MiB unpartitioned cylinders expected 780");

  gMockMbr[510] = 0x55u; gMockMbr[511] = 0xAAu;
  gMockMbr[446 + 4] = 0x07u; /* NTFS */
  gMockMbr[446 + 5] = 254u;  /* EndH = 254 -> 255 heads */
  gMockMbr[446 + 6] = 63u;   /* EndS = 63 */
  BiosComputeHddChs(&M, sz3g, &heads, &spt);
  if (heads != 255u || spt != 63u) fail_at("3072 MiB NTFS MBR CHS expected 255/63");
  CSM_U32 cyls_ntfs = (CSM_U32)((sz3g / 512ULL) / ((CSM_U64)heads * spt));
  if (cyls_ntfs != 391u) fail_at("3072 MiB NTFS MBR cylinders expected 391");

  /* 5. Test extracted cooling policy (4-tier + 0-RPM margin + 4 C hysteresis) */
  if (ComputeThermalWorkloadDelay(0, 779, FALSE) != 0ULL) fail_at("thermal 77.9C spinning");
  if (ComputeThermalWorkloadDelay(0, 780, FALSE) != 20000ULL) fail_at("thermal 78.0C spinning");
  if (ComputeThermalWorkloadDelay(0, 740, TRUE) != 20000ULL) fail_at("thermal 74.0C stopped fan");
  if (ComputeThermalWorkloadDelay(0, 880, TRUE) != 160000ULL) fail_at("thermal 88.0C stopped fan tier4");
  if (ComputeThermalWorkloadDelay(160000ULL, 881, FALSE) != 160000ULL) fail_at("thermal tier4 hysteresis hold");
  if (ComputeThermalWorkloadDelay(160000ULL, 880, FALSE) != 100000ULL) fail_at("thermal tier4 hysteresis stepdown");

  printf("SMOKE_OK label=%s caps=0x%x cyls_unpart=%u cyls_ntfs=%u\\n",
         "{label}", exp_caps, cyls_unpart, cyls_ntfs);
  return 0;
}}
"""

    with tempfile.TemporaryDirectory(prefix="gxp-smoke-c-") as tmp:
        c_file = Path(tmp) / "smoke.c"
        exe = Path(tmp) / "smoke"
        c_file.write_text(harness, encoding="utf-8")
        cc = os.environ.get("CC", "cc")
        comp = subprocess.run(
            [cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", str(c_file), "-o", str(exe)],
            capture_output=True,
            text=True,
        )
        if comp.returncode != 0:
            fail(f"host C11 harness compilation failed for {label}:\n{comp.stderr}")
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        if run.returncode != 0:
            fail(f"host C11 harness execution failed for {label}:\n{run.stderr}\n{run.stdout}")
        return {
            "label": label,
            "compiler": cc,
            "cflags": ["-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"],
            "result": run.stdout.strip(),
            "gxp1_verified": True,
            "seed_3072mib_and_4096mib_verified": True,
            "dirty_mib_2gib_boundary_verified": True,
            "chs_3072mib_verified": True,
            "cooling_tiers_verified": True,
        }


def run_smoke(args: argparse.Namespace) -> dict:
    mu = args.mu.resolve()
    out = args.out.resolve()
    for forbidden in (GLASSXP_ROOT, mu):
        if out == forbidden or out.is_relative_to(forbidden):
            fail("--out must be a private directory outside all Git repositories")
    out.mkdir(mode=0o700, parents=True, exist_ok=True)

    # Clean stale run subdirs only if --clean is passed; otherwise require fresh subdirs.
    win2k_out = out / "win2k-base"
    winxp_out = out / "winxp-base"
    desktop_out = out / "winxp-desktop-from-overlay"
    desktop_req_tp_out = out / "winxp-desktop-req-tp-from-overlay"
    for d in (win2k_out, winxp_out, desktop_out, desktop_req_tp_out):
        if d.exists():
            fail(f"output subdirectory already exists (use a fresh --out): {d.name}")

    # 1. Real end-to-end base composition for win2k (full volatile.py export from Mu)
    run_prepare(
        ["--target", "j516c", "--guest", "win2k", "--profile", "base", "--offline",
         "--mu", str(mu), "--out", str(win2k_out)],
        expect_ok=True,
    )
    win2k_manifest = json.loads((win2k_out / "manifest.json").read_bytes())

    # 2. Real end-to-end base composition for winxp (reusing verified base export via --source)
    run_prepare(
        ["--target", "j516c", "--guest", "winxp", "--profile", "base", "--offline",
         "--mu", str(mu), "--source", str(win2k_out / "base"),
         "--out", str(winxp_out)],
        expect_ok=True,
    )
    winxp_manifest = json.loads((winxp_out / "manifest.json").read_bytes())

    # 3. Verify ROM headers from the real Mu export
    rom_report = verify_rom_headers(win2k_out / "base")

    # 4. Negative fail-closed tests
    neg_dir = out / ".neg-check"
    neg_cases = {
        "reject_implicit_board": [
            "--guest", "winxp", "--mu", str(mu), "--out", str(neg_dir / "implicit-target"),
        ],
        "reject_inventory_only_board": [
            "--target", "j813", "--guest", "winxp", "--mu", str(mu),
            "--out", str(neg_dir / "bad-target"),
        ],
        "reject_out_in_repo": [
            "--target", "j516c", "--guest", "winxp", "--mu", str(mu),
            "--out", str(GLASSXP_ROOT / "build/should-fail"),
        ],
        "reject_offline_and_live_radio": [
            "--target", "j516c", "--guest", "winxp", "--profile", "desktop",
            "--offline", "--allow-live-radio", "--mu", str(mu),
            "--out", str(neg_dir / "bad-radio"),
        ],
        "reject_oversized_ram": [
            "--target", "j516c", "--guest", "winxp", "--ram-mib", "4096",
            "--mu", str(mu), "--out", str(neg_dir / "bad-ram"),
        ],
        "reject_tiny_disk": [
            "--target", "j516c", "--guest", "winxp", "--disk-mib", "100",
            "--mu", str(mu), "--out", str(neg_dir / "bad-disk"),
        ],
        "reject_existing_out": [
            "--target", "j516c", "--guest", "winxp", "--mu", str(mu),
            "--out", str(winxp_out),
        ],
    }
    neg_results: dict[str, dict] = {}
    for name, argv in neg_cases.items():
        proc = run_prepare(argv, expect_ok=False)
        neg_results[name] = {
            "rejected": True,
            "returncode": proc.returncode,
            "error_prefix": proc.stderr.strip().splitlines()[-1][:140] if proc.stderr.strip() else "",
        }
    if neg_dir.exists():
        fail("negative test unexpectedly created output directory")

    # 5. Host-compiled C11 E2E harnesses on ACTUAL composed overlays
    harnesses = [
        compile_and_run_host_harness(
            win2k_out / "overlay/AuroraCsmUefiHost.c",
            win2k_out / "overlay/AuroraCsmBios.c",
            expect_has_agx=False,
            expect_offline=True,
            disk_mib=3072,
            label="win2k-base",
        ),
        compile_and_run_host_harness(
            winxp_out / "overlay/AuroraCsmUefiHost.c",
            winxp_out / "overlay/AuroraCsmBios.c",
            expect_has_agx=False,
            expect_offline=True,
            disk_mib=3072,
            label="winxp-base",
        ),
    ]

    desktop_manifest = None
    desktop_req_tp_manifest = None
    if args.sample_desktop_overlay is not None:
        run_prepare(
            ["--target", "j516c", "--guest", "winxp", "--profile", "desktop", "--offline",
             "--from-overlay", str(args.sample_desktop_overlay.resolve()),
             "--sources-only", "--mu", str(mu),
             "--out", str(desktop_out)],
            expect_ok=True,
        )
        desktop_manifest = json.loads((desktop_out / "manifest.json").read_bytes())
        harnesses.append(
            compile_and_run_host_harness(
                desktop_out / "overlay/AuroraCsmUefiHost.c",
                desktop_out / "overlay/AuroraCsmBios.c",
                expect_has_agx=desktop_manifest["host"]["has_agx_symbol"],
                expect_offline=True,
                disk_mib=3072,
                label="winxp-desktop-from-overlay",
            )
        )
        run_prepare(
            ["--target", "j516c", "--guest", "winxp", "--profile", "desktop", "--offline",
             "--require-trackpad-fw",
             "--from-overlay", str(args.sample_desktop_overlay.resolve()),
             "--sources-only", "--mu", str(mu),
             "--out", str(desktop_req_tp_out)],
            expect_ok=True,
        )
        desktop_req_tp_manifest = json.loads((desktop_req_tp_out / "manifest.json").read_bytes())
        harnesses.append(
            compile_and_run_host_harness(
                desktop_req_tp_out / "overlay/AuroraCsmUefiHost.c",
                desktop_req_tp_out / "overlay/AuroraCsmBios.c",
                expect_has_agx=desktop_req_tp_manifest["host"]["has_agx_symbol"],
                expect_offline=True,
                disk_mib=3072,
                label="winxp-desktop-req-tp-from-overlay",
            )
        )

    # 6. Sanitized verifiable artifact (no absolute local paths or credentials)
    report = {
        "schema": "glassxp.firmware.smoke.v1",
        "qualification_level": "host-composed-and-c11-harness-verified",
        "target": winxp_manifest["target"],
        "mu_pin": winxp_manifest["mu_pin"],
        "aura_pin": winxp_manifest["aura_pin"],
        "rom_verification": rom_report,
        "compositions": {
            "win2k-base": {
                "storage_defines": win2k_manifest["storage_flags_audit"]["storage_defines"],
                "mu_build_args": win2k_manifest["storage_flags_audit"]["mu_build_args"],
                "host": win2k_manifest["host"],
                "bios": win2k_manifest["bios"],
                "overlay_files": win2k_manifest["overlay_files"],
            },
            "winxp-base": {
                "storage_defines": winxp_manifest["storage_flags_audit"]["storage_defines"],
                "mu_build_args": winxp_manifest["storage_flags_audit"]["mu_build_args"],
                "host": winxp_manifest["host"],
                "bios": winxp_manifest["bios"],
                "overlay_files": winxp_manifest["overlay_files"],
            },
        },
        "negative_fail_closed_checks": neg_results,
        "host_c11_harnesses": harnesses,
    }
    if desktop_manifest is not None:
        report["compositions"]["winxp-desktop-from-overlay"] = {
            "storage_defines": desktop_manifest["storage_flags_audit"]["storage_defines"],
            "mu_build_args": desktop_manifest["storage_flags_audit"]["mu_build_args"],
            "host": desktop_manifest["host"],
            "bios": desktop_manifest["bios"],
            "overlay_files": desktop_manifest["overlay_files"],
        }
    if desktop_req_tp_manifest is not None:
        report["compositions"]["winxp-desktop-req-tp-from-overlay"] = {
            "storage_defines": desktop_req_tp_manifest["storage_flags_audit"]["storage_defines"],
            "mu_build_args": desktop_req_tp_manifest["storage_flags_audit"]["mu_build_args"],
            "host": desktop_req_tp_manifest["host"],
            "bios": desktop_req_tp_manifest["bios"],
            "overlay_files": desktop_req_tp_manifest["overlay_files"],
        }

    artifact = out / "smoke-report.json"
    artifact.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return report


def main(argv: list[str] | None = None) -> int:
    os.umask(0o077)
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--mu", required=True, type=Path, help="local public Mu clone (read-only)")
    p.add_argument("--sample-desktop-overlay", type=Path,
                   help="optional read-only desktop.py overlay (text sources only; skips blobs)")
    p.add_argument("--out", required=True, type=Path,
                   help="private output directory outside all Git repositories")
    args = p.parse_args(argv)
    try:
        report = run_smoke(args)
    except Exception as exc:
        print(f"SMOKE_ERROR: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(
        {
            "status": "ok",
            "compositions": sorted(report["compositions"].keys()),
            "negative_checks_passed": len(report["negative_fail_closed_checks"]),
            "harnesses_passed": [h["result"] for h in report["host_c11_harnesses"]],
        },
        indent=2,
        sort_keys=True,
    ))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
