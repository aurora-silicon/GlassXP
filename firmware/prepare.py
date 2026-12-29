#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Prepare a repeatable, fail-safe J516c NT5 AuroraCsm volatile firmware overlay.

Uses the local platform builders and read-only upstream inputs. Enforces J516c-only identity, all five ANS
storage flags OFF, 512 MiB default RAM, 3072 MiB 64-bit-safe disposable IDE
disk seeding, GXP1 BIOS identity publication at M->BiosRom+0xD080, and strict
offline suppression of Ops.WebSend, Ops.WebPoll, TempSave, capture/uploads,
and live radio.
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
GLASSXP_ROOT = HERE.parent

if __package__:
    from .volatile import CSM as CSM_REL, PIN as MU_PIN, TOOLS, verify
else:
    from volatile import CSM as CSM_REL, PIN as MU_PIN, TOOLS, verify

AURA_PIN = "a98efeca8d666b60caea5e3e8f16db91301a548a"

STORAGE_DEFINES = (
    "BLD_*_NTASI_ENABLE_ANS",
    "BLD_*_NTASI_ANS_PUBLISH_ACPI",
    "BLD_*_NTASI_ANS_DXE_BRINGUP",
    "BLD_*_NTASI_ANS_PUBLISH_BLOCK_IO",
    "BLD_*_NTASI_ANS_PRESERVE_FOR_OS",
)
FORBIDDEN_SMC_TOKENS = ("Ftst", "F0Md", "F1Md", "F0Tg", "F1Tg", "smc_write")
TEXT_HASH_SUFFIXES = (".c", ".h", ".inc", ".asm", ".inf", ".asl", ".json")

GXP_CAP_SMC = 1
GXP_CAP_TRACKPAD = 2
GXP_CAP_WIFI = 4
GXP_CAP_GPU = 8


class PrepareError(ValueError):
    """Fail-closed preparation or validation error."""


def fail(msg: str) -> None:
    raise PrepareError(msg)


def replace_exact(text: str, old: str, new: str, label: str, *, count: int = 1) -> str:
    actual = text.count(old)
    if actual != count:
        fail(f"anchor mismatch for {label}: expected {count} match(es), found {actual}")
    return text.replace(old, new)


def sha256_file(path: Path) -> str:
    h = sha256()
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def ensure_no_symlinks(root: Path, label: str) -> None:
    if root.is_symlink():
        fail(f"refusing symlink for {label}: {root}")
    if root.is_dir():
        for item in root.rglob("*"):
            if item.is_symlink():
                fail(f"refusing symlink inside {label}: {item.name}")


def validate_output_path(out: Path, forbidden_roots: tuple[Path, ...]) -> Path:
    if out.is_symlink() or out.exists():
        fail("output path already exists or is a symlink; choose a fresh private directory")
    parent = out.parent
    if parent.is_symlink():
        fail("refusing symlink output parent directory")
    resolved = out.resolve()
    for root in forbidden_roots:
        r = root.resolve()
        if resolved == r or resolved.is_relative_to(r):
            fail("output path must be outside GlassXP, Mu, and all input directories")
    return resolved


def verify_lab_target(target: str) -> dict:
    """Match the experimental hardware binding to the NT inventory profile."""
    if __package__:
        from .backend import lab_target
    else:
        from backend import lab_target
    try:
        board = lab_target(target, "desktop", "j516c")
    except (ValueError, OSError) as exc:
        fail(str(exc))
    target_path = GLASSXP_ROOT / "targets" / board["target"] / "target.json"
    adt_path = GLASSXP_ROOT / "targets/adt.json"
    return {
        "target": board["target"],
        "soc": board["soc"],
        "chip_id": "0x" + board["soc"][1:],
        "board_id": hex(board["board_id"]),
        "model": board["model"],
        "target_json_sha256": sha256_file(target_path),
        "adt_json_sha256": sha256_file(adt_path),
    }


def verify_mu_storage_flags(mu: Path, target: str, *, with_wireless: bool) -> dict:
    """Verify all five ANS storage defines resolve FALSE in pinned Mu Platform/Features.py."""
    try:
        raw = subprocess.check_output(
            ["git", "-C", str(mu), "show", f"{MU_PIN}:Platform/Features.py"],
            stderr=subprocess.PIPE,
        )
    except subprocess.CalledProcessError as exc:
        fail(f"cannot read Platform/Features.py at pinned Mu {MU_PIN[:12]}: {exc.stderr.decode(errors='replace').strip()}")

    ns: dict = {}
    exec(compile(raw, "Platform/Features.py", "exec"), ns)
    with_feats = ("csm", "wireless") if with_wireless else ("csm",)
    without_feats = ("storage",) if with_wireless else ("storage", "wireless")
    resolved_defines = dict(ns["defines"](target, with_=with_feats, without=without_feats))
    resolved_on = sorted(ns["resolve"](target, with_=with_feats, without=without_feats))

    for define in STORAGE_DEFINES:
        val = resolved_defines.get(define)
        if val != "FALSE":
            fail(f"unsafe storage flag {define}={val!r}; all 5 ANS storage flags must be FALSE")
    if resolved_defines.get("BLD_*_AURORA_CSM_ENABLE") != "TRUE":
        fail("BLD_*_AURORA_CSM_ENABLE did not resolve TRUE")
    expected_wireless = "1" if with_wireless else "0"
    if resolved_defines.get("BLD_*_NTASI_ENABLE_WIRELESS_DART_HANDOFF") != expected_wireless:
        fail("unexpected wireless DART handoff define state")

    return {
        "mu_pin": MU_PIN,
        "features_py_sha256": sha256(raw).hexdigest(),
        "mu_build_args": [
            target,
            "--with",
            "csm",
            "--without",
            "storage",
            "--with" if with_wireless else "--without",
            "wireless",
        ],
        "resolved_features_on": resolved_on,
        "storage_defines": {k: resolved_defines[k] for k in STORAGE_DEFINES},
        "csm_define": resolved_defines["BLD_*_AURORA_CSM_ENABLE"],
        "wireless_handoff_define": resolved_defines["BLD_*_NTASI_ENABLE_WIRELESS_DART_HANDOFF"],
    }


def verify_source_export(source: Path, target: str) -> dict:
    if target != "j516c":
        fail("unsupported firmware target")
    return verify(source, "nt5")


def run_cmd(cmd: list[str], *, cwd: Path | None = None) -> None:
    subprocess.run(cmd, cwd=cwd, check=True)


def ram_fallback_table(ram_mib: int) -> tuple[int, int, int, int]:
    candidates = [ram_mib, 512, 384, 256, 128]
    out: list[int] = []
    for c in candidates:
        if c <= ram_mib and (not out or c < out[-1]):
            out.append(c)
    while len(out) < 4:
        out.append(min(128, ram_mib))
    return (out[0], out[1], out[2], out[3])


def build_gxp_seed_helper() -> str:
    return """
// GlassXP 64-bit chunked HvXfer RAM-disk seeder (>2 GiB / >=4 GiB safe).
// Never casts TotalBytes to UINT32 and never silently zero-fills on short read/EOF.
STATIC
BOOLEAN
GxpSeedRamDiskFromXfer (
  IN  UEFI_ISO_BACKING  *Disk,
  OUT UINT8             *Dst,
  IN  UINT64            TotalBytes
  )
{
  UINT64  Done = 0ULL;

  if (Disk == NULL || Dst == NULL || TotalBytes == 0ULL ||
      Disk->XferBase == 0ULL || Disk->XferWin == 0ULL || Disk->XferWinSize == 0u ||
      Disk->SizeBytes != TotalBytes) {
    return FALSE;
  }
  while (Done < TotalBytes) {
    UINT64  Rem   = TotalBytes - Done;
    UINT32  Chunk = (Rem > (UINT64)Disk->XferWinSize) ? Disk->XferWinSize : (UINT32)Rem;
    INT32   St;
    UINT32  Got;

    MmioWrite32 ((UINTN)(Disk->XferBase + AURORA_XFER_REG_TAG), Disk->XferStreamTag);
    MmioWrite32 ((UINTN)(Disk->XferBase + AURORA_XFER_REG_OFF), 0u);
    MmioWrite32 ((UINTN)(Disk->XferBase + AURORA_XFER_REG_LEN), Chunk);
    MmioWrite32 ((UINTN)(Disk->XferBase + AURORA_XFER_REG_FOFF_LO), (UINT32)Done);
    MmioWrite32 ((UINTN)(Disk->XferBase + AURORA_XFER_REG_FOFF_HI), (UINT32)(Done >> 32));
    MmioWrite32 ((UINTN)(Disk->XferBase + AURORA_XFER_REG_CMD), AURORA_XFER_CMD_PREAD);
    St  = (INT32)MmioRead32 ((UINTN)(Disk->XferBase + AURORA_XFER_REG_STATUS));
    Got = MmioRead32 ((UINTN)(Disk->XferBase + AURORA_XFER_REG_RESULT));
    if (St != 0 || Got == 0u || Got > Chunk) {
      return FALSE;
    }
    MemoryFence ();
    CopyMem (Dst + (UINTN)Done, (CONST VOID *)(UINTN)Disk->XferWin, Got);
    Done += (UINT64)Got;
  }
  return TRUE;
}
"""


def build_gxp_identity_helper(*, target: dict, build_caps: int, has_live_wifi_symbols: bool, has_agx_symbol: bool) -> str:
    wifi_expr = "(M->Host.WebSend != NULL) && (M->Host.WebPoll != NULL) && G9Ready" if has_live_wifi_symbols else "FALSE"
    agx_expr = "G9GpuAdmitted" if has_agx_symbol else "FALSE"
    return f"""
// GlassXP NT5 BIOS identity record at M->BiosRom + 0xD080 (GPA 0x000FD080).
// Eight little-endian UINT32 words; additive sum mod 2^32 == 0.
// Never published if live /chosen/chip-id != {target["chip_id"]} or /chosen/board-id != {target["board_id"]}.
#define GXP_BIOS_ID_OFFSET   0xD080u
#define GXP_BIOS_ID_MAGIC    0x31505847u
#define GXP_BIOS_ID_VERSION  1u
#define GXP_BIOS_ID_LENGTH   32u
#define GXP_{target["target"].upper()}_CHIP_ID    {target["chip_id"]}u
#define GXP_{target["target"].upper()}_BOARD_ID   {target["board_id"]}u
#define GXP_CAP_SMC          1u
#define GXP_CAP_TRACKPAD     2u
#define GXP_CAP_WIFI         4u
#define GXP_CAP_GPU          8u
#define GXP_BUILD_CAPS       0x{build_caps:X}u

_Static_assert (GXP_BIOS_ID_OFFSET >= 0xD074u &&
                GXP_BIOS_ID_OFFSET + GXP_BIOS_ID_LENGTH <= CSM_BIOS_APM_ENTRY,
                "GXP1 BIOS identity slot overlaps adjacent BIOS ROM fields");

STATIC
BOOLEAN
GxpReadChosenU32 (
  IN  CONST CHAR8  *Name,
  OUT UINT32       *ValueOut
  )
{{
  UINTN       Len = 0;
  CONST VOID  *Prop;

  if (Name == NULL || ValueOut == NULL) {{
    return FALSE;
  }}
  Prop = dt_get_prop ("/chosen", Name, &Len);
  if (Prop == NULL || Len != sizeof (UINT32)) {{
    return FALSE;
  }}
  CopyMem (ValueOut, Prop, sizeof (UINT32));
  return TRUE;
}}

STATIC
BOOLEAN
GxpWifiCapabilityLive (
  IN CONST CSM_MACHINE  *M
  )
{{
  (VOID)M;
  return (BOOLEAN)({wifi_expr});
}}

STATIC
BOOLEAN
GxpAgxCapabilityLive (
  VOID
  )
{{
  return (BOOLEAN)({agx_expr});
}}

STATIC
VOID
GxpPublishBiosIdentity (
  IN CONST UEFI_CSM_HOST_CTX  *H,
  IN OUT CSM_MACHINE          *M
  )
{{
  UINT32  Chip = 0u;
  UINT32  Board = 0u;
  UINT32  Caps = 0u;
  UINT32  Words[8];
  UINT32  Sum = 0u;

  if (H == NULL || M == NULL || M->BiosRom == NULL) {{
    return;
  }}
  CsmZeroMem (M->BiosRom + GXP_BIOS_ID_OFFSET, GXP_BIOS_ID_LENGTH);
  if (M->ActiveBootMode != CSM_BOOT_LEGACY_BIOS) {{
    return;
  }}
  if (!GxpReadChosenU32 ("chip-id", &Chip) || Chip != GXP_{target["target"].upper()}_CHIP_ID ||
      !GxpReadChosenU32 ("board-id", &Board) || Board != GXP_{target["target"].upper()}_BOARD_ID) {{
    DEBUG ((DEBUG_ERROR, "[GXP] BIOS identity refused (chip=0x%x board=0x%x)\\r\\n", Chip, Board));
    return;
  }}
  if (((GXP_BUILD_CAPS & GXP_CAP_SMC) != 0u) &&
      ((H->AuraCaps & AURORA_CSM_CTL_CAP_POWER) != 0ULL) &&
      (M->NumVcpus == 1u)) {{
    Caps |= GXP_CAP_SMC;
  }}
  if (((GXP_BUILD_CAPS & GXP_CAP_TRACKPAD) != 0u) && H->MtpReady) {{
    Caps |= GXP_CAP_TRACKPAD;
  }}
  if (((GXP_BUILD_CAPS & GXP_CAP_WIFI) != 0u) && GxpWifiCapabilityLive (M)) {{
    Caps |= GXP_CAP_WIFI;
  }}
  if (((GXP_BUILD_CAPS & GXP_CAP_GPU) != 0u) && GxpAgxCapabilityLive ()) {{
    Caps |= GXP_CAP_GPU;
  }}

  Words[0] = GXP_BIOS_ID_MAGIC;
  Words[1] = GXP_BIOS_ID_VERSION;
  Words[2] = GXP_BIOS_ID_LENGTH;
  Words[3] = Chip;
  Words[4] = Board;
  Words[5] = Caps;
  Words[6] = 0u;
  for (UINT32 I = 0u; I < 7u; I++) {{
    Sum += Words[I];
  }}
  Words[7] = (UINT32)(0u - Sum);
  for (UINT32 I = 0u; I < 8u; I++) {{
    CsmWriteLe32 (M->BiosRom + GXP_BIOS_ID_OFFSET + I * 4u, Words[I]);
  }}
  MemoryFence ();
  DEBUG ((DEBUG_ERROR, "[GXP] BIOS identity published at 0xFD080 chip=0x%x board=0x%x caps=0x%x csum=0x%08x\\r\\n",
          Chip, Board, Caps, Words[7]));
}}
"""


