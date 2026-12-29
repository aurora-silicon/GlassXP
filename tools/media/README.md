# GlassXP NT5 Media Audit (`tools/media`)

Portable, zero-Python-dependency audit tools for validating GlassXP guest `.EXE`, `.SYS`, and `.DLL` binaries against original unmodified Microsoft installation ISOs:

- **`audit_x64.py`**: Primary **Windows XP Professional x64 Edition SP2 (NT 5.2 AMD64)** `/AMD64/` media, PE32+ driver ABI, and genuine OS export verification.
- **`nt5_media_audit.py`**: Retained **Windows 2000 Professional SP4 (NT 5.0 x86)** and **Windows XP Professional SP3 (NT 5.1 x86)** `/I386/` regression verification.

Both scripts share the same strict read-only ISO/CAB whitelist engine, PE32/PE32+ parser, import/forwarder resolver, and INF / `TXTSETUP.SIF` inventory implementation.

## Requirements

- **Python 3.9+** (standard library only; no `pip` dependencies).
- One ISO9660 extraction tool on `PATH` (auto-detected in order):
  - `xorriso` (preferred), `7zz`, `7z`, or `bsdtar`.
- One Microsoft CAB extraction tool on `PATH` (auto-detected in order):
  - `cabextract`, `7zz`, `7z`, or `bsdtar`.
  - Legacy `SZDD` compressed `/I386/` files are decompressed in pure Python.

## Strict Read-Only Whitelist Policy

The tool never mounts ISOs, never extracts entire ISOs, never reads installed Windows disks, and never touches keys, credentials, or answer files.

1. **ISO validation**: Verifies the input is a regular file with an ISO9660 Primary Volume Descriptor (`CD001` at offset `0x8001`).
2. **Directory listing only**:
   - `/` (root): checked **by filename presence only** for vanilla OS/SP markers (`CDROM_NT.5`, `CDROM_IP.5`, `CDROMSP4.TST`, `WIN51`, `WIN51IP`, `WIN51IP.SP3`, `WIN51AP`, `WIN51AP.SP2`, etc.). Root marker file contents are never read.
   - `/I386/` (in `nt5_media_audit.py`) or `/AMD64/` (in `audit_x64.py`): top-level filenames only. Subdirectories (`$OEM$`, `DOCS`, `SUPPORT`, `VALUEADD`, etc.) are never traversed or extracted, and `audit_x64.py` never touches `/I386/` WOW64 files.
3. **Allowed `/I386/` or `/AMD64/` extractions only**:
   - Required PE binaries: `*.DLL`, `*.DL_`, `*.EXE`, `*.EX_`, `*.SYS`, `*.SY_`, `*.DRV`, `*.DR_`, `*.OCX`, `*.OC_`.
   - Driver / Service Pack CABs: `SP4.CAB`, `SP3.CAB`, `SP2.CAB`, `SP1.CAB`, `DRIVER.CAB` (`SP2.CAB`, `SP1.CAB`, `DRIVER.CAB` on AMD64; indexed via pure-Python CAB header parsing; only explicitly needed members are extracted).
   - Setup manifest: `TXTSETUP.SIF` (arch-scoped file rename table, `[SCSI.Load]`, `[HardwareIdsDatabase]`).
   - Network INFs: `NET*.INF` / `NET*.IN_`.
   - Storage INFs: `MSHDC`, `SCSI`, `PNPSCSI`, `SCSIDEV`, `DISK`, `CDROM`, `FDC`, `FLPYDISK`, `USBSTOR`, `SBP2`, `VOLUME`, `VOLSNAP`, `MPIO`, `ATAPI`, `PCIIDE`, `INTELIDE`, `VIAIDE`, `ALIIDE`, `CMDIDE`, `SISIDE`, `TOSIDE` (`.INF` / `.IN_`).
4. **Explicit denylist (defense in depth)**: `WINNT.SIF`, `UNATTEND.TXT`, `UNATTEND.UDF`, `SETUPP.INI`, `EULA.TXT`, `PIDGEN.*`, `DPCDLL.*`, `OEMBIOS.*`, `WPA.DBL`, and `*.KEY`/`*.LIC`/`*.PEM`/`*.PFX`/`*.BAT`/`*.CMD`/`*.REG`.
5. **Audit trail**: Every ISO path actually extracted is recorded in `whitelist_audit.extracted_iso_paths` in the JSON output.

Inspect the exact policy at any time:

```sh
python3 tools/media/audit_x64.py --show-whitelist
python3 tools/media/nt5_media_audit.py --show-whitelist
```

## Exact Usage

Run from the `GlassXP` repository root (or call the scripts by absolute path from anywhere).

### AMD64 NT 5.2 (Windows XP Professional x64 SP2) — `audit_x64.py`

