# Failure Modes — GlassXP Windows XP Professional x64 SP2 (NT 5.2.3790 AMD64)

Documented before writing implementation or test code, per `AGENTS.md`.
Covers PE32+ AMD64 NT 5.2.3790 kernel drivers (`GXP.SYS`, `gxpnet.sys`,
`gxpvbe.sys`, optional offline `GXPLAB.SYS`), XP x64 INFs (`gxpnet.inf`,
`gxpvbe.inf`), x86 WOW64 <-> AMD64 kernel ABI compatibility, the WOW64 bridge
controller (`GXPCTL.EXE`), and shared x86 user-facing clients alongside retained
x86 Windows 2000 Pro SP4 (`5.0.2195`) and Windows XP Pro SP3 (`5.1.2600`)
regression builds.

---

## 1. PE32+ AMD64 Kernel Loader & Toolchain Failure Modes

- **FM-X64-01 — Missing `-D_AMD64_=1` misaligns `IO_STACK_LOCATION`**:
  `x86_64-w64-mingw32-gcc` predefines `__amd64__` and `_WIN64` but does **not**
  define `_AMD64_`. MinGW `ddk/wdm.h` applies `<pshpack4.h>` whenever
  `!defined(_AMD64_) && !defined(_IA64_)`, shrinking `IO_STACK_LOCATION` and
  misaligning `Parameters.DeviceIoControl.IoControlCode` and `FileObject`,
  causing an immediate bugcheck (`0x0000007E` / `0x00000050`) on the first IRP.
  - *Mitigation*: Always pass `-D_AMD64_=1 -D_WIN32_WINNT=0x0502 -DNTDDI_VERSION=0x05020200 -DNTDDI_WINVISTA=0x06000000`
    and enforce compile-time `sizeof(IO_STACK_LOCATION) == 72` and exact field
    offset assertions in `bridge.c`.

- **FM-X64-02 — Red zone or floating-point/XMM instructions in Ring-0 kernel code**:
  Windows x64 kernel mode has no stack red zone (interrupts/APCs/DPCs clobber
  memory below `RSP`), and touching XMM/SSE/MMX/x87 registers without
  `KeSaveFloatingPointState` corrupts user-mode vector state or raises `#NM`.
  - *Mitigation*: Compile all AMD64 kernel objects with
    `-mno-red-zone -mno-sse -mno-sse2 -mno-mmx -mno-3dnow -msoft-float -mno-80387`
    and audit disassembly of every `build/x64/*.sys` to prove zero `xmm*`/`mm*`/x87
    instructions.

- **FM-X64-03 — Wrong PE32+ entry point, subsystem version, checksum, or missing `.reloc`**:
  AMD64 PE32+ symbols have no leading underscore or `@N` stdcall suffix
  (`DriverEntry`, not `_DriverEntry@8`). `MmLoadSystemImage` on NT 5.2 rejects
  drivers with `CheckSum == 0`, mismatched checksum, stripped relocations,
  wrong machine (`0x014C` instead of `0x8664`), `PE32` instead of `PE32+`
  (`0x020B`), subsystem != `NATIVE (1)`, or subsystem/OS version > `5.2`.
  High-entropy VA / ASLR (`DYNAMIC_BASE`) or `FORCE_INTEGRITY` flags are
  post-NT5 artifacts and must remain clear.
  - *Mitigation*: Link with `-Wl,--subsystem,native:5.2,--major-os-version,5,--minor-os-version,2,--entry,DriverEntry,--enable-reloc-section,--no-insert-timestamp,--disable-dynamicbase,--disable-high-entropy-va,--disable-nxcompat,--disable-tsaware`,
    compute/verify exact PE32+ CheckSum, and enforce all header invariants in
    `x64-verify`.

- **FM-X64-04 — Unintended post-NT5.2 imports, user-mode DLLs, or CRT/libgcc helpers**:
  Pulling in `msvcrt.dll`, `kernel32.dll`, Vista+ `ntoskrnl.exe` APIs, NDIS 6.x
  Vista+ exports, or `___chkstk_ms` from `libgcc` breaks driver loading or
  introduces runtime faults on XP x64 SP2.
  - *Mitigation*: Link freestanding (`-ffreestanding -fno-builtin -nostdlib`),
    keep kernel stack frames well below 4 KiB, and audit every `.sys` import
    table against an explicit per-driver NT 5.2 AMD64 baseline allowlist.