def prepare_base_cooling_bridge(overlay: Path, services: Path) -> None:
    """Attach minimal no-op G9 stubs to a base export and apply the NT cooling policy."""
    host = overlay / "AuroraCsmUefiHost.c"
    text = host.read_text(encoding="utf-8")

    # Insert minimal fail-safe no-op radio/privacy stubs so the shared
    # restart-power.patch and patch_cooling.py apply verbatim read-only.
    text = replace_exact(
        text,
        "STATIC BOOLEAN TempSave (UEFI_CSM_HOST_CTX *H) {",
        "STATIC CONST BOOLEAN G9Pci = FALSE;\n"
        "STATIC BOOLEAN G9Private = TRUE;\n"
        "STATIC VOID G9Shutdown (VOID) {}\n"
        "STATIC BOOLEAN TempSave (UEFI_CSM_HOST_CTX *H) {",
        "base_g9_stubs",
    )
    text = replace_exact(
        text,
        "  if (!CsmMachineInit (M, &Ops, (CSM_U8 *)(UINTN)RamAddr, RamBytes,\n"
        "                       (CSM_U8 *)(UINTN)VramAddr, (CSM_U8 *)(UINTN)ScratchAddr,\n"
        "                       ScratchBytes, BootMode, WantTso, FALSE)) {\n"
        "    DEBUG ((DEBUG_ERROR, \"[CSM] ERROR: CsmMachineInit failed for %a\\r\\n\", H->Iso.Label));",
        "  if (!CsmMachineInit (M, &Ops, (CSM_U8 *)(UINTN)RamAddr, RamBytes,\n"
        "                       (CSM_U8 *)(UINTN)VramAddr, (CSM_U8 *)(UINTN)ScratchAddr,\n"
        "                       ScratchBytes, BootMode, WantTso, FALSE)) {\n"
        "    G9Shutdown();\n"
        "    DEBUG ((DEBUG_ERROR, \"[CSM] ERROR: CsmMachineInit failed for %a\\r\\n\", H->Iso.Label));",
        "base_init_g9shutdown",
    )
    text = replace_exact(
        text,
        "    ExitReason = CsmMachineRun (M);\n"
        "    if (ExitReason == CSM_EXIT_REBOOT || ExitReason == CSM_EXIT_SHUTDOWN) {\n"
        "      if (!TempSave (H)) {\n"
        "        DEBUG ((DEBUG_ERROR,\"[TEMP] Snapshot failure; keeping RAM disk powered\\r\\n\"));\n"
        "        for (;;) CpuPause ();\n"
        "      }\n"
        "    }",
        "    ExitReason = CsmMachineRun (M);\n"
        "    if(ExitReason != CSM_EXIT_REBOOT)G9Shutdown();\n"
        "    if (ExitReason == CSM_EXIT_REBOOT || ExitReason == CSM_EXIT_SHUTDOWN) {\n"
        "      if (!G9Private && !TempSave (H)) {\n"
        "        DEBUG ((DEBUG_ERROR,\"[TEMP] Snapshot failure; keeping RAM disk powered\\r\\n\"));\n"
        "        for (;;) CpuPause ();\n"
        "      }\n"
        "    }",
        "base_exit_g9_hook",
    )
    text = replace_exact(
        text,
        "    Ops.BootDeviceOrder = AURORA_CSM_BOOT_HDD_FIRST;\n"
        "    goto RestartGuest;\n"
        "  }\n"
        "  if (H->MtpReady) {",
        "    Ops.BootDeviceOrder = AURORA_CSM_BOOT_HDD_FIRST;\n"
        "    goto RestartGuest;\n"
        "  }\n"
        "  if(G9Pci)G9Shutdown();\n"
        "  if (H->MtpReady) {",
        "base_restart_g9_hook",
    )
    host.write_text(text, encoding="utf-8")

    # Apply the same power policy as the desktop profile.
    restart_patch = services / "restart-power.patch"
    cooling_script = services / "patch_cooling.py"
    if not restart_patch.is_file() or not cooling_script.is_file():
        fail("missing restart-power.patch or patch_cooling.py")
    run_cmd(["git", "apply", "--whitespace=nowarn", str(restart_patch)], cwd=overlay)
    run_cmd([sys.executable, "-B", str(cooling_script), str(host)])


def pace_planar_vga(overlay: Path) -> None:
    """Coalesce slow Mode 12h scanouts without slowing input or VBE."""
    core = overlay / "AuroraCsmCore.c"
    devices = overlay / "AuroraCsmDevices.c"
    text = replace_exact(
        core.read_text(),
        "  const CSM_U64 kFrameIntervalNs = g9_panel_rate()==120 ? 8333333ULL : 16666667ULL;",
        """  // Synchronous four-plane readback exceeds the panel period during NT boot.
  // Bound only the legacy VGA presenter. Keep the dirty bit until presentation.
  const CSM_BOOL Planar = !M->G9.width && !M->Vga.VbeEnabled &&
                          (M->Vga.Gc[6] & 1u) && !(M->Vga.Gc[5] & 0x40u);
  const CSM_U64 kFrameIntervalNs = Planar ? 100000000ULL :
      (g9_panel_rate()==120 ? 8333333ULL : 16666667ULL);""",
        "legacy_vga_interval",
    )
    core.write_text(text)
    text = replace_exact(
        devices.read_text(),
        "    M->Vram[(p << 16) + Off] = Out;\n  }\n  V->Dirty = CSM_TRUE;",
        """    if (M->Vram[(p << 16) + Off] != Out) {
      M->Vram[(p << 16) + Off] = Out;
      V->Dirty = CSM_TRUE;
    }
  }""",
        "planar_changed",
    )
    # A palette or graphics mode change must still redraw even if the guest
    # subsequently rewrites exactly the bytes already in VRAM.
    text = replace_exact(text, "        V->Attr[V->AttrIndex & 0x1Fu] = (CSM_U8)Val;",
                         "        V->Attr[V->AttrIndex & 0x1Fu] = (CSM_U8)Val;\n"
                         "        V->Dirty = CSM_TRUE;", "attr_redraw")
    text = replace_exact(
        text, "    case 0x03CF: V->Gc[V->GcIndex & 0x0Fu] = (CSM_U8)Val; return;",
        """    case 0x03CF: {
      CSM_U32 Idx = V->GcIndex & 0x0Fu;
      if ((Idx == 5u && ((V->Gc[Idx] ^ Val) & 0x40u)) ||
          (Idx == 6u && ((V->Gc[Idx] ^ Val) & 1u))) V->Dirty = CSM_TRUE;
      V->Gc[Idx] = (CSM_U8)Val;
      return;
    }""", "mode_redraw",
    )
    devices.write_text(text)


def nt_serial(overlay: Path) -> None:
    """Expose one 16550A and implement the NT modem loopback probe."""
    bios = overlay / "AuroraCsmBios.c"
    devices = overlay / "AuroraCsmDevices.c"
    machine = overlay / "AuroraCsmMachine.h"
    bios.write_text(replace_exact(bios.read_text(),
        "CSM_GPA_BDA_BASE + 0x10u, 0x0027u", "CSM_GPA_BDA_BASE + 0x10u, 0x0227u",
        "serial_equipment"))
    machine.write_text(replace_exact(machine.read_text(), "  CSM_U8   Dll, Dlm;",
        "  CSM_U8   Dll, Dlm, TxPending;", "serial_irq_state"))
    s = devices.read_text()
    start = "  if ((U->Ier & 0x01u) != 0 && U->RxCount > 0) {"
    end = "\n}\n\nstatic void\nUartPushRx"
    if s.count(start) != 1 or s.count(end) != 1 or s.index(start) >= s.index(end):
        fail("unexpected UART interrupt layout")
    s = s[:s.index(start)] + """  // A receive interrupt may temporarily outrank an unacknowledged THRE.
  CSM_U8 Cause = 1u;
  if ((U->Ier & 4u) && (U->Lsr & 0x1eu)) Cause = 6u;
  else if ((U->Ier & 1u) && U->RxCount) Cause = 4u;
  else if ((U->Ier & 2u) && U->TxPending) Cause = 2u;
  else if ((U->Ier & 8u) && (U->Msr & 15u)) Cause = 0u;
  U->Iir = (CSM_U8)(FifoFl | Cause);
  CsmIrqSet (M, 4u, (U->Mcr & 0x18u) == 8u && Cause != 1u);""" + s[s.index(end):]
    changes = [
        ("U->Lsr |= 0x02u;  // Overrun", "U->Lsr |= 0x02u;  // Overrun\n    UartUpdateIrq (M);"),
        ("U->Iir = (CSM_U8)((U->Iir & 0xC0u) | 0x01u);", "U->TxPending = 0;"),
        ("U->Lsr &= (CSM_U8)(~0x0Eu);  // Clear error bits on read",
         "U->Lsr &= (CSM_U8)(~0x1Eu);\n      UartUpdateIrq (M);"),
        ("case 6: return U->Msr;", """case 6: {
      CSM_U8 Val = U->Msr;
      U->Msr &= 0xf0u;
      UartUpdateIrq (M);
      return Val;
    }"""),
        ("U->Thr  = Val;", "U->TxPending = 0;\n      UartUpdateIrq (M);\n      U->Thr  = Val;"),
        ("""      if (U->Ier & 0x02u) {
        U->Iir = (CSM_U8)((U->Fcr & 0x01u ? 0xC0u : 0x00u) | 0x02u);
      }""", "      U->TxPending = 1;"),
        ("""      U->Ier = Val & 0x0Fu;
      if ((U->Ier & 0x02u) != 0 && (U->Lsr & 0x20u) != 0) {
        U->Iir = (CSM_U8)((U->Fcr & 0x01u ? 0xC0u : 0x00u) | 0x02u);
      }""", """      if ((Val & 2u) && !(U->Ier & 2u) && (U->Lsr & 0x20u)) U->TxPending = 1;
      U->Ier = Val & 0x0Fu;"""),
        ("case 4: U->Mcr = Val & 0x1Fu; break;", """case 4: {
      // Loop RTS/DTR/OUT1/OUT2 to CTS/DSR/RI/DCD. RI latches on falling edge.
      U->Mcr = Val & 0x1fu;
      CSM_U8 Lines = (Val & 16u) ? (CSM_U8)(((Val & 2u) << 3) |
                    ((Val & 1u) << 5) | ((Val & 12u) << 4)) : 0xb0u;
      CSM_U8 Delta = (CSM_U8)(((Lines ^ U->Msr) >> 4) & 0xbu);
      if ((U->Msr & 0x40u) && !(Lines & 0x40u)) Delta |= 4u;
      U->Msr = (CSM_U8)(Lines | Delta | (U->Msr & 15u));
      UartUpdateIrq (M);
      break;
    }"""),
    ]
    for i, (before, after) in enumerate(changes):
        s = replace_exact(s, before, after, f"serial_{i}")
    devices.write_text(s)


