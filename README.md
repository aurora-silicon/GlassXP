# GlassXP

Guest driver bring-up for Windows Me, Windows 2000, XP and Server 2003 on Apple silicon, beginning with the M3 Max (J516c). [AuroraCsm](https://github.com/aurora-silicon/mu) presents PC devices to x86 Windows. Firmware on the ARM64 side owns Apple hardware access.

## Targets

| Guest | Driver starting point | First check |
| --- | --- | --- |
| Windows Me | Win9x VxD and compatible WDM drivers | Compare the DOS and Windows PCI inventories with [Glass9x](https://github.com/aurora-silicon/Glass9x) |
| Windows 2000 | NT 5.0 x86 WDM | Confirm installed PCI nodes, resources and a clean reboot |
| Windows XP | NT 5.1 x86 WDM | Compare enumeration and Plug and Play start/stop with 2000 |
| XP x64 and Server 2003 | NT 5.2, per-architecture builds | Establish independent setup, boot and driver-loading evidence |

Me shares the Win9x architecture. Keep its kernel binaries separate from the NT 5 builds. Treat each OS and CPU architecture as a separate test target.

## Capture PCI IDs

With Make and the i686 MinGW-w64 compiler on the build host, run `make`. Copy `build/GXPBUS.EXE` to a disposable guest and run it from a command prompt.

```bat
GXPBUS.EXE > PCIBUS.TXT
TYPE PCIBUS.TXT
```

The x86 tool reads the PCI enumeration keys and prints vendor and device IDs. It omits instance paths. Registry entries can be stale and multiple instances may share a key. Confirm device presence and driver status in Device Manager. The executable uses ANSI Win32 calls and does not require a C runtime DLL.

Exit code 0 means the probe found IDs, 1 means the inventory is incomplete or empty, and 2 means output failed. The tool has been cross-built. Guest runs and driver support remain unverified.

## Bring-up order

1. Record the OS build, service pack, CPU architecture, firmware commit, guest RAM, probe hash and inventory. Retain a read-only disk checkpoint.
2. Verify the emulated display, keyboard, pointer and disk with inbox drivers. Check resources across a second boot before assigning a custom hardware ID.
3. Implement one documented device interface at a time. Check installation, restart, error handling and uninstall on a private disk copy. Keep Windows media, DDK files and license data out of the repository.

[Glass7](https://github.com/aurora-silicon/Glass7) covers the NT 6.0 and 6.1 clients.