- **FM-X64-05 — Missing `libvideoprt.a` in host `x86_64-w64-mingw32`**:
  Homebrew's `x86_64-w64-mingw32` provides `ddk/video.h`, `libntoskrnl.a`,
  `libhal.a`, and `libndis.a`, but omits `libvideoprt.a`.
  - *Mitigation*: Maintain an explicit minimal `drivers/display/videoprt_x64.def`
    listing only the verified Win2K/XP/XP64 baseline `VIDEOPRT.SYS` exports
    (undecorated AMD64 names) and generate `build/x64/libvideoprt.a` via
    `x86_64-w64-mingw32-dlltool` during `x64-drivers`.

---

## 2. OS & Architecture Gate Failure Modes (XP x64 SP2 Workstation vs Server 2003 / IA64)

- **FM-X64-06 — Accepting Windows Server 2003 x64 or XP IA64 as XP x64**:
  Windows Server 2003 (x86, x64, IA64) and Windows XP 64-Bit Edition (IA64)
  share version `5.2.3790` with Windows XP Professional x64 Edition SP2.
  Checking only `major == 5 && minor == 2 && build == 3790` fails to reject
  Server 2003 or IA64.
  - *Mitigation*:
    - In AMD64 kernel `bridge.c`: call `RtlGetVersion((PRTL_OSVERSIONINFOW)&v)`
      with `RTL_OSVERSIONINFOEXW` and require `dwMajorVersion == 5`,
      `dwMinorVersion == 2`, `dwBuildNumber == 3790`,
      `wProductType == VER_NT_WORKSTATION (1)`, and `wServicePackMajor == 2`.
    - In user-mode clients (x86 WOW64 and native x64): require
      `OSVERSIONINFOEXA` with `dwPlatformId == VER_PLATFORM_WIN32_NT`,
      `dwMajorVersion == 5`, `dwMinorVersion == 2`, `dwBuildNumber == 3790`,
      `wProductType == VER_NT_WORKSTATION`, `wServicePackMajor == 2`, **AND**
      explicit `PROCESSOR_ARCHITECTURE_AMD64 (9)` verified via dynamically
      resolved `GetNativeSystemInfo` + `IsWow64Process == TRUE` (on x86) or
      `GetSystemInfo` (on native x64).

- **FM-X64-07 — Breaking Windows 2000 SP4 static imports when adding WOW64 detection**:
  Statically importing `GetNativeSystemInfo`, `IsWow64Process`,
  `Wow64DisableWow64FsRedirection`, or `Wow64RevertWow64FsRedirection` causes
  every shared x86 `.EXE` to fail to load on Windows 2000 SP4 (`STATUS_ENTRYPOINT_NOT_FOUND`).
  - *Mitigation*: Resolve all XP/XP64-only `kernel32.dll` helpers dynamically
    through `GetModuleHandleA("kernel32.dll")` + `GetProcAddress(...)` (both
    Windows 2000 SP4 baseline exports). Retain strict Win2K static import
    allowlists across every x86 component verifier.

---

## 3. WOW64 Controller (`GXPCTL.EXE`) & IOCTL ABI Failure Modes

