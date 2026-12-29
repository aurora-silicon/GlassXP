# Failure Modes — GlassXP Shared x86 NT 5 NIC Data Path (`GXPNET.EXE`)

Documented before writing implementation or isolated test code, per `AGENTS.md`.
Covers the shared Windows 2000 SP4 (`5.0.2195`) & Windows XP SP3 (`5.1.2600`) x86
Ethernet data path on AuroraCsm and the `GXPNET.EXE` guest diagnostic and targeted
DHCP renewal tool.

---

## 1. Firmware / Emulated PCI NIC & Inbox Driver Failure Modes

1. **Stock AuroraCsm exposes Intel 82540EM (`8086:100E`) instead of PCnet (`1022:2000`)**:
   - On `unified-windows` Mu without `AURORA_CSM_ENABLE_PCNET` + `Ops.UsePcnet=1`
     (`--pcnet`), PCI `00:03.0` presents `PCI\VEN_8086&DEV_100E&SUBSYS_001E8086&REV_03`.
   - Neither Windows 2000 SP4 nor Windows XP SP3 ships an inbox driver matching
     `DEV_100E` (`nete1000.inf` covers earlier 82542/82543/82544 devices only).
   - **Expected behavior**: `GXPNET.EXE` must detect `8086:100E` with `Problem=28`
     (`CM_PROB_FAILED_INSTALL`), classify it explicitly as
     `TIER_E1000_NO_INBOX_DRIVER`, and recommend enabling AuroraCsm opt-in PCnet
     (`UsePcnet=1` for inbox Win2000 `netamd.inf`/`pcntn5m.sys` or XP
     `netamd2.inf`/`pcntpci5.sys`) or supplying an out-of-box Intel PRO/1000
     NDIS 5.x driver locally.
2. **Firmware NIC disabled (`DisableNic=1` / `CsmNicEnable=0`)**:
   - No Ethernet device exists at `00:03.0`.
   - **Expected behavior**: Report `TIER_NO_NIC_FOUND` (exit `1`), refuse renewal
     (`REFUSED_NO_TARGET_ADAPTER`), and direct the operator to check `CsmNicEnable=1`.
3. **PCnet `1022:2000` present but unbound (`Problem=28`)**:
   - Guest has not completed Found New Hardware or media lacked `DRIVER.CAB` /
     inbox INF (`netamd.inf` + `pcntn5m.sys` on Win2000 SP4; `netamd2.inf` +
     `pcntpci5.sys` on XP SP3). Note: before initial PnP installation, the `.sys`
     may still live inside `%SystemRoot%\Driver Cache\i386\driver.cab`.
   - **Expected behavior**: Check disk presence of the OS-appropriate INF plus
     either the extracted `.sys` or `Driver Cache\i386\driver.cab`, report
     `TIER_PCNET_UNBOUND_INBOX_AVAILABLE` (or `TIER_PCNET_INBOX_FILES_MISSING`),
     and guide PnP Device Manager installation.
4. **PCnet Am79C970 vs Am79C970A NT5 miniport initialization failure (`Problem=10`)**:
   - `AuroraCsmPcnetImpl.h` reports Am79C970 silicon ID (`CSR88=0x3003`,
     `CSR89=0x0000`, PCI `REV_02`) and requires 32-bit RAM-only DMA below
     `FwReserveBase`. If inbox `pcntn5m.sys` (Win2000 SP4) or `pcntpci5.sys`
     (XP SP3) rejects a register, chip ID, or descriptor/DMA edge case on a
     live guest, PnP reports `Problem=10` (`CM_PROB_FAILED_START`) or `Problem=31`.
   - **Expected behavior**: Surface exact `PNP_PROBLEM` code (`10`/`31`), report
     `TIER_PCI_PROBLEM`, never mask failure as ready, and print targeted
     AuroraCsm PCnet bring-up checks.
