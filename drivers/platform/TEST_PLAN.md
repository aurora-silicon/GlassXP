# GXPPNP E2E Failure Modes and Test Plan

This document defines the failure modes and end-to-end (E2E) verification plan for `GXPPNP.EXE`, the shared NT 5 x86 present-only Plug and Play, resource, installed-driver and status inventory companion to `GXPBUS.EXE`.

Per repository policy (`AGENTS.md`), failure modes are documented prior to implementation, E2E verification on real disposable NT 5 guest disk copies is the authoritative test mechanism, and host cross-build checks are strictly distinguished from host-emulated and on-device guest runs.

## Scope and Targets

| Target Guest | Architecture | Role | Status |
| --- | --- | --- | --- |
| Windows 2000 Professional SP4 (NT 5.0.2195) | x86 (i386) | Primary NT 5.0 target | Cross-built only (guest E2E pending) |
| Windows XP Professional SP3 (NT 5.1.2600) | x86 (i386) | Primary NT 5.1 target | Cross-built only (guest E2E pending) |

`GXPPNP.EXE` must run from the same x86 binary on both targets without a C runtime DLL, without mutating disks or the registry, without fabricating Apple devices, and without emitting serial numbers, paths, or free-form names.

---

## Failure Modes Catalog

### 1. Binary Loader and NT 5.0 / NT 5.1 API Compatibility Failures

| ID | Failure Mode | Root Cause | Expected Handling / Mitigation |
| --- | --- | --- | --- |
| FM-API-01 | Loader failure on Windows 2000 Pro SP4 (`Entry Point Not Found` or `Not a valid Win32 application`) | Importing XP+/Vista+ APIs (e.g., `RegGetValueA`, `SetupDiGetDevicePropertyW`, `CM_MapCrToWin32Err`), setting subsystem > 5.0, or emitting i686/SSE instructions | Compile with `-march=i386`, `WINVER=0x0500`, `_WIN32_WINNT=0x0500`, `-ffreestanding -nostdlib`, subsystem `console:5.0`, OS version `5.0`, `--disable-dynamicbase`, `--disable-nxcompat`. Import only NT 5.0-present exports from `KERNEL32.dll`, `ADVAPI32.dll`, and `SETUPAPI.dll`. |
| FM-API-02 | `SPDRP_*` or `CM_*` flag mismatch on Windows 2000 | Querying XP-only `SPDRP_INSTALL_STATE` (0x22) / `SPDRP_REMOVAL_POLICY` (0x1F) or passing XP-only `CM_RESDES_WIDTH_*` flags to `CM_Get_Res_Des_Data*` | Restrict `SPDRP_*` calls strictly to NT 5.0-supported properties (`<= SPDRP_ADDRESS`, 0x1C) and pass `ulFlags = 0` to all `CM_*` resource calls. |
| FM-API-03 | Stack guard-page fault or missing `___chkstk_ms` under `-nostdlib` | Stack frame exceeding 4 KiB page commit without CRT/libgcc stack probe | Keep all stack frames well below 1 KiB; place large scratch buffers in file-scope `.bss` and use `HeapAlloc`/`HeapFree` for variable-length tables. |
| FM-API-04 | Unintended `libgcc` dependency (`__udivdi3`, `memset`, `memcpy`) | 64-bit integer division or compiler-synthesized memory intrinsics under `-nostdlib` | Use shifts (`>> 10`, `>> 20`, `>> 4`) for 64-bit values and explicit memory helpers; verify zero unexpected imports/relocations via `objdump`. |
| FM-API-05 | Non-NT5 or Win9x execution | Running on Win9x or NT 4.0 where Win2000 SetupAPI/memory APIs differ | Fail closed immediately via `GetVersionExA`: require `VER_PLATFORM_WIN32_NT` and `dwMajorVersion >= 5`, otherwise emit an error and exit `1`. Flag `nt5=NO` if `dwMajorVersion > 5`. |

### 2. Present-Only Enumeration vs Registry Stale-State Divergence