def parallel_scanout(overlay: Path, workers: int) -> None:
    """Reuse Mu's AP storage and PSCI bootstrap without adding any x86 CPUs."""
    path = overlay / "AuroraCsmUefiHost.c"
    text = path.read_text()

    def edit(old: str, new: str) -> None:
        nonlocal text
        text = replace_exact(text, old, new, "NT scanout")

    def before(anchor: str, code: str) -> None:
        edit(anchor, code + "\n" + anchor)

    before("// Platform-agnostic ARMv8-A Stage-1 page-table filter",
           f"#define GXP_WORKERS {workers}u\n" +
           (GLASSXP_ROOT / "firmware/scanout.inc").read_text())
    before("STATIC void UefiPresentFb (void *Ctx,",
           (GLASSXP_ROOT / "firmware/scanout_rows.inc").read_text())
    edit("  if (DstW == W * 2u && DstH == H * 2u) {",
         """  if (UseShadow && Host->LastFrameValid && Pitch >= W && H <= GXP_ROWS &&
      W <= ARRAY_SIZE (Host->ScaleXEnd) && W <= ARRAY_SIZE (Host->SrcPackScratch) &&
      DstW >= W && DstH >= H && Host->ScaleXEnd[W - 1] == DstW) {
    AnyDirty = GxpPresentRows (Host, Pixels, W, H, Pitch, DstH, OffX, OffY);
  } else if (DstW == W * 2u && DstH == H * 2u) {""")

    # A clone allocation failure can otherwise return an unfiltered subtree.
    for anchor in ("H->ApPtPageCount >= 256u",
                   "EFI_ERROR (gBS->AllocatePages (AllocateAnyPages, EfiBootServicesData, "
                   "AllocPages + ExtraPages, &RawPa))"):
        edit(f"if ({anchor}) {{\n    return SrcPa;",
             f"if ({anchor}) {{\n    GxpCloneFailed = TRUE;\n    return SrcPa;")
    edit("  H->ApPtPages[H->ApPtPageCount]      = RawPa;",
         """  if (H->ApPtPageCount >= ARRAY_SIZE (H->ApPtPages)) {
    GxpCloneFailed = TRUE;
    gBS->FreePages (RawPa, AllocPages + ExtraPages);
    return SrcPa;
  }
  H->ApPtPages[H->ApPtPageCount]      = RawPa;""")

    edit("  if (H->NumVcpus > 1u) {\n    BOOLEAN               ApAllocOk",
         """  if (H->NumVcpus == 1 && H->AuraHvcPresent && H->LastFrame && !WantHwMmu)
    GxpSelect (H, CpuCount);
  if (H->NumVcpus > 1u || GxpCount) {
    BOOLEAN               ApAllocOk""")
    edit("v < H->NumVcpus && ApAllocOk", "v < H->NumVcpus + GxpCount && ApAllocOk")
    before("      H->ApJitBuf[v] = UefiAllocJitDirect", "      if (GxpCount) continue;")
    before('      DEBUG ((DEBUG_ERROR, "[CSM] SMP: AP resource allocation failed',
           "      GxpCount = 0;")
    edit("if (M->NumVcpus > 1u && H->ApTrampolinePage",
         "if ((M->NumVcpus > 1u || GxpCount) && H->ApTrampolinePage")
    edit("      for (UINT32 v = 1u; v < M->NumVcpus; v++) {\n        UEFI_AP_BOOT_BLOCK",
         """      if (GxpCount && (M->NumVcpus != 1 || M->HwMmuEnabled || GxpCloneFailed ||
          ApTtbr0El1 == Ttbr0El1 || !H->ApPtPageCount || !(ApBootTcrEl1 & (1ULL << 23))))
        GxpCount = 0;
      for (UINT32 v = 1u; v < M->NumVcpus + GxpCount; v++) {
        UEFI_AP_BOOT_BLOCK""")
    edit("Blk->CEntry   = (UINT64)(UINTN)&UefiApCEntry;",
         "Blk->CEntry   = (UINT64)(UINTN)(GxpCount ? &GxpWorker : &UefiApCEntry);")
    before("        if (PsciRet == 0) {", """        if (GxpCount) {
          if (!GxpReady (H, v, PsciRet)) break;
          continue;
        }""")
    edit("    ExitReason = CsmMachineRun (M);", r"""    GxpDisplay = M;
    ExitReason = CsmMachineRun (M);
    GxpDisplay = NULL;
    GxpPark (H);
    DEBUG ((DEBUG_ERROR, "[GXPSCAN] checked=%Lu errors=%Lu\r\n", GxpCheckedRows, GxpBadRows));
    DEBUG ((DEBUG_ERROR, "[GXPSCAN] scans=%Lu row=%Lu span=%Lu ns=%Lu\r\n",
            GxpScans, GxpRowPixels, GxpSpanPixels, GxpScanNs));""")
    before("          for (UINT32 F = 0; F < GxpFrameCount; ++F) {",
           r"""          DEBUG ((DEBUG_ERROR, "[GXPSCAN] bench bpp=%u workers=%u\r\n",
                  GxpDisplay ? GxpDisplay->Vga.Bpp : 0, GxpStarted));""")
    path.write_text(text)


def desktop_services(overlay: Path, check: bool, picker: bool = False) -> None:
    """Expose the existing DCP service through fixed NT desktop ports."""
    host = overlay / "AuroraCsmUefiHost.c"
    devices = overlay / "AuroraCsmDevices.c"
    text = host.read_text()
    panel = (GLASSXP_ROOT / "firmware/panel.inc").read_text()
    log = "void g9_panel_log (const char *tag, UINT64 a, UINT64 b, UINT64 c) {"
    text = replace_exact(text, log, panel + "\n" + log + "\n  GxpPanelReport (tag, a, b, c);",
                         "panel_feedback")
    text = replace_exact(text, "if (G9PanelReady) G9Steps=g9_panel_service (G9Steps);",
                         "if (G9PanelReady) GxpPanelPoll ();", "panel_poll")
    if check or picker:
        anchor = "STATIC CSM_BOOL UefiWriteDiskDirect ("
        check_code = (GLASSXP_ROOT / "firmware/desktop_check.inc").read_text()
        if picker:
            check_code = "#define GXP_PICKER_CHECK\n" + check_code + "\n#undef GXP_PICKER_CHECK\n"
        text = replace_exact(text, anchor, check_code + "\n" + anchor, "check_code")
        write = "      CopyMem (H->RamDiskHdd + (UINTN)Off, InBuf, Len);"
        text = replace_exact(text, write, write + "\n      GxpDesktopCheck (InBuf, Len);",
                             "check_status")
    code = devices.read_text()
    if check:
        anchor = "        G9_CPU_WRITE(G9_CLEAR);"
        code = replace_exact(code, anchor, anchor + """
        if (s->width == 320 && s->height == 240) {
            extern void GxpRecordFrame(void);
            GxpRecordFrame();
        }""", "frame_clock")
        anchor = "        G9_CPU_WRITE(G9_READ);"
        code = replace_exact(code, anchor, anchor + """
        if (!p[0] && !p[1] && s->width == 320 && s->height == 240) {
            extern void GxpFrameRead(unsigned);
            GxpFrameRead(0);
        }""", "frame_read_start")
        anchor = "        return s->pixels[s->cursor++];"
        code = replace_exact(code, anchor, """    {
        if (s->cursor + 1 == 320u * 240u && s->width == 320 && s->height == 240) {
            extern void GxpFrameRead(unsigned);
            GxpFrameRead(1);
        }
        return s->pixels[s->cursor++];
    }""", "frame_scalar_end")
        cpu = overlay / "AuroraCsmCpu.c"
        anchor = "        *Index += N;\n        DoneTotal += N;"
        cpu.write_text(replace_exact(cpu.read_text(), anchor, anchor + """
        if (Input && *Index == Limit && Surface->width == 320 && Surface->height == 240) {
          extern void GxpFrameRead(unsigned);
          GxpFrameRead(1);
        }""", "frame_bulk_end"))
    read = "  if (Port >= G9_BASE && Port <= G9_TIMING && Size == 4) return G9Get(M, Port);"
    write = "  if (Port >= G9_BASE && Port <= G9_TIMING && Size == 4) { G9Put(M, Port, Val); return; }"
    code = replace_exact(code, read, read + """
  if (Size == 4 && Port >= 0x50d0 && Port <= 0x50dc && !(Port & 3)) {
    extern unsigned GxpPanelRead (unsigned);
    return GxpPanelRead (Port);
  }""", "panel_read")
    code = replace_exact(code, write, write + """
  if (Size == 4 && Port == 0x50dc) {
    extern void GxpPanelWrite (unsigned);
    GxpPanelWrite (Val);
    return;
  }""", "panel_write")
    devices.write_text(code)
    host.write_text(text)


def nt_calendar(overlay: Path) -> None:
    """Carry elapsed days through the calendar shared by INT 1Ah and CMOS."""
    path = overlay / "AuroraCsmUefiHost.c"
    text = path.read_text()
    init = "STATIC void UefiInitWallClockBase (UEFI_CSM_HOST_CTX *H) {"
    text = replace_exact(text, init, """STATIC UINT8 GxpMonthDays (UINT16 Year, UINT8 Month) {
  STATIC CONST UINT8 Days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  // The emulated RTC accepts 2000 through 2099 inclusive.
  if (Month == 2u && Year % 4u == 0u) {
    return 29u;
  }
  return Days[Month - 1u];
}

""" + init, "calendar_bounds")
    text = replace_exact(text, "T.Day >= 1u && T.Day <= 31u &&",
                         "T.Day >= 1u && T.Day <= GxpMonthDays (T.Year, T.Month) &&",
                         "calendar_validate")
    text = replace_exact(text,
        "  *Day  = (CSM_U8)(1u + ((H->WallBaseDay - 1u + AddDay) % 28u));",
        """  AddDay += H->WallBaseDay - 1u;
  while (AddDay >= GxpMonthDays (*Year, *Mon)) {
    AddDay -= GxpMonthDays (*Year, *Mon);
    if (*Mon == 12u) {
      if (*Year == 2099u) {
        AddDay = 30u;
        DaySec = 86399u;
        break;
      }
      ++*Year;
      *Mon = 1u;
    } else {
      ++*Mon;
    }
  }
  *Day = (CSM_U8)(AddDay + 1u);""", "calendar_advance")
    path.write_text(text)

    # Both NT5 PC HALs select the AT century byte (32h) only when the
    # CMOS configuration checksum is valid. Otherwise they read 37h.
    devices = overlay / "AuroraCsmDevices.c"
    anchor = "  M->Rtc.LastPeriodicNs = NowNs;\n  M->Rtc.LastSecondNs   = NowNs;"
    devices.write_text(replace_exact(devices.read_text(), anchor, """  // PC/AT CMOS checksum, after equipment and extended RAM are known.
  {
    CSM_U16 Sum = 0;
    for (I = 0x10u; I <= 0x2Du; ++I) {
      Sum += M->Rtc.Cmos[I];
    }
    M->Rtc.Cmos[0x2E] = (CSM_U8)(Sum >> 8);
    M->Rtc.Cmos[0x2F] = (CSM_U8)Sum;
  }
""" + anchor, "at_cmos_checksum"))


def enable_user_jit(path: Path) -> None:
    """Opt in to translating NT application code before any 3D surface exists."""
    text = path.read_text()
    guard = (
        "M->NumVcpus == 1u && !Ctx->HwMmuActive &&\n"
        "                        Cpu->Cpl == 3u && Cpu->Rip < 0x80000000ULL && !Is64 &&\n"
        "                        Ctx->SlowRip[SlowSlot] != Cpu->Rip + 1 && JitIsFlat32Mode(Cpu);"
    )
    # Keep the block-boundary, CPL, TLB and address-space checks unchanged.
    # Also require paging. BIOS, real mode and the NT kernel stay interpreted.
    text = replace_exact(text, "M->G9.width && " + guard,
                         "(Cpu->ModeFlags & CSM_MODE_PG) && " + guard, "nt_user_jit")
    path.write_text(text)