5. **Shared IRQ 11 or BAR resource conflict (`Problem=12`) / Disabled (`Problem=22`) / Restart Pending (`Problem=14`)**:
   - `00:03.0` shares IRQ 11 (`INTA#`) with UHCI (`00:01.2`) and xHCI (`00:05.0`),
     using BAR0 `0xC080` and BAR1 `0xFEB80000`.
   - **Expected behavior**: Surface exact `CM_PROB_*` code and give specific
     remediation (check IRQ/BAR allocation, enable device, or reboot guest).
6. **Stale / phantom PCI registry entries after switching NIC mode (`e1000` <-> `pcnet`)**:
   - `HKLM\SYSTEM\CurrentControlSet\Enum\PCI` retains historical keys across boots
     even when a virtual NIC is removed or switched.
   - **Expected behavior**: Always query live PnP presence via `cfgmgr32.dll`
     (`CM_Locate_DevNodeA` + `CM_Get_DevNode_Status`). Count stale entries
     separately (`STALE_NIC_COUNT`) and NEVER treat a phantom registry key as a
     live adapter or target it for renewal.

---

## 2. NDIS / TCP-IP Bindings, Link & DHCP Failure Modes

7. **Adapter started in PnP, but TCP/IP is unbound or disabled**:
   - `pcntpci5.sys` starts cleanly, yet `\Device\{NetCfgInstanceId}` is absent
     from `HKLM\SYSTEM\CurrentControlSet\Services\Tcpip\Linkage` (`Bind` /
     `Export` / `Route`), or `Services\Tcpip\Start == 4` (Disabled).
   - **Expected behavior**: Report `TCPIP_BIND_STATE=UNBOUND`, classify as
     `TIER_DRIVER_STARTED_TCPIP_UNBOUND`, refuse renewal (`REFUSED_TCPIP_UNBOUND`),
     and instruct binding Internet Protocol (TCP/IP).
8. **L2 carrier / host transport down (`LINK_STATE=DOWN`)**:
   - Host UEFI SNP has no cable/link or onboard Wi-Fi has not yet associated
     (handled by separate Wi-Fi agent), so `BCR4.LEDOUT=0` and NDIS reports
     `IF_OPER_STATUS_DISCONNECTED` / `NON_OPERATIONAL`.
   - **Expected behavior**: Report `TIER_DRIVER_BOUND_LINK_DOWN` and refuse
     default `/renew` (`REFUSED_LINK_DOWN`) unless the operator explicitly passes
     `/force-link` to override stale MediaSense.
9. **DHCP Client service disabled or stopped**:
   - `Services\Dhcp\Start == 4` prevents lease acquisition/renewal.
   - **Expected behavior**: Report `DHCP_SERVICE_START=DISABLED`, refuse renewal
     (`REFUSED_DHCP_SERVICE_DISABLED`), and guide enabling the DHCP Client service.
10. **APIPA fallback (`169.254.0.0/16`) or unleased (`0.0.0.0`)**:
    - Adapter is started, bound, and link is UP, but DHCP discovery timed out.
    - **Expected behavior**: Never count `169.254.x.y` as a healthy routable IP.
      Classify `IPV4_SCOPE=APIPA_LINK_LOCAL`, `IPV4_CONFIGURED=NO`,
      `DHCP_LEASE_STATE=APIPA_FALLBACK`, `NET_TIER=TIER_LINK_UP_NO_IP`, exit `1`.
11. **Opt-in targeted renewal hits wrong interface or clobbers static IP**:
    - Calling `IpRenewAddress` on index 0 or blindly renewing all interfaces could
      disrupt unrelated adapters or fail on static configurations.
    - **Expected behavior**:
      - Default mode NEVER calls `IpRenewAddress` or `IpReleaseAddress`.
      - `/renew` and `/release-renew` require a unique live started AuroraCsm
        target adapter (`1022:2000` or `8086:100E`), exact `{NetCfgInstanceId}`
        GUID match in both `GetAdaptersInfo` and `GetInterfaceInfo` (plus matching
        interface `Index` and `MIB_IF_TYPE_ETHERNET`), `DhcpEnabled != 0`,
        `TCPIP_BIND_STATE=BOUND`, and `Dhcp` service not disabled.
      - Ambiguous multiple AuroraCsm adapters -> `REFUSED_AMBIGUOUS_ADAPTER`.
      - Static IP (`DhcpEnabled == 0`) -> `REFUSED_STATIC_IP`.
      - Non-Aurora adapters are never targeted for renewal.