| ID | Failure Mode | Root Cause | Expected Handling / Mitigation |
| --- | --- | --- | --- |
| FM-PNP-01 | Stale or phantom registry entries reported as active hardware | Omitting `DIGCF_PRESENT` or walking `HKLM\SYSTEM\CurrentControlSet\Enum` directly like `GXPBUS.EXE` | Always enumerate via `SetupDiGetClassDevsA(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT)`. Compare `GXPPNP.EXE` `[PCI_PRESENT]` against `GXPBUS.EXE` to expose stale registry-only PCI keys. |
| FM-PNP-02 | Truncated enumeration loop or silent missed error | Stopping on any `FALSE` from `SetupDiEnumDeviceInfo` without checking `GetLastError() == ERROR_NO_MORE_ITEMS` | Require `ERROR_NO_MORE_ITEMS` and at least 1 present device; otherwise increment `query_errors`, print `Inventory incomplete`, and exit `1`. |
| FM-PNP-03 | Hot-plug removal race during inventory | Device disappears between `SetupDiGetClassDevsA` and `CM_Get_DevNode_Status` | Treat `CM_Get_DevNode_Status` failure as `query_errors++`, emit `st=???????? prob=????????`, continue remaining devices, and exit `1` (`Inventory incomplete`). |
| FM-PNP-04 | Missing optional properties miscounted as fatal errors | Treating absent `SPDRP_BUSNUMBER`, `SPDRP_ADDRESS`, `SPDRP_SERVICE`, or `DIREG_DRV` on non-PCI/null-driver nodes as failures | Distinguish normal absence (`ERROR_INVALID_DATA`, `ERROR_FILE_NOT_FOUND`, `CR_NO_MORE_LOG_CONF`) from actual API errors. |

### 3. Resource Descriptor Traversal and Read-Only Safety Failures

| ID | Failure Mode | Root Cause | Expected Handling / Mitigation |
| --- | --- | --- | --- |
| FM-RES-01 | Accidental mutation/deletion of PnP logical configurations | Calling `CM_Free_Log_Conf` or `CM_Free_Res_Des` instead of `CM_Free_Log_Conf_Handle` / `CM_Free_Res_Des_Handle` | Strictly call ONLY `CM_Free_Log_Conf_Handle` and `CM_Free_Res_Des_Handle`. Verify in PE import table that mutating `CM_*` exports are absent. |
| FM-RES-02 | Missing boot resources on failed/unstarted devices | Checking only `ALLOC_LOG_CONF` and missing BIOS/firmware `BOOT_LOG_CONF` or `FORCED_LOG_CONF` | Probe `ALLOC_LOG_CONF`, falling back to `BOOT_LOG_CONF`, then `FORCED_LOG_CONF`, explicitly labeling `ALLOC`, `BOOT`, `FORCED`, or `NONE`. |
| FM-RES-03 | Truncation of large resource lists (e.g., PCI root bridge `PNP0A03` or motherboard `PNP0C02`) | Formatting all descriptors into a fixed single-line buffer | Stream resource descriptors directly across wrapped `RES` continuation lines; use 16 KiB static buffer with bounded `HeapAlloc` fallback for oversized descriptors. |
| FM-RES-04 | Mis-parsing `ResType_DevicePrivate` or ignored-bit descriptors | Masking `ResType_Ignored_Bit` blindly or parsing `DevicePrivate` as memory/IO | Match exact `ResType_Mem`, `ResType_MemLarge`, `ResType_IO`, `ResType_IRQ`, `ResType_DMA`, `ResType_BusNumber` with explicit struct size checks; ignore `ResType_DevicePrivate` and `ResType_Ignored_Bit` descriptors so private bytes are never emitted and hardware resource counts stay accurate. |
| FM-RES-05 | Handle leak during resource loop | Failing to free previous `RES_DES` handle on next iteration or error break, or passing `LOG_CONF` to `CM_Free_Res_Des_Handle` | Track `cur_is_resdes` explicitly; free every `RES_DES` handle with `CM_Free_Res_Des_Handle` and the `LOG_CONF` handle once with `CM_Free_Log_Conf_Handle`. |