def limit_lab_network(path: Path) -> None:
    """Keep legacy guest applications off the LAN during a lease check."""
    text = path.read_text()
    # Only the pre-guest profile may select an AP. Guest G9WB opcodes
    # are restricted independently of the Ethernet packet filter.
    text = replace_exact(text,
                         "  if(n<20 || n>84 || CsmReadLe32(req+8)<4 || CsmReadLe32(req+8)>7) return 0;",
                         """  if(n<20 || n>84 || (CsmReadLe32(req+8)!=4 && CsmReadLe32(req+8)!=6)) {
    DEBUG((DEBUG_ERROR, "[GXP] lab control denied\\r\\n"));
    return 0;
  }""", "lease_readonly_control")
    text = replace_exact(text, "    if(kind==0)return 0;",
                         """    if(kind==0)return 0;
    if(CsmReadLe32(G9Cmd+8)==6u && kind==3) {
      DEBUG((DEBUG_ERROR, "[GXP] guest radio status\\r\\n"));
    }""", "lease_status")
    anchor = "static CSM_BOOL G9Tx(void *c,const CSM_U8 *p,CSM_U32 n) {"
    # Confirm that the guest actually uses the offered address even when
    # logon is waiting on an interactive PnP dialog. Keep the comparison in
    # RAM and emit only a fixed marker. Never send the observed data frame.
    text = replace_exact(text, anchor, r"""static UINT8 GxpXid[4], GxpLease[4];
static BOOLEAN GxpDhcpSent, GxpAwaitSource;
static BOOLEAN GxpLeaseFrame(const UINT8 *p, UINT32 n, BOOLEAN tx) {
  if (n < 285 || !G9IsDhcp(p,n,tx ? 67 : 68) || p[34] || p[35] != (tx ? 68 : 67) ||
      (p[20] & 0x3f) || p[21] || p[42] != (tx ? 1 : 2) || p[43] != 1 || p[44] != 6 ||
      CompareMem(p+70, Radio.mac, 6) || p[278] != 99 || p[279] != 130 ||
      p[280] != 83 || p[281] != 99) return FALSE;
  UINT32 udp = ((UINT32)p[38] << 8) | p[39];
  UINT32 ip = ((UINT32)p[16] << 8) | p[17];
  if (udp < 251u || ip != udp + 20u || n != ip + 14u) return FALSE;
  return tx ? !CompareMem(p+6, Radio.mac, 6) :
              (GxpDhcpSent && !CompareMem(p+46, GxpXid, 4));
}
""" + anchor + r"""
  if (!GxpLeaseFrame(p,n,TRUE)) {
    if (GxpAwaitSource && n >= 34 && !CompareMem(p+6, Radio.mac, 6) &&
        p[12] == 8 && p[13] == 0 && p[14] == 0x45 &&
        !CompareMem(p+26, GxpLease, 4)) {
      DEBUG((DEBUG_ERROR, "[GXP] Guest used leased IPv4 source (blocked)\r\n"));
      ZeroMem(GxpLease, sizeof(GxpLease));
      GxpAwaitSource = FALSE;
    }
    return 0;
  }""", "lease_tx")
    text = replace_exact(text, "  G9Sent++;if(G9IsDhcp(p,n,67))G9TxDhcp++;",
                         "  CopyMem(GxpXid, p+46, 4); GxpDhcpSent = TRUE;\n"
                         "  G9Sent++; G9TxDhcp++;", "lease_request")
    text = replace_exact(text, "      reported = TRUE;",
                         "      CopyMem(GxpLease, p+58, 4); GxpAwaitSource = TRUE;\n"
                         "      reported = TRUE;", "lease_address")
    text = replace_exact(text, "  if(len){G9LeaseEvent(p,len);",
                         "  if (len && (len > n || !GxpLeaseFrame(p,len,FALSE))) return 0;\n"
                         "  if(len){G9LeaseEvent(p,len);", "lease_rx")
    path.write_text(text)


