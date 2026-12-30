<div align="center">

<img src="docs/assets/glassxp-luna.png" alt="GlassXP waving window in orange, coral, violet and blue" width="112" />

# GlassXP

**Windows 2000 Professional SP4 and Windows XP Professional x64 Edition SP2 on Apple silicon** · [Aurora Silicon](https://github.com/aurora-silicon)

[![Branch unified-windows](https://img.shields.io/badge/branch-unified--windows-2ea44f.svg)](https://github.com/aurora-silicon/GlassXP/tree/unified-windows)
[![NT 5 x86 and AMD64](https://img.shields.io/badge/NT%205-x86%20%2B%20AMD64-1767ae.svg)](docs/xp64.md)
[![Lab target J516c](https://img.shields.io/badge/lab-J516c%20M3%20Max-555a79.svg)](docs/j516c.md)
[![Status experimental](https://img.shields.io/badge/status-experimental-e3951c.svg)](docs/j516c.md)

[Build](#build) · [Port another Mac](#port-another-mac) · [Driver map](#how-the-drivers-fit-together) · [Stack](#stack) · [Hardware results](docs/j516c.md) · [Device catalog](docs/devices.md) · [Firmware](docs/firmware.md) · [Lab guide](tools/lab/README.md) · [Test software](docs/references.md) · [Contributing](AGENTS.md)

</div>

GlassXP shares driver sources and a fixed-width firmware protocol across NT 5. The first target is the **16-inch MacBook Pro with Apple M3 Max** (J516c, Mac15,9). [AuroraCsm](https://github.com/aurora-silicon/mu) runs the Windows guest and presents PC devices. ARM64 firmware controls the Apple hardware.

| Target | Role | Driver architecture |
| --- | --- | --- |
| Windows 2000 Professional SP4 | Primary Windows 2000 target | i386 |
| [Windows XP Professional x64 Edition SP2](docs/xp64.md) | Primary XP target, in bring-up | AMD64 with Win32 clients under WOW64 |
| Windows XP Professional SP3 | Regression testing for the existing x86 port | i386 |

Each row requires independent boot, device and workload results. See [multiprocessor testing](docs/smp.md) for scheduling and firmware evidence.

> [!IMPORTANT]
> This is a volatile bring-up environment. Use private, disposable images with physical storage disabled. Keep an untouched recovery copy. A reboot discards changes in the RAM disk. Keep all guests offline during automated tests.

**Start here.** [Build the guest packages](#build) on a development host. Start a new Mac with [read-only inventory](docs/devices.md). For the J516c, check the [recorded hardware runs](docs/j516c.md) before preparing a [temporary firmware overlay](docs/firmware.md).

## What runs today

**XP Professional x64 SP2 reached Explorer on all 16 physical cores**
of the J516c. The [physical core profile](docs/smp.md#physical-cores-on-xp-x64)
assigns one guest processor to each of the M3 Max's 12 performance and
four efficiency cores. The native guest completed pinned work on all
16 processor IDs and passed the [fixed workload](tools/lab/corebench.md).
AuroraCsm still interprets AMD64 instructions. The host limits sustained
work to manage heat.

Start with two processors for initial bring-up. Windows 2000 SP4
completed both pinned jobs. In separate stress tests, XP x64 completed
pinned jobs on 64 virtual processors and XP SP3 on 32. Both tests used
four physical cores.
See the [bring-up record](docs/j516c.md#multiprocessor-bring-up) for shell checks,
thermal limits and open issues. In the two-processor XP x64 run, the Win32
inventory program ran under WOW64 and matched the native AMD64 program.
All three 64-processor runs showed the Found New Hardware Wizard and
failed the desktop check even though the scheduling test passed.

On XP x64 the [sustained load and gaming tests](docs/j516c.md#sustained-load-and-gaming)
completed 64 CPU rounds and exercised Direct3D 7, 8 and 9 and OpenGL
under WOW64 on 12 and 16 cores. The 12 performance cores finished the
CPU work fastest. GLQuake demo 2 reached E1M4 and exited cleanly on 12P.
With 16 cores online it timed out before demo start under default
scheduling. A retry passed with [`--game-bsp`](docs/smp.md#sustained-load-and-gaming),
which restricts the launcher and game to the boot performance core.
The test uses the AMD64 kernel bridge, Win32 graphics libraries and
reference pixel comparisons. Frame intervals still exceed a second
in the sampled gameplay.

On the original **32-bit builds**, Windows 2000 SP4 and XP SP3 each passed all 29 [desktop checks](docs/j516c.md#shader-and-benchmark-results)
on the physical J516c. Both reached Explorer, exercised 1728×1117 at 32 bpp,
restored the original mode and read SMC and trackpad data. The panel ran at
120 Hz. Both guests changed brightness and restored it.

The application-local OpenGL 1.1, DirectDraw and Direct3D 7, 8 and 9
converters passed 66 pixel probes per guest. These include three
[shader programs](drivers/graphics/ps1.md) each for D3D8 and D3D9.
A short, silent run of GLQuake’s second demo reached E1M4 and exited
cleanly. All 1,616 AGX submissions per guest matched the reference,
including 1,467 from the game. The [30-frame benchmark](tools/lab/bench.md)
measures a separate OpenGL workload. The [offline timing profile](docs/firmware.md#timing-and-scanout-on-the-j516c)
uses two additional P cores to find changed pixels. The Standard PC HAL
still sees one x86 CPU. The [PIT fix](firmware/nt_clock.md) preserves missed
timer periods during long graphics operations within a bounded backlog.

In separate [live Wi-Fi trials](docs/j516c.md#live-picker-results),
firmware joined the approved network on the Mac’s internal radio.
Each Windows picker displayed signal bars, scanned and selected the
connected network. Both guests obtained and used a DHCP lease through
PCnet. The lab blocked other traffic and network changes.

Physical gestures, switching networks, normal network traffic and broader
game compatibility still need testing. Keep the fan-release guard enabled
for every supervised boot.

## Stack

| Layer | Role |
| --- | --- |
| [GlassXP](drivers/) | Unified NT 5 kernel bridge, desktop tools, inventory and [application-local graphics](drivers/graphics/core/). All guest sources and host checks live here. |
| [Mu / AuroraCsm](https://github.com/aurora-silicon/mu/tree/f7f88f02b73211e4451894990981be99b3d84dab) | The [firmware builder](firmware/prepare.py) verifies a pinned Mu export. Mu owns the shared desktop, graphics transport, NT timer and multiprocessor profiles. |
| [Aura](https://github.com/aurora-silicon/aura/tree/04149b730ff4ec393541b5bcbbbebb3ef9db1e79) | Boot supervision, temporary transfers and SMC services. Use the paired cooling configuration in the [lab procedure](docs/firmware.md). |
| [Glass](https://github.com/aurora-silicon/Glass) and [Mesa](https://github.com/aurora-silicon/mesa) | The optional hardware desktop build uses modern Glass radio and AGX sources, local [G15C build and adapters](docs/agx.md) and Mesa shader tools. Supply board-specific data privately. |

## How the drivers fit together

Windows uses inbox drivers for standard PC interfaces. For Apple-specific services, the [kernel bridge](drivers/bridge/README.md) validates the firmware identity, board and capabilities before it accepts bounded requests from local administrators. The [shared ABI](include/gxp.h) has no general port or physical memory access. A missing capability leaves that feature unavailable.

| Area | Windows side | Hardware path and scope |
| --- | --- | --- |
| [Discovery](drivers/platform/README.md) | GXPBUS and GXPPNP | Registry inventory plus present-device status. The [catalog](targets/adt.json) covers 68 boards across 21 SoCs. Catalog entries grant no hardware access. |
| [Boot and storage](docs/firmware.md) | NTLDR, PIIX IDE and ATAPI | 512 MiB guest, 3 GiB raw disk and optional read-only installation CD. No physical NVMe access. |
| [Power](drivers/smc/README.md) | GXPSMC tray and command line | Read-only battery, temperature and fan samples. Firmware retains cooling and shutdown control. Windows battery-class integration remains open. |
| [Input](drivers/input/README.md) | Inbox i8042 keyboard and mouse, GXPINPUT | Firmware converts built-in input to PS/2. The helper handles optional scroll events. Check for duplicate events before enabling it. |
| [Networking](drivers/network/README.md) | Inbox AMD PCnet and GXPNET | PCI 1022:2000 carries Ethernet frames. Check the bound driver, DHCP lease and traffic separately. |
| [Wi-Fi](drivers/wifi/README.md) | GXPWIFI tray picker | Scan, signal and join control for the firmware radio service. The offline profile disables that service. |
| [Display](drivers/display/README.md) | Inbox VGA and GXPDISP | The optional Bochs VBE miniport is a separate experiment. Keep a VGA recovery image. |
| [Internal panel](drivers/panel/README.md) | GXPPANEL | Reads DCP refresh and brightness through the bridge. Explicit brightness steps are limited to 25 nits. |
| [Graphics](drivers/graphics/README.md) | GXPGPU, application-local OpenGL 1.1, DirectDraw and Direct3D 7, [8](drivers/d3d8/README.md) and [9](drivers/d3d9/README.md) subsets | The G9R1 path requires a live AGX adapter. [GXPDRAW](tools/render/README.md) checks pixel readback. Three [pixel shader programs](drivers/graphics/ps1.md) map to existing AGX operations. General shaders remain unsupported. |

## Build

Start in a clean GlassXP checkout. GlassXP includes the guest sources and checks. You can run the following commands without Glass9x, Windows media or board firmware. Use GNU Make, `patch`, Python 3.12, a host C compiler with sanitizers, and both i686 and x86_64 MinGW-w64 compilers with DDK headers and binutils.

```sh
make inventory GLASSXP_TARGET=j516c
make inventory-xp64 GLASSXP_TARGET=j516c
make xp64 PYTHON=python3.12
make verify PYTHON=python3.12
make -f tools/lab/corebench.mk verify PYTHON=python3.12
```

The two inventory commands produce discovery packages. `make verify` rebuilds and checks both architectures and the graphics package. The last command exercises the optional [native CPU benchmark](tools/lab/corebench.md). For the separate media, staging and firmware workflows see the [repository guide](#repository-guide). These can require mtools, xorriso, 7-Zip, hivex, NASM and LLVM.

| Artifact | Use |
| --- | --- |
| `build/GlassXP-j516c-inventory.zip` | Read-only discovery on an unqualified board |
| `build/GlassXP-j516c-winxp-sp2-amd64-native-inventory.zip` | Native AMD64 discovery on XP x64, stored separately from the WOW64 probe |
| `build/GlassXP-x64.zip` | XP x64 native bridge, controller and inventory, optional network and VBE drivers, and Win32 companion tools |
| `build/GlassXP.zip` | Windows 2000 and XP x86 bridge, inventory, service tool, desktop utilities and smoke script |
| `build/GlassXP-graphics.zip` | Optional application-local renderer and checks under `GXP/RENDER` |
| `build/GXPDESK.EXE` | [Offline Win32 lab launcher](tools/lab/README.md#offline-win32-graphics-and-panel-check) for a throwaway image. Excluded from driver packages. |
| `build/GXPOBS.EXE` and `build/GXPGAME.EXE` | Optional offline shell observer and [game exercise](tools/lab/game.md). Both are lab-only. Supply the game separately. |
| `build/GXPFPS.EXE` | [Offline OpenGL benchmark](tools/lab/bench.md) with 30 timed presentations and separate pixel checks. Excluded from both driver packages. |
| `build/GXPLAB.SYS` | [Early bridge exercise](tools/lab/README.md#early-bridge-exercise) for a disposable offline disk only. Excluded from both driver packages. |
| `build/display/gxpvbe.sys` and `gxpvbe.inf` | Manual miniport experiment outside the guest packages |

## Test the x86 guests

For the primary XP target, follow the [separate x64 procedure](docs/xp64.md).

1. Check the [installation media](docs/media.md) and run the [binary and INF audit](tools/media/README.md). Preserve a powered-off checkpoint for each guest.
2. Extract the same verified archives to an administrator-controlled directory. On an ordinary offline PC run `GXP\SMOKE.CMD generic`. Inspect both service refusals and cleanup, the PnP report and the stock rendering results.
3. Follow the [firmware procedure](docs/firmware.md) and [offline Win32 exercise](tools/lab/README.md#offline-win32-graphics-and-panel-check) on an independently verified J516c. Use a fresh copy for each run. Never replace system graphics DLLs. Save the reports privately and check each result before declaring support.
4. For a new Mac, start with [board selection and ADTs](docs/devices.md). Add one measured profile and exercise both systems. Keep the common drivers unified as described in [AGENTS.md](AGENTS.md).

## Port another Mac

Build the same NT programs for every Mac. The [catalog](targets/adt.json) covers 68 boards. Only J516c has a reviewed volatile firmware experiment. [J813](targets/j813/target.json) shows the starting point for another Mac. Its inventory records the selected board and cannot enable J516c hardware.

```sh
make inventory inventory-xp64 GLASSXP_TARGET=j813 PYTHON=python3.12
python3.12 -B tools/devices/devices.py --target j813 --guest winxp-sp2-amd64
```

Omitting the board leaves it unknown. A [new port](docs/devices.md#add-a-board-or-refresh-pins) starts with a live ADT, an inventory profile and separate evidence for each OS. Keep differences in target data and reusable controller implementations. The shared bridge checks the chip and board reported by the firmware at runtime.

## Repository guide

| Location | Start with |
| --- | --- |
| [drivers/](drivers/) and [include/](include/) | [Bridge ABI](drivers/bridge/README.md), [AMD64 failure modes](drivers/X64_FAILURE_MODES.md) and the [driver map](#how-the-drivers-fit-together) |
| [targets/](targets/) and [tools/devices/](tools/devices/) | [ADT import, live identity and adding a board](docs/devices.md) |
| [firmware/](firmware/) | [Build the base and desktop overlays](docs/firmware.md) and [select a CPU profile](docs/smp.md) |
| [tools/media/](tools/media/) | [Media selection](docs/media.md) and [offline import audits](tools/media/README.md) |
| [tools/lab/](tools/lab/) | [Desktop procedure](tools/lab/README.md), [SMP probes](tools/lab/smp.md), [disk staging](tools/lab/smp_stage.md) and [game tests](tools/lab/game.md) |
| [tools/benchmarks/](tools/benchmarks/) | [Software acquisition](tools/benchmarks/README.md) and [Archive.org references](docs/references.md) |
| [docs/](docs/) | [XP x64 bring-up](docs/xp64.md), [J516c evidence and known issues](docs/j516c.md), [Windows 2000 Setup on the host harness](docs/win2000-host.md) |
| [Makefile](Makefile) and [AGENTS.md](AGENTS.md) | Build targets and rules for contributing to the unified driver stack |

## Related work

[Glass9x](https://github.com/aurora-silicon/Glass9x) covers Windows 95, 98 SE and Me. [Glass7](https://github.com/aurora-silicon/Glass7) covers Vista and 7. [Glass](https://github.com/aurora-silicon/Glass) is the modern Windows driver project. Server 2003 remains outside the client qualification matrix.

See [vibe98](https://git.nhaiden.io/niklas/vibe98) for related legacy Windows application work. Keep installation media, product keys, firmware blobs, calibration data and private logs outside Git. Follow [Aurora's contribution guidelines](https://github.com/aurora-silicon/.github/blob/main/CONTRIBUTING.md).