### 4. Installed Driver and Service Inspection Failures

| ID | Failure Mode | Root Cause | Expected Handling / Mitigation |
| --- | --- | --- | --- |
| FM-DRV-01 | Registry write or key creation side effect | Using `SetupDiCreateDevRegKey` or `KEY_ALL_ACCESS` | Use ONLY `SetupDiOpenDevRegKey(..., DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_QUERY_VALUE)` and `RegOpenKeyExA(..., KEY_QUERY_VALUE, ...)`. |
| FM-DRV-02 | Non-admin / restricted SCM privilege failure | Failing the entire probe when `OpenSCManagerA` or `OpenServiceA` returns `ERROR_ACCESS_DENIED` | Open SCM with minimal `SC_MANAGER_CONNECT` and services with `SERVICE_QUERY_STATUS`; degrade gracefully to `sstate=?` if denied without aborting PnP enumeration. |
| FM-DRV-03 | Locale-dependent `DriverDate` parsing failure | Printing raw localized date strings or failing when `DriverDate` format differs | Prefer locale-independent `DriverDateData` (`FILETIME` -> `FileTimeToSystemTime` -> `YYYY-MM-DD`), falling back to strict numeric `M-D-YYYY` / `M/D/YYYY` parsing. |
| FM-DRV-04 | Null-driver / INF-only system devices falsely flagged as missing drivers | Marking devices without `SPDRP_SERVICE` (e.g., PCI host bridge using `machine.inf`) as `NO_DRV` | Treat a device as missing a driver only when it has neither a driver software key nor a service, OR has `CM_PROB_FAILED_INSTALL` / `CM_PROB_NOT_CONFIGURED` / `CM_PROB_REINSTALL`. |

### 5. Focus-Subsystem Bring-Up Failures (IDE, Video, NIC, USB, Keyboard, Mouse, Battery)

| ID | Failure Mode | Root Cause | Expected Handling / Mitigation |
| --- | --- | --- | --- |
| FM-SUB-01 | Driverless PCI focus devices invisible to focus summary | Classifying solely by `GUID_DEVCLASS_*` (which is `GUID_NULL` / `UNKNOWN` when Code 28 occurs) | Classify by BOTH setup class GUID AND PCI class code (`CC_0101xx` IDE, `CC_03xxxx` Video, `CC_02xxxx` NIC, `CC_0C03xx` USB) plus standard ACPI/PNP IDs (`PNP0600`, `PNP03xx`, `PNP0Fxx`, `PNP0C0A`, `ACPI0003`). |
| FM-SUB-02 | Boot IDE channels or drives missed or conflated with USB/SCSI storage | Looking only at PCI controllers and ignoring `PCIIDE` channels (`atapi`, IRQ 14/15, IO `01F0`/`0170`) and `IDE` disk/CD-ROM children | Track IDE controllers (`PCI`/`CC_0101`/`HDC`), IDE channels (`PCIIDE`), and IDE disks/CD-ROMs (`IDE` enumerator) separately; do not fold `USBSTOR` or `SCSI` disks into `IDE`. |
| FM-SUB-03 | Video `VgaSave` fallback masked as working PnP display driver | Counting `ROOT\LEGACY_VGASAVE` as a started PCI display adapter or omitting `VgaSave` when PCI video fails | Count PCI/Display-class adapters in `VIDEO` `PRESENT`/`STARTED` and separately report live `VgaSave` service start/run status (`VGASAVE` header line and `vgasave=` detail). |
| FM-SUB-04 | Virtual WAN/RAS/Packet Scheduler miniports counted as hardware NICs | Counting all `GUID_DEVCLASS_NET` devices (including `ROOT\MS_NDISWAN*`, `ROOT\MS_L2TP*`, `ROOT\MS_PSCHEDMP`) as present NIC hardware | Separate hardware NICs (non-`ROOT`/non-`SW` enumerator or PCI `CC_02xxxx`) from virtual `ROOT`/`SW` net miniports (`NIC_VIRT`), reporting `hw=<n> virt=<m>`. |
| FM-SUB-05 | Win2000 vs XP USB driver token mismatch | Recognizing only XP's `usbuhci`/`usbohci` and missing Windows 2000's `uhcd`/`openhci`/`usbhub20` | Include both Win2000 (`uhcd`, `openhci`, `usbehci`, `usbhub`, `usbhub20`) and XP (`usbuhci`, `usbohci`, `usbehci`, `usbhub`, `usbccgp`, `hidusb`, `usbstor`) inbox driver tokens; classify `hc`, `hub`, and `dev` counts. |
| FM-SUB-06 | USB HID keyboard/mouse misclassified solely as generic USB | Assigning `USB` focus before checking `Keyboard`/`Mouse` class or HID usage | Evaluate `KBD` and `MOUSE` before generic `USB`, breaking out `ps2=` vs `hid=` (and `ser=` for mouse) counts. |
| FM-SUB-07 | Fabricated or misleading battery/AC reporting | Assuming Apple SMC/battery hardware exists or counting `ROOT\COMPOSITE_BATTERY` alone as a physical battery | Never fabricate devices. Separately count real ACPI battery (`PNP0C0A`/`ACPI0002`), AC adapter (`ACPI0003`), composite battery (`CompBatt`), and EC (`PNP0C09`), paired with live `GetSystemPowerStatus`. Report `0` honestly when absent. |