def transform_uefi_host(
    host: Path,
    *,
    target: dict,
    guest: str,
    ram_mib: int,
    disk_mib: int,
    offline: bool,
    require_trackpad_fw: bool,
    base_jit: bool,
    lab_join: bool,
) -> dict:
    """Apply the NT5 J516c volatile overlay to AuroraCsmUefiHost.c fail-closed."""
    orig = host.read_text(encoding="utf-8")
    if "\r" in orig:
        fail("AuroraCsmUefiHost.c has unexpected CR/CRLF line endings")
    if "// Glass9x cooling reliability patch v1" not in orig:
        fail("AuroraCsmUefiHost.c is missing Glass9x cooling reliability patch v1")
    if "GxpPublishBiosIdentity" in orig:
        fail("AuroraCsmUefiHost.c already has the GlassXP NT5 overlay")

    # Detect source guest image naming (win95, win98, or winme).
    m = re.search(r'AsciiSPrint \(IsoName, sizeof \(IsoName\), "(win95|win98|winme)\.iso"\);', orig)
    if not m:
        fail("cannot detect source guest image name in AuroraCsmUefiHost.c")
    src_guest = m.group(1)

    has_agx = "static BOOLEAN G9GpuAdmitted;" in orig
    has_radio_symbols = ("Ops.WebSend=WebSend;" in orig) or ("#include \"G9Radio.inc\"" in orig)
    has_live_wifi_symbols = has_radio_symbols and not offline

    build_caps = GXP_CAP_SMC | GXP_CAP_TRACKPAD
    if has_live_wifi_symbols:
        build_caps |= GXP_CAP_WIFI
    if has_agx:
        build_caps |= GXP_CAP_GPU

    text = orig

    # A 1.1 s interval plus the guest slice and VGA work can miss the
    # ninth opportunity to confirm motion inside EL2's ten-second window.
    # Measure from completion so even a long SMC transaction cannot cause
    # the next call to arrive inside EL2's one-second rate limit.
    text = replace_exact(
        text,
        "MinIntervalNs = H->PowerRepublish ? 1100000000ULL : 2000000000ULL;",
        "MinIntervalNs = (H->PowerRepublish || H->PowerLastFanPolicy == 0u) ?\n"
        "                  1050000000ULL : 2000000000ULL;",
        "smc_transition_poll",
    )
    text = replace_exact(text, "  H->PowerLastNs = NowNs;\n", "", "smc_before_call")
    anchor = "  Args.Arg1 = AURORA_CSM_CTL_OP_POWER;\n  ArmCallHvc (&Args);"
    text = replace_exact(text, anchor, anchor + "\n  H->PowerLastNs = UefiNowNs (H);",
                         "smc_after_call")

    # An extra 10 ms at the wake threshold caused repeated cooldown
    # cancellations even when both rotors were moving. Apply a stepped
    # floor while stopped. Keep the full guard on missing tachometers,
    # the underlying thermal tiers, hysteresis and the EL2 handoff checks.
    text = replace_exact(
        text,
        "    H->PowerDelay = ComputeThermalWorkloadDelay (H->PowerDelay, Hot, AnyFanStopped);",
        "    H->PowerDelay = ComputeThermalWorkloadDelay (H->PowerDelay, Hot, AnyFanStopped);\n"
        "    if (AnyFanStopped || ((Valid & (BIT6 | BIT7)) != (BIT6 | BIT7))) {\n"
        "      UINT64 SpinDelay = Hot >= 790u ? 100000ULL : (Hot >= 740u ? 40000ULL : 0ULL);\n"
        "      if ((Valid & (BIT6 | BIT7)) != (BIT6 | BIT7))\n"
        "        SpinDelay = Hot >= 740u ? 100000ULL : 40000ULL;\n"
        "      if (H->PowerDelay < SpinDelay) H->PowerDelay = SpinDelay;\n"
        "    }",
        "smc_startup_load",
    )

    # 1. Guest disk and optional ISO names (both XferOpenBlk tag selection and seed/discovery).
    text = replace_exact(text, f'"{src_guest}.hdd"', f'"{guest}.hdd"', "guest_hdd_name", count=2)
    text = replace_exact(text, f'"{src_guest}.iso"', f'"{guest}.iso"', "guest_iso_name", count=2)

    # 2. Allow HDD-first preinstalled raw boot without requiring an ISO (strictly HvXfer-only).
    text = replace_exact(
        text,
        "    if (!HaveLocal) {\n"
        "      if (CanPxe) {",
        "    if (!HaveLocal) {\n"
        "      if (H->CsmBootDeviceOrder == AURORA_CSM_BOOT_HDD_FIRST) {\n"
        "        H->Iso.Kind      = ISO_SRC_NONE;\n"
        "        H->Iso.SizeBytes = 0ULL;\n"
        f'        AsciiSPrint (H->Iso.Label, sizeof (H->Iso.Label), "HvXfer:%a", "{guest}.hdd");\n'
        '        DEBUG ((DEBUG_ERROR, "[GXP] Optional ISO absent; booting preinstalled raw HDD via HvXfer only\\r\\n"));\n'
        "      } else if (CanPxe) {",
        "optional_iso_hdd_first",
    )
    text = replace_exact(
        text,
        "  } else if (H->Iso.Kind == ISO_SRC_HV_XFER) {\n"
        "    MmioWrite32 ((UINTN)(H->Iso.XferBase + AURORA_XFER_REG_TAG), H->Iso.XferStreamTag);\n"
        "    MmioWrite32 ((UINTN)(H->Iso.XferBase + AURORA_XFER_REG_CMD), AURORA_XFER_CMD_CLOSE);\n"
        "  }",
        "  } else if (H->Iso.Kind == ISO_SRC_HV_XFER && H->Iso.SizeBytes > 0ULL && H->Iso.XferStreamTag != 0u) {\n"
        "    MmioWrite32 ((UINTN)(H->Iso.XferBase + AURORA_XFER_REG_TAG), H->Iso.XferStreamTag);\n"
        "    MmioWrite32 ((UINTN)(H->Iso.XferBase + AURORA_XFER_REG_CMD), AURORA_XFER_CMD_CLOSE);\n"
        "  }",
        "guard_iso_close",
    )

    # 3. 64-bit chunked RAM-disk seeder (>2 GiB / >=4 GiB safe, fail-closed on EOF/short read).
    text = replace_exact(
        text,
        "  return TRUE;\n"
        "}\n"
        "\n"
        "// ---------------------------------------------------------------------------\n"
        "// NTFS BlockIo Adapter & Streaming ISO Read + 4 MiB LRU Cache",
        "  return TRUE;\n"
        "}\n"
        + build_gxp_seed_helper()
        + "\n// ---------------------------------------------------------------------------\n"
        "// NTFS BlockIo Adapter & Streaming ISO Read + 4 MiB LRU Cache",
        "insert_gxp_seed_helper",
    )

    # 4. Widen DirtyMiB and make UefiWriteDiskDirect explicitly 64-bit safe.
    dirty_old_504 = (
        "// This one-vCPU experiment uses a fixed, private 504 MiB disk. Keep\n"
        "// the map cumulative, so every checkpoint stands on its own with the seed.\n"
        "STATIC UINT8 DirtyMiB[504];\n"
        "STATIC CSM_BOOL UefiWriteDiskDirect (UEFI_CSM_HOST_CTX *H, CSM_U32 DriveId, CSM_U64 Off, CSM_U32 Len, const void *InBuf) {\n"
        "  if (DriveId == CSM_DRIVE_HDD) {\n"
        "    if (H->UsbHddBlk == NULL && H->RamDiskHdd != NULL &&\n"
        "        H->RamDiskHddSize == sizeof (DirtyMiB) * 1048576ULL &&\n"
        "        Off <= H->RamDiskHddSize && Len <= H->RamDiskHddSize - Off) {\n"
        "      if (Len != 0) {\n"
        "        for (UINTN i = Off >> 20; i <= ((Off + Len - 1) >> 20); ++i) DirtyMiB[i] = 1;\n"
        "      }\n"
        "      CopyMem (H->RamDiskHdd + (UINTN)Off, InBuf, Len);\n"
        "      return CSM_TRUE;\n"
        "    }\n"
        "  }\n"
        "  return CSM_FALSE;\n"
        "}"
    )
    dirty_old_1008 = dirty_old_504.replace("504", "1008")
    dirty_new = (
        f"// GlassXP single-vCPU disposable {disk_mib} MiB RAM disk (>2 GiB 64-bit safe).\n"
        f"#define GXP_DISK_MIB {disk_mib}u\n"
        "STATIC UINT8 DirtyMiB[GXP_DISK_MIB];\n"
        "STATIC CSM_BOOL UefiWriteDiskDirect (UEFI_CSM_HOST_CTX *H, CSM_U32 DriveId, CSM_U64 Off, CSM_U32 Len, const void *InBuf) {\n"
        "  if (DriveId == CSM_DRIVE_HDD) {\n"
        "    if (H->UsbHddBlk == NULL && H->RamDiskHdd != NULL &&\n"
        "        H->RamDiskHddSize == (UINT64)sizeof (DirtyMiB) * 1048576ULL &&\n"
        "        Off <= H->RamDiskHddSize && Len <= H->RamDiskHddSize - Off) {\n"
        "      if (Len != 0u) {\n"
        "        UINT64 FirstMiB = Off >> 20;\n"
        "        UINT64 LastMiB  = (Off + (UINT64)Len - 1ULL) >> 20;\n"
        "        for (UINT64 i = FirstMiB; i <= LastMiB; ++i) {\n"
        "          DirtyMiB[i] = 1u;\n"
        "        }\n"
        "      }\n"
        "      CopyMem (H->RamDiskHdd + (UINTN)Off, InBuf, Len);\n"
        "      return CSM_TRUE;\n"
        "    }\n"
        "  }\n"
        "  return CSM_FALSE;\n"
        "}"
    )
    if dirty_old_504 in text:
        text = replace_exact(text, dirty_old_504, dirty_new, "dirty_mib_504")
    elif dirty_old_1008 in text:
        text = replace_exact(text, dirty_old_1008, dirty_new, "dirty_mib_1008")
    else:
        fail("unexpected DirtyMiB / UefiWriteDiskDirect layout")

    # 5. Keep the disk volatile on every boot, including local radio tests.
    tempsave_old = (
        "STATIC BOOLEAN TempSave (UEFI_CSM_HOST_CTX *H) {\n"
        "  STATIC UINT32 Seq;\n"
        "  CHAR8 Name[48];\n"
        "  if (Seq >= 9999u || H->RamDiskHdd == NULL || H->UsbHddBlk) return FALSE;\n"
        "  Seq++;\n"
        "  if (H->RamDiskHddSize != sizeof (DirtyMiB) * 1048576ULL) return FALSE;\n"
        "  for (UINT32 i=0; i<sizeof (DirtyMiB); i++) {\n"
        "    if (!DirtyMiB[i]) continue;\n"
        '    AsciiSPrint (Name, sizeof (Name), "disk-%04u-%03u.raw", Seq, i);\n'
        "    if (!TempSend (H, Name, H->RamDiskHdd+((UINTN)i<<20), 1048576u)) return FALSE;\n"
        "  }\n"
        '  AsciiSPrint (Name, sizeof (Name), "map-%04u.bin", Seq);\n'
        "  if (!TempSend (H, Name, DirtyMiB, sizeof (DirtyMiB))) return FALSE;\n"
        '  DEBUG ((DEBUG_ERROR, "[TEMP] Disk checkpoint %u complete\\r\\n", Seq));\n'
        "  return TRUE;\n"
        "}"
    )
    tempsave_new = (
        "STATIC BOOLEAN TempSave (UEFI_CSM_HOST_CTX *H) {\n"
        "  // GlassXP: all disk checkpoints and host uploads are disabled.\n"
        "  (VOID)H;\n"
        "  return FALSE;\n"
        "}"
    )
    text = replace_exact(text, tempsave_old, tempsave_new, "disable_tempsave")

    # 6. RAM sizing (default 512 MiB) + fail-closed descending fallback table.
    ram_128 = "  BootMode = CSM_BOOT_LEGACY_BIOS;\n  ReqRamMiB = 128u;\n  ReqVcpus = 1u;\n"
    ram_768 = "  BootMode = CSM_BOOT_LEGACY_BIOS;\n  ReqRamMiB = 768u;\n  ReqVcpus = 1u;\n"
    ram_new = f"  BootMode = CSM_BOOT_LEGACY_BIOS;\n  ReqRamMiB = {ram_mib}u;\n  ReqVcpus = 1u;\n"
    if ram_128 in text:
        text = replace_exact(text, ram_128, ram_new, "ram_req_128")
    elif ram_768 in text:
        text = replace_exact(text, ram_768, ram_new, "ram_req_768")
    else:
        fail("unexpected ReqRamMiB override anchor")

    fb = ram_fallback_table(ram_mib)
    try_stock = (
        "  TryMiB[0] = ReqRamMiB;\n"
        "  TryMiB[1] = 2048u;\n"
        "  TryMiB[2] = 1024u;\n"
        "  TryMiB[3] = 512u;\n"
        "  TryMiB[4] = 256u;\n"
        "  for (I = 0; I < 5u; I++) {"
    )
    try_g9x = (
        "  // Glass9x Win95. Never retry with more memory than requested.\n"
        "  TryMiB[0] = ReqRamMiB;\n"
        "  TryMiB[1] = 512u;\n"
        "  TryMiB[2] = 448u;\n"
        "  TryMiB[3] = 256u;\n"
        "  TryMiB[4] = 128u;\n"
        "  for (I = 0; I < 5u; I++) {"
    )
    try_new = (
        "  // GlassXP NT5. Never retry with more memory than requested.\n"
        "  TryMiB[0] = ReqRamMiB;\n"
        f"  TryMiB[1] = {fb[0]}u;\n"
        f"  TryMiB[2] = {fb[1]}u;\n"
        f"  TryMiB[3] = {fb[2]}u;\n"
        f"  TryMiB[4] = {fb[3]}u;\n"
        "  for (I = 0; I < 5u; I++) {"
    )
    if try_stock in text:
        text = replace_exact(text, try_stock, try_new, "ram_fallback_stock")
    elif try_g9x in text:
        text = replace_exact(text, try_g9x, try_new, "ram_fallback_g9x")
    else:
        fail("unexpected TryMiB RAM fallback table")

    # 7. Trackpad firmware loading (fail-closed on bad size/read; optional when absent unless required).
    track_old = (
        "  {\n"
        "    UEFI_ISO_BACKING Track;\n"
        "    ZeroMem (&Track, sizeof (Track));\n"
        '    if (!XferOpenBlk (&Track, H->AuraXferBase, "tpmtfw-j516c.bin") || Track.SizeBytes != 80468u) {\n'
        '      DEBUG ((DEBUG_ERROR, "[TEMP] Trackpad image missing\\r\\n"));\n'
        "      return EFI_NOT_FOUND;\n"
        "    }\n"
        "    TempTrackpadFw = AllocatePool (80468u);\n"
        "    BOOLEAN TrackReady = TempTrackpadFw && XferPreadRaw (&Track, 0, 80468u, TempTrackpadFw);\n"
        "    MmioWrite32 ((UINTN)(Track.XferBase + AURORA_XFER_REG_TAG), Track.XferStreamTag);\n"
        "    MmioWrite32 ((UINTN)(Track.XferBase + AURORA_XFER_REG_CMD), AURORA_XFER_CMD_CLOSE);\n"
        "    if (TrackReady) H->MtpReady = AuroraMtpHwInit (&H->Mtp);\n"
        "    if (TempTrackpadFw) FreePool (TempTrackpadFw);\n"
        "    TempTrackpadFw = NULL;\n"
        "    if (!TrackReady) return EFI_DEVICE_ERROR;\n"
        "  }"
    )
    if not require_trackpad_fw:
        track_new = (
            "  {\n"
            "    UEFI_ISO_BACKING Track;\n"
            "    ZeroMem (&Track, sizeof (Track));\n"
            '    if (!XferOpenBlk (&Track, H->AuraXferBase, "tpmtfw-j516c.bin")) {\n'
            '      DEBUG ((DEBUG_ERROR, "[GXP] Trackpad image absent in HvXfer; built-in MTP disabled\\r\\n"));\n'
            "    } else {\n"
            "      BOOLEAN TrackReady = FALSE;\n"
            "      if (Track.SizeBytes == 80468u) {\n"
            "        TempTrackpadFw = AllocatePool (80468u);\n"
            "        TrackReady = (TempTrackpadFw != NULL) && XferPreadRaw (&Track, 0, 80468u, TempTrackpadFw);\n"
            "      }\n"
            "      MmioWrite32 ((UINTN)(Track.XferBase + AURORA_XFER_REG_TAG), Track.XferStreamTag);\n"
            "      MmioWrite32 ((UINTN)(Track.XferBase + AURORA_XFER_REG_CMD), AURORA_XFER_CMD_CLOSE);\n"
            "      if (TrackReady) {\n"
            "        H->MtpReady = AuroraMtpHwInit (&H->Mtp);\n"
            "      }\n"
            "      if (TempTrackpadFw != NULL) {\n"
            "        FreePool (TempTrackpadFw);\n"
            "        TempTrackpadFw = NULL;\n"
            "      }\n"
            "      if (!TrackReady) {\n"
            '        DEBUG ((DEBUG_ERROR, "[GXP] Invalid or unreadable trackpad image (size=%lu)\\r\\n", Track.SizeBytes));\n'
            "        return EFI_DEVICE_ERROR;\n"
            "      }\n"
            "    }\n"
            "  }"
        )
        text = replace_exact(text, track_old, track_new, "trackpad_optional_strict_size")
    else:
        if track_old not in text:
            fail("unexpected trackpad firmware anchor")

    # 8. RAM disk allocation & 64-bit seeding block.
    hdd_alloc_504 = "    UINT64                HddSz   = 504ULL * 1024ULL * 1024ULL;"
    hdd_alloc_1008 = "    UINT64                HddSz   = sizeof (DirtyMiB) * 1048576ULL;"
    hdd_alloc_new = "    UINT64                HddSz   = (UINT64)sizeof (DirtyMiB) * 1048576ULL;"
    if hdd_alloc_504 in text:
        text = replace_exact(text, hdd_alloc_504, hdd_alloc_new, "hdd_alloc_504")
    elif hdd_alloc_1008 in text:
        text = replace_exact(text, hdd_alloc_1008, hdd_alloc_new, "hdd_alloc_1008")
    else:
        fail("unexpected HddSz allocation anchor")

    seed_pattern = re.compile(
        r"  \{\n"
        r"    UEFI_ISO_BACKING Disk;\n"
        r"    ZeroMem \(&Disk, sizeof \(Disk\)\);\n"
        r"    if \(!H->RamDiskHdd \|\| H->UsbHddBlk \|\| H->Iso\.Kind != ISO_SRC_HV_XFER \|\|\n"
        r'        !XferOpenBlk \(&Disk, H->AuraXferBase, "' + re.escape(guest) + r'\.hdd"\) \|\|\n'
        r"        Disk\.SizeBytes != H->RamDiskHddSize \|\|\n"
        r"        !XferPreadRaw \(&Disk, 0, \(UINT32\)H->RamDiskHddSize, H->RamDiskHdd\) \|\|\n"
        r"        H->RamDiskHdd\[510\] != 0x55 \|\| H->RamDiskHdd\[511\] != 0xaa\) \{\n"
        r'      DEBUG \(\(DEBUG_ERROR, "\[TEMP\] Cannot seed (?:504|1008) MiB scratch disk\\r\\n"\)\);\n'
        r"      return EFI_DEVICE_ERROR;\n"
        r"    \}\n"
        r"    MmioWrite32 \(\(UINTN\)\(Disk\.XferBase \+ AURORA_XFER_REG_TAG\), 2\);\n"
        r"    MmioWrite32 \(\(UINTN\)\(Disk\.XferBase \+ AURORA_XFER_REG_CMD\), AURORA_XFER_CMD_CLOSE\);\n"
        r'    DEBUG \(\(DEBUG_ERROR, "\[TEMP\] RAM HDD ready, (?:504|1008) MiB, no USB HDD, [^\n"]+"\)\);\n'
        r"  \}"
    )
    seed_matches = list(seed_pattern.finditer(text))
    if len(seed_matches) != 1:
        fail(f"expected 1 RAM disk seed block, found {len(seed_matches)}")
    mode_desc = "offline volatile" if offline else "onboard radio only"
    seed_new = (
        "  {\n"
        "    UEFI_ISO_BACKING Disk;\n"
        "    ZeroMem (&Disk, sizeof (Disk));\n"
        "    if (!H->RamDiskHdd || H->UsbHddBlk || H->AuraXferBase == 0ULL ||\n"
        f'        !XferOpenBlk (&Disk, H->AuraXferBase, "{guest}.hdd")) {{\n'
        '      DEBUG ((DEBUG_ERROR, "[GXP] Cannot open %u MiB scratch disk via HvXfer\\r\\n", GXP_DISK_MIB));\n'
        "      return EFI_DEVICE_ERROR;\n"
        "    }\n"
        "    BOOLEAN SeedOk = (Disk.SizeBytes == H->RamDiskHddSize) &&\n"
        "                     GxpSeedRamDiskFromXfer (&Disk, H->RamDiskHdd, H->RamDiskHddSize) &&\n"
        "                     (H->RamDiskHdd[510] == 0x55u) && (H->RamDiskHdd[511] == 0xAAu);\n"
        "    if (SeedOk && H->Iso.Kind != ISO_SRC_HV_XFER) {\n"
        "      H->Iso.Kind          = ISO_SRC_HV_XFER;\n"
        "      H->Iso.XferBase      = Disk.XferBase;\n"
        "      H->Iso.XferWin       = Disk.XferWin;\n"
        "      H->Iso.XferWinSize   = Disk.XferWinSize;\n"
        "      H->Iso.XferStreamTag = 0u;\n"
        "      H->Iso.SizeBytes     = 0ULL;\n"
        f'      AsciiSPrint (H->Iso.Label, sizeof (H->Iso.Label), "HvXfer:%a", "{guest}.hdd");\n'
        "    }\n"
        "    MmioWrite32 ((UINTN)(Disk.XferBase + AURORA_XFER_REG_TAG), Disk.XferStreamTag);\n"
        "    MmioWrite32 ((UINTN)(Disk.XferBase + AURORA_XFER_REG_CMD), AURORA_XFER_CMD_CLOSE);\n"
        "    if (!SeedOk) {\n"
        '      DEBUG ((DEBUG_ERROR, "[GXP] Cannot seed %u MiB scratch disk (got=%lu expected=%lu)\\r\\n",\n'
        "              GXP_DISK_MIB, Disk.SizeBytes, H->RamDiskHddSize));\n"
        "      return EFI_DEVICE_ERROR;\n"
        "    }\n"
        f'    DEBUG ((DEBUG_ERROR, "[GXP] RAM HDD ready, %u MiB, no USB HDD, {mode_desc}\\r\\n", GXP_DISK_MIB));\n'
        "  }"
    )
    text = text[: seed_matches[0].start()] + seed_new + text[seed_matches[0].end() :]

    # 9. Live radio is a separate opt-in from the one-boot Keychain handoff.
    #    Neither permits image capture, disk checkpoints or host uploads.
    if "STATIC BOOLEAN CaptureOff = TRUE;" not in text or "CaptureOff = FALSE;" in text:
        fail("CaptureOff must start TRUE and never be cleared")

    if offline:
        if "  G9Startup(H);\n" in text:
            text = replace_exact(text, "  G9Startup(H);\n", "  (VOID)G9Startup;\n", "offline_no_g9startup")
        if "  G9BootJoin(H);\n" in text:
            text = replace_exact(text, "  G9BootJoin(H);\n", "  (VOID)G9BootJoin;\n", "offline_no_g9bootjoin")
        if "  Ops.WebSend=WebSend;\n  Ops.WebPoll=WebPoll;\n" in text:
            text = replace_exact(
                text,
                "  Ops.WebSend=WebSend;\n  Ops.WebPoll=WebPoll;\n",
                "  // GlassXP offline: suppress G9WB BIOS/port transport (no live radio).\n"
                "  (VOID)WebSend;\n"
                "  (VOID)WebPoll;\n",
                "offline_suppress_web_ops",
            )

    else:
        if not has_radio_symbols or "STATIC CSM_PXE_TEST_SERVER OfflineNetwork;" in text:
            fail("expected an unbound desktop radio overlay")
        # The shared builder supplies the single-CPU template without NIC
        # overrides. Only this explicit NT option activates the physical radio.
        text = replace_exact(text, "  (VOID)G9Startup;\n", "  G9Startup(H);\n", "enable_radio")
        if lab_join:
            text = replace_exact(text, "  (VOID)G9BootJoin;\n", "  G9BootJoin(H);\n", "lab_join")
        text = replace_exact(
            text, "  if (G9Ready) {\n    Ops.UsePcnet=1;",
            "  // No other NIC or PXE fallback if the onboard radio fails.\n"
            "  ZeroMem (&Ops.Net, sizeof (Ops.Net));\n"
            "  Ops.DisableNic = 1; Ops.DisablePxe = 1;\n"
            "  if (G9Ready) {\n    Ops.UsePcnet=1;", "radio_only",
        )
        for call in ("Ops.WebSend=WebSend;", "Ops.WebPoll=WebPoll;", "G9Startup(H);"):
            if text.count(call) != 1:
                fail("missing or duplicate live radio binding")

    # Suppress periodic framebuffer capture/upload block.
    cap_pattern = re.compile(
        r"    STATIC BOOLEAN AutoStopped;\n"
        r"    if \(ElapS >= 45u && !AutoStopped\) \{ CaptureOff = TRUE; AutoStopped = TRUE; \}\n"
        r"    STATIC UINT32 LastSent;\n"
        r"    STATIC UINT32 Seq;\n"
        r"    if \((?:!G9Private && )?!CaptureOff && H->LastFrameValid && \(LastSent != H->PresentCount \|\| AutoStopped\) &&\n"
        r"        H->LastPresentW && H->LastPresentH &&\n"
        r"        \(UINT64\)H->LastPresentW \* H->LastPresentH <= H->LastFramePixels\) \{\n"
        r"      CHAR8 Name\[64\];\n"
        r'      AsciiSPrint \(Name, sizeof \(Name\), "frame-%06u-%ux%u\.bgrx", \+\+Seq, H->LastPresentW, H->LastPresentH\);\n'
        r"      if \(TempSend \(H, Name, \(UINT8 \*\)H->LastFrame, H->LastPresentW \* H->LastPresentH \* 4u\)\) \{ LastSent = H->PresentCount; if \(AutoStopped\) CaptureOff = TRUE; \}\n"
        r"    \}"
    )
    cap_matches = list(cap_pattern.finditer(text))
    if len(cap_matches) != 1:
        fail(f"expected 1 frame capture block, found {len(cap_matches)}")
    text = (
        text[: cap_matches[0].start()]
        + "    // GlassXP: all framebuffer capture/uploads suppressed.\n"
        + "    (VOID)CaptureOff;"
        + text[cap_matches[0].end() :]
    )

    # Suppress backtick manual TempSave trigger.
    tick_pattern = re.compile(
        r"      if \(Key\.UnicodeChar == L'`'\) \{ (?:if\(!G9Private\))?TempSave \(H\); continue; \}"
    )
    tick_matches = list(tick_pattern.finditer(text))
    if len(tick_matches) != 1:
        fail(f"expected 1 backtick TempSave handler, found {len(tick_matches)}")
    text = (
        text[: tick_matches[0].start()]
        + "      if (Key.UnicodeChar == L'`') {\n"
        + '        DEBUG ((DEBUG_ERROR, "[GXP] TempSave disabled\\r\\n"));\n'
        + "        continue;\n"
        + "      }"
        + text[tick_matches[0].end() :]
    )

    # Suppress exit TempSave block completely (even on reboot/shutdown).
    exit_save_pattern = re.compile(
        r"    if \(ExitReason == CSM_EXIT_REBOOT \|\| ExitReason == CSM_EXIT_SHUTDOWN\) \{\n"
        r"      if \(!G9Private && !TempSave \(H\)\) \{\n"
        r"        // Never park in an infinite loop with an open SMC or manual fan session\.\n"
        r"        CloseLegacyPower \(H\);\n"
        r'        DEBUG \(\(DEBUG_ERROR,"\[TEMP\] Snapshot failure; keeping RAM disk powered\\r\\n"\)\);\n'
        r"(?:        g9_hw_stop \(\);\n)?"
        r"        for \(;;\) CpuPause \(\);\n"
        r"      \}\n"
        r"    \}"
    )
    exit_matches = list(exit_save_pattern.finditer(text))
    if len(exit_matches) != 1:
        fail(f"expected 1 exit TempSave block, found {len(exit_matches)}")
    text = (
        text[: exit_matches[0].start()]
        + "    if (ExitReason == CSM_EXIT_REBOOT || ExitReason == CSM_EXIT_SHUTDOWN) {\n"
        + "      // GlassXP: suppress all TempSave and host uploads even on exit.\n"
        + "      (VOID)G9Private;\n"
        + "      (VOID)TempSave;\n"
        + "      (VOID)TempSend;\n"
        + "    }"
        + text[exit_matches[0].end() :]
    )

    # 10. Optional JIT toggle on base profile (desktop.py already toggles JIT in desktop mode).
    if base_jit:
        if not offline or "  WantHwMmu = FALSE;" not in text or "  ReqVcpus = 1u;" not in text:
            fail("--jit requires the single-CPU offline software-MMU profile")
        text = replace_exact(
            text,
            "ScratchBytes, BootMode, WantTso, FALSE))",
            "ScratchBytes, BootMode, WantTso, TRUE))",
            "base_enable_jit",
        )

    # 11. Insert GXP1 BIOS identity helper and call it right after CsmMachineInit (inside RestartGuest:).
    text = replace_exact(
        text,
        "STATIC BOOLEAN CaptureOff = TRUE;",
        build_gxp_identity_helper(
            target=target,
            build_caps=build_caps,
            has_live_wifi_symbols=has_live_wifi_symbols,
            has_agx_symbol=has_agx,
        )
        + "\nSTATIC BOOLEAN CaptureOff = TRUE;",
        "insert_gxp_identity_helper",
    )
    text = replace_exact(
        text,
        '  DEBUG ((DEBUG_ERROR, "[CSM] Starting x86/x86_64 guest:',
        "  GxpPublishBiosIdentity (H, M);\n\n"
        '  DEBUG ((DEBUG_ERROR, "[CSM] Starting x86/x86_64 guest:',
        "call_gxp_publish_identity",
    )

    # 12. Post-transform safety assertions (fail closed before writing).
    if text.count("{") - text.count("}") != orig.count("{") - orig.count("}"):
        fail("internal check failed: brace balance changed in AuroraCsmUefiHost.c")
    for token in FORBIDDEN_SMC_TOKENS:
        if token in text and token not in orig:
            fail(f"safety check failed: forbidden SMC token {token!r} introduced")
    if "// Glass9x cooling reliability patch v1" not in text:
        fail("internal check failed: cooling reliability marker lost")
    if "(UINT32)H->RamDiskHddSize" in text:
        fail("internal check failed: 32-bit RamDiskHddSize cast remained")
    if text.count("GxpPublishBiosIdentity (H, M);") != 1:
        fail("internal check failed: GxpPublishBiosIdentity call site missing")
    if text.index("RestartGuest:") >= text.index("GxpPublishBiosIdentity (H, M);"):
        fail("internal check failed: GxpPublishBiosIdentity must execute inside RestartGuest:")
    if text.index("GxpPublishBiosIdentity (H, M);") >= text.index("CsmMachineRun (M)"):
        fail("internal check failed: GxpPublishBiosIdentity must execute before CsmMachineRun")
    if offline:
        for forbidden in ("Ops.WebSend", "Ops.WebPoll", "G9Startup(", "G9BootJoin(", "CaptureOff = FALSE"):
            if forbidden in text:
                fail(f"offline safety check failed: {forbidden!r} remained in AuroraCsmUefiHost.c")
    if bool(re.search(r"\bG9BootJoin\s*\(", text)) != lab_join:
        fail("unexpected saved-profile policy")
    for func in ("TempSave", "TempSend"):
        if re.search(rf"(?<!STATIC BOOLEAN )\b{func}\s*\(", text):
            fail(f"upload safety check failed: live {func}() call remained")

    host.write_text(text, encoding="utf-8")
    return {
        "source_guest": src_guest,
        "target_guest": guest,
        "ram_mib": ram_mib,
        "disk_mib": disk_mib,
        "offline": offline,
        "lab_join": lab_join,
        "uploads_enabled": False,
        "has_agx_symbol": has_agx,
        "has_radio_symbols": has_radio_symbols,
        "gxp_build_caps": build_caps,
        "gxp_bios_id_offset": "0xD080",
        "gxp_bios_id_gpa": "0x000FD080",
        "jit_enabled": "ScratchBytes, BootMode, WantTso, TRUE))" in text,
        "offline_pcnet_enabled": "STATIC CSM_PXE_TEST_SERVER OfflineNetwork;" in text,
    }