#### 1. Audit PE32+ guest drivers and apps against original XP x64 SP2 ISO (with digest check & full inventories)

```sh
python3 tools/media/audit_x64.py \
  --xp64-iso "$PRIVATE/xp64.iso" \
  --expected-sha1 cd9479e1dbad7f26b8bdcf97e4aa71cbb8de932b \
  --guest build/x64 \
  --json results/xp64-media-audit.json \
  --markdown results/xp64-media-audit.md \
  --verbose
```

#### 2. Fast PE32+ kernel driver ABI + import-only check (`--drivers-only`, skipping INF inventories)

```sh
python3 tools/media/audit_x64.py \
  --xp64-iso "$PRIVATE/xp64.iso" \
  --guest build/x64 \
  --drivers-only \
  --no-inventory \
  --no-iso-hash
```

#### 3. Standalone XP x64 SP2 inbox NIC & storage media inventory

```sh
python3 tools/media/audit_x64.py \
  --xp64-iso "$PRIVATE/xp64.iso" \
  --inventory-net \
  --inventory-storage \
  --json results/xp64-media-inventory.json \
  --markdown results/xp64-media-inventory.md
```

### i386 NT 5.0 / 5.1 (Windows 2000 SP4 & XP SP3 Regression) — `nt5_media_audit.py`

### 1. Audit guest binaries against both vanilla Windows 2000 SP4 and XP SP3 ISOs (with full PCI NIC & storage inventories)

The auditor walks subdirectories. After `make verify`, keep `build/x64` for the AMD64 command above and stage a fresh i386 directory for this run. The check still rejects any AMD64 binary misplaced in an i386 directory.

```sh
x86_build=$(mktemp -d "$PRIVATE/i386.XXXXXXXX")
rsync -a --exclude=/x64/ build/ "$x86_build/"
python3 tools/media/nt5_media_audit.py \
  --w2k-iso "$PRIVATE/2000.iso" \
  --xp-iso  "$PRIVATE/xp.iso" \
  --guest "$x86_build" \
  --json results/nt5-media-audit.json \
  --markdown results/nt5-media-audit.md \
  --verbose
```

### 2. Fast PE + import-only check on a single binary (skipping INF inventories)

```sh
python3 tools/media/nt5_media_audit.py \
  --w2k-iso /path/to/2000.iso \
  --xp-iso  /path/to/xp.iso \
  --guest build/GXPBUS.EXE \
  --no-inventory \
  --no-iso-hash
```

### 3. Audit multiple specific `.EXE`, `.SYS`, and `.DLL` targets (including sibling guest DLLs)

```sh
python3 tools/media/nt5_media_audit.py \
  --iso /path/to/2000.iso \
  --iso /path/to/xp.iso \
  --guest build/GXPBUS.EXE \
  --guest build/GXP.SYS \
  --guest build/graphics/GXPGPU.DLL \
  --strict-warnings
```

### 4. Standalone media inventory (network PCI IDs + storage INF / `TXTSETUP.SIF` only)

```sh
python3 tools/media/nt5_media_audit.py \
  --w2k-iso /path/to/2000.iso \
  --xp-iso  /path/to/xp.iso \
  --inventory-net \
  --inventory-storage \
  --json results/media-inventory.json \
  --markdown results/media-inventory.md
```

### 5. Force a specific extraction backend

```sh
python3 tools/media/nt5_media_audit.py \
  --iso-tool 7z \
  --cab-tool 7z \
  --w2k-iso /path/to/2000.iso \
  --guest build/GXPBUS.EXE
```

### Exit Codes

- `0`: All PE header checks, media identity checks, and import resolutions passed.
- `1`: One or more guest PE compatibility checks, media target checks, or import resolutions failed.
- `2`: Usage error, missing extraction tool, unreadable/invalid ISO, or whitelist violation.

## What Is Checked

### PE Machine, Version, Header & NT5 Loader Checks (`pe_audit.py`)

- **Architecture & Container**:
  - i386 (`nt5_media_audit.py`): Valid DOS/PE headers, COFF `Machine == 0x014C` (`I386`), PE32 magic `0x010B`, `IMAGE_FILE_EXECUTABLE_IMAGE`.
  - AMD64 (`audit_x64.py`): Valid DOS/PE headers, COFF `Machine == 0x8664` (`AMD64`), PE32+ magic `0x020B`, `IMAGE_FILE_EXECUTABLE_IMAGE`, `IMAGE_FILE_32BIT_MACHINE` unset, warns if `IMAGE_FILE_LARGE_ADDRESS_AWARE` is unset.
