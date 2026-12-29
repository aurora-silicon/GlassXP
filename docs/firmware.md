# GlassXP Volatile Firmware Preparation (J516c, NT 5)

Prepare the volatile **AuroraCsm** firmware overlay for Windows 2000 Professional SP4 x86, Windows XP Professional x64 Edition SP2 and the XP SP3 x86 regression guest on the 16-inch MacBook Pro M3 Max (J516c, SoC `T6031` / `0x6031`, board ID `0x46` / `70`, model `Mac15,9`).

The original commands below cover single-processor x86 guests. For the
[multiprocessor profile](smp.md), select a fresh offline desktop overlay.
The [XP x64 guest](xp64.md) uses `--guest winxp64`, `winxp64.hdd` and
`winxp64.iso`. Its ACPI boot path retains the native HAL and kernel.
Keep JIT, live radio, physical storage and guest uploads disabled.

GlassXP carries the NT protocol headers, display and radio adapters, and GPU submission sources in this repository. The base workflow exports the pinned Mu source. The desktop workflow also needs the modern Glass driver inputs and private board firmware described below. Keep all generated files outside the source trees.

[Mu legacy desktop profiles](https://github.com/aurora-silicon/mu/blob/f868b59b1eaf0139c66b9bb896fa5cf1a0cae5de/Tools/LegacyCsm/README.md) supply the RAM boot, restart, cooling, radio hooks, graphics transport, panel builder, JIT and NT processor profiles. The exported `source.json` is pinned by its own SHA-256 in `firmware/volatile.py`. It covers every file in the export, including the Python helpers. Use a fresh export for a new revision. Keep all other inputs outside it. The NT build uses the normal emulated I/O permission checks.

## 1. Scope, Pins, and Safety Invariants

- **Target lock (J516c only)**: Requires explicit `--target` selection and rejects any target other than `j516c` (`t6031`, `board_id = 0x46`, `Mac15,9`), validated against `targets/j516c/target.json` and `targets/adt.json`.
- **Pinned public sources**:
  - Mu (`aurora-silicon/mu`): `f868b59b1eaf0139c66b9bb896fa5cf1a0cae5de` (exported via `git archive` by `firmware/volatile.py`).
  - Aura EL2 (`aurora-silicon/aura`, paired SMC/cooling reference): `a9c625686aff9030ed83c064e77932f8947e27eb` with [SMC build and release instructions](https://github.com/aurora-silicon/aura/blob/a9c625686aff9030ed83c064e77932f8947e27eb/docs/windows-csm-smc.md).
- **All five internal storage (`ANS`) flags forced OFF**:
  - `BLD_*_NTASI_ENABLE_ANS = FALSE` (`ans`)
  - `BLD_*_NTASI_ANS_PUBLISH_ACPI = FALSE` (`ans-acpi`)
  - `BLD_*_NTASI_ANS_DXE_BRINGUP = FALSE` (`ans-dxe`)
  - `BLD_*_NTASI_ANS_PUBLISH_BLOCK_IO = FALSE` (`ans-block-io`)
  - `BLD_*_NTASI_ANS_PRESERVE_FOR_OS = FALSE` (`ans-preserve`)
  - `firmware/prepare.py` evaluates `Platform/Features.py` from the pinned Mu commit read-only and fails closed if any of the five defines is not `FALSE`.
- **Volatile RAM-only boot & offline suppression**:
  - Never flash this firmware to NOR or merge `DeviceBootManagerLib.c` into a general-purpose build.
  - `DiscoverAndOpenIso` is restricted strictly to Aura `HvXfer` (`ISO_SRC_HV_XFER`); UEFI `SimpleFileSystem`, ESP, NTFS, raw `BlockIo`, removable USB, and PXE fallbacks are bypassed.
  - `ExternalUsbBoot`, `CsmUsbEnable`, `CsmAudioEnable`, `CsmNicEnable`, and `CsmPxeEnable` are forced `FALSE` by default.
  - In **every offline build** (default for both `--profile base` and `--profile desktop --offline`, as well as `--from-overlay`):
    - No live radio startup (`G9Startup` and `G9BootJoin` are never called).
    - `Ops.WebSend` and `Ops.WebPoll` are suppressed (not assigned), so `0x000FD070` (`G9WB`) stays zero and ports `0x5040..0x504C` return `0xFFFFFFFF`.
  - In **every profile**, all `TempSave` disk checkpoints and `TempSend` framebuffer captures/uploads are completely suppressed — including on operator backtick `` ` `` and on guest reboot/shutdown exit (`CaptureOff = TRUE`, zero `TempSave`/`TempSend` invocations).
- **Local privacy boundary**:
  - Keep Windows media, installed disk images, keys, Apple touch/Wi-Fi/calibration blobs, raw ADTs, compiled `.fd`/`.lib` artifacts, and credentials strictly in a `0700` (`umask 077`) `$PRIVATE` directory outside all Git repositories.

## 2. NT5 Kernel Bridge Contract & BIOS Identity (`GXP1`)

The NT5 kernel bridge verifies platform identity from read-only guest physical ROM memory (`0x000E0000..0x000FFFFF`) before exposing any device IOCTL (`include/gxp.h`).

### 2.1 BIOS ROM Physical Memory Map (`0x000E0000..0x000FFFFF`)

`M->BiosRom` backs `GPA 0x000F0000..0x000FFFFF` (64 KiB, read-only to x86). `CsmBiosInit` zeroes `0x0000..0xDFFF` and loads `gAuroraCsmBiosRom` (8 KiB) at `0xE000..0xFFFF`.

| Guest Physical Address | `M->BiosRom` Offset | Size | Record / Signature | Producer & Lifetime |
| --- | --- | ---: | --- | --- |
| `0x000E0000` | *(RAM/RSDP)* | 36 B | ACPI RSDP v2 (`"RSD PTR "`, OEMID `"AURORA"`) | `CsmAcpiBuildTables` during `CsmMachineInit` |
| `0x000E1000` | *(RAM/SMBIOS)* | 31 B + table | SMBIOS 2.7 EPS (`"_SM_"`, `"_DMI_"`, `"Aurora Silicon"` / `"Aurora CSM 1.0"`) | `BuildSmbiosTables` during `CsmMachineInit` |
| `0x000FD000` | `0xD000` | 32 B | `G9SM` v1 (`0x4D533947`, ver `1`, size `32`, seqlock, reserved `0`) | `PollLegacyPower` on first EL2 power poll (after `CsmMachineRun` starts) |
| `0x000FD040` | `0xD040` | 16 B | `G9TP` v1 (`0x50543947`, ver `1`, size `16`, flags, scroll count, reserved `0`) | `CsmMtpScroll` **lazily on first trackpad wheel event** (see §3.6) |
| `0x000FD070` | `0xD070` | 4 B | `G9WB` (`0x42573947`) | `CsmBiosInit` **only** when `WebSend && WebPoll` are active (suppressed in all offline builds) |
| **`0x000FD080`** | **`0xD080`** | **32 B** | **`GXP1` v1 (`0x31505847`)** | **`GxpPublishBiosIdentity` after `CsmMachineInit` on every boot/restart, before `CsmMachineRun`** |
| `0x000FD100` | `0xD100` | 3 B | `CSM_BIOS_APM_ENTRY` (`OUT 0xE9, AX; RETF`) | `CsmBiosInit` |
| `0x000FE000` | `0xE000` | 8192 B | Legacy BIOS ROM (`"Aurora CSM Legacy BIOS v1.0\0"` at `0xFE000`, date `"12/08/26"` at `0xFFFF5`) | `CsmBiosInit` |

Free-space check: `0xD074..0xD0FF` (140 bytes) is unused in pinned Mu `f868b59b` and the GlassXP overlays (`G9WB` ends at `0xD074`; `CSM_BIOS_APM_ENTRY` starts at `0xD100`). A compile-time `_Static_assert` enforces `0xD080 + 32 <= CSM_BIOS_APM_ENTRY`.

### 2.2 `GXP1` Record Layout (`M->BiosRom + 0xD080`, GPA `0x000FD080`)

Eight little-endian `uint32_t` words (32 bytes total):

| Word | Byte Offset | Field | Required Value / Semantics |
| ---: | ---: | --- | --- |
| `0` | `+0x00` | `magic` | `0x31505847` (`'G'`, `'X'`, `'P'`, `'1'` in LE) |
| `1` | `+0x04` | `version` | `1` |
| `2` | `+0x08` | `length` | `32` |
| `3` | `+0x0C` | `chip` | Live `/chosen/chip-id` via `dt_get_prop`, **must equal `0x00006031`** |
| `4` | `+0x10` | `board` | Live `/chosen/board-id` via `dt_get_prop`, **must equal `0x00000046`** |
| `5` | `+0x14` | `caps` | Capability bitmask enabled in this build and live on this boot (matches `include/gxp.h`): `1` = `SMC` (`G9SM`), `2` = `G9TP`, `4` = `G9WB` (Wi-Fi), `8` = `AGX` (`G9R1`) |
| `6` | `+0x18` | `reserved` | `0` |
| `7` | `+0x1C` | `checksum` | Additive complement `(uint32_t)(0u - sum(word[0..6]))` so `(sum(word[0..7]) mod 2^32) == 0` |

**Fail-closed publication rules (`GxpPublishBiosIdentity`)**:
1. Executes inside `RestartGuest:` immediately after `CsmMachineInit` succeeds and before `CsmMachineRun` starts (re-published on every boot and every in-place guest restart).
2. Zeroes `M->BiosRom + 0xD080` (32 bytes) unconditionally before probing device tree properties.
3. Requires `M->ActiveBootMode == CSM_BOOT_LEGACY_BIOS` and `M->BiosRom != NULL`.
4. Reads live `/chosen/chip-id` and `/chosen/board-id` via `dt_get_prop` (`AppleDTLib`). Both properties must exist, have exact length `4`, and equal `0x6031` and `0x46`.
5. If either property is absent, wrong-sized, or mismatched, **nothing is published** (`0x000FD080..0x000FD09F` stays all zeros).
6. Capability bits reflect both build enablement and live runtime admission:
   - Bit `0` (`1`, SMC): set iff compiled in, `(H->AuraCaps & AURORA_CSM_CTL_CAP_POWER) != 0`, and `M->NumVcpus == 1`.
   - Bit `1` (`2`, G9TP): set iff compiled in and `H->MtpReady == TRUE`.
   - Bit `2` (`4`, G9WB): **`0` in all offline builds** (`base` and `desktop --offline`); set only in opt-in `--allow-live-radio` desktop builds when `M->Host.WebSend && M->Host.WebPoll && G9Ready`.
   - Bit `3` (`8`, AGX): `0` in `base`; set in `desktop` builds only when `G9GpuAdmitted == TRUE`.

**Constraints for the NT5 kernel bridge**:
- Verify the Legacy BIOS banner at `0x000FE000` (`"Aurora CSM Legacy BIOS v1.0"`), ACPI RSDP (`0x000E0000`), and `GXP1` (`0x000FD080`, all 8 words and mod-`2^32` additive checksum) independently.
- Validate each subsystem's live BIOS or I/O signature before servicing its IOCTL:
  - `G9SM` (`0x000FD000`): magic `0x4D533947`, ver `1`, size `32`, even non-zero seqlock (word `+8` matched before and after read), `(valid & 0xFC00) == 0`, reserved `+28 == 0`. Populated on the first `PollLegacyPower` tick after `CsmMachineRun` begins, so `DriverEntry` should tolerate `seq == 0` and re-check on IOCTL.
  - `G9TP` (`0x000FD040`): `CsmMtpScroll` writes `G9TP` **lazily on the first trackpad wheel event**, and sets `flags = 0` (`Disabled`) whenever NT5 `i8042prt.sys` negotiates IntelliMouse (`M->Ps2.MouseId == 3`) so scroll wheel packets arrive natively via 4-byte PS/2 packets instead of `G9TP`.
  - `G9WB`: `0x000FD070` (`0x42573947`) and I/O `0x5040..0x504C`; strictly absent (`0` / `0xFFFFFFFF`) in all offline builds.
  - `G9R1` (AGX): I/O `0x50A0` (`0x31523947`) and `0x50AC` (`0x47396031` for T6031 AGX vs `0x47390001` for comparator); absent (`0xFFFFFFFF`) in `base` builds.

## 3. Exact Boot Path & Blockers (Windows 2000 Pro SP4 & Windows XP SP3)

### 3.1 Boot Path & Preinstalled Raw IDE Images

1. `DeviceBootManagerLib.c` (`volatile.patch`) enters `AuroraCsm` directly when `PcdAuroraCsmEnable && !AuroraIsSecureBootEnforced()`.
2. `AuroraCsmUefiHost.c` enforces `BootMode = CSM_BOOT_LEGACY_BIOS`, `ReqVcpus = 1`, `WantHwMmu = FALSE`, `CsmBootDeviceOrder = AURORA_CSM_BOOT_HDD_FIRST`.
3. Optional `<guest>.iso` (`win2k.iso` or `winxp.iso`) is probed **only** via Aura `HvXfer`. Absence is non-fatal on HDD-first preinstalled boots (fixing a blocker in `Tools/LegacyCsm/volatile.patch`, which returned `EFI_NOT_FOUND` when no ISO was served).
4. Required preinstalled raw disk image (`win2k.hdd` or `winxp.hdd`) is opened via `HvXfer` `OPEN_BLK` (`Tag = 2`), checked for exact size match (**default `3072 MiB` = `3,221,225,472` bytes = `6,291,456` sectors**), streamed via 64-bit `GxpSeedRamDiskFromXfer`, and verified to have `0x55 0xAA` at MBR offset `510..511` before closing stream `Tag = 2`.
5. `CsmMachineInit` builds ACPI/SMBIOS/BIOS tables and `CsmBiosPrepareBoot` loads HDD LBA 0 (`DL = 0x80`) to `0000:7C00` (`BootFromCd = FALSE`).
6. `GxpPublishBiosIdentity` publishes `GXP1` at `M->BiosRom + 0xD080` if live `/chosen/chip-id == 0x6031` and `/chosen/board-id == 0x46`.
7. MBR -> partition VBR -> `NTLDR` -> `NTDETECT.COM` (INT 13h / INT 15h E820 / PCI BIOS) -> `ntoskrnl.exe` + `hal.dll` -> `pci.sys` -> `pciidex.sys`/`intelide.sys` + `atapi.sys` -> `disk.sys`.

**NT5 boot blockers & constraints**:
- Fresh NT overlays omit legacy Win98/Me disk hooks. When importing an older overlay, the builder refuses a 1008 MiB disk if it would activate the legacy IDE installer.
- **Preinstalled HAL & boot-storage driver**: Preinstalled raw images must use a uniprocessor HAL (`halaacpi.dll`, `halacpi.dll`, or `hal.dll`) and have `intelide.sys`/`pciide.sys` + `atapi.sys` active in `CriticalDeviceDatabase` to match PIIX3 IDE (`PCI\VEN_8086&DEV_7010`) and avoid `0x0000007B` (`INACCESSIBLE_BOOT_DEVICE`).
- **Dual IDE + AHCI aliasing**: AuroraCsm exposes both PIIX3 IDE (`00:01.1`, `8086:7010`) and ICH9 AHCI (`00:1F.2`, `8086:2922`) over the **same** `CSM_DRIVE_HDD` buffer. Neither Windows 2000 SP4 nor XP SP3 ships an inbox AHCI driver, so both bind PIIX3 IDE cleanly; never install an AHCI driver alongside PIIX3 IDE in NT5.
- **In-place guest restarts**: Up to 6 `CSM_EXIT_REBOOT` restarts clear guest RAM/VRAM/scratch, keep the 3072 MiB RAM disk and EL2 SMC session alive, and re-run `CsmMachineInit` + `GxpPublishBiosIdentity`.

### 3.2 RAM Sizing (`512 MiB` Default)

- `ReqRamMiB = 512u` (default; configurable via `--ram-mib` within `128..2048`), with a descending fail-closed fallback table (`512 -> 384 -> 256 -> 128 MiB`) that never retries above `ReqRamMiB`.
- `LowRamSize = 512 MiB`, `HighRamSize = 0`, `FwReserveBase = 508 MiB` (`0x1FC00000`, 4 MiB ACPI Reclaim/NVS/UEFI RT reserve), leaving 508 MiB usable in `E820` / `E801` and CMOS.
- Total UEFI RAM footprint on J516c: ~`3.64 GiB` (`base`) or ~`5.27 GiB` (`desktop` with AGX `1600 + 32 MiB` DMA pool and `32 MiB` panel LFB).

### 3.3 IDE Images & `> 2 GiB` (`3072 MiB`) Integer-Limit Audit

Every layer handling `3072 MiB` (`0xC0000000` bytes = `6,291,456` sectors) was audited against signed 32-bit (`2 GiB`) and unsigned 32-bit (`4 GiB`) limits:

| Layer | Audit Finding | Fix / Status |
| --- | --- | --- |
| `AuroraCsmUefiHost.c` seed (`XferPreadRaw`) | **Bug**: `volatile.patch` cast `(UINT32)H->RamDiskHddSize` (wraps to `0` at `4 GiB`) and `XferPreadRaw` silently zero-fills + returns `TRUE` on premature EOF / short read. | Replaced with 64-bit chunked `GxpSeedRamDiskFromXfer`: `UINT64` offset/remaining, `St == 0 && Got > 0 && Got <= Chunk`, fails closed on any short read before `TotalBytes`. |
| `AuroraCsmUefiHost.c` `UefiReadDiskDirect` / `UefiWriteDiskDirect` | 64-bit bounds (`Off <= Size && Len <= Size - Off`) and 64-bit `UINTN` pointer offset; `DirtyMiB` indexed with `UINT64`. | Widened `DirtyMiB[3072]` with explicit `UINT64` shift/index bounds. |
| `AuroraCsmUefiHost.c` `TempSave` | The shared checkpoint format is incompatible with these images. | Every profile removes disk and frame uploads, including exit handlers. |
| `AuroraCsmBios.c` `INT 13h AH=48h` | **Bug**: hardcoded `Cyl=1024, Heads=16, Spt=63` (504 MiB) with valid-CHS flag `0x0002`, contradicting `AH=08h` (`128/63` or MBR `255/63`) on `3072 MiB` disks. | Patched `AH=48h` to use `BiosResolveDriveEx` / `BiosComputeHddChs` and report matching `Cyls`, `Heads`, `Spt`, and 64-bit `TotalSecs`. |
| `AuroraCsmBios.c` `INT 13h AH=42h/43h` | `Lba * SectorSize` lacked pre-multiply range check against `DiskSize / SectorSize`. | Added `Lba >= DiskSize / SectorSize` and subtraction-safe `Total64 > DiskSize - ByteOff`. |
| `AuroraCsmStorage.c` PIIX3 IDE (`8086:7010`) | `BuildIdentifyHdd` sets `Lba28 = 6,291,456` (limit `128 GiB`), `LBA48 W[100..103] = 6,291,456`, `IdeGeometry = 6241/16/63`; PIO & BM-DMA use `CSM_U64` byte offsets. | Verified 64-bit safe; no patch needed. |
| Aura EL2 `hv_xfer.c` & host `xfer.py` (`a9c62568`) | `OPEN_BLK` returns 64-bit `SIZE_LO/SIZE_HI`; `PREAD` uses 64-bit `FOFF_LO/FOFF_HI` and `os.pread(fd, to_read, foff)` without `max_stream_bytes` cap. | Verified 64-bit safe; no Aura change needed. |

**Sizing conclusion**: `3072 MiB` is safe across all layers with the fixes above, fits installed Windows 2000 Pro SP4 or Windows XP Pro SP3 with NTFS headroom, stays below 1024 translated BIOS cylinders (`780/128/63` or `391/255/63`), and stays below 28-bit LBA (`128 GiB`).

### 3.4 ACPI & CPU (`AuroraCsmAcpi.c`, `AuroraCsmDsdt.asl`, `AuroraCsmMmu.c`)

- Publishes RSDP v2 (`0xE0000`, valid ACPI 1.0 20-byte checksum + 32-bit `RSDT` and 36-byte `XSDT`), FADT rev 3 (`PM1a 0x600/0x604`, `PM_TMR 0x608`, `GPE0 0x620`, `SCI_INT = 9`, `SMI_CMD = 0xB2` with `ACPI_ENABLE = 0xF1` setting `SCI_EN`, `RESET_REG = 0xCF9/0x06`, `HW_REDUCED_ACPI = 0`), MADT rev 2 (`PCAT_COMPAT = 1`, LAPIC `0xFEE00000`, IOAPIC `0xFEC00000`, ISO `IRQ0 -> GSI2` and `IRQ9 -> GSI9`), HPET (`0xFED00000`), and DSDT rev 2 (`PCI0`, `LPC0` + `LNKA..LNKD`, `PICP`/`APCP`, `KBD`/`MOU`/`COM1`).
- **Expected non-fatal NT5 Device Manager items**:
  - `Device (CPU0)` uses `_HID "ACPI0007"` (ACPI 4.0) instead of legacy `Scope (\_PR) { Processor (...) }` -> unclaimed ACPI node on NT5 (HAL still boots via MADT/UP).
  - `Device (HPET)` (`PNP0103`) -> no inbox NT5 driver (HAL uses PIT/RTC/PM_TMR/LAPIC).
- `CPUID` reports `GenuineIntel` (`0x000206A7`), `FPU..SSE2`, `PAE`, `PSE`, `PGE`, `APIC`, `SYSENTER/SYSEXIT`, `NX`, and `HTT = 0` for `NumVcpus = 1`.

#### Calendar and CMOS

The NT overlay uses the same calendar for BIOS INT 1Ah and the CMOS
clock. The original calendar wrapped days 29–31 back to 1–3. The overlay
validates the UEFI date and advances through month and year boundaries
including leap days over the supported 2000–2099 range. This changes only
the guest clock. The fallback for an unavailable UEFI clock is unchanged.

After initializing equipment and RAM, the overlay sums CMOS bytes
`0x10`–`0x2D` and stores the high and low bytes in `0x2E` and `0x2F`.
Both NT5 PC HALs use that checksum to select the century at `0x32`.
Without it, Windows 2000 on the J516c read zero at `0x37`. Both editions
reported 1601 and stalled before Explorer. Preserve the entire generated
overlay, including `AuroraCsmDevices.c`, when testing either profile.

### 3.5 Display

- **Default path**: PCI `00:02.0` (`1234:1111`, Bochs VGA, `16 MiB` LFB at `0xE0000000`, DISPI `0x01CE/0x01CF`) + VGA/VBE 3.0 Option ROM (`0xC0000`) with Mu’s V86 `CsmBiosRead`/`CsmBiosWrite`, `cld`, and Mode 12h 64-entry EGA DAC fix, presented over UEFI GOP.
  - Windows 2000 Pro SP4 inbox `vga.sys` drives Mode 12h (`640x480x16`); 32-bpp modes require a Bochs/VBE NT5 miniport.
  - Windows XP SP3 inbox `vgasave.sys` uses VBE 3.0 LFB (`640x480x32` .. `1280x1024x32`) via V86 `INT 10h`.
- **Native DCP panel (`--profile desktop`)**: Comes from `firmware/panel/build.py` (invoked by `desktop.py`). Requires `G9GpuAdmitted`, exact `3456x2234` BGRA handoff, and `32 MiB` LFB aperture; otherwise `G9PanelStart` refuses safely and UEFI GOP continues.

The fresh desktop overlay with `--game-render` also wires the
[DXP1 status and step interface](../drivers/panel/README.md) to the DCP
poll loop. Windows can queue one 25-nit brightness step. Firmware waits
for feedback before reporting the new level. The panel can scan out at
120 Hz while the guest continues to use its own VGA or VBE resolution.

The optional [offline graphics exercise](../tools/lab/README.md) uses
`--desktop-check`. Only predefined stage identifiers and small numeric
results are forwarded from writes to the volatile test disk. Firmware
models COM1 discovery and modem loopback separately. The disk markers
provide no evidence that Windows has bound the serial driver.

The [benchmark](../tools/lab/bench.md) brackets its 30 measured swaps
with two write-through markers. Firmware records its own counter in
nanoseconds at those boundaries. The Windows performance counter runs
inside the interval and excludes both file writes. The two clocks can
disagree. For the rendering rate, use the 29 intervals between the 30
color clears accepted by the 320×240 renderer. This workload clears once
at the start of every frame. Firmware buffers the timestamps in RAM
and logs them only after the final timing marker. A missing or extra
clear invalidates the measurement. Keep the guest and outer firmware
intervals for diagnostics and record whether reference comparison ran.

The separate [picker exercise](../tools/lab/README.md#check-the-live-picker-on-the-already-associated-network)
uses `--picker-check --allow-live-radio --lab-join` on a fresh desktop
build with `--game-render`. Firmware accepts only five numeric Wi-Fi
results in that profile. The lab profile admits only scan and status
opcodes from the guest after preboot association. The guest cannot use
the control service to join a different network or disconnect.
The DHCP packet filter remains active for the duration of the boot.

### 3.6 SMC, Cooling & Input

- **SMC & cooling**: Reuses Mu’s `restart-power.patch` and `patch_cooling.py` read-only (4-tier graduated hysteretic workload guard, 4 °C zero-RPM margin, 4 ms telemetry-loss fail-safe floor, `CpuSleep` timer loop, guaranteed `CloseLegacyPower` on every terminal exit, `|` latch, 1.1 s `PowerRepublish`). Zero SMC writes from UEFI or x86. Pair with Aura `a9c62568` with `CSM_SMC=1 CSM_BOOST=1` for supervised heavy runs.
- **Input**: i8042 PS/2 keyboard (`PNP0303`) and mouse (`PNP0F13`). Apple `tpmtfw-j516c.bin` (`80468` bytes over HvXfer): validated strictly when present (fails closed on wrong size or read error); when absent (unless `--require-trackpad-fw` is set), skips `AuroraMtpHwInit` cleanly without probing ESP (`H->MtpReady = FALSE`, `GXP_CAP_TRACKPAD = 0`). NT5 `i8042prt.sys` negotiates IntelliMouse (`MouseId = 3`), delivering native PS/2 wheel packets while suppressing `G9TP` accumulation.

### 3.7 Wi-Fi, Offline PCnet & AGX

- **Default `--profile base`**: Wi-Fi OFF, PCnet OFF, AGX OFF, JIT OFF (`GXP_CAP_WIFI = 0`, `GXP_CAP_GPU = 0`). Zero radio blobs, zero GPU shaders, zero credentials.
- **Opt-in `--profile desktop --offline`** (or `--from-overlay`):
  - Composes via `firmware/desktop.py` read-only, supporting `--offline` (default), `--offline-pcnet` (in-memory `CSM_PXE_TEST_SERVER` on AMD PCnet-PCI `1022:2000`, with inbox `pcntn5m.sys` on Windows 2000 SP4 and `pcntpci5.sys` on XP SP3, with zero external network/radio), `--compare` / `--compare-groups`, `--game-render` / `--render-probe` / `--depth-probe`, and `--jit` / `--jit-x87`.
  - Offline hardening strips `Ops.WebSend`, `Ops.WebPoll`, all `TempSave`, all `TempSend` captures, and `G9Startup`/`G9BootJoin`.
  - AGX (`G9R1` at `0x50A0..0x50B0`) remains J516c G15C-only (`T6031` board `0x46`), reserves `1600 + 32 MiB` until full reboot, fails closed without silent CPU fallback, and sets `GXP_CAP_GPU` in `GXP1` only when `G9GpuAdmitted == TRUE`.
- **J516c desktop translation**. Add `--jit-user` to a fresh `--jit --game-render` build to translate paged, flat, 32-bit user code before a 3D surface opens. BIOS and kernel code stay interpreted. The shared single-CPU, software-MMU and block eligibility checks still apply. Verify that `native` increases in `G9PROFILE` before reporting translation. Only the four-plane VGA boot path coalesces dirty frames at 100 ms. VBE, 3D and input retain their own timing.
- **XP x64 offline test**. Use `--offline-e1000` for the 82540EM adapter with the same in-memory peer. This requires a fresh `winxp64` desktop overlay. Choose only one offline adapter. Follow the [multiprocessor procedure](smp.md) for the matching disk, interpreter and processor count.
- **Operator-directed radio check**. A fresh i386 desktop build with `--allow-live-radio` starts the onboard adapter and keeps its matching `j516wifi.bin` in the private output. Manual selection uses the Windows picker. The additional `--lab-join` flag enables a single pre-OS profile request and limits the guest to DHCP. It requires the [supervised handoff](../tools/lab/README.md#supervised-j516c-radio-check). Never mix either mode with an offline adapter or a supplied overlay. Keep capture and disk transfer back to the host disabled throughout.

## 4. Pre-Implementation Failure Modes (Documented Before Code)

1. **FM-01 — Wrong target / non-J516c board**: `prepare.py` locks `--target j516c` against the local target catalog; `GxpPublishBiosIdentity` verifies live `/chosen/chip-id == 0x6031` and `/chosen/board-id == 0x46` via `dt_get_prop` and leaves `0x000FD080` zeroed on absence or mismatch.
2. **FM-02 — Internal physical storage exposure (`ANS`)**: `prepare.py` evaluates pinned `mu:Platform/Features.py` and refuses if any of the five `ANS` flags is enabled; `DiscoverAndOpenIso` is HvXfer-only; `ExternalUsbBoot = FALSE`.
3. **FM-03 — `> 2 GiB` / `>= 4 GiB` disk truncation or silent EOF zero-fill**: `GxpSeedRamDiskFromXfer` uses 64-bit offsets/remaining bytes and fails closed on `St != 0 || Got == 0 || Got > Chunk`, size mismatch, or missing `0x55 0xAA` MBR.
4. **FM-04 — `INT 13h` geometry/LBA mismatch on `3072 MiB` disks**: `AH=48h` uses `BiosResolveDriveEx`/`BiosComputeHddChs`; `AH=42h/43h` checks `Lba < DiskSize / SectorSize` before multiply.
5. **FM-05 — Missing optional ISO aborts HDD-first preinstalled boot**: Tolerates absent `<guest>.iso` on `AURORA_CSM_BOOT_HDD_FIRST`, seeds `H->Iso.XferBase/XferWin/XferWinSize` from the HDD stream while keeping `H->Iso.SizeBytes = 0`, and skips ISO `CLOSE` when `SizeBytes == 0`.
6. **FM-06 — HvXfer stream tag collision**: Updates both `XferOpenBlk` (`Tag = 2u`) and seed open/close atomically with exact match count `2`, closing via `Disk.XferStreamTag`.
7. **FM-07 — `GXP1` slot overlap or loss across guest restart**: `_Static_assert` verifies `[0xD080..0xD0A0) <= CSM_BIOS_APM_ENTRY`; `GxpPublishBiosIdentity` executes inside `RestartGuest:` after `CsmMachineInit` and zeroes `0xD080..0xD09F` before checking DT props.
8. **FM-08 — Offline build leaks `G9WB`, `TempSave`, capture, or live radio**: Offline transform suppresses `Ops.WebSend`, `Ops.WebPoll`, `G9Startup`, `G9BootJoin`, frame capture, backtick `TempSave`, and exit `TempSave`, and asserts all six post-conditions before writing output.
9. **FM-09 — RAM fallback exceeds requested `512 MiB`**: Descending table `512 -> 384 -> 256 -> 128 MiB` never retries above `ReqRamMiB`.
10. **FM-10 — SMC/cooling regression or stranded fan session**: Applies Mu’s `restart-power.patch` and `patch_cooling.py` verbatim (or verifies the `// Glass9x cooling reliability patch v1` marker on `--from-overlay`) and keeps `CloseLegacyPower` on every terminal exit.
11. **FM-11 — Output inside Git or sibling mutation**: Refuses symlinks, existing outputs, and outputs inside GlassXP, Mu, Glass, or any input directory under `umask 077`.
12. **FM-12 — Trackpad firmware ESP scan or corrupt blob**: Enforces exact `80468`-byte size/read when present; skips `AuroraMtpHwInit` cleanly when absent unless `--require-trackpad-fw` is set.
13. **FM-13 — Source drift in pinned Mu or the local overlay**: Verifies Mu commit `f868b59b1eaf0139c66b9bb896fa5cf1a0cae5de`, `source.json` digests, exact anchor match counts, and brace balance.
14. **FM-14 — Unintended live radio or credentials**: Offline is default across all profiles; `--profile base` needs zero radio blobs, shaders, or credentials; `--allow-live-radio` is explicitly opt-in and incompatible with `--offline` or `--offline-pcnet`.

## 5. Repeatable Invocation

Run from the GlassXP repository root with `umask 077` and `$PRIVATE` pointing to a fresh private directory outside all Git repositories.

### 5.1 Fail-Safe Base Overlay (`base`, offline, zero blobs)

```sh
set -eu
umask 077
python3 -B firmware/prepare.py \
  --target j516c \
  --guest winxp \
  --mu "$MU" \
  --out "$PRIVATE/winxp-base"
```

Use `--guest win2k` for Windows 2000 Pro SP4 (`win2k.hdd`). Defaults: `--profile base`, `--offline`, `--ram-mib 512`, `--disk-mib 3072`.

### 5.2 Desktop Offline Overlay (PCnet Test Server + AGX Render Comparison + JIT)

Follow the [AGX build instructions](agx.md) to create `$GPU_LIB` with its matching `gpu.json` receipt. Point `$GLASS` at the pinned modern Glass checkout and `$RADIO` at the private J516c wireless package. The builder stages the radio inputs for the desktop profile even when network access stays off.

```sh
set -eu
umask 077
python3 -B firmware/prepare.py \
  --target j516c \
  --guest winxp \
  --profile desktop \
  --offline \
  --offline-pcnet \
  --game-render \
  --compare \
  --jit \
  --jit-x87 \
  --mu "$MU" \
  --glass "$GLASS" \
  --radio "$RADIO" \
  --gpu "$GPU_LIB" \
  --out "$PRIVATE/winxp-desktop"
```

#### Timing and scanout on the J516c

For the offline performance run, first build the wide readback library.
Use the pinned Glass ARM64 engine and the G15C game sampler shader bundle.
The [readback builder](agx.md) copies the local AGX sources into a temporary directory,
checks the platform source digest, and invokes the original builder there.
It preserves the render bundle, protocol layout, engine and all pixel checks.

```sh
umask 077
python3.12 -B firmware/agx_readback.py "$GLASS" "$ENGINE" \
  "$SHADER" "$PRIVATE/nt5-readback"
GPU_LIB="$PRIVATE/nt5-readback/gpu.lib"
for guest in win2k winxp
do
  python3.12 -B firmware/prepare.py --target j516c --guest "$guest" \
    --profile desktop --offline --offline-pcnet --require-trackpad-fw \
    --game-render --compare --compare-groups --jit --jit-x87 --jit-user \
    --desktop-check --nt-clock --scanout-workers 2 \
    --mu "$MU" \
    --glass "$GLASS" --radio "$RADIO" --gpu "$GPU_LIB" \
    --out "$PRIVATE/$guest-timed"
done
```

The [NT timer option](../firmware/nt_clock.md) and scanout workers require
fresh offline desktop checks. Omit both for the previous CPU policy.
The [lab workflow](../tools/lab/README.md) records the guest and firmware
digests and compares timestamps over the same frame boundaries.

The NT Standard PC HAL still receives one x86 processor. The BSP alone
executes guest instructions and owns firmware services, devices, cooling
and panel writes. A multiprocessor guest would need a different HAL,
interrupt routing and separate JIT, graphics and power qualification.
Increasing the virtual CPU count alone would disable existing services.

For scanout, Aura enumerates live same-cluster P cores. Mu starts at most
two idle cores through PSCI with filtered memory mappings. They compare
disjoint rows in cached RAM, then wait for the next job. The BSP joins
before modifying the shadow or allowing the guest to resume. It packs
only the changed spans and checks rotating rows against a scalar result.
The original presenter handles the first frame, mode changes without a
valid shadow and downscaling. Thermal delay suspends dispatch to helpers.
A timeout requires confirmed CPU parking before serial fallback. An
unconfirmed park stops the session before shared memory can be reused.

#### Using a previous desktop overlay

Adapt an already-composed read-only `desktop.py` overlay directly into a new private NT5 overlay.

```sh
set -eu
umask 077
python3 -B firmware/prepare.py \
  --target j516c \
  --guest winxp \
  --profile desktop \
  --offline \
  --from-overlay "$PRIVATE/shared-overlay" \
  --mu "$MU" \
  --out "$PRIVATE/winxp-from-overlay"
```

### 5.3 Apply Overlay to a Disposable Pinned Mu Tree

On a clean disposable Mu checkout at `f868b59b1eaf0139c66b9bb896fa5cf1a0cae5de` (never flash):

```sh
test "$(git -C "$FRESH_MU" rev-parse HEAD)" = f868b59b1eaf0139c66b9bb896fa5cf1a0cae5de
test -z "$(git -C "$FRESH_MU" status --porcelain)"
cp -R "$PRIVATE/winxp-base/base/Silicon/." "$FRESH_MU/Silicon/"
cp -R "$PRIVATE/winxp-base/overlay/." "$FRESH_MU/Silicon/Apple/AppleSiliconPkg/Application/AuroraCsm/"
# Base offline build (all 5 ANS storage flags off, wireless off):
(cd "$FRESH_MU" && Tools/mu-build j516c --with csm --without storage --without wireless)
# Desktop build (all 5 ANS storage flags off, wireless DART handoff retained for desktop overlay):
# (cd "$FRESH_MU" && Tools/mu-build j516c --with csm --without storage --with wireless)
```

### 5.4 End-to-End Composition & Host-Compiled Smoke Check

```sh
python3 -B firmware/smoke_check.py \
  --mu "$MU" \
  --out "$PRIVATE/firmware-smoke"
```

Pass `--sample-desktop-overlay "$PRIVATE/shared-overlay"` optionally to also run the smoke check over an existing read-only `desktop.py` overlay without reading any binary blobs.

## 6. Qualification Status

See the [physical run record](j516c.md) for the paired firmware, MPS HAL issue, thermal recovery and Windows results. While fan ownership is pending, the NT overlay polls 1.05 seconds after the preceding controller call returns. The steady interval is two seconds. With a stopped rotor the additional delay is 4 ms at 74 °C and 10 ms at 79 °C. Missing tachometers retain a 4 ms floor and 10 ms at 74 °C. The original thermal tiers and telemetry-loss guard can require a longer delay. The ARM64 controller retains the transition deadline, second moving sample, ownership checks and release procedure.


| Target / Profile | Composition & Storage-Flag Audit | Host C11 Smoke Harness | Mu UEFI `.fd` Build | Physical J516c Boot |
| --- | --- | --- | --- | --- |
| J516c `win2k` (`base`, 512 MiB RAM, 3072 MiB IDE, offline) | Host-verified via `firmware/smoke_check.py` | Host-verified (`GXP1`, 3072 MiB 64-bit seed/I/O, `AH=48h`, offline suppression, cooling) | Untested here | Untested |
| J516c `winxp` (`base`, 512 MiB RAM, 3072 MiB IDE, offline) | Host-verified via `firmware/smoke_check.py` | Host-verified (`GXP1`, 3072 MiB 64-bit seed/I/O, `AH=48h`, offline suppression, cooling) | Untested here | Untested |
| J516c `desktop --offline` (`--from-overlay` or `desktop.py`) | Host-verified via `firmware/smoke_check.py` (when overlay/inputs provided) | Host-verified (`GXP1` AGX/offline caps, `WebSend`/`WebPoll`/`TempSave` suppression, 3072 MiB seed/I/O) | Both guest profiles built | Both pre-OS disk checks passed. See [J516c](j516c.md) for guest startup. |