def transform_bios(bios: Path, *, disk_mib: int) -> dict:
    """Fix INT 13h >2 GiB LBA bounds and AH=48h CHS consistency in AuroraCsmBios.c."""
    orig = bios.read_text(encoding="utf-8")
    if "\r" in orig:
        fail("AuroraCsmBios.c has unexpected CR/CRLF line endings")

    text = orig

    # 1. Guard INT 13h AH=42h/43h against Lba * SectorSize overflow and wraparound.
    edd_rw_old = (
        "      CSM_U64 ByteOff = Lba * (CSM_U64)SectorSize;\n"
        "      CSM_U64 Total64 = (CSM_U64)Count * (CSM_U64)SectorSize;\n"
        "      if (ByteOff >= DiskSize) {\n"
        "        BiosSetAh(M, 0x04u);\n"
        "        BiosSetIretFlag(M, X86_FLAG_CF, CSM_TRUE);\n"
        "        return;\n"
        "      }\n"
        "      if (ByteOff + Total64 > DiskSize) {\n"
        "        Total64 = DiskSize - ByteOff;\n"
        "      }"
    )
    edd_rw_new = (
        "      CSM_U64 MaxLba  = DiskSize / (CSM_U64)SectorSize;\n"
        "      if (Lba >= MaxLba) {\n"
        "        BiosSetAh(M, 0x04u);\n"
        "        BiosSetIretFlag(M, X86_FLAG_CF, CSM_TRUE);\n"
        "        return;\n"
        "      }\n"
        "      CSM_U64 ByteOff = Lba * (CSM_U64)SectorSize;\n"
        "      CSM_U64 Total64 = (CSM_U64)Count * (CSM_U64)SectorSize;\n"
        "      if (Total64 > DiskSize - ByteOff) {\n"
        "        Total64 = DiskSize - ByteOff;\n"
        "      }"
    )
    text = replace_exact(text, edd_rw_old, edd_rw_new, "int13_edd_rw_overflow")

    # 2. Fix INT 13h AH=48h so reported CHS agrees with BiosComputeHddChs on 3072 MiB disks.
    edd_48_old = (
        "    case 0x48u:  // EDD Get Drive Parameters\n"
        "    {\n"
        "      if (!BiosResolveDrive(M, Dl, &DriveId, &SectorSize, &DiskSize)) {\n"
        "        BiosSetAh(M, 0x01u);\n"
        "        BiosSetIretFlag(M, X86_FLAG_CF, CSM_TRUE);\n"
        "        return;\n"
        "      }\n"
        "      CSM_U16 Si = (CSM_U16)(Cpu->Regs[X86_RSI] & 0xFFFFu);\n"
        "      CSM_U64 BufAddr = BiosRealAddr(M, X86_SEG_DS, Si);\n"
        "      CSM_U16 CallerSize = BiosCallerRead16(M, BufAddr);\n"
        "      if (CallerSize < 26u) {\n"
        "        BiosSetAh(M, 0x01u);\n"
        "        BiosSetIretFlag(M, X86_FLAG_CF, CSM_TRUE);\n"
        "        return;\n"
        "      }\n"
        "\n"
        "      CSM_U8 Out[30];\n"
        "      CsmZeroMem(Out, sizeof(Out));\n"
        "      CSM_U16 WriteSize = (CallerSize >= 30u) ? 30u : 26u;\n"
        "      CSM_U64 TotalSecs = DiskSize / (CSM_U64)SectorSize;\n"
        "      CSM_U16 Flags = (DriveId == CSM_DRIVE_CDROM) ? 0x000Cu : 0x0002u;\n"
        "\n"
        "      CsmWriteLe16(Out + 0, WriteSize);\n"
        "      CsmWriteLe16(Out + 2, Flags);\n"
        "      CsmWriteLe32(Out + 4, 1024u);\n"
        "      CsmWriteLe32(Out + 8, 16u);\n"
        "      CsmWriteLe32(Out + 12, 63u);"
    )
    edd_48_new = (
        "    case 0x48u:  // EDD Get Drive Parameters\n"
        "    {\n"
        "      CSM_U64  BaseOff = 0;\n"
        "      CSM_U32  Heads = 16u, Spt = 63u;\n"
        "      CSM_BOOL IsFloppy = CSM_FALSE;\n"
        "      if (!BiosResolveDriveEx(M, Dl, &DriveId, &SectorSize, &DiskSize,\n"
        "                              &BaseOff, &Heads, &Spt, &IsFloppy)) {\n"
        "        BiosSetAh(M, 0x01u);\n"
        "        BiosSetIretFlag(M, X86_FLAG_CF, CSM_TRUE);\n"
        "        return;\n"
        "      }\n"
        "      CSM_U16 Si = (CSM_U16)(Cpu->Regs[X86_RSI] & 0xFFFFu);\n"
        "      CSM_U64 BufAddr = BiosRealAddr(M, X86_SEG_DS, Si);\n"
        "      CSM_U16 CallerSize = BiosCallerRead16(M, BufAddr);\n"
        "      if (CallerSize < 26u) {\n"
        "        BiosSetAh(M, 0x01u);\n"
        "        BiosSetIretFlag(M, X86_FLAG_CF, CSM_TRUE);\n"
        "        return;\n"
        "      }\n"
        "\n"
        "      CSM_U8 Out[30];\n"
        "      CsmZeroMem(Out, sizeof(Out));\n"
        "      CSM_U16 WriteSize = (CallerSize >= 30u) ? 30u : 26u;\n"
        "      CSM_U64 TotalSecs = DiskSize / (CSM_U64)SectorSize;\n"
        "      CSM_U64 TrackSecs = (CSM_U64)Heads * (CSM_U64)Spt;\n"
        "      CSM_U32 Cyls = (TrackSecs > 0ULL) ? (CSM_U32)CSM_MIN(TotalSecs / TrackSecs, 16383ULL) : 1024u;\n"
        "      if (Cyls == 0u) Cyls = 1u;\n"
        "      CSM_U16 Flags = (DriveId == CSM_DRIVE_CDROM) ? 0x000Cu : 0x0002u;\n"
        "\n"
        "      CsmWriteLe16(Out + 0, WriteSize);\n"
        "      CsmWriteLe16(Out + 2, Flags);\n"
        "      CsmWriteLe32(Out + 4, Cyls);\n"
        "      CsmWriteLe32(Out + 8, Heads);\n"
        "      CsmWriteLe32(Out + 12, Spt);"
    )
    text = replace_exact(text, edd_48_old, edd_48_new, "int13_ah48_chs")

    # If derived from a win98 overlay, verify BiosInstallIdeDisk stays strictly gated on 1008 MiB.
    has_win98_ide_hook = "BiosInstallIdeDisk" in text
    if has_win98_ide_hook:
        if disk_mib == 1008:
            fail("refusing 1008 MiB disk on a win98-derived overlay (would trigger Win9x BiosInstallIdeDisk)")
        if "if (M->Bios.BootFromCd || M->Bios.HddSizeBytes != 1008ULL * 1024 * 1024)" not in text:
            fail("unexpected BiosInstallIdeDisk guard in AuroraCsmBios.c")

    if text.count("{") - text.count("}") != orig.count("{") - orig.count("}"):
        fail("internal check failed: brace balance changed in AuroraCsmBios.c")

    bios.write_text(text, encoding="utf-8")
    return {
        "int13_edd_64bit_guarded": True,
        "int13_ah48_chs_consistent": True,
        "win98_ide_hook_inactive_for_disk": has_win98_ide_hook,
    }