### 6. Privacy, Artifact Hygiene, and Storage Safety Failures

| ID | Failure Mode | Root Cause | Expected Handling / Mitigation |
| --- | --- | --- | --- |
| FM-PRV-01 | Leakage of serial numbers or unique identifiers | Emitting raw Device Instance IDs (USB serials, disk serials, PCI instance suffixes), volume GUIDs, or MAC addresses | Never call `CM_Get_Device_ID*` or `SetupDiGetDeviceInstanceId*` or network MAC/volume serial APIs. |
| FM-PRV-02 | Leakage of filesystem, registry, or PDO paths | Emitting `InfPath`, `ImagePath`, `SPDRP_DRIVER`, `SPDRP_PHYSICAL_DEVICE_OBJECT_NAME`, or `HKLM\...` paths | Never print raw path strings; classify `InfPath` into closed tokens (`INBOX`/`OEM`/`OTHER`/`-`). |
| FM-PRV-03 | Leakage of user, host, disk model, or vendor names | Emitting `SPDRP_FRIENDLYNAME`, `SPDRP_DEVICEDESC`, `SPDRP_MFG`, `SPDRP_LOCATION_INFORMATION`, raw `IDE\Disk*` hardware IDs, raw `ACPI\*` OEM IDs, or arbitrary third-party service/filter/provider strings | Emit ONLY compile-time constant vocabulary tokens and strictly validated numeric fields (hex IDs, BDF, dates, dotted versions, bitmasks, resource ranges). Unknown ACPI IDs -> `ACPI:OTHER`; unknown services -> `custom`; `ProviderName` -> `MS`/`3P`/`-`; filters -> counts only (`U/L`). |
| FM-PRV-04 | Unchecked stdout write failure (disk full / broken pipe) | Ignoring `WriteFile` return value or short write count | Loop until all buffered bytes are written; on any error or zero-byte write, immediately `ExitProcess(2)`. |
| FM-PRV-05 | Storage mutation or access to host/physical disks | Opening block devices, writing registry keys, or creating temporary files | Zero file-creation, device-I/O, or registry-write imports; guest tests run exclusively on disposable disk copies with physical storage inaccessible. |

---

## E2E Test Plan

### Phase 0: Host Cross-Build and Static PE Verification (Build Host Only)

*Note: Host cross-build checks validate compilation, PE structure, import surface, and determinism ONLY. They do NOT establish Windows 2000 or Windows XP guest execution.*