- **OS & Subsystem Version**:
  - Windows 2000 (NT 5.0): `SubsystemVersion <= 5.0` and `OperatingSystemVersion <= 5.0` (hard loader failure above 5.0).
  - Windows XP x86 (NT 5.1): `SubsystemVersion <= 5.1` and `OperatingSystemVersion <= 5.1` (hard loader failure above 5.1).
  - Windows XP x64 SP2 (NT 5.2): `SubsystemVersion <= 5.2` and `OperatingSystemVersion <= 5.2` (hard loader failure on Vista 6.0+).
  - Win32 GUI/CUI apps must have `SubsystemVersion >= 3.10` (i386) / `>= 4.0` (AMD64).
- **Kernel Drivers (`.SYS`, plus `NATIVE`-subsystem `.DLL` display drivers on AMD64)**:
  - `Subsystem == NATIVE (1)` (for `.SYS`).
  - Valid non-zero PE `CheckSum` (verified via exact Windows `CheckSumMappedFile` / `MmLoadSystemImage` 16-bit fold-with-carry algorithm).
  - Base relocations:
    - i386: `IMAGE_FILE_RELOCS_STRIPPED` unset and non-empty `.reloc` directory.
    - AMD64: `IMAGE_FILE_RELOCS_STRIPPED` unset (empty `.reloc` allowed for pure RIP-relative drivers, matching genuine Microsoft XP x64 `.SYS` binaries), validates `.reloc` block bounds, and **rejects 32-bit `HIGHLOW`/`HIGH`/`LOW` relocations** in AMD64 kernel images (kernel modules load above 4 GB; only `DIR64` and `ABSOLUTE` padding are valid).
  - AMD64 PE32+ ABI checks (`audit_x64.py`):
    - Parses `.pdata` (`DIR_EXCEPTION` `RUNTIME_FUNCTION[]`, including `RUNTIME_FUNCTION_INDIRECT`), verifies sorted non-overlapping spans and mapped `UNWIND_INFO` structures, and **requires `UNWIND_INFO` Version 1** (Version 2 is Windows 8+).
    - Rejects missing `.pdata` when importing SEH/unwind-dependent APIs (`__C_specific_handler`, `ProbeForRead`, `ProbeForWrite`, `MmProbeAndLockPages`, etc.) and warns otherwise.
    - Rejects delay-load imports (`DIR_DELAY_IMPORT`) and static TLS (`DIR_TLS`) in kernel drivers.
    - Rejects x86-decorated `__stdcall`/`__fastcall` import names (`_Foo@8`, `@Foo@8`).
    - Verifies non-zero `AddressOfEntryPoint` inside an executable section, valid `FileAlignment`/`SectionAlignment`, page-aligned `ImageBase` (and canonical XP x64 8 TB user VA space for user `.EXE`/`.DLL`), and warns on W+X sections.
  - Rejects accidental imports of user-mode DLLs (`KERNEL32.DLL`, `NTDLL.DLL`, `USER32.DLL`, `ADVAPI32.DLL`, `MSVCRT.DLL`, `WOW64*.DLL`, etc.).
- **User Executables (`.EXE`) & Libraries (`.DLL`)**:
  - Enforces `IMAGE_FILE_DLL` consistency with extension.
  - Rejects CLR/.NET headers (not inbox on vanilla 2000/XP/XP x64).
  - Warns on stripped DLL relocations, implicit DLL TLS directories (NT5 `LoadLibrary` limitation), and mismatched non-zero checksums.

### Actual PE Import Resolution Against Original Media (`iso_media.py`, `nt5_media_audit.py`, `audit_x64.py`)

- Parses both **standard imports** (ILT with IAT fallback) and **delay-load imports** (RVA and legacy VA descriptors), by both **case-sensitive symbol name** and **ordinal**.
- Resolves exports from loose `/I386/` or `/AMD64/` files (`.DLL`/`.DL_`/`.EXE`/`.EX_`/`.SYS`/`.SY_`), `MSCF` CABs (`SP4.CAB` > `SP3.CAB` > `SP2.CAB` > `SP1.CAB` > `DRIVER.CAB` on x86; `SP2.CAB` > `SP1.CAB` > `DRIVER.CAB` on AMD64), and legacy `SZDD` compressed files, comparing PE `VS_FIXEDFILEINFO` versions when both loose and CAB copies exist. In AMD64 mode, only genuine `AMD64` `PE32+` OS binaries are accepted.
- **Multi-variant kernel & HAL verification**:
  - x86: `NTOSKRNL.EXE` checked against all present variants (`NTOSKRNL.EXE`, `NTKRNLMP.EXE`, `NTKRNLPA.EXE`, `NTKRPAMP.EXE`); `HAL.DLL` checked against all present PC/ACPI/MPS HAL variants (`HAL.DLL`, `HALACPI.DLL`, `HALAACPI.DLL`, `HALMACPI.DLL`, `HALAPIC.DLL`, `HALMPS.DLL`).
  - AMD64: `NTOSKRNL.EXE` checked against both UP and MP kernels (`NTOSKRNL.EXE`, `NTKRNLMP.EXE`); `HAL.DLL` checked against the unified ACPI APIC x64 `HAL.DLL` (with diagnostic hints when a driver accidentally imports x86-only HAL intrinsics like `KeGetCurrentIrql` or `READ_PORT_ULONG`).
  - Any symbol present in some variants but missing in others fails with `variant_mismatch`.
