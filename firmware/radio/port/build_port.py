#!/usr/bin/env python3
"""
Generator and freestanding ARM64 Mu UEFI build script for the MIT Glass
AppleBcmWifi hardware stack.

Reads upstream MIT sources from AuroraSilicon/drivers/{AppleBcmWifi,
AppleBcmCommon,AppleWifiCommon}, applies explicit asserted transforms to
prune Windows Registry/KMDF-only code while preserving all hardware logic,
PCI safety guards, DART translation contracts, and signed-boot validation,
then builds COFF ARM64 .obj files using:

  clang --target=aarch64-windows-msvc -ffreestanding -fshort-wchar \
        -fno-builtin -ffunction-sections -fdata-sections -O2
"""

import os
import pathlib
import shutil
import subprocess
import sys

PORT_DIR = pathlib.Path(__file__).resolve().parent
INCLUDE_DIR = PORT_DIR / "include"
FREESTANDING_INC_DIR = INCLUDE_DIR / "freestanding"
SRC_DIR = PORT_DIR / "src"
GEN_SRC_DIR = SRC_DIR / "generated"
BUILD_DIR = PORT_DIR / "build"

UPSTREAM_ROOT = pathlib.Path(os.environ["GLASS_ROOT"]).resolve() / "drivers"
UPSTREAM_WIFI = UPSTREAM_ROOT / "AppleBcmWifi"
UPSTREAM_COMMON = UPSTREAM_ROOT / "AppleBcmCommon"
UPSTREAM_WIFICOMMON = UPSTREAM_ROOT / "AppleWifiCommon"

CLANG = os.environ.get("CLANG", "clang")
LLVM_NM = os.environ.get(
    "LLVM_NM",
    "/opt/homebrew/opt/llvm/bin/llvm-nm"
    if pathlib.Path("/opt/homebrew/opt/llvm/bin/llvm-nm").exists()
    else "llvm-nm",
)

TARGET_CFLAGS = [
    "--target=aarch64-windows-msvc",
    "-ffreestanding",
    "-fshort-wchar",
    "-fno-builtin",
    "-ffunction-sections",
    "-fdata-sections",
    "-O2",
]