def collect_overlay_digests(overlay: Path) -> dict[str, dict]:
    """Hash text overlay files; record binary artifacts by size without inspecting blob internals."""
    records: dict[str, dict] = {}
    for p in sorted(overlay.rglob("*")):
        if not p.is_file():
            continue
        rel = str(p.relative_to(overlay))
        st = p.stat()
        if p.suffix.lower() in TEXT_HASH_SUFFIXES:
            records[rel] = {"kind": "text", "size": st.st_size, "sha256": sha256_file(p)}
        else:
            records[rel] = {"kind": "binary", "size": st.st_size}
    return records


def copy_tree_no_blobs_read(src: Path, dst: Path, *, text_only: bool) -> None:
    """Copy a read-only overlay directory safely (refusing symlinks)."""
    ensure_no_symlinks(src, "from-overlay")
    dst.mkdir(mode=0o700, parents=True, exist_ok=True)
    for item in sorted(src.rglob("*")):
        rel = item.relative_to(src)
        target = dst / rel
        if item.is_dir():
            target.mkdir(mode=0o700, parents=True, exist_ok=True)
        elif item.is_file():
            if text_only and item.suffix.lower() not in TEXT_HASH_SUFFIXES:
                continue
            if text_only and item.name == "G9Image.h":
                continue
            target.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
            shutil.copyfile(item, target)
            os.chmod(target, 0o600)


@contextmanager
def profile_tools(source: Path):
    """Import only the selected archive, even when preparing several guests in one process."""
    from importlib import import_module
    from types import ModuleType

    name = "_glassxp_legacy_csm"
    package = ModuleType(name)
    package.__path__ = [str(source / TOOLS)]
    previous = sys.dont_write_bytecode
    sys.dont_write_bytecode = True
    sys.modules[name] = package
    try:
        yield lambda module: import_module(f"{name}.nt.{module}")
    finally:
        sys.dont_write_bytecode = previous
        for key in list(sys.modules):
            if key == name or key.startswith(name + "."):
                del sys.modules[key]