---

## 3. Privacy, ABI, Security & Host Isolation Failure Modes

12. **Private identifier leakage in stdout or saved reports**:
    - On J516c, AuroraCsm forwards the physical Mac's Wi-Fi MAC onto the virtual
      NIC. Raw IPv4 addresses, gateway/DHCP/DNS server IPs, hostnames, DNS domain
      suffixes, adapter GUIDs, PnP instance paths, arbitrary vendor strings, or
      local user file paths (`C:\Documents and Settings\<user>\...`) must NEVER
      appear in `GXPNET.EXE` output or report files.
    - **Expected behavior**: Emit only fixed allow-listed tokens, integer counters,
      MAC class (`VALID_UNICAST_GLOBAL` / `VALID_UNICAST_LOCAL` / `INVALID`),
      IPv4 RFC scope + prefix length (`/24`), gateway/DNS/DHCP server booleans,
      and relative lease duration in seconds. Never echo raw strings or `/out:`
      paths into report bodies.
13. **Windows 2000 SP4 ABI breakage**:
    - Static import of XP-only APIs (`GetAdaptersAddresses`, `IsWow64Process`),
      Vista-only APIs (`GetIfEntry2`), CRT DLLs (`msvcrt.dll`), or SSE/MMX/i686
      instructions (`cmov*`, `xmm*`) would crash or fail to load on Windows 2000
      SP4 or minimal i386/i486 guests.
    - **Expected behavior**: Build freestanding `-nostdlib -march=i386 -mno-sse -mno-mmx`,
      subsystem `4.0`, statically importing ONLY Win2000-safe ANSI exports from
      `KERNEL32.dll` and `ADVAPI32.dll`. Dynamically load `cfgmgr32.dll` and
      `iphlpapi.dll` using Win2000-minimum functions (`CM_Locate_DevNodeA`,
      `CM_Get_DevNode_Status`, `GetAdaptersInfo`, `GetIfEntry`, `GetInterfaceInfo`,
      `GetPerAdapterInfo`, `IpReleaseAddress`, `IpRenewAddress`).
14. **Ring-3 port I/O or registry mutation on NT 5**:
    - Any `in`/`out` instruction in Ring-3 raises `STATUS_PRIVILEGED_INSTRUCTION`
      (`#GP`) on Windows 2000/XP. Registry writes risk corrupting guest PnP/TCP-IP.
    - **Expected behavior**: Zero port I/O instructions (verified in disassembly),
      strictly read-only `KEY_READ` registry handles, and zero registry writes.
15. **Dynamic buffer sizing / malformed registry / integer overflow**:
    - `GetAdaptersInfo`, `GetInterfaceInfo`, and `GetPerAdapterInfo` return
      `ERROR_BUFFER_OVERFLOW` / `ERROR_INSUFFICIENT_BUFFER` with required sizes;
      registry strings may lack NUL terminators (`REG_SZ` / `REG_MULTI_SZ`) or
      exceed fixed buffers.
    - **Expected behavior**: Enforce strict upper bounds (`<= 1 MiB` heap caps),
      bounded retry loops, explicit NUL termination after every `RegQueryValueExA`,
      overflow-checked string builders, and clean `HeapFree` / `RegCloseKey` on
      every exit path.
16. **Unsupported OS, Safe Mode, or Mac storage exposure**:
    - Running on Win9x (`VER_PLATFORM_WIN32_WINDOWS`), unknown non-NT5 OS, Safe
      Mode without networking (`SM_CLEANBOOT == 1`), or a misconfigured firmware
      exposing Apple PCI (`PCI\VEN_106B`) must fail closed clearly.
    - **Expected behavior**: Reject non-NT5 (`TIER_UNSUPPORTED_OS`, exit `2`),
      flag `PCI\VEN_106B` as `MAC_STORAGE_GUARD=FAIL_APPLE_PCI_EXPOSED` (exit `2`),
      and refuse renewal in Safe Mode (`REFUSED_SAFE_MODE`).
