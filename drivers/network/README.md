# GlassXP Shared x86 NT 5 Network Data Path (`GXPNET.EXE`)

Shared Ethernet NIC data path analysis, inbox driver verification matrix, setup
guidance, and freestanding guest tool (`GXPNET.EXE`) for **x86 Windows 2000 SP4
(NT 5.0, build 2195)** and **x86 Windows XP SP3 (NT 5.1, build 2600)** running
under Mu [AuroraCsm](https://github.com/aurora-silicon/mu/tree/f7f88f02b73211e4451894990981be99b3d84dab/Silicon/Apple/AppleSiliconPkg/Application/AuroraCsm/)
on Apple silicon.

The inbox matrix below applies to i386. The [XP x64 SP2](../../docs/xp64.md)
disc has an Intel 82540EM match for PCI `8086:100E`, subsystem `001E8086`,
in `NETE1G3E.INF`. Use `--offline-e1000` for that guest's isolated
[SMP boot](../../docs/smp.md). The optional GlassXP AMD64 PCnet miniport
needs its own binding, receive, lease and traffic checks before use.

> **Scope boundary**: This directory owns the shared **L2/L3 Ethernet NIC data
> path** (PCI NIC selection, NT 5 inbox NDIS 5.0 driver matching, TCP/IP & DHCP
> bindings, link/IP/DHCP inspection, and opt-in targeted DHCP renewal). Wi-Fi
> scanning, association, control (`GXP_IOCTL_WIFI` / `G9WB`), and tray UI are
> owned by a separate component.

---

## 1. AuroraCsm NIC Transport & PCI Surfaces (Read-Only Study)

The Mu `AuroraCsm` firmware and [local radio adapter](../../firmware/radio/) expose a
single virtual PCI Ethernet slot at **`00:03.0`** (`INTA#` -> IRQ 11 / GSI 11,
PCI class `02:00:00`), backed by the transport-agnostic `CSM_NET_HOST_OPS`
callback table (`NetTx`, `NetRx`, `NetLinkUp`, `NetGetMac`, `GetTicksNs`):

- **Host UEFI SNP transport** (`mu/.../AuroraCsmUefiHost.c`): bridges ARM64
  `EFI_SIMPLE_NETWORK_PROTOCOL` (`UefiNetTx`, `UefiNetRx`, `UefiNetLinkUp`,
  `UefiNetGetMac`) into `Ops.Net` when `CsmNicEnable` and `HostSnpReady` are set.
- **Onboard J516c BCM4388 radio bridge** (`firmware/radio/G9Radio.inc`
  + Mu’s `Tools/LegacyCsm/radio.patch`): feeds Ethernet II frames (`G9Tx`, `G9Rx`, `G9Link`, `G9Mac`)
  into `Ops.Net` and explicitly enables the opt-in PCnet NIC
  (`Ops.UsePcnet = 1; Ops.DisableNic = 0; Ops.DisablePxe = 1;`).

AuroraCsm implements **two** mutually exclusive PCI NIC personalities at `00:03.0`:

| AuroraCsm Personality | Exact PCI Identity | PCI BARs & IRQ | Mu Source | Windows 2000 SP4 (5.0.2195) Inbox | Windows XP SP3 (5.1.2600) Inbox |
| --- | --- | --- | --- | --- | --- |
| **Opt-in AMD PCnet-PCI** (`AURORA_CSM_ENABLE_PCNET`, `Ops.UsePcnet=1` / `--pcnet`) | `PCI\VEN_1022&DEV_2000`<br>`SUBSYS_20001022` `REV_02` | BAR0: 32 B I/O (`0xC080`)<br>BAR1: 32 B MMIO (`0xFEB80000`)<br>IRQ 11 (`INTA#`, updates on PCI `0x3C` write) | `origin/feat/j516c-win95-pcnet` (`592cec70`): `AuroraCsmPcnet.h`, `AuroraCsmPcnetImpl.h`, `AuroraCsmDevices.c` | **Verified inbox NDIS 5.0** (`I386\NETAMD.IN_`, `DriverVer=10/28/1999,4.8.0.0`: `[AMD]` generic `PCI\VEN_1022&DEV_2000` -> `PCIpcnet.ndi`, `AddService=PCnet`, `Ndi\Service=PCNet5`, `ServiceBinary=%12%\pcntn5m.sys`) | **Verified inbox NDIS 5.0** (`I386\NETAMD2.IN_`, `DriverVer=07/01/2001,4.38.0.0`: `[AMD]` generic `PCI\VEN_1022&DEV_2000` -> `PCIpcnet.ndi`, `AddService=PCnet`, `Ndi\Service=PCNet5`, `ServiceBinary=%12%\pcntpci5.sys`) |
| **Default Intel 82540EM (e1000)** (`DisableNic=0`, `UsePcnet=0`) | `PCI\VEN_8086&DEV_100E`<br>`SUBSYS_001E8086` `REV_03` | BAR0: 128 KiB MMIO (`0xFEB80000`)<br>BAR1: 64 B I/O (`0xC080`)<br>IRQ 11 (`INTA#`) | `unified-windows`: `AuroraCsmNetPxe.h`, `AuroraCsmNetPxe.c`, `AuroraCsmDevices.c` | **NO inbox driver**<br>(`nete1000.inf` covers older 82542/82543 only, not `DEV_100E`) | **NO inbox driver**<br>(`nete1000.inf` covers 82542/82543/82544 only, not `DEV_100E`) |

---

## 2. Selected Shared Data Path: Inbox-Compatible AMD PCnet-PCI (`1022:2000`)

**Recommendation**: Use AuroraCsm's existing opt-in **AMD PCnet-PCI (`PCI\VEN_1022&DEV_2000`)**
personality (`AURORA_CSM_ENABLE_PCNET` + `Ops.UsePcnet = 1`) as the canonical
shared Ethernet data path across both **Windows 2000 SP4** and **Windows XP SP3**.

### Why this path is preferred (no custom unsigned NDIS 5.0 `.sys` required)

1. **Verified inbox NDIS 5.0 miniport match on BOTH Windows 2000 SP4 and Windows XP SP3**:
   Direct inspection of original x86 installation INFs confirms exact generic
   PCI matches for AuroraCsm's `PCI\VEN_1022&DEV_2000&SUBSYS_20001022&REV_02`
   (no revision or subsystem exclusion) on both targets:
   - **Windows 2000 Professional SP4 (`I386\NETAMD.IN_`, `DriverVer=10/28/1999,4.8.0.0`)**:
     `[AMD]` maps **`PCI\VEN_1022&DEV_2000`** -> `PCIpcnet.ndi`
     (`AMD PCNET Family PCI Ethernet Adapter`), copies **`pcntn5m.sys`** to
     `%12%`, registers service `PCnet` (`ServiceBinary=%12%\pcntn5m.sys`,
     `LoadOrderGroup=NDIS`), sets `Ndi\Service="PCNet5"`, `UpperRange="ndis5"`,
     `LowerRange="ethernet"`, and sets `LED0..LED3="10000"`.
   - **Windows XP SP3 (`I386\NETAMD2.IN_`, `DriverVer=07/01/2001,4.38.0.0`)**:
     `[AMD]` maps **`PCI\VEN_1022&DEV_2000`** -> `PCIpcnet.ndi`
     (`AMD PCNET Family PCI Ethernet Adapter`), copies **`pcntpci5.sys`** to
     `%12%`, registers service `PCnet` (`ServiceBinary=%12%\pcntpci5.sys`,
     `LoadOrderGroup=NDIS`), sets `Ndi\Service="PCNet5"`, `UpperRange="ndis5"`,
     `LowerRange="ethernet"`, and sets `TcpipOffload="0"`, `Priority8021p="0"`,
     `LED0..LED3="10000"`.
   - **PnP auto-match note**: Both INFs list `PCI\VEN_1022&DEV_2000` under
     `[ControlFlags] ExcludeFromSelect`, so Windows binds it automatically via
     Plug and Play (Found New Hardware / Update Driver search) rather than the
     manual Add Hardware picker.
2. **Same virtual NIC across Glass9x and GlassXP**: Matches the exact PCI device
   and `CSM_NET_HOST_OPS` Ethernet II transport already proven with Glass9x
   (`pcntn3.vxd` / `pcntn4m.sys` / `pcntn5m.sys`) and the J516c BCM4388 radio
   bridge (`G9Radio.inc`).
3. **32-bit PCI NDIS 5.0 hardware features already present in `AuroraCsmPcnetImpl.h`**:
   - **32-bit DWIO mode**: automatically entered on a 32-bit write to RDP (`0x10`)
     on BAR0 I/O or BAR1 MMIO (with WIO/DWIO resets preserving mode per Am79C970 spec).
   - **32-bit PCI descriptor format (`SWSTYLE = 2/3`)**: `BCR20` / `CSR58` sets
     `SSIZE32` (`bit 8`) for 28-byte Init Blocks, 16-byte TX/RX ring descriptors,
     and full 32-bit physical addresses (`PcnetLoadInitBlock`, `PcnetTransmit`,
     `PcnetDeliverOneRx`).
   - **Link carrier reporting (`MediaSense`)**: `BCR4` bit 15 (`LEDOUT`) reflects
     live `Net->NetLinkUp()` whenever `LNKSE` (bit 6) is set.
   - **Dynamic NT5 PCI IRQ routing**: writing PCI config offset `0x3C` updates
     `M->Pcnet.Irq` via `CsmPcnetSetIrqLine()`.
   - **Framing & DMA safety**: appends IEEE 802.3 CRC-32 FCS on RX, enforces
     64-bit LADRF multicast hash filtering, and restricts DMA strictly to valid
     32-bit guest RAM below `FwReserveBase` (`PcnetDmaRangeValid`).

### Firmware & On-Guest Bring-Up Watchpoints (Must Verify on Real NT 5 Guests)

Windows 2000 SP4 and XP SP3 each obtained an active DHCP lease and two
echo replies on an isolated QEMU PCnet network. Reproduce the test with
[the offline peer](../../tools/lab/README.md#isolated-pcnet-check). Verify
AuroraCsm independently on each guest.

- **Firmware selection**. Verify the compiled PCnet switch and
  `Ops.UsePcnet=1` in the selected firmware. An Intel `8086:100E` interface
  instead triggers `TIER_E1000_NO_INBOX_DRIVER`.
- **Am79C970 vs Am79C970A Chip ID (`CSR88`/`CSR89`)**: `AuroraCsmPcnetImpl.h`
  currently reports Am79C970 (`CSR88=0x3003`, `CSR89=0x0000`, `REV_02`). Confirm
  that inbox Windows 2000 SP4 `pcntn5m.sys` and XP SP3 `pcntpci5.sys` start
  cleanly (`Problem=0`, `DN_STARTED`) with `0x00003003` (if either miniport
  requires Am79C970A `0x02621003` / `CSR5` suspend semantics, investigate
  the firmware contract in Mu first).
- **32-bit DMA guest RAM ceiling**: `PcnetDmaRangeValid` rejects physical
  addresses `> 0xFFFFFFFF`. Keep x86 NT 5 guest RAM `<= 3 GiB` (no PAE buffers
  above 4 GiB).
- **Default `8086:100E` fallback**: If a test intentionally runs stock AuroraCsm
  with `8086:100E` (`UsePcnet=0`), supply Intel's out-of-box PRO/1000 NDIS 5.x
  driver (`e1000325.sys` matching `PCI\VEN_8086&DEV_100E&SUBSYS_001E8086`)
  locally on disposable media (never commit vendor drivers to Git). `GXPNET.EXE`
  discovers, inspects, and supports targeted DHCP renewal on **both** `1022:2000`
  and `8086:100E` once a driver and TCP/IP are bound.

---

## 3. Guest Tool Usage (`GXPNET.EXE`)

`GXPNET.EXE` is a freestanding, zero-CRT i386 Win32 console executable
(PE subsystem `4.0`, ANSI, statically importing only Windows 2000-safe exports
from `KERNEL32.dll` and `ADVAPI32.dll`, dynamically loading Windows 2000-safe
functions from `cfgmgr32.dll` and `iphlpapi.dll`, zero port I/O, zero registry
writes).

```bat
GXPNET.EXE
GXPNET.EXE /out:C:\GXP\NET01.TXT
GXPNET.EXE /target:pcnet
GXPNET.EXE /renew
GXPNET.EXE /release-renew /out:C:\GXP\NETRENEW.TXT
```

### Command-Line Options

| Option | Behavior |
| --- | --- |
| *(none)* / `/probe` | Read-only discovery of PCI NICs, live PnP status (`cfgmgr32`), inbox file presence, `Tcpip`/`Dhcp` services & bindings, NDIS link/speed/counters, IPv4/DHCP classification, and OS-specific setup guidance. Never mutates network state. |
| `/out:<path>` | Also writes the sanitized report to `<path>` (path itself is never echoed inside the report). |
| `/target:auto\|pcnet\|e1000` | Target adapter selection (`auto` prefers live started PCnet `1022:2000`, then live started e1000 `8086:100E`, then any live AuroraCsm NIC). |
| `/renew` | **Opt-in** targeted DHCP renewal (`IpRenewAddress`) strictly on the verified, unique AuroraCsm Ethernet adapter matched by exact `{NetCfgInstanceId}` GUID and interface index. Re-snapshots before/after IPv4 and DHCP state. |
| `/release-renew` | **Opt-in** targeted `IpReleaseAddress` followed by `IpRenewAddress` strictly on the verified AuroraCsm adapter. |
| `/force-link` | Only with `/renew` or `/release-renew`: allows renewal attempt even if NDIS MediaSense reports link down. |
| `/quiet` | Emits structured `KEY=VALUE` lines only (omits human-readable `GUIDANCE:` block). |
| `/?`, `/h`, `/help` | Prints usage and exits `0`. |

### Privacy Guarantees (Zero Private Identifiers)

`GXPNET.EXE` inspects MACs, IPv4 addresses, gateways, DHCP/DNS servers, adapter
GUIDs, PnP instance IDs, and registry paths internally, and **never prints** any
of them:

- **MAC address** -> classified only as `VALID_UNICAST_GLOBAL`, `VALID_UNICAST_LOCAL`, `INVALID`, or `UNAVAILABLE`.
- **IPv4 / Gateway** -> classified only by scope (`RFC1918_10`, `RFC1918_172_16`, `RFC1918_192_168`, `CGNAT_100_64`, `APIPA_LINK_LOCAL`, `LOOPBACK`, `PUBLIC_ROUTABLE`, `NONE`) and CIDR prefix length (`/24`).
- **DNS / DHCP servers** -> reported only as presence flags (`YES`/`NO`), count (`DNS_COUNT`), lease state (`ACTIVE`, `APIPA_FALLBACK`, `UNLEASED`, `EXPIRED`, `STATIC`, `UNKNOWN`), and relative lease duration in seconds (`DHCP_LEASE_DURATION_SEC`).
- **GUIDs / Instance IDs / Hostnames / DNS suffixes / User paths** -> never printed.

### Targeted Renewal Fail-Closed Gates

Default runs perform **zero** mutations. `/renew` and `/release-renew` refuse to
call `IpReleaseAddress` / `IpRenewAddress` (exiting `1` with explicit
`RENEW_STATUS=REFUSED_*`) if any gate fails:

- Non-NT5 OS (`REFUSED_UNSUPPORTED_OS`) or Safe Mode without networking (`REFUSED_SAFE_MODE`)
- `iphlpapi.dll` missing or missing `GetInterfaceInfo`/`IpRenewAddress` (`REFUSED_API_UNAVAILABLE`)
- No live started AuroraCsm adapter (`REFUSED_NO_TARGET_ADAPTER`) or multiple ambiguous candidates (`REFUSED_AMBIGUOUS_ADAPTER`)
- `Tcpip\Linkage` does not bind the adapter (`REFUSED_TCPIP_UNBOUND`) or exact `{NetCfgInstanceId}` not found in `GetAdaptersInfo` / `GetInterfaceInfo` (`REFUSED_INTERFACE_NOT_MATCHED`)
- Adapter configured for static IP (`REFUSED_STATIC_IP`) or `Dhcp` service disabled (`REFUSED_DHCP_SERVICE_DISABLED`)
- Link reported DOWN without `/force-link` (`REFUSED_LINK_DOWN`)

### Exit Codes

| Exit Code | Meaning |
| --- | --- |
| `0` | Ready (`TIER_READY_IP_DHCP` or `TIER_READY_IP_STATIC`), and any requested `/renew` or `/release-renew` succeeded with a valid non-APIPA IPv4 address (or `/help` displayed). |
| `1` | Discovery completed cleanly, but the network data path is not yet ready (unbound driver, missing NIC, PnP problem, TCP/IP unbound, link down, APIPA/no IP, Safe Mode, or renewal refused/failed). See `NET_TIER`, `REASON`, and `GUIDANCE:` lines. |
| `2` | Fatal error: invalid CLI arguments, unsupported non-NT5 OS, output file/stdout write failure, or Mac storage isolation guard failure (`PCI\VEN_106B` exposed). |

---

## 4. Windows 2000 SP4 & Windows XP SP3 Setup Checklist

1. **Firmware**: Boot AuroraCsm with `CsmNicEnable=1` (`DisableNic=0`) and
   opt-in PCnet (`AURORA_CSM_ENABLE_PCNET`, `Ops.UsePcnet=1`). Keep internal Mac
   storage inaccessible and use disposable guest disk copies (`<= 3 GiB` RAM).
2. **Verify PCI node**: Run `GXPBUS.EXE` and `GXPNET.EXE` in a Command Prompt.
   Confirm `PCI_ID=1022:2000`, `PCI_SUBSYS_MATCH=EXACT_PCNET_20001022`, and
   `PNP_STATE=LIVE_STARTED` (`PNP_PROBLEM=0`).
   - If `NET_TIER=TIER_PCNET_UNBOUND_INBOX_AVAILABLE`: open **Device Manager** ->
     **Ethernet Controller** -> **Update Driver** (let Plug and Play search
     automatically; `[ControlFlags] ExcludeFromSelect` hides the manual picker)
     and install the inbox **AMD PCNET Family PCI Ethernet Adapter**
     (`netamd.inf` / `pcntn5m.sys` on Windows 2000 SP4; `netamd2.inf` /
     `pcntpci5.sys` on Windows XP SP3, from `%SystemRoot%\inf` and `DRIVER.CAB`
     / installation `I386`).
   - If `NET_TIER=TIER_E1000_NO_INBOX_DRIVER`: switch AuroraCsm to `UsePcnet=1`
     (recommended) or install Intel's out-of-box PRO/1000 driver for
     `PCI\VEN_8086&DEV_100E&SUBSYS_001E8086` locally.
3. **Verify TCP/IP & DHCP bindings**:
   - **Windows 2000 SP4**: *Start -> Settings -> Network and Dial-up Connections* ->
     *Local Area Connection* -> *Properties* -> confirm **Internet Protocol (TCP/IP)**
     is checked and configured for *Obtain an IP address automatically* (unless
     static IP is intended). Verify `DHCP Client` service is *Automatic / Started*.
   - **Windows XP SP3**: *Start -> Control Panel -> Network Connections* ->
     *Local Area Connection* -> *Properties* -> confirm **Internet Protocol (TCP/IP)**
     is checked and `DHCP Client` service is *Automatic / Started*.
4. **Link & Lease**: If using onboard Wi-Fi, associate first with the separate
   GlassXP Wi-Fi utility so `LINK_STATE=UP`, then run `GXPNET.EXE` (and
   `GXPNET.EXE /renew` if an existing APIPA/stale lease needs targeted renewal).

---

## 5. Build & Repeatable Isolated E2E Verification

From the `GlassXP` root (with `i686-w64-mingw32-gcc`, `i686-w64-mingw32-objdump`,
a host C compiler, and `python3`):

```sh
make -C drivers/network all verify e2e
```

To build and verify into a private scratch path without touching `build/`:

```sh
make -C drivers/network OUT=/tmp/gxpnet-scratch/GXPNET.EXE REPORT=/tmp/gxpnet-scratch/net-e2e.json all verify e2e
```

- `all` builds `../../build/GXPNET.EXE` (deterministic PE32, no CRT, i386 floor).
- `verify` audits PE32 headers (`pei-i386`, non-zero `BaseOfData`, OS/Subsystem
  `4.0`, console), static DLL allow-list (`ADVAPI32.dll` + `KERNEL32.dll` only),
  i386-only ISA, and zero `in`/`out` port I/O instructions.
- `e2e` runs `verify_network.py`: verifies every imported symbol against a
  strict Windows 2000 SP4 export allow-list, checks deterministic rebuild SHA-256
  equality, and compiles + runs 14 host-emulated end-to-end scenarios directly
  against `gxpnet.c` (covering Windows 2000 SP4, Windows XP SP3, PCnet, e1000,
  ghost PCI keys, bindings, link states, APIPA, targeted `/renew` &
  `/release-renew`, static IP refusal, disabled DHCP refusal, ambiguous NIC
  refusal, PnP problems, storage isolation, and strict PII leakage torture
  testing), producing a verifiable JSON artifact.

---

## 6. Qualification Status

| Layer | Status | Evidence |
| --- | --- | --- |
| Inbox INF PCI match (`PCI\VEN_1022&DEV_2000` -> `PCIpcnet.ndi`) | **Verified** | Original x86 Win2000 SP4 `I386\NETAMD.IN_` (`pcntn5m.sys`) & WinXP SP3 `I386\NETAMD2.IN_` (`pcntpci5.sys`) |
| Cross-build (`GXPNET.EXE` i386 PE32, Win2000 ABI, zero CRT, zero port I/O) | **Verified** | `make -C drivers/network verify` |
| Host-emulated E2E (`gxpnet.c` against Win2000 SP4 & XP SP3 registry/CfgMgr32/IPHelper scenarios + PII scrub) | **Verified** | `make -C drivers/network e2e` JSON report |
| Windows 2000 SP4 and XP SP3 on QEMU | Passed | Inbox PCnet, isolated DHCP and two replies per guest |
| J516c onboard radio and PCnet | DHCP verified | [Both Windows guests](../../docs/j516c.md#supervised-wi-fi-and-address-assignment) used their assigned addresses. Firmware matched the source of an outgoing IPv4 frame and blocked it. General traffic remains untested. |
