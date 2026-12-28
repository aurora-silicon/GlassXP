# Offline NT 5 x86 SMP HAL/Kernel Staging (`smp_stage.py`)

`smp_stage.py` is a standalone CLI that prepares a private, disposable
3072 MiB FAT32 lab image for **Windows 2000 Professional SP4 (5.0.2195)** or
**Windows XP Professional SP3 (5.1.2600)** with matching Service Pack
multiprocessor kernel (`NTKRNLMP.EXE` on 2000, `NTKRPAMP.EXE` on XP) and HAL (`HALMPS.DLL`, default, or
`HALMACPI.DLL`, opt-in) selected via `BOOT.INI` `/kernel=` and `/hal=`.

It never mounts or modifies the input disk, never patches Microsoft binaries,
never alters licensing or activation state, preserves the original `BOOT.INI`
entry and existing GlassXP Startup/desktop check artifacts intact, and fails
closed on any version, checksum, import/export, geometry, or ACPI mismatch.

## Prerequisites

- Host tools: `python3` (3.10+ or 3.12), `mtools` (`mtype`, `mcopy`, `mdir`,
  `mattrib`), `7z`, `hivexsh`, and `xorriso` (when staging from `--iso`).
- Inputs (kept read-only, `chmod 400`, outside Git):
  - A powered-off 3072 MiB FAT32 lab image (single active partition at LBA 63),
    such as a round6 desktop-check copy (`w6b.raw` / `x6b.raw`) or a clean
    checkpoint (`clean.raw`).
  - The matching pinned installation disc (`2000.iso` / `xp.iso`, verified by
    SHA-256 against [docs/media.md](../../docs/media.md)), or `--from-driver-cache`
    using the guest's installed `WINNT/Driver Cache/i386/sp4.cab` / `sp3.cab`.
- Output: a **new** private directory (`umask 077`, mode `0700`) outside any
  Git repository and without `@@` in its path.

## Exact Staging Invocations

### Preferred MPS Multiprocessor Path (ACPI disabled, `HALMPS.DLL`)

```sh
umask 077
python3.12 -B tools/lab/smp_stage.py 2000 "$PRIVATE/w6b.raw" \
  "$PRIVATE/win2k-mps" --iso "$PRIVATE/2000.iso"

python3.12 -B tools/lab/smp_stage.py xp "$PRIVATE/x6b.raw" \
  "$PRIVATE/winxp-mps" --iso "$PRIVATE/xp.iso"
```

Each invocation writes a read-only (`0400`) disposable image (`win2k.hdd` or
`winxp.hdd`) and a `0600` provenance receipt (`receipt.json`) inside the new
private output directory.

### Optional Switches

- **Stage without the ISO** (extracting and hash-verifying directly from
  `WINNT/Driver Cache/i386/sp4.cab` or `sp3.cab` on the input disk):
  ```sh
  python3.12 -B tools/lab/smp_stage.py 2000 "$PRIVATE/w6b.raw" \
    "$PRIVATE/win2k-mps" --from-driver-cache
  ```
- **Read-only preflight check** (validates input disk, PE versions, ACPI state,
  and `BOOT.INI` without copying 3 GiB):
  ```sh
  python3.12 -B tools/lab/smp_stage.py xp "$PRIVATE/x6b.raw" \
    --iso "$PRIVATE/xp.iso" --check-only
  ```
- **Keep the original boot entry as default** (SMP stays selectable in the
  NTLDR menu): add `--default original`.
- **Cap logical processors in `BOOT.INI`**: add `--numproc 2` (accepts `1..32`).
- **Adjust NTLDR menu timeout**: add `--timeout 2` (default `2`, accepts `0..30`).
- **ACPI Multiprocessor HAL (`HALMACPI.DLL`)**: add `--hal macpi`. Fails closed
  unless the input disk actually has ACPI installed (`acpi.sys` present,
  `Services\ACPI\Start == 0`, and `Enum\ACPI_HAL` present). Use
  `--allow-non-acpi-macpi` only for explicit negative-control experiments.

## Pinned Service Pack Binaries Verified by `smp_stage.py`

All binaries are extracted verbatim from unmodified Microsoft media and checked
for x86 PE32 machine/subsystem, relocations, exact `CheckSumMappedFile`
checksum, `RT_VERSION` `FileVersion`/`ProductVersion`/`OriginalFilename`,
pinned SHA-256, and full bi-directional `NTKRNLMP.EXE` ↔ `HAL*.DLL`
import/export compatibility:

| Edition | File | Version | SHA-256 |
| --- | --- | --- | --- |
| 2000 SP4 | `NTKRNLMP.EXE` | `5.0.2195.6717` | `4b7dfd1c2ad3213eeab5d70edab865d0a9a4d60344aa15ce3d70c04eab2dd16f` |
| 2000 SP4 | `HALMPS.DLL` | `5.0.2195.6691` | `1a5d0ad6fc56a029980a634a6b3b275ce07afc0fd7816f517bf6258f6a0ca817` |
| 2000 SP4 | `HALMACPI.DLL` | `5.0.2195.6691` | `869542caf5780041f2f14d621c335d016155819d191440acc028bfe51eda8ca5` |
| 2000 SP4 | `kernel32.dll` (unmodified `SP4.CAB`) | `5.0.2195.6688` | `0dd366a7d74b47585979b496ebf918ff143c4df3ca40eb37e2d2d6d36b80cbad` |
| 2000 SP4 | `ntdll.dll` (unmodified `SP4.CAB`) | `5.0.2195.6685` | `9ae83d1944415cdba067ae76ae554c5803a0135eace1240e7ebe3023c2101761` |
| 2000 SP4 | `win32k.sys` (unmodified `SP4.CAB`) | `5.0.2195.6708` | `f36bd8eb8251a3e5d22c539aa64636f4dc96e9f218b637f3253f667172b95c76` |
| XP SP3 | `NTKRPAMP.EXE` | `5.1.2600.5512` | `745f710fa3788db04e1f4370b75fee8b25bd64877fb2e4244a3c54eef061968e` |
| XP SP3 | `HALMPS.DLL` | `5.1.2600.5512` | `e5a6b1fcd1a82161e4c9915ce2489112dacce985dbb3bd20b934ce253f7db143` |
| XP SP3 | `HALMACPI.DLL` | `5.1.2600.5512` | `034f6e289d979189553f44b7cf92e4f5c7a761248d50e22c9dcde8313654b279` |

Existing GlassXP kernel drivers (`GXP.SYS`, `GXPLAB.SYS`, `gxpvbe.sys`) were
audited against both `NTKRNLMP.EXE` + `HALMPS.DLL` and `HALMACPI.DLL` on both
editions with zero missing imports.

## `BOOT.INI` Layout and Fallback Preservation

NTLDR selects the **first** entry under `[operating systems]` whose ARC path
matches `default=multi(0)disk(0)rdisk(0)partition(1)\WINNT`. By default
(`--default smp`), `smp_stage.py` inserts the SMP entry immediately above the
verbatim original entry (preserving `GXPHAL.DLL` on round6 images or the stock
entry on clean checkpoints):

- **Windows 2000 SP4 (`--hal mps`)**:
  ```ini
  multi(0)disk(0)rdisk(0)partition(1)\WINNT="Microsoft Windows 2000 Professional (MPS SMP)" /kernel=NTKRNLMP.EXE /hal=HALMPS.DLL /fastdetect /sos /bootlog
  ```
- **Windows XP SP3 (`--hal mps`)**:
  ```ini
  multi(0)disk(0)rdisk(0)partition(1)\WINNT="Microsoft Windows XP Professional (MPS SMP)" /noexecute=optin /pae /kernel=NTKRPAMP.EXE /hal=HALMPS.DLL /fastdetect /sos /bootlog
  ```

Original `WINNT/system32/ntoskrnl.exe`, `hal.dll`, `GXPHAL.DLL` (when present),
`GXPOBS.EXE` (when present), and `Startup/GXPLAB.CMD` (when present) are
hash-verified untouched before and after staging.

## Specific Obstacles Identified and Resolved

1. **Windows 2000 SP4 `STOP: 0xC0000249 (STATUS_IMAGE_MP_UP_MISMATCH)`**:
   - During uniprocessor installation of Windows 2000, Microsoft Setup replaces
     x86 `LOCK` prefixes (`0xF0` → `0x90` NOP) on disk at every address in the
     PE `IMAGE_LOAD_CONFIG_DIRECTORY.LockPrefixTable` of `kernel32.dll` (5
     sites), `ntdll.dll` (7 sites), and `win32k.sys` (6 sites).
   - Booting `NTKRNLMP.EXE` + `HALMPS.DLL` with `> 1` active CPU immediately
     bugchecks `0xC0000249` if those UP-stripped binaries remain on disk.
   - Microsoft's own `2000.iso/I386/HAL.INF` (`[MP.CopyFiles]`) restores
     `kernel32.dll`, `ntdll.dll`, `win32k.sys`, and `winsrv.dll` alongside
     `ntkrnlmp.exe`. `smp_stage.py` restores the unmodified SP4 copies directly
     from verified `SP4.CAB` (also updating `dllcache` if cached there) without
     patching any binary. Because `LOCK` prefixes are valid on uniprocessor
     CPUs, the preserved original Standard PC (`GXPHAL.DLL`) fallback entry
     continues to boot cleanly.
   - Windows XP SP3 does not strip `LOCK` prefixes on disk (it applies UP NOP
     optimization in memory only when `KeNumberProcessors == 1`); `smp_stage.py`
     verifies zero stripped `0x90` entries on XP without touching those files.