- **FM-X64-08 — WOW64 File System Redirection drops `GXP.SYS` into `SysWOW64\drivers\`**:
  When 32-bit `GXPCTL.EXE` runs under WOW64 on XP x64 SP2, `CopyFileA` /
  `SetFileAttributesA` / `CreateFileA` / `DeleteFileA` targeting
  `C:\WINDOWS\system32\drivers\GXP.SYS` are silently redirected by WOW64 to
  `C:\WINDOWS\SysWOW64\drivers\GXP.SYS`. SCM then starts `System32\drivers\GXP.SYS`
  and fails with `ERROR_FILE_NOT_FOUND` (`2`), while XP x64 SP2 lacks the
  `Sysnative` alias by default (pre-KB942589).
  - *Mitigation*: Under WOW64, dynamically resolve `Wow64DisableWow64FsRedirection`
    and `Wow64RevertWow64FsRedirection`, disable redirection **strictly** around
    the four `dst` file operations (`CopyFileA`, `SetFileAttributesA`,
    `matching()`, `DeleteFileA`), and immediately revert before any SCM or other
    Win32 API call. Fail closed if redirection cannot be disabled under WOW64.

- **FM-X64-09 — Loading wrong-architecture `GXP.SYS` (x86 PE32 on XP x64 or AMD64 PE32+ on x86)**:
  Copying a PE32 x86 `GXP.SYS` into `System32\drivers\` on XP x64 fails `StartServiceA`
  with `ERROR_BAD_EXE_FORMAT` (`193`) and risks polluting `System32\drivers\`.
  - *Mitigation*: `ctl.c` parses the DOS/COFF header of the candidate `GXP.SYS`
    before copying: on XP x64 it requires `Machine == 0x8664` (checking
    `<dir>\GXP.SYS`, then `<dir>\X64\GXP.SYS`, then `<dir>\AMD64\GXP.SYS`), and
    on x86 Win2K/XP it requires `Machine == 0x014C` in `<dir>\GXP.SYS`. Any
    mismatch fails closed with `driver=arch-mismatch` before copying or
    touching SCM.

- **FM-X64-10 — Pointer-width or packing divergence across WOW64 IOCTL boundary**:
  Any pointer, `HANDLE`, `SIZE_T`, or 8-byte aligned field inside a
  `METHOD_BUFFERED` IOCTL struct would break 32-bit WOW64 user apps talking to
  64-bit `GXP.SYS`.
  - *Mitigation*: All `GXP_IOCTL_*` payloads (`GXP_INFO`, `G9SM`, `G9TP`,
    `GXP_WIFI_*`, `GXP_PANEL_*`, `GXP_GPU_*`) consist exclusively of fixed-size
    32-bit `ULONG` and byte arrays with zero pointers. Compile-time `sizeof` and
    `offsetof` assertions in `include/gxp.h`, `wifi_abi.h`, `panel_abi.h`, and
    `gxp_gpu_abi.h` verify identical layouts across both i686 and x86_64 builds.

- **FM-X64-11 — WOW64 FS redirection breaks system file presence probes in `GXPNET.EXE` / `GXPDISP.EXE`**:
  Under WOW64, `GetFileAttributesA("C:\\WINDOWS\\system32\\drivers\\gxpvbe.sys")`
  checks `SysWOW64\drivers\`, falsely reporting installed 64-bit drivers and
  inbox `vga.sys`/`ndis.sys`/`tcpip.sys` as missing.
  - *Mitigation*: Wrap `System32` file existence checks in the shared Win2K-safe
    WOW64 FS redirection disable/revert helper when running under WOW64.

---

## 4. Network NDIS 5.1 Miniport (`gxpnet.sys` + `gxpnet.inf`) Failure Modes

- **FM-X64-12 — Absence of inbox XP x64 drivers for both AuroraCsm NIC personalities**:
  Windows XP x64 SP2 ships neither an inbox AMD PCnet (`1022:2000`) driver nor a
  reliable inbox Intel 82540EM (`8086:100E`) driver.
  - *Mitigation*: Implement a clean, freestanding NDIS 5.1 deserialized miniport
    (`drivers/network/gxpnet_drv.c` -> `build/x64/gxpnet.sys`, plus shared-source
    x86 regression build) supporting both `PCI\VEN_1022&DEV_2000` (PCnet 32-bit
    DWIO `SWSTYLE=2`) and `PCI\VEN_8086&DEV_100E` (Intel 82540EM MMIO legacy
    descriptors).

- **FM-X64-13 — DMA above 4 GiB on AMD64 breaks 32-bit PCnet rings/buffers**:
  AMD PCnet (`SWSTYLE=2`) only addresses 32-bit physical DMA memory (`<= 0xFFFFFFFF`).
  - *Mitigation*: Register DMA with `Dma64BitAddresses = FALSE` for PCnet via
    `NdisMAllocateMapRegisters` (falling back to `NdisMInitializeScatterGatherDma`
    only when 32-bit DMA is enforced) and allocate all rings and bounce buffers
    via `NdisMAllocateSharedMemory`, explicitly verifying `PhysicalAddress.HighPart == 0`
    before programming PCnet `CSR1/CSR2` / `RDRA` / `TDRA` / descriptor buffers
    (fail closed with `NDIS_STATUS_RESOURCES` if any high bits are set). For
    e1000 (`8086:100E`), program full 64-bit `RDBAH`/`TDBAH` and 64-bit
    descriptor `BufferAddr` fields cleanly.

- **FM-X64-14 — Shared PCI IRQ 11 storm, unhandled foreign interrupt, or FCS length mismatch**:
  AuroraCsm shares IRQ 11 (`INTA#`) across NIC, UHCI, and xHCI.
  - *Mitigation*:
    - In `MiniportISR`: read hardware interrupt cause (`CSR0` bit 7 `INTR` for
      PCnet, `ICR` non-zero for e1000). If clear, set `*InterruptRecognized = FALSE`
      and `*QueueMiniportHandleInterrupt = FALSE` immediately without masking
      or touching unrelated registers.
    - When ours: mask interrupts (`CSR0` clearing `INEA` + W1C cause bits on
      PCnet; `IMC = 0xFFFFFFFF` on e1000) and queue `MiniportHandleInterrupt`
      DPC, which drains TX/RX rings and re-enables interrupts.
    - On PCnet RX: strip the 4-byte IEEE 802.3 FCS appended by AuroraCsm/QEMU
      (`len -= 4` when `len >= 18`) before indicating to NDIS. On e1000 RX: set
      `RCTL_SECRC` and verify reported length stays within `[14..1514]`.

