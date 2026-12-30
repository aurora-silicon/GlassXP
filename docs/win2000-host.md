# Windows 2000 on the AuroraCsm host harness

On 2026-12-28 Windows 2000 Professional SP4 installed from retail media, reached the desktop, restarted and powered off under the AuroraCsm host harness. Every result on this page is **host-emulated** on an AArch64 Linux machine. No Apple silicon firmware ran this guest.

Stock Mu `b74d4ae8` stops in the HAL before Setup draws its first screen. The guest needs the first three AuroraCsm changes listed under [Required AuroraCsm changes](#required-auroracsm-changes). The fourth gives the inbox sound driver a working device and the fifth makes the arrow keys work in boot menus. With the [display miniport](../drivers/display/README.md), `gxpvbe.sys`, the desktop ran at 1280 × 1024 in 32-bit color.

The [J516c hardware runs](j516c.md) start from images installed under QEMU on the Standard PC HAL. This page covers the other route: retail Setup under AuroraCsm itself, which installs the ACPI HAL.

## Configuration

| Item | Value |
| --- | --- |
| Guest | Windows 2000 Professional SP4, English, 5.00.2195, x86 |
| ISO SHA-256 | `e3816f6e80b66ff686ead03eeafffe9daf020a5e4717b8bd4736b7c51733ba22` |
| Installed HAL and kernel | `halaacpi.dll` 5.00.2195.6691, `ntoskrnl.exe` 5.00.2195.6717 |
| Mu | `b74d4ae8663e7285572f005f0f6b9e4f8d8c3594` plus the AuroraCsm changes below |
| Harness | `tests/AuroraCsmHostMain.c`, clang, `-DAURORA_CSM_HOST -DAURORA_CSM_ENABLE_PCNET`, JIT on |
| Machine | 1 vCPU, 256 MiB, BIOS mode, PCnet, 4 GiB FAT32 disk on the PIIX3 IDE channel, Setup ISO as the CD |
| Harness options | `--mode bios --cpus 1 --ram 256 --pcnet --ide-irq-delay-us 100` |
| Probe | `GXPBUS.EXE` SHA-256 `c32d2b8c8c356cc3c535d18b8b805e0deed8eed6c6ed357d592e49c3d7ee58fb` (GlassXP `87267531`) |

## Results

| Check | Result |
| --- | --- |
| Text-mode Setup: partition, FAT32 format, file copy | Pass |
| GUI Setup through "Completing the Windows 2000 Setup Wizard" | Pass |
| First boot to the desktop, automatic logon | Pass |
| Restart from the Start menu, back to the desktop | Pass |
| Shut down from the Start menu | Pass: ACPI power off, FAT32 volume marked clean |
| Display, inbox | VGA, 640 × 480, 16 colors. `PCI\VEN_1234&DEV_1111` has no inbox driver |
| Display, `gxpvbe.sys` | Installed with Have Disk. 800 × 600 at 32 bits after the restart, then 1280 × 1024 at 32 bits, kept across a restart. See the [display check](#display-check) |
| Keyboard and pointer | PS/2 keyboard and mouse on `i8042prt`. Typing, pointer travel and a left click worked |
| Disk and CD-ROM | `intelide` and `atapi` on `8086:7010` |
| Network | Inbox AMD PCnet driver. DHCP lease `10.0.2.15` from the harness PXE test server, 70 frames sent, 2 received |
| Sound | Inbox "Sound Blaster 16 or AWE32 or compatible (WDM)" driver. Playback captured on the host matches the source file |
| PCI and ACPI enumeration across a restart and a cold boot | Identical apart from volatile `DeviceReference` values |
| 2048 MiB and 4096 MiB of guest RAM | Desktop and clean shutdown at both sizes |
| Two vCPUs on the uniprocessor installation | Desktop and clean shutdown, one CPU in use |
| Fresh installation with two vCPUs | Setup chose `halmacpi.dll` and `ntkrnlmp.exe`, started both CPUs and reached Regional Settings. Not continued |
| Default e1000 in place of PCnet | Desktop. Found New Hardware asks for a driver, as Windows 2000 ships none |

Sound was checked by playing `C:\WINNT\Media\chimes.wav` with Sound Recorder while the harness wrote the PCM stream to a WAV file. The 22050 Hz stereo capture correlates with the source at 1.00000 on both channels at a gain of 0.53. The logon sound precedes it in the same capture.

## PCI inventory

`GXPBUS.EXE` printed the same list on both boots and exited with code 0.

~~~text
NT PCI registry
1022:2000
1234:1111
1B36:000D
8086:1237
8086:2668
8086:2918
8086:2922
8086:7000
8086:7010
8086:7020
Enumeration complete
~~~

| Device | Location | Windows 2000 driver |
| --- | --- | --- |
| `8086:1237` host bridge | 00.0 | Inbox, no service |
| `8086:7000` PCI to ISA bridge | 01.0 | `isapnp` |
| `8086:7010` IDE controller | 01.1 | `intelide` |
| `8086:7020` UHCI | 01.2 | `uhcd` |
| `1234:1111` display | 02.0 | None inbox. Listed as "Video Controller (VGA Compatible)" until `gxpvbe.sys` is installed |
| `1022:2000` PCnet | 03.0 | `PCnet` |
| `8086:2668` HD Audio | 04.0 | None inbox |
| `1B36:000D` xHCI | 05.0 | None inbox |
| `8086:2918` LPC bridge | 1F.0 | None inbox |
| `8086:2922` AHCI | 1F.2 | None inbox |

The ACPI namespace also leaves `ACPI0007` and `PNP0103` as unknown devices. The Sound Blaster and its game port are root-enumerated by Setup's legacy detection.

## Display check

Run on 2026-12-30, two days after the rest of this page and on a newer tree, on a copy of the installed disk.

| Item | Value |
| --- | --- |
| GlassXP | `aaccc0d2` |
| Mu | `449acad` merged with the AuroraCsm changes below at `40d4908` |
| `gxpvbe.sys` | Cross-built with llvm-mingw 20261215 (clang) instead of GCC, without `-fno-tree-loop-distribute-patterns`, which clang does not accept. SHA-256 `8e435a898ae1b7d0ceaee0c4b22f6fe27962e4524f38fda51780a20915081a73` |
| Harness options | As above |

| Check | Result |
| --- | --- |
| Device Manager, "Video Controller (VGA Compatible)", Reinstall Driver, Have Disk | Offers "AuroraCsm Bochs VBE Display Adapter (GlassXP)". Installs after the unsigned-driver prompt and asks for a restart |
| After the restart | 800 × 600 at 32 bits. "Display adapters" is listed and the entry under "Other devices" is gone |
| Display Properties, 1280 × 1024 at 32 bits, Apply, keep | Works. The harness reports the same mode |
| Restart from the Start menu | Back at 1280 × 1024 |
| Shut down from the Start menu | ACPI power off |

Not checked: `GXPDISP.EXE` (it does not link with llvm-mingw, which leaves `memcpy` undefined), any other mode, 16-bit color, a full-screen command prompt, Safe Mode, uninstalling, and sound or network alongside the driver.

## Required AuroraCsm changes

They are proposed in [Mu #122](https://github.com/aurora-silicon/mu/pull/122). Each failure below was reproduced on the unchanged emulator and cleared by the change. The four AuroraCsm end-to-end ISOs (legacy CSM, UEFI x64, UEFI IA32 and hybrid) still pass with all changes applied, and their serial output is byte-identical to the unchanged build.

| Change | Without it |
| --- | --- |
| The RSDT points at an ACPI 1.0 FADT (revision 1, 116 bytes). The XSDT keeps the revision 3 table | `halaacpi.dll` copies `Length` bytes of the FADT into a 132-byte buffer. The 244-byte table overruns it and zeroes the HAL's processor table. Bugcheck `0x5C` (`0xDEAD000A`) about 24 seconds into Setup, with the screen still on "Setup is starting Windows 2000" |
| Legacy IDE INTRQ can follow the command by a set delay (`--ide-irq-delay-us`, off by default) | GUI Setup wrote 3,669 empty 1 MiB `edb*.log` files to `WINNT\security` in two minutes, filled the disk and stalled at the end of "Installing Devices". With 100 µs or 1000 µs the folder never held more than four log files and Setup completed |
| VGA attribute, sequencer, graphics and CRTC indices beyond the standard set read as zero and ignore writes | Setup's legacy detection found a "Tseng Labs W32p Compatible Graphics Adapter" (`*PNP091A`) and installed `w32.sys`. The first boot after Setup then spun forever in that driver on a black screen |
| ISA DMA controllers (8237A pair and page registers) and a PCM data path for the Sound Blaster 16 | The inbox driver installed, but playback stayed at position 0.00 and no audio reached the host |
| The BIOS keyboard handler honors the `E0` prefix | INT 16h returned digits for the arrow keys (`5032` for Down), so the F8 startup menu ignored them. A boot sector that prints INT 16h results now shows `5000`, `4800`, `4B00` and `4D00` |

Firmware builds have no setting for the IDE delay yet. Only the host harness exposes it.

## Repeat

1. Build the harness from the AuroraCsm directory with the changes applied.
2. Create a 4 GiB sparse disk file. Boot the retail ISO with the options above and install to a FAT32 partition. FAT32 lets mtools read the guest disk on the host.
3. After the first desktop, shut down through Windows and copy the disk as a checkpoint. Work on copies.
4. With the guest stopped, copy `GXPBUS.EXE` to `C:\GXP`. Boot, run `GXPBUS.EXE > PCIBUS.TXT`, export `HKLM\SYSTEM\CurrentControlSet\Enum\PCI` with `regedit /e`, restart, repeat and compare.
5. For the network check, give the harness a PXE test server (`--pxe-nbp` with any file) and read `ipconfig /all`. For sound, add `--audio-wav` and compare the capture with the file played.

## Not established

- Nothing here ran on Apple silicon firmware.
- The interpreter (`--no-jit`) was used only for the first minutes of Setup.
- Recording, MIDI, the game port, USB devices, standby and hibernation were not exercised.
- The network check covers DHCP only.
- A full-screen command prompt shows only the first 25 of its 50 text rows. AuroraCsm draws 25.
- `command /c ver` printed nothing in one check. MS-DOS programs are unexamined.
- NTFS was not tried.
- Windows Me, XP and Server 2003 have not been run.