1. From `drivers/platform/`, run:
   ```sh
   make clean && make && make check
   ```
2. Verify:
   - `../../build/GXPPNP.EXE` builds cleanly with `i686-w64-mingw32-gcc` under `-Wall -Wextra -Werror`.
   - `objdump -p ../../build/GXPPNP.EXE` confirms:
     - Format: `pei-i386` (PE32)
     - `MajorSubsystemVersion = 5`, `MinorSubsystemVersion = 0`, `Subsystem = Windows CUI`
     - `MajorOSystemVersion = 5`, `MinorOSystemVersion = 0`
     - `Time/Date = 1969/1970 epoch` (reproducible timestamp omitted)
     - `DllCharacteristics = 0x0000`
     - Imports come strictly from `KERNEL32.dll`, `ADVAPI32.dll`, and `SETUPAPI.dll` (zero CRT, zero Vista+/XP-only exports, zero registry/file/CM write exports, zero `CM_Get_Device_ID*` / `SetupDiGetDeviceInstanceId*`).
   - Reproducibility check: rebuild twice and compare `shasum -a 256 ../../build/GXPPNP.EXE` — hashes must match identically.

### Phase 1: Guest E2E Baseline — Windows 2000 Professional SP4 (x86)

Perform on a **disposable disk copy** (read-only checkpoint retained before running; physical storage inaccessible to the guest):

1. Record test metadata in a local run log (outside Git):
   - Repository commit hash (`git rev-parse HEAD`)
   - SHA-256 hashes of `build/GXPBUS.EXE` and `build/GXPPNP.EXE`
   - Guest OS edition, build, service pack (`Windows 2000 Pro SP4, 5.0.2195`), architecture (`x86`)
   - Machine model, firmware/AuroraCsm revision (or emulator name + version + flags, explicitly labeled as host emulation vs on-device run)
   - Configured guest RAM and attached virtual devices