- **FM-X64-15 — Resource leak or live DMA during halt/reset/shutdown/init failure**:
  Leaving interrupts enabled or rings active across `MiniportHalt`,
  `MiniportShutdown`, or a partial `MiniportInitialize` failure causes memory
  corruption or bugchecks after `NdisMFreeSharedMemory`.
  - *Mitigation*: Stop hardware and mask interrupts first (`CSR0 = STOP` on
    PCnet; `IMC = 0xFFFFFFFF`, `RCTL = 0`, `TCTL = 0`, `CTRL_RST` on e1000),
    deregister shutdown handler and interrupt before unmapping I/O / MMIO and
    freeing shared memory, packet/buffer pools, and adapter context in reverse
    order.

- **FM-X64-16 — XP x64 INF rejection due to missing `.NTamd64` decoration**:
  Windows XP x64 SP2 SetupAPI refuses undecorated `[Manufacturer]` model
  sections for x64 drivers.
  - *Mitigation*: Decorate `drivers/network/gxpnet.inf` and
    `drivers/display/gxpvbe_x64.inf` with `[Manufacturer] %Aurora% = Aurora.Mfg, NTamd64`
    and `[Aurora.Mfg.NTamd64]`, pure ASCII, CRLF line endings, explicit PCI
    VEN/DEV IDs (never generic `PCI\CC_0200` or `PCI\CC_0300`), and verify in
    `x64-verify`.

---

## 5. Display Miniport (`gxpvbe.sys` + `gxpvbe_x64.inf`) Failure Modes

- **FM-X64-17 — `VIDEO_HW_INITIALIZATION_DATA` size or `VideoPortInt10` mismatch on AMD64**:
  Passing a wrong `HwInitDataSize` causes `VideoPortInitialize` to fail with
  `STATUS_REVISION_MISMATCH`.
  - *Mitigation*: Assert at compile time on AMD64 that
    `SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA == sizeof(VIDEO_HW_INITIALIZATION_DATA) == 144`.
    Keep `gxpvbe.c` strictly on Win2K/XP/XP64 baseline `VIDEOPRT.SYS` imports
    (including `VideoPortInt10`, which XP x64 `videoprt.sys` implements via its
    in-kernel x86 BIOS emulator), pair exclusively with unmodified inbox x64
    `framebuf.dll`, and preserve untouched inbox `vga.sys` / `vgasave.sys` /
    `display.inf` recovery.

---

## 6. Qualification Boundaries (Honest Scope)

- **Cross-build + static PE32+/disasm/INF/host-E2E verification** on this host
  proves valid PE32+ AMD64 images, ABI/struct compatibility, zero FPU/SSE in
  kernel code, strict NT 5.2 export compliance, WOW64 redirection logic, and
  retained x86 Win2K/XP regression builds.
- **Unverified gaps (not executed in this task)**:
  - Live boot / `ntoskrnl.exe` / `ndis.sys` / `videoprt.sys` export audit against
    an original Windows XP Professional x64 SP2 ISO (`AMD64/`).
  - Live QEMU or J516c guest boot, PnP installation, DHCP/traffic exchange,
    VBE mode switch, or WOW64 app execution on real XP x64 SP2.
