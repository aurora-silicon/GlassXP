# GlassXP Platform PnP Inventory (`GXPPNP.EXE`)

`GXPPNP.EXE` is a shared NT 5 x86 (Windows 2000 Professional SP4 and Windows XP Professional SP3) read-only diagnostic executable that accompanies the registry-based PCI scanner `GXPBUS.EXE`.

While `GXPBUS.EXE` reads `HKLM\SYSTEM\CurrentControlSet\Enum\PCI` (which can include stale keys and omits resources, driver bindings, non-PCI devices, and live status), `GXPPNP.EXE` queries the live **present-only** Plug and Play device tree via SetupAPI and Configuration Manager (`DIGCF_ALLCLASSES | DIGCF_PRESENT`), reports assigned hardware resources, installed driver metadata, and DevNode status/problem codes, and highlights the seven core bring-up subsystems:

1. **Boot IDE** (`IDE`: PCI IDE controllers, `PCIIDE` channels, `IDE` disk and CD-ROM children)
2. **Video** (`VIDEO`: `Display` / PCI `03xxxx` adapters plus `VgaSave` fallback state)
3. **NIC** (`NIC`: hardware network controllers separated from `ROOT`/`SW` virtual WAN/RAS/packet-scheduler miniports)
4. **USB** (`USB`: UHCI/OHCI/EHCI host controllers, root/external hubs, and attached USB devices)
5. **Keyboard** (`KBD`: PS/2 `i8042prt` and HID `kbdhid` keyboards)
6. **Mouse** (`MOUSE`: PS/2 `i8042prt`, serial, and HID `mouhid` mice)
7. **Battery** (`BATTERY`: ACPI `PNP0C0A` battery, `ACPI0003` AC adapter, `CompBatt`, EC `PNP0C09`, and live `GetSystemPowerStatus`)

## Build

From `drivers/platform/`:

```sh
make
```

This cross-builds `../../build/GXPPNP.EXE` using `i686-w64-mingw32-gcc` (`-march=i386`, `-ffreestanding -nostdlib`, subsystem `console:5.0`, reproducible `--no-insert-timestamp`, linking only `-lsetupapi -ladvapi32 -lkernel32`).

Run `make check` to audit the resulting PE headers, import table, and determinism on the build host.

## Usage (Disposable NT 5 Guest)

Copy `build/GXPBUS.EXE` and `build/GXPPNP.EXE` to a disposable Windows 2000 Pro SP4 or Windows XP Pro SP3 guest disk copy and run from a command prompt:

```bat
GXPBUS.EXE > PCIBUS.TXT
GXPPNP.EXE > PNP.TXT
```

### Exit Codes

| Exit Code | Meaning |
| --- | --- |
| `0` | Present-only PnP inventory completed cleanly (`Enumeration complete`). Present devices with `DN_HAS_PROBLEM` are still valid diagnostic output, not probe errors. |
| `1` | Unsupported OS (non-NT or NT < 5.0), empty enumeration, or one or more mandatory query errors (`Inventory incomplete`). |
| `2` | Standard output write failed. |

## Privacy and Safety Guarantees

- **No serials, paths, or free-form names**: `GXPPNP.EXE` never queries Device Instance IDs, PDO names, friendly names, device descriptions, manufacturer strings, location strings, MAC addresses, volume serials, or computer/user names. Every output byte comes exclusively from compile-time constant tokens or strictly validated numeric fields (hex IDs, PCI BDF, bitmasks, resource ranges, dotted `DriverVersion`, ISO `YYYY-MM-DD` `DriverDate`, counts, and percentages).
- **Allowlisted driver tokens**: Standard Windows 2000/XP inbox driver service names are emitted from a compile-time allowlist; any non-allowlisted driver service is emitted as `custom`, `InfPath` is classified only as `INBOX`/`OEM`/`OTHER`/`-`, `ProviderName` as `MS`/`3P`/`-`, and upper/lower filters as counts (`u/l`).
- **Strictly read-only**: Zero file-creation, block-device, or registry-write calls. Opens registry keys with `KEY_QUERY_VALUE`, SCM with `SC_MANAGER_CONNECT` / `SERVICE_QUERY_STATUS`, and frees Configuration Manager handles exclusively with `CM_Free_Log_Conf_Handle` and `CM_Free_Res_Des_Handle`.
- **No fabricated hardware**: Reports only live present PnP devices and real OS power/service queries. Absent subsystems report `0` honestly.

## Verification Status

- **Host cross-build & static PE audit**: Verified on macOS build host via `i686-w64-mingw32-gcc` (see `make check`).
- The [offline Windows 2000 SP4 and XP SP3 guests](../../docs/j516c.md#verified-observations) completed their live PnP probes under QEMU. See [TEST_PLAN.md](TEST_PLAN.md) for the remaining failure cases and repeatable procedure.