def exact_replace(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise RuntimeError(
            f"Transform '{label}' expected exactly 1 match, found {count}"
        )
    return text.replace(old, new, 1)


def generate_headers() -> list[str]:
    log: list[str] = []

    verbatim_headers = [
        (UPSTREAM_WIFI / "AppleBcmWifiCore.h", INCLUDE_DIR / "AppleBcmWifiCore.h"),
        (UPSTREAM_WIFI / "AppleBcmWifiSignedBoot.h", INCLUDE_DIR / "AppleBcmWifiSignedBoot.h"),
        (UPSTREAM_WIFI / "AppleBcmWifiScanCore.h", INCLUDE_DIR / "AppleBcmWifiScanCore.h"),
        (UPSTREAM_WIFI / "AppleBcmWifiTelemetry.h", INCLUDE_DIR / "AppleBcmWifiTelemetry.h"),
        (UPSTREAM_COMMON / "AppleDartClientAbi.h", INCLUDE_DIR / "AppleDartClientAbi.h"),
        (UPSTREAM_COMMON / "AppleBcmMsiDiag.h", INCLUDE_DIR / "AppleBcmMsiDiag.h"),
        (UPSTREAM_WIFICOMMON / "WifiCountry.h", INCLUDE_DIR / "WifiCountry.h"),
    ]
    for src, dst in verbatim_headers:
        dst.write_bytes(src.read_bytes())
        log.append(f"copied verbatim: {dst.name}")

    # AppleBcmWifiHardware.h: flatten relative include to AppleBcmDartClient.h
    hw_h = (UPSTREAM_WIFI / "AppleBcmWifiHardware.h").read_text(encoding="utf-8")
    hw_h = exact_replace(
        hw_h,
        '#include "../AppleBcmCommon/AppleBcmDartClient.h"',
        '#include "AppleBcmDartClient.h"',
        "AppleBcmWifiHardware.h flatten AppleBcmDartClient.h include",
    )
    (INCLUDE_DIR / "AppleBcmWifiHardware.h").write_text(hw_h, encoding="utf-8")
    log.append("transformed header: AppleBcmWifiHardware.h (flattened AppleBcmDartClient.h path)")

    # AppleBcmDartClient.h: hook DMA barriers to g9_dma_sync_for_{device,cpu}
    dart_h = (UPSTREAM_COMMON / "AppleBcmDartClient.h").read_text(encoding="utf-8")
    dart_h = exact_replace(
        dart_h,
        """FORCEINLINE VOID AppleBcmDartArenaWriteBarrier(VOID)
{
    KeMemoryBarrier();
}

FORCEINLINE VOID AppleBcmDartArenaReadBarrier(VOID)
{
    KeMemoryBarrier();
}""",
        """FORCEINLINE VOID AppleBcmDartArenaWriteBarrier(VOID)
{
    KeMemoryBarrier();
    g9_dma_sync_for_device(NULL, 0ULL);
}

FORCEINLINE VOID AppleBcmDartArenaReadBarrier(VOID)
{
    g9_dma_sync_for_cpu(NULL, 0ULL);
    KeMemoryBarrier();
}""",
        "AppleBcmDartClient.h route DMA barriers through g9_dma_sync_*",
    )
    (INCLUDE_DIR / "AppleBcmDartClient.h").write_text(dart_h, encoding="utf-8")
    log.append("transformed header: AppleBcmDartClient.h (wired g9_dma_sync_for_{device,cpu})")

    return log


def generate_sources() -> list[str]:
    GEN_SRC_DIR.mkdir(parents=True, exist_ok=True)
    log: list[str] = []

    for name in (
        "AppleBcmWifiCore.c",
        "AppleBcmWifiSignedBoot.c",
        "AppleBcmWifiScanCore.c",
    ):
        src = UPSTREAM_WIFI / name
        dst = GEN_SRC_DIR / name
        dst.write_bytes(src.read_bytes())
        log.append(f"copied verbatim: {name}")

    # AppleBcmWifiHardware.c: minimal, asserted KMDF/registry pruning ONLY.
    # All hardware logic, PCI safety guards, window readbacks, EROM/sys_mem
    # discovery, two-ended TCM gate, signed-boot validation, msgbuf rings,
    # IOCTL polling, and release quiesce remain verbatim.
    hw_c = (UPSTREAM_WIFI / "AppleBcmWifiHardware.c").read_text(encoding="utf-8")

    # Transform 1: Allow BusInterfaceAcquired=TRUE with NULL Get/SetBusData to
    # fall back cleanly to G9BcmPortBusGetData/SetData while preserving the
    # fail-closed !Context->BusInterfaceAcquired guard.
    hw_c = exact_replace(
        hw_c,
        """NTSTATUS
AppleBcmWifiConfigRead32(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context, ULONG Offset,
                         PULONG Value)
{
    ULONG got;

    if (!Context->BusInterfaceAcquired ||
        Context->BusInterface.GetBusData == NULL)
        return STATUS_INVALID_DEVICE_STATE;
    got = Context->BusInterface.GetBusData(Context->BusInterface.Context,
                                           PCI_WHICHSPACE_CONFIG, Value,
                                           Offset, sizeof(*Value));
    return got == sizeof(*Value) ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

NTSTATUS
AppleBcmWifiConfigWrite32(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context, ULONG Offset,
                          ULONG Value)
{
    ULONG set;

    if (!Context->BusInterfaceAcquired ||
        Context->BusInterface.SetBusData == NULL)
        return STATUS_INVALID_DEVICE_STATE;
    set = Context->BusInterface.SetBusData(Context->BusInterface.Context,
                                           PCI_WHICHSPACE_CONFIG, &Value,
                                           Offset, sizeof(Value));
    return set == sizeof(Value) ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}""",
        """NTSTATUS
AppleBcmWifiConfigRead32(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context, ULONG Offset,
                         PULONG Value)
{
    ULONG got;
    PGET_SET_DEVICE_DATA getter;

    if (Context == NULL || Value == NULL || !Context->BusInterfaceAcquired)
        return STATUS_INVALID_DEVICE_STATE;
    getter = Context->BusInterface.GetBusData != NULL
                 ? Context->BusInterface.GetBusData
                 : G9BcmPortBusGetData;
    got = getter(Context->BusInterface.Context, PCI_WHICHSPACE_CONFIG, Value,
                 Offset, sizeof(*Value));
    return got == sizeof(*Value) ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

NTSTATUS
AppleBcmWifiConfigWrite32(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context, ULONG Offset,
                          ULONG Value)
{
    ULONG set;
    PGET_SET_DEVICE_DATA setter;

    if (Context == NULL || !Context->BusInterfaceAcquired)
        return STATUS_INVALID_DEVICE_STATE;
    setter = Context->BusInterface.SetBusData != NULL
                 ? Context->BusInterface.SetBusData
                 : G9BcmPortBusSetData;
    set = setter(Context->BusInterface.Context, PCI_WHICHSPACE_CONFIG, &Value,
                 Offset, sizeof(Value));
    return set == sizeof(Value) ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}""",
        "AppleBcmWifiHardware.c ConfigRead32/Write32 fallback to G9BcmPortBus*",
    )

    # Transform 2: Prune Windows Registry write inside AppleBcmWifiDumpFirmwareConsoleEx
    # while keeping full TCM console dump and HW_LOG output intact.
    hw_c = exact_replace(
        hw_c,
        """Persist:
    if (persistBuf != NULL) {
        if (persistLen > 0 && KeGetCurrentIrql() == PASSIVE_LEVEL) {
            DECLARE_CONST_UNICODE_STRING(valName, L"LastTimeoutConsole");
            DECLARE_CONST_UNICODE_STRING(reattachValName,
                                         L"LastReattachTimeoutConsole");
            WDFKEY key;
            if (NT_SUCCESS(WdfDriverOpenParametersRegistryKey(
                    WdfGetDriver(), KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES,
                    &key))) {
                (VOID)WdfRegistryAssignValue(key, &valName, REG_BINARY,
                                             persistLen, persistBuf);
                if (Context->InPlaceReattachPending &&
                    Context->ReattachAttempt <= 1u) {
                    (VOID)WdfRegistryAssignValue(key, &reattachValName,
                                                 REG_BINARY, persistLen,
                                                 persistBuf);
                }
                WdfRegistryClose(key);
            }
        }
        ExFreePoolWithTag(persistBuf, APPLE_BCM_WIFI_POOL_TAG);
    }""",
        """Persist:
    if (persistBuf != NULL) {
        UNREFERENCED_PARAMETER(persistLen);
        ExFreePoolWithTag(persistBuf, APPLE_BCM_WIFI_POOL_TAG);
    }""",
        "AppleBcmWifiHardware.c prune registry console persistence",
    )

    # Transform 3: Prune Windows Registry parameter helpers; keep safe defaults
    # and never allow FwSeedOverride to override cryptographic RNG seeding.
    hw_c = exact_replace(
        hw_c,
        """static ULONG
AppleBcmWifiHwReadParameterUlong(PCWSTR Name, ULONG Default)
{
    UNICODE_STRING valueName;
    WDFKEY key;
    ULONG value = Default;

    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(
            WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key)))
        return Default;
    RtlInitUnicodeString(&valueName, Name);
    if (!NT_SUCCESS(WdfRegistryQueryULong(key, &valueName, &value)))
        value = Default;
    WdfRegistryClose(key);
    return value;
}""",
        """static ULONG
AppleBcmWifiHwReadParameterUlong(PCWSTR Name, ULONG Default)
{
    UNREFERENCED_PARAMETER(Name);
    return Default;
}""",
        "AppleBcmWifiHardware.c prune ReadParameterUlong registry access",
    )

    hw_c = exact_replace(
        hw_c,
        """static int
AppleBcmWifiHwReadParameterBinaryExact(PCWSTR Name, PUCHAR Buffer,
                                       ULONG Length, PULONG Malformed)
{
    UNICODE_STRING valueName;
    WDFKEY key;
    ULONG lengthQueried = 0;
    ULONG valueType = REG_NONE;
    NTSTATUS status;

    *Malformed = 0;
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(
            WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key)))
        return 0;
    RtlInitUnicodeString(&valueName, Name);
    status = WdfRegistryQueryValue(key, &valueName, Length, Buffer,
                                   &lengthQueried, &valueType);
    WdfRegistryClose(key);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND)
        return 0;
    if (!NT_SUCCESS(status) || valueType != REG_BINARY ||
        lengthQueried != Length) {
        *Malformed = 1;
        return 0;
    }
    return 1;
}""",
        """static int
AppleBcmWifiHwReadParameterBinaryExact(PCWSTR Name, PUCHAR Buffer,
                                       ULONG Length, PULONG Malformed)
{
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);
    if (Malformed != NULL)
        *Malformed = 0;
    return 0;
}""",
        "AppleBcmWifiHardware.c prune ReadParameterBinaryExact registry access",
    )

    hw_c = exact_replace(
        hw_c,
        """static VOID
AppleBcmWifiHwWriteParameterUlong(PCWSTR Name, ULONG Value)
{
    UNICODE_STRING valueName;
    WDFKEY key;

    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(
            WdfGetDriver(), KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key)))
        return;
    RtlInitUnicodeString(&valueName, Name);
    (VOID)WdfRegistryAssignULong(key, &valueName, Value);
    WdfRegistryClose(key);
}""",
        """static VOID
AppleBcmWifiHwWriteParameterUlong(PCWSTR Name, ULONG Value)
{
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(Value);
}""",
        "AppleBcmWifiHardware.c prune WriteParameterUlong registry access",
    )

    # Transform 4: Prune KMDF-only WdfDeviceSetFailed call in QueryFirmwareVersion
    # while preserving error logging, telemetry verdict, and STATUS_IO_TIMEOUT return.
    hw_c = exact_replace(
        hw_c,
        """            WdfDeviceSetFailed(Context->Device, WdfDeviceFailedNoRestart);""",
        """            /* KMDF WdfDeviceSetFailed pruned in UEFI port; caller handles NTSTATUS. */""",
        "AppleBcmWifiHardware.c prune WdfDeviceSetFailed",
    )

    (GEN_SRC_DIR / "AppleBcmWifiHardware.c").write_text(hw_c, encoding="utf-8")
    log.append(
        "transformed source: AppleBcmWifiHardware.c "
        "(config fallback + pruned registry/WdfDeviceSetFailed only)"
    )

    return log


def compile_obj(src: pathlib.Path, obj: pathlib.Path, extra_flags: list[str] | None = None) -> None:
    cmd = [
        CLANG,
        *TARGET_CFLAGS,
        "-I",
        str(INCLUDE_DIR),
        "-I",
        str(FREESTANDING_INC_DIR),
        "-Wall",
        "-Wextra",
        "-Wno-unused-parameter",
        "-Wno-unknown-pragmas",
    ]
    if extra_flags:
        cmd.extend(extra_flags)
    cmd.extend(["-c", str(src), "-o", str(obj)])
    print("+", " ".join(cmd))
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.stderr:
        print(res.stderr, end="")
    if res.returncode != 0:
        raise RuntimeError(f"Compilation failed for {src} (rc={res.returncode})")


def check_header_portability() -> None:
    probe = r"""
#include "g9_platform.h"
#include "AppleBcmWifi.h"
#include "AppleBcmWifiHardware.h"
#include "AppleBcmWifiCore.h"
#include "AppleBcmWifiSignedBoot.h"
#include "AppleBcmWifiScanCore.h"

int g9_port_header_probe(PAPPLE_BCM_WIFI_DEVICE_CONTEXT ctx) {
    (void)AppleBcmWifiHwIdentify;
    (void)AppleBcmWifiHwSetPassive;
    (void)AppleBcmWifiHwDownloadFirmware;
    (void)AppleBcmWifiHwReadSharedInfo;
    (void)AppleBcmWifiHwInitRings;
    (void)AppleBcmWifiHwStartDatapath;
    (void)AppleBcmWifiHwQueryFirmwareVersion;
    (void)AppleBcmWifiHwIoctl;
    (void)AppleBcmWifiHwPollService;
    (void)AppleBcmWifiHwStop;
    (void)AppleBcmWifiHwQuiesceForRelease;
    (void)AppleBcmWifiBuildFirmwareFooters;
    (void)AppleBcmWifiBuildEscanRequestVersioned;
    (void)AppleBcmWifiParseEscanResult;
    (void)AppleBcmWifiPortInitContext;
    (void)AppleBcmDartArenaCreate;
    return ctx != NULL ? 1 : 0;
}
"""
    checks = [
        (
            "clang aarch64-windows-msvc -ffreestanding",
            [
                CLANG,
                *TARGET_CFLAGS,
                "-I",
                str(INCLUDE_DIR),
                "-Wall",
                "-Wextra",
                "-Werror",
                "-x",
                "c",
                "-fsyntax-only",
                "-",
            ],
        ),
        (
            "host clang -std=c11 (LP64 header check)",
            [
                CLANG,
                "-std=c11",
                "-I",
                str(INCLUDE_DIR),
                "-Wall",
                "-Wextra",
                "-Werror",
                "-x",
                "c",
                "-fsyntax-only",
                "-",
            ],
        ),
    ]
    gcc_path = shutil.which("gcc")
    if gcc_path:
        checks.append(
            (
                f"{gcc_path} -std=c11 (GCC/host header check)",
                [
                    gcc_path,
                    "-std=c11",
                    "-I",
                    str(INCLUDE_DIR),
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-x",
                    "c",
                    "-fsyntax-only",
                    "-",
                ],
            )
        )
    for label, cmd in checks:
        res = subprocess.run(cmd, input=probe, capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(
                f"Header portability check failed ({label}):\n{res.stderr}"
            )
        print(f"OK header check: {label}")


def audit_symbols(objs: list[pathlib.Path]) -> str:
    defined_by: dict[str, str] = {}
    undef_by_obj: dict[str, set[str]] = {}
    def_by_obj: dict[str, set[str]] = {}

    for obj in objs:
        res = subprocess.run(
            [LLVM_NM, "--no-sort", str(obj)],
            capture_output=True,
            text=True,
            check=True,
        )
        defs: set[str] = set()
        undefs: set[str] = set()
        for line in res.stdout.splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[0] == "U":
                undefs.add(parts[1])
            elif len(parts) >= 3:
                sym_type = parts[1]
                sym_name = parts[2]
                if sym_type in ("T", "D", "R", "B", "C"):
                    defs.add(sym_name)
                    defined_by[sym_name] = obj.name
        def_by_obj[obj.name] = defs
        undef_by_obj[obj.name] = undefs

    lines: list[str] = []
    lines.append("=== Per-Object Undefined Symbols ===")
    for obj in objs:
        u = sorted(undef_by_obj[obj.name])
        lines.append(f"\n[{obj.name}] ({obj.stat().st_size} bytes, {len(def_by_obj[obj.name])} defined, {len(u)} undefined)")
        for sym in u:
            lines.append(f"  U {sym}")

    # Combined without g9_libc_compat.obj
    core_set = [o.name for o in objs if o.name != "g9_libc_compat.obj"]
    core_defs = set().union(*(def_by_obj[n] for n in core_set))
    core_undefs = set().union(*(undef_by_obj[n] for n in core_set)) - core_defs

    lines.append("\n=== Unresolved Symbols (4 WiFi objs + g9_bcm_runtime.obj) ===")
    for sym in sorted(core_undefs):
        lines.append(f"  U {sym}")

    # Combined with g9_libc_compat.obj
    all_defs = set().union(*(def_by_obj[o.name] for o in objs))
    all_undefs = set().union(*(undef_by_obj[o.name] for o in objs)) - all_defs

    lines.append("\n=== Unresolved Symbols (4 WiFi objs + g9_bcm_runtime.obj + g9_libc_compat.obj) ===")
    for sym in sorted(all_undefs):
        lines.append(f"  U {sym}")

    # Duplicate definition check across core set + libc
    seen: dict[str, str] = {}
    dups: list[str] = []
    for obj in objs:
        for sym in sorted(def_by_obj[obj.name]):
            if sym in seen:
                dups.append(f"{sym}: {seen[sym]} and {obj.name}")
            seen[sym] = obj.name
    if dups:
        lines.append("\n=== WARNING: Duplicate Defined Symbols ===")
        for d in dups:
            lines.append(f"  DUP {d}")
    else:
        lines.append("\n=== Duplicate Defined Symbols: NONE ===")

    report = "\n".join(lines) + "\n"
    (BUILD_DIR / "symbols.txt").write_text(report, encoding="utf-8")
    return report


def main() -> int:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    hlog = generate_headers()
    slog = generate_sources()
    for line in hlog + slog:
        print("GEN:", line)

    units = [
        (GEN_SRC_DIR / "AppleBcmWifiHardware.c", BUILD_DIR / "AppleBcmWifiHardware.obj"),
        (GEN_SRC_DIR / "AppleBcmWifiCore.c", BUILD_DIR / "AppleBcmWifiCore.obj"),
        (GEN_SRC_DIR / "AppleBcmWifiSignedBoot.c", BUILD_DIR / "AppleBcmWifiSignedBoot.obj"),
        (GEN_SRC_DIR / "AppleBcmWifiScanCore.c", BUILD_DIR / "AppleBcmWifiScanCore.obj"),
        (SRC_DIR / "g9_bcm_runtime.c", BUILD_DIR / "g9_bcm_runtime.obj"),
        (SRC_DIR / "g9_libc_compat.c", BUILD_DIR / "g9_libc_compat.obj"),
    ]
    for src, obj in units:
        compile_obj(src, obj)

    check_header_portability()
    report = audit_symbols([obj for _, obj in units])
    print("\n" + report)
    return 0


if __name__ == "__main__":
    sys.exit(main())