2. Stage `GXPBUS.EXE` and `GXPPNP.EXE` onto the disposable guest copy (e.g., `C:\GXP\`).
3. Boot #1 into Windows 2000 Pro SP4; open `CMD.EXE` and run:
   ```bat
   cd \GXP
   GXPBUS.EXE > BUS_B1.TXT
   echo BUS_RC=%ERRORLEVEL%
   GXPPNP.EXE > PNP_B1.TXT
   echo PNP_RC=%ERRORLEVEL%
   ```
4. Verify Boot #1 expectations:
   - `PNP_RC=0`, footer is `Enumeration complete`, `query_errors=0`.
   - `OS` line reports `major=5 minor=0 build=2195 sp=4.0 nt5=YES`.
   - `[PCI_PRESENT]` matches every live PCI `VEN:DEV` in `BUS_B1.TXT`; any extra entry in `BUS_B1.TXT` is verified in Device Manager as stale/non-present.
   - `[FOCUS_SUMMARY]` accurately matches Device Manager across all 7 subsystems:
     - `IDE`: PCI IDE controller (`pciide`/`intelide`), primary/secondary `PCIIDE` channels (`atapi`, `IO:01F0-01F7`/`03F6`/`IRQ:14` and `IO:0170-0177`/`0376`/`IRQ:15` or native PCI BARs/IRQ), boot `IDE:DISK` (`disk`), and `IDE:CDROM` (`cdrom`) if attached.
     - `VIDEO`: PCI display adapter (`CC_03xxxx`, `MEM`/`IO` ranges) and truthful `VGASAVE` service state.
     - `NIC`: `hw=` reflects only real/emulated NIC hardware (not `ROOT` WAN miniports in `virt=`).
     - `USB`: matches present UHCI (`uhcd`), OHCI (`openhci`), or EHCI (`usbehci`) controllers, hubs (`usbhub`/`usbhub20`), and devices — or `0` if absent.
     - `KBD` & `MOUSE`: PS/2 (`i8042prt`, `IO:0060`/`0064`/`IRQ:1` and `IRQ:12`) and/or HID (`kbdhid`/`mouhid`).
     - `BATTERY`: matches actual ACPI `PNP0C0A`/`ACPI0003`/`CompBatt` and `PWR` line — `0` if no battery is presented (zero fabricated Apple devices).
5. Reboot cleanly (Boot #2) with no configuration changes and capture `PNP_B2.TXT`:
   - Diff `PNP_B1.TXT` vs `PNP_B2.TXT`: verify deterministic output, identical present devices, identical resources, and zero unintended registry/storage changes.
6. Error-handling checks inside the guest:
   - Redirect output to a read-only/full medium or broken pipe (`GXPPNP.EXE | REM` or full floppy image) and verify exit code `2` (or clean failure without crash).
   - Run under a non-Administrator account (Users group) if available: verify `GXPPNP.EXE` completes cleanly without crashing (`sstate=?` if SCM restricted, read-only registry queries still succeed).

### Phase 2: Guest E2E Baseline — Windows XP Professional SP3 (x86)

Repeat Phase 1 verbatim on a **separate disposable disk copy** of Windows XP Professional SP3 (NT 5.1.2600 x86) using the **exact same `GXPPNP.EXE` binary (identical SHA-256)**:

1. Verify `PNP_RC=0`, `OS major=5 minor=1 build=2600 sp=3.0 nt5=YES`, `Enumeration complete`.
2. Cross-compare `W2K_PNP_B1.TXT` vs `XP_PNP_B1.TXT` on the same machine/firmware revision:
   - Confirm PCI BDFs, `VEN:DEV`, and PCI class codes match.
   - Record expected NT 5.0 vs NT 5.1 differences honestly (e.g., USB `uhcd`/`openhci` on 2000 vs `usbuhci`/`usbohci` on XP, `ROOT\MS_PSCHEDMP` virtual NIC miniport on XP, driver version `5.0.2195.*` vs `5.1.2600.*`, IRQ routing / ACPI vs PIC differences).

### Phase 3: Negative / Problem-State and Driver-Transition E2E Checks

On disposable guest copies (restoring from the read-only checkpoint afterward):

1. **Driverless / Problem Device Test**:
   - Present a PCI device without a matching inbox driver (or disable a non-boot NIC/USB device in Device Manager -> Code 22 `CM_PROB_DISABLED`).
   - Run `GXPPNP.EXE`: verify the device still appears in `[PCI_PRESENT]`, `[PNP_PRESENT]`, `[FOCUS_SUMMARY]` (`PROBLEM=1` and `NO_DRV=1` for Code 28), and `[PROBLEMS]` with exact problem token (`FAILED_INSTALL` / `DISABLED`), while exit code remains `0` (complete inventory with failing device reported).
2. **Driver Install & Rollback Diff Test**:
   - Capture `BEFORE.TXT`, install one candidate driver, reboot, capture `AFTER.TXT`, uninstall/rollback, reboot, capture `ROLLBACK.TXT`.
   - Diff `BEFORE.TXT`, `AFTER.TXT`, and `ROLLBACK.TXT` to confirm driver service/version/date/origin (`INBOX` vs `OEM`, `MS` vs `3P`), resource allocation, and status changes are faithfully captured and roll back cleanly.

### Phase 4: Privacy and Artifact Publication Audit

Before archiving or publishing any captured `PNP_*.TXT` artifact:

1. Inspect the full artifact line-by-line (and run pattern scans) to verify absence of:
   - Disk, USB, SMBIOS, or volume serial numbers and instance path segments (`\3&`, `\4&`, `\5&`, `\\`, `C:\`, `\Device\`, `HKLM\`)
   - MAC addresses, IP addresses, computer/host names, usernames, domain names, volume labels, disk model strings, or friendly names
   - Third-party INF filenames or driver file paths
2. Archive the sanitized artifact alongside the test metadata (commit hash, OS edition/build/SP, architecture, firmware revision, machine, probe SHA-256, and whether the run was host-emulated or on-device).