def prepare(args: argparse.Namespace) -> dict:
    if not (128 <= args.ram_mib <= 2048):
        fail("--ram-mib must be within 128..2048")
    if not (512 <= args.disk_mib <= 3584):
        fail("--disk-mib must be within 512..3584")

    offline = not args.allow_live_radio
    if args.offline_e1000 and args.guest != "winxp64":
        fail("--offline-e1000 requires the XP x64 inbox driver")
    test_nic = args.offline_pcnet or args.offline_e1000
    if args.guest == "winxp64" and (not offline or args.jit or args.from_overlay):
        fail("XP x64 requires a fresh offline interpreter build")
    if args.allow_live_radio and args.offline:
        fail("cannot combine --offline with --allow-live-radio")
    if args.allow_live_radio and args.profile == "base":
        fail("--allow-live-radio requires --profile desktop")
    if args.allow_live_radio and (test_nic or args.from_overlay or args.render_probe or args.depth_probe):
        fail("live radio requires fresh desktop composition without test NICs or boot probes")
    if args.desktop_check and (not offline or not args.game_render or args.from_overlay):
        fail("--desktop-check requires fresh offline --game-render composition")
    if args.physical_cores and (args.guest != "winxp64" or args.smp not in (4, 8, 12, 16)):
        fail("--physical-cores requires j516c winxp64 and --smp 4, 8, 12 or 16")
    if args.smp == 12 and not args.physical_cores:
        fail("--smp 12 requires --physical-cores")
    if args.smp:
        if (not args.desktop_check or not offline or not args.compare or
                args.scanout_workers or args.nt_clock or args.jit or args.from_overlay):
            fail("--smp requires a fresh offline desktop check with --compare and no UP accelerators")
        if args.guest == "win2k" and args.smp != 2:
            fail("Windows 2000 Professional supports two processors")
    if args.scanout_workers and not args.desktop_check:
        fail("--scanout-workers requires --desktop-check")
    if args.nt_clock and not args.desktop_check:
        fail("--nt-clock requires --desktop-check")
    if args.lab_join and not args.allow_live_radio:
        fail("--lab-join requires --allow-live-radio")
    if args.picker_check and (not args.lab_join or not args.game_render or args.from_overlay):
        fail("--picker-check requires fresh --game-render composition with --lab-join")
    if args.jit_user and (not args.jit or not args.game_render or args.from_overlay):
        fail("--jit-user requires fresh --jit --game-render composition")
    if args.jit_x87 and not (args.jit and args.game_render):
        fail("--jit-x87 requires --jit --game-render")
    if args.depth_probe and args.render_probe:
        fail("choose one render probe")
    if args.game_render and (args.render_probe or args.depth_probe):
        fail("--game-render cannot be combined with a render probe")
    if args.profile == "base" and any(
        (test_nic, args.compare, args.compare_groups, args.game_render,
         args.render_probe, args.depth_probe, args.jit_x87, args.from_overlay is not None)
    ):
        fail("desktop-only flags (--from-overlay, offline NICs, --compare*, --game-render, --*-probe, --jit-x87) require --profile desktop")

    ensure_no_symlinks(GLASSXP_ROOT / "targets", "targets")
    target_info = verify_lab_target(args.target)
    target = target_info["target"]

    forbidden: list[Path] = [GLASSXP_ROOT]
    for opt in (args.mu, args.source, args.glass, args.radio, args.gpu, args.from_overlay):
        if opt is not None:
            forbidden.append(opt.resolve())
    out = validate_output_path(args.out, tuple(forbidden))

    if args.from_overlay is not None:
        if not args.from_overlay.is_dir():
            fail("--from-overlay must be an existing overlay directory")
    elif args.profile == "desktop":
        for req_name, req_val in (("--glass", args.glass), ("--radio", args.radio), ("--gpu", args.gpu)):
            if req_val is None:
                fail(f"--profile desktop requires {req_name} (or use --from-overlay)")
        if args.mu is None and args.source is None:
            fail("--profile desktop requires --mu (or a verified --source export)")
    else:
        if args.mu is None and args.source is None:
            fail("--profile base requires --mu (or a verified --source export)")

    storage_audit = None
    if args.mu is not None:
        storage_audit = verify_mu_storage_flags(args.mu.resolve(), target, with_wireless=(args.profile == "desktop"))

    out.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent, prefix=".glassxp-fw-") as tmp:
        stage = Path(tmp) / "out"
        stage.mkdir(mode=0o700)

        source_info = None
        base_dir: Path | None = None
        if args.from_overlay is None:
            if args.source is not None:
                base_dir = args.source.resolve()
                source_info = verify_source_export(base_dir, target)
            else:
                base_dir = stage / "base"
                volatile_script = HERE / "volatile.py"
                if not volatile_script.is_file():
                    fail("missing firmware/volatile.py")
                run_cmd([sys.executable, "-B", str(volatile_script), str(args.mu.resolve()),
                         str(base_dir), "--target", target])
                source_info = verify_source_export(base_dir, target)

        overlay = stage / "overlay"

        if args.from_overlay is not None:
            copy_tree_no_blobs_read(args.from_overlay.resolve(), overlay, text_only=args.sources_only)
            composition_mode = "desktop-from-overlay"
        elif args.profile == "base":
            overlay.mkdir(mode=0o700)
            assert base_dir is not None
            csm_src = base_dir / CSM_REL
            for name in ("AuroraCsmUefiHost.c", "AuroraCsmBios.c", "AuroraCsmDevices.c"):
                shutil.copyfile(csm_src / name, overlay / name)
                os.chmod(overlay / name, 0o600)
            prepare_base_cooling_bridge(overlay, base_dir / TOOLS)
            composition_mode = "base-volatile"
        else:
            assert base_dir is not None
            desktop_script = HERE / "desktop.py"
            if not desktop_script.is_file():
                fail("missing firmware/desktop.py")
            desktop_out = stage / "desktop_work"
            cmd = [
                sys.executable,
                "-B",
                str(desktop_script),
                str(base_dir),
                str(args.glass.resolve()),
                str(args.radio.resolve()),
                str(args.gpu.resolve()),
                str(desktop_out),
                "--target", target,
            ]
            # Ask the desktop builder for an inert template in all cases.
            # Only transform_uefi_host may turn on the radio or boot profile.
            cmd.append("--offline")
            if test_nic:
                cmd.append("--offline-pcnet")
            if args.compare:
                cmd.append("--compare")
            if args.compare_groups:
                cmd.append("--compare-groups")
            if args.game_render:
                cmd.append("--game-render")
            if args.render_probe:
                cmd.append("--render-probe")
            if args.depth_probe:
                cmd.append("--depth-probe")
            if args.jit:
                cmd.append("--jit")
            if args.jit_x87:
                cmd.append("--jit-x87")
            run_cmd(cmd)
            shutil.move(str(desktop_out / "overlay"), str(overlay))
            if not offline:
                package = desktop_out / "wireless/j516wifi.bin"
                header = (overlay / "G9Image.h").read_text()
                if ('#define G9_IMAGE_SHA "' + sha256_file(package) + '"') not in header:
                    fail("radio package does not match this build")
                shutil.move(str(package), str(stage / "j516wifi.bin"))
            if (desktop_out / "panel.json").is_file():
                shutil.copyfile(desktop_out / "panel.json", stage / "panel.json")
            if not args.keep_intermediate:
                shutil.rmtree(desktop_out)
            composition_mode = "desktop-composed"

        host_file = overlay / "AuroraCsmUefiHost.c"
        bios_file = overlay / "AuroraCsmBios.c"
        if not all(f.is_file() for f in (host_file, bios_file, overlay / "AuroraCsmDevices.c")):
            fail("overlay must include AuroraCsmUefiHost.c, AuroraCsmBios.c and AuroraCsmDevices.c")

        host_meta = transform_uefi_host(
            host_file,
            target=target_info,
            guest=args.guest,
            ram_mib=args.ram_mib,
            disk_mib=args.disk_mib,
            offline=offline,
            require_trackpad_fw=args.require_trackpad_fw,
            base_jit=(args.profile == "base" and args.jit),
            lab_join=args.lab_join,
        )
        if args.offline_e1000:
            # The XP x64 SP2 disc binds the Mu 82540EM, including its
            # 001E8086 subsystem, but has no AMD PCnet driver. Keep the
            # in-memory DHCP server and all of its offline callbacks.
            ops = "  CsmPxeTestServerGetOps(&OfflineNetwork, &Ops.Net);\n"
            disable = "  Ops.DisableNic = 0;\n  Ops.DisablePxe = 1;"
            text = replace_exact(host_file.read_text(), ops + "  Ops.UsePcnet = 1;\n" + disable,
                                 ops + "  Ops.UsePcnet = 0;\n" + disable, "offline e1000")
            host_file.write_text(text)
            host_meta["offline_pcnet_enabled"] = False
            host_meta["offline_e1000_enabled"] = True
        nt_calendar(overlay)
        host_meta["gregorian_rtc"] = True
        bios_meta = transform_bios(bios_file, disk_mib=args.disk_mib)
        if args.game_render and not args.from_overlay:
            pace_planar_vga(overlay)
            nt_serial(overlay)
            desktop_services(overlay, args.desktop_check, args.picker_check)
        host_meta["panel_ports"] = bool(args.game_render and not args.from_overlay)
        host_meta["desktop_check"] = args.desktop_check
        host_meta["frame_clock"] = args.desktop_check
        host_meta["read_clock"] = args.desktop_check
        host_meta["picker_check"] = args.picker_check
        if args.nt_clock:
            assert base_dir is not None
            with profile_tools(base_dir) as load:
                nt_clock = load("nt_clock")
                try:
                    host_meta["nt_clock"] = nt_clock.apply(overlay)
                except ValueError as exc:
                    fail(f"NT timer composition failed: {exc}")
        if args.desktop_check:
            host_meta["gpu_library_sha256"] = sha256_file(args.gpu)
        if args.scanout_workers:
            parallel_scanout(overlay, args.scanout_workers)
            host_meta["scanout_workers"] = args.scanout_workers
            host_meta["scanout_reference"] = True
        if args.jit_user:
            enable_user_jit(overlay / "AuroraCsmJitA64.c")
        host_meta["jit_user"] = args.jit_user
        if args.smp or args.guest == "winxp64":
            assert base_dir is not None
            with profile_tools(base_dir) as load:
                nt_smp = load("nt_smp")
                try:
                    if args.smp:
                        host_meta["smp"] = nt_smp.apply(overlay, args.smp, base_dir,
                                                        amd64=args.guest == "winxp64",
                                                        physical=args.physical_cores,
                                                        stream=args.physical_cores and args.compare_groups)
                    else:
                        nt_smp.configure_ide(overlay, base_dir / CSM_REL, amd64=True)
                except ValueError as exc:
                    fail(f"NT processor and disk composition failed: {exc}")
        if not offline:
            host_meta["radio_sha256"] = sha256_file(stage / "j516wifi.bin")
        if args.lab_join:
            limit_lab_network(overlay / "G9Radio.inc")

        manifest = {
            "schema": "glassxp.firmware.prepare.v1",
            "composition_mode": composition_mode,
            "profile": args.profile,
            "target": target_info,
            "mu_pin": MU_PIN,
            "aura_pin": AURA_PIN,
            "storage_flags_audit": storage_audit,
            "base_export_present": (stage / "base").is_dir(),
            "base_source_patch_sha256": source_info.get("patch") if source_info else None,
            "host": host_meta,
            "bios": bios_meta,
            "overlay_files": collect_overlay_digests(overlay),
        }
        (stage / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        stage.rename(out)

    return manifest


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--target", required=True, help="explicit Mac with a reviewed lab profile")
    p.add_argument("--guest", required=True, choices=("win2k", "winxp64", "winxp"),
                   help="NT5 image prefix (winxp64 is AMD64, winxp is the x86 regression image)")
    p.add_argument("--profile", default="base", choices=("base", "desktop"),
                   help="base (default offline, zero blobs) or desktop (desktop.py / --from-overlay)")
    p.add_argument("--mu", type=Path, help="local public Mu clone (read-only)")
    p.add_argument("--source", type=Path, help="existing verified volatile.py export (read-only)")
    p.add_argument("--glass", type=Path, help="local Glass checkout (read-only, for --profile desktop)")
    p.add_argument("--radio", type=Path, help="local private J516c radio dir (read-only, for --profile desktop)")
    p.add_argument("--gpu", type=Path, help="local gpu.lib with gpu.json receipt (read-only, for --profile desktop)")
    p.add_argument("--from-overlay", type=Path,
                   help="adapt an existing read-only desktop.py overlay into a new NT5 overlay")
    p.add_argument("--out", required=True, type=Path, help="fresh private output directory outside all repos")
    p.add_argument("--ram-mib", type=int, default=512, help="guest RAM in MiB (default 512)")
    p.add_argument("--disk-mib", type=int, default=3072, help="disposable IDE RAM disk in MiB (default 3072)")
    p.add_argument("--require-trackpad-fw", action="store_true",
                   help="fail boot if tpmtfw-j516c.bin is absent in HvXfer (default: degrade to MtpReady=FALSE)")
    p.add_argument("--offline", action="store_true",
                   help="offline mode (default): suppress Ops.WebSend, Ops.WebPoll, live radio, TempSave, and captures")
    p.add_argument("--allow-live-radio", action="store_true",
                   help="explicitly opt into live radio in --profile desktop (disabled by default)")
    p.add_argument("--lab-join", action="store_true",
                   help="allow one preboot profile read and restrict PCnet traffic to DHCP")
    p.add_argument("--desktop-check", action="store_true",
                   help="recognize fixed offline desktop exercise status markers on volatile disk writes")
    p.add_argument("--physical-cores", action="store_true",
                   help="require one J516c physical core per XP x64 processor with bounded AP work")
    p.add_argument("--smp", type=int, choices=(2, 4, 8, 12, 16, 32, 64), default=0,
                   help="offline HAL test with this many virtual CPUs (4 physical cores by default at most), "
                        "requires a matching staged disk")
    p.add_argument("--scanout-workers", type=int, choices=(1, 2), default=0,
                   help="use idle Aura performance cores for offline display dirty spans only")
    p.add_argument("--nt-clock", action="store_true",
                   help="catch up missed PIT interrupts on the offline single-processor NT HAL")
    p.add_argument("--picker-check", action="store_true",
                   help="recognize only fixed Wi-Fi tray and DHCP results during a lab join")
    p.add_argument("--jit-user", action="store_true",
                   help="translate flat NT user code before opening a graphics surface")
    nic = p.add_mutually_exclusive_group()
    nic.add_argument("--offline-pcnet", action="store_true",
                     help="enable Mu in-memory PCnet test server (desktop offline only)")
    nic.add_argument("--offline-e1000", action="store_true",
                     help="use Mu's 82540EM with the in-memory server (XP x64 offline only)")
    p.add_argument("--compare", action="store_true", help="enable AGX reference comparison (desktop)")
    p.add_argument("--compare-groups", action="store_true", help="compare ordered AGX batches (desktop)")
    p.add_argument("--game-render", action="store_true", help="enable G15C TA/fragment rendering (desktop)")
    p.add_argument("--render-probe", action="store_true", help="enable G15C render boot probe (desktop offline)")
    p.add_argument("--depth-probe", action="store_true", help="enable Z32F render boot probe (desktop offline)")
    p.add_argument("--jit", action="store_true", help="enable ARM64 JIT on a single-CPU profile")
    p.add_argument("--jit-x87", action="store_true", help="translate selected x87 ops with --jit --game-render")
    p.add_argument("--sources-only", action="store_true",
                   help="with --from-overlay, copy only C/H/ASM/INF text sources (skip binary archives)")
    p.add_argument("--keep-intermediate", action="store_true",
                   help="keep intermediate desktop_work directory inside --out")
    return p.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    os.umask(0o077)
    args = parse_args(argv)
    try:
        manifest = prepare(args)
    except PrepareError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(
        {
            "status": "ok",
            "composition_mode": manifest["composition_mode"],
            "profile": manifest["profile"],
            "guest": manifest["host"]["target_guest"],
            "ram_mib": manifest["host"]["ram_mib"],
            "disk_mib": manifest["host"]["disk_mib"],
            "offline": manifest["host"]["offline"],
            "gxp_build_caps": manifest["host"]["gxp_build_caps"],
            "jit_enabled": manifest["host"]["jit_enabled"],
            "offline_pcnet_enabled": manifest["host"]["offline_pcnet_enabled"],
            "offline_e1000_enabled": manifest["host"].get("offline_e1000_enabled", False),
        },
        indent=2,
        sort_keys=True,
    ))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