- **Forwarded export chains**: Follows PE export forwarders (e.g. `KERNEL32.DLL!HeapAlloc -> NTDLL.DLL!RtlAllocateHeap` or `#ordinal`) transitively across media DLLs with cycle detection.
- **Guest sibling binaries**: When multiple guest binaries are audited together, imports satisfied by another audited guest `.DLL` are verified against that sibling's export table and tagged `ok_guest_sibling`.

### Network PCI ID & Storage INF Inventory (`inf_inventory.py`)

- **Network PCI IDs**: Parses whitelisted `/I386/NET*.IN_` / `NET*.INF` files with `Class=Net`, expands `[Strings]` / `[Strings.0409]`, filters x86 model sections, resolves `ServiceBinary` `.SYS` drivers, checks driver presence in `/I386/` or CABs, and produces both a full `VEN:DEV` table and a quick readiness matrix for common PC/CSM/emulated NICs.
- **Storage Support**: Parses `/I386/TXTSETUP.SIF` (`[SCSI.Load]`, `[SCSI]`, `[BootBusExtenders.Load]`, `[HardwareIdsDatabase]`) for F6-less text-mode boot storage drivers AND whitelisted PnP storage INFs (`MSHDC.IN_`, `SCSI.IN_`, `PNPSCSI.IN_`, `USBSTOR.IN_`, `DISK.IN_`, `CDROM.IN_`, etc.), distinguishing text-mode boot support from PnP INF support (including `PCI\CC_0101` IDE, `PCI\CC_0106` AHCI, `PCI\CC_0108` NVMe, Intel PIIX/ICH, LSI/BusLogic SCSI, and `USB\Class_08`).

## Repeatable End-to-End Verification

Before running against real vanilla ISOs—or on CI hosts without Windows media—run the self-contained E2E verifier:

```sh
python3 tools/media/verify_e2e.py --artifact-dir results/media-audit-e2e
```

`verify_e2e.py` synthesizes realistic ISO9660 Windows 2000 Pro SP4 and Windows XP Pro SP3 test images (with real PE32 binaries, `VS_FIXEDFILEINFO`, MSZIP `.DL_`/`.SY_`/`.IN_` CABs, `DRIVER.CAB`/`SP4.CAB`/`SP3.CAB`, `SZDD`-compressed files, multi-variant kernels & HALs, forwarded and ordinal exports, `TXTSETUP.SIF`, network/storage INFs, plus decoy sensitive files `WINNT.SIF`, `UNATTEND.TXT`, `SETUPP.INI`, `$OEM$/SECRET.TXT`), audits both `build/GXPBUS.EXE` (if built) and synthetic pass/fail `.EXE`/`.SYS`/`.DLL` fixtures across available backends, verifies zero non-whitelisted reads, and writes verifiable JSON and Markdown artifacts.

## Files

- `audit_x64.py`: CLI entry point for Windows XP Professional x64 SP2 (NT 5.2 AMD64) media and PE32+ driver import/ABI verification.
- `nt5_media_audit.py`: CLI entry point for Windows 2000 SP4 / XP SP3 x86 regression audit, plus shared import/forwarder resolver and JSON/Markdown report generators.
- `pe_audit.py`: Pure-Python PE32/PE32+ parser, checksum calculator, `.reloc` & AMD64 `.pdata`/`UNWIND_INFO` verifier, `RT_VERSION` parser, and NT 5.0/5.1/5.2 compatibility checks.
- `iso_media.py`: Whitelist policy (`/I386/` and `/AMD64/`), ISO9660 PVD validator, `xorriso`/`7zz`/`7z`/`bsdtar` ISO backends, pure-Python CAB index & `SZDD` decoder, `cabextract`/`7zz`/`7z`/`bsdtar` CAB backends, and OS/SP detector.
- `inf_inventory.py`: Arch-aware NT5 INF / `TXTSETUP.SIF` parser, inbox PCI NIC inventory, and storage driver inventory.
- `verify_e2e.py`: Repeatable end-to-end verification suite covering both i386 (Win2k/XP) and AMD64 (XP x64 SP2) media & PE32+ ABI workflows, producing verifiable artifacts.