2. **Intel MP 1.4 Topology (`sockets` vs `cores`) and 2-Socket Edition Caps**:
   - Under `qemu-system-i386 -M pc,acpi=off`, bare `-smp 2` defaults in QEMU 11
     to `sockets=1,cores=2,threads=1`. SeaBIOS's Intel MP 1.4 generator emits
     one MP Processor Entry per socket, so bare `-smp 2` exposes only 1 CPU
     (`LAPIC1` remains disabled and `NUMBER_OF_PROCESSORS=1`).
   - Passing `-smp 2,sockets=2,cores=1,threads=1` emits 2 MP Processor Entries
     and brings both CPUs online on both Windows 2000 SP4 and Windows XP SP3.
   - **Firmware implication**: For AuroraCsm with ACPI disabled, the MP
     Configuration Table must emit an enabled Processor Entry (`CPU_EN=1`,
     unique APIC ID, `CPU_BP=1` on BSP only) for each vCPU intended for
     `HALMPS.DLL`. Under MPS 1.4, both Windows 2000 Professional and Windows XP
     Professional bring up at most **2** sockets (confirmed in QEMU with
     `-smp 4,sockets=4,cores=1,threads=1`: CPUs 0 and 1 come online; CPUs 2 and
     3 remain cleanly parked).

3. **`HALMACPI.DLL` on Non-ACPI Lab Images (`w6b.raw` / `x6b.raw`)**:
   - Both `w6b.raw` and `x6b.raw` were installed with ACPI disabled
     (`WINNT/system32/drivers/acpi.sys` absent, `ControlSet001\Services\ACPI\Start=4`,
     `ControlSet001\Enum\ACPI_HAL` absent).
   - Empirically booting `HALMACPI.DLL` + `NTKRNLMP.EXE` on those non-ACPI
     disks under QEMU `-M pc,acpi=on` failed as expected: Windows 2000 SP4 hit
     `STOP: 0x0000007B (INACCESSIBLE_BOOT_DEVICE)` (both LAPICs enabled, no
     ACPI PCI/IDE root bus) and Windows XP SP3 entered an early reboot loop to
     the NTLDR recovery screen.
   - `smp_stage.py` therefore fails closed on `--hal macpi` unless the input
     disk passes the `acpi.sys` + `Services\ACPI\Start=0` + `Enum\ACPI_HAL`
     check.

4. XP SP3 uses the PAE multiprocessor kernel from the verified `SP3.CAB`.
   Staging keeps the original enabled DEP policy and requires a PAE and NX
   capable CPU. The original boot entry remains available.

## Offline QEMU `i386` Multi-CPU Test Command

Always clone the staged read-only `.hdd` to a disposable private scratch file
(`umask 077`, `-nic none`, no host shares, short relative QMP socket path):

```sh
umask 077
cd "$PRIVATE_RUN_DIR"
cp -c "$PRIVATE/win2k-mps/win2k.hdd" trial.raw && chmod 600 trial.raw
qemu-system-i386 \
  -M pc,acpi=off,usb=off,hpet=off \
  -cpu core2duo,+pae,+nx,-tsc \
  -m 512 \
  -smp 2,sockets=2,cores=1,threads=1 \
  -accel tcg,tb-size=256 \
  -display none -vga std -nic none \
  -serial file:serial.log -parallel none -monitor none \
  -qmp unix:qmp.sock,server=on,wait=off \
  -rtc clock=vm,base=localtime \
  -drive file=trial.raw,if=ide,index=0,format=raw,cache=writeback \
  -boot order=c
```

Inspect `info lapic 0`, `info lapic 1`, and `info registers -a` via QMP, and
verify `WINNT/ntbtlog.txt` records the selected MP kernel and `HALMPS.DLL`. Keep
all raw logs, screenshots, and guest disks strictly private outside Git.
