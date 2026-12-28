#!/usr/bin/env python3
"""Prepare a fresh FAT32 lab image offline. Never mount or modify the input."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from package import BUILD, amd64_binary, collect, verify
from media.pe_audit import check_pe_compatibility, parse_pe_bytes

SIZE = 3072 << 20
FIRST = 63
MEDIA = {
    "xp64": (
        "winxp64",
        b"Windows XP Professional x64 Edition",
        "ace108a116ed33ddbfd6b7e2c5f21bcef9b3ba777ca9a8052730138341a3d67d",
        "7b7671166cde8cbb8af9ede79d0c4cd38208f77a5b59e7ba661d839a870a101e",
    ),
    "xp": (
        "winxp",
        b"Microsoft Windows XP Professional",
        "fd8c8d42c1581e8767217fe800bfc0d5649c0ad20d754c927d6c763e446d1927",
        "77263ad2c7b56ca964f6055a21a303bf7f031794a8ab27d251d9d2888fe5cfba",
    ),
    "2000": (
        "win2k",
        b"Microsoft Windows 2000 Professional",
        "e3816f6e80b66ff686ead03eeafffe9daf020a5e4717b8bd4736b7c51733ba22",
        "7c040e3792dbbbccab173e845da9a86bb8e753f2de07f007efba625a18be0d1a",
    ),
}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def run(*args, data=None):
    return subprocess.run(
        args, input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True
    ).stdout


def check_layout(path):
    if path.stat().st_size != SIZE or path.stat().st_mode & 0o222:
        raise ValueError("expected a read-only 3072 MiB checkpoint")
    with path.open("rb") as disk:
        mbr = disk.read(512)
        disk.seek(FIRST * 512)
        vbr = disk.read(512)
    if (
        mbr[510:] != b"\x55\xaa"
        or mbr[446] != 128
        or mbr[450] not in (11, 12)
        or any(mbr[462:510])
        or vbr[510:] != b"\x55\xaa"
        or struct.unpack_from("<II", mbr, 454) != (FIRST, SIZE // 512 - FIRST)
        or struct.unpack_from("<H", vbr, 11)[0] != 512
        or struct.unpack_from("<II", vbr, 28) != (FIRST, SIZE // 512 - FIRST)
        or vbr[82:90] != b"FAT32   "
    ):
        raise ValueError("unexpected partition table or FAT32 geometry")


def boot_entry(original, edition):
    line = (
        rb'(?im)^multi\(0\)disk\(0\)rdisk\(0\)partition\(1\)\\WINNT="'
        + re.escape(edition)
        + rb'"'
    )
    if (
        len(original) > 8192
        or len(re.findall(line, original)) != 1
        or b"/hal=" in original.lower()
        or b"/kernel=" in original.lower()
        or b"default=multi(0)disk(0)rdisk(0)partition(1)\\winnt\r\n"
        not in original.lower()
        or original.lower().count(b"/fastdetect") != 1
    ):
        raise ValueError("unexpected loader entry or edition")
    updated, n = re.subn(rb"(?im)^timeout=[0-9]+\r$", b"timeout=2\r", original)
    if n != 1:
        raise ValueError("missing or duplicate loader timeout")
    return re.sub(
        rb"(?i)/fastdetect", b"/hal=GXPHAL.DLL /fastdetect /sos /bootlog", updated
    )


def lab_binary(source):
    if source.is_symlink() or not source.is_file() or not 0 < source.stat().st_size < 1 << 20:
        raise ValueError("missing or invalid lab binary")
    driver = source.read_bytes()
    pe = parse_pe_bytes(driver, source.name)
    issues = check_pe_compatibility(pe, "win2000", source.suffix.lower())
    if pe.timestamp or (source.suffix.lower() == ".sys" and not pe.checksum_valid) or any(f.severity == "error" for f in issues):
        raise ValueError("invalid lab binary")
    return driver


def lab_service(folder, vol, read, write, desktop=False, observer=False, *, amd64=False):
    """Register one lab binary on the disposable copy. Never replace a service."""
    source = BUILD / ("GXPOBS.EXE" if observer else "GXPDESK.EXE" if desktop else "GXPLAB.SYS")
    if amd64 and not (desktop and observer):
        raise ValueError("only the native observer is supported on XP x64")
    driver = amd64_binary(BUILD / "x64" / source.name) if amd64 else lab_binary(source)
    base = "WINNT/system32/"
    service_dir = base if desktop else base + "drivers/"
    if source.name.lower().encode() in run("mdir", "-a", "-b", "-i", vol, "::/" + service_dir).lower():
        raise ValueError("lab binary already exists")
    system = base + "config/SYSTEM"
    hive = folder / "SYSTEM"
    hive.write_bytes(read(system))
    select = run("hivexsh", hive, data=b"cd Select\nlsval\n")
    for name in (b"Current", b"Default"):
        if b'"' + name + b'"=dword:00000001' not in select.splitlines():
            raise ValueError("expected the first control set")
    path = b"cd ControlSet001\\Services\n"
    services = run("hivexsh", hive, data=path + b"ls\n").lower().splitlines()
    if not services or {b"gxplab", b"gxp", b"glassxp", b"gxpdesktop"}.intersection(services):
        raise ValueError("missing or previously modified Services")
    if desktop:
        # Fixed one-shot application on the interactive NT 5 window station.
        # No change to Winlogon or the account used by the installed shell.
        executable = source.name.encode("ascii")
        run("hivexsh", "-w", hive, data=path + (
            b"add GXPDesktop\ncd GXPDesktop\nsetval 5\nObjectName\nstring:LocalSystem\nType\ndword:272\nStart\ndword:2\n"
            b"ErrorControl\ndword:0\nImagePath\nexpandstring:%SystemRoot%\\system32\\" + executable + b"\ncommit\n"
        ))
        values = run("hivexsh", hive, data=path + b"cd GXPDesktop\nlsval\n")
        if set(values.splitlines()) != {
            b'"ObjectName"="LocalSystem"', b'"Type"=dword:00000110', b'"Start"=dword:00000002', b'"ErrorControl"=dword:00000000',
            b'"ImagePath"=str(2):"%SystemRoot%\\\\system32\\\\' + executable + b'"'
        }:
            raise ValueError("desktop service readback failed")
        write(service_dir + source.name, driver)
        write(system, hive.read_bytes())
        return hashlib.sha256(driver).hexdigest()
    # Use NT's Base load group and an explicit, noncritical system-start path.
    run("hivexsh", "-w", hive, data=path + (
        b"add GXPLAB\ncd GXPLAB\nsetval 5\nType\ndword:1\nStart\ndword:1\n"
        b"ErrorControl\ndword:0\nGroup\nstring:Base\n"
        b"ImagePath\nexpandstring:system32\\drivers\\gxplab.sys\ncommit\n"
    ))
    values = run("hivexsh", hive, data=path + b"cd GXPLAB\nlsval\n")
    if set(values.splitlines()) != {
        b'"Type"=dword:00000001', b'"Start"=dword:00000001', b'"ErrorControl"=dword:00000000',
        b'"Group"="Base"', b'"ImagePath"=str(2):"system32\\\\drivers\\\\gxplab.sys"'
    }:
        raise ValueError("lab service readback failed")
    write(service_dir + source.name, driver)
    write(system, hive.read_bytes())
    return hashlib.sha256(driver).hexdigest()


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("edition", choices=MEDIA)
    cli.add_argument("checkpoint", type=Path)
    cli.add_argument("iso", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--graphics", action="store_true")
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument(
        "--smoke",
        choices=("generic", "j516c"),
        help="run the offline smoke exercise once at first desktop logon on this copy",
    )
    mode.add_argument("--early", action="store_true", help="J516c kernel test on a disposable offline copy")
    mode.add_argument("--lease-check", action="store_true",
                      help="report PCnet readiness at logon without scanning or joining")
    mode.add_argument("--picker-check", action="store_true",
                      help="check the current lab association in the NT picker, DHCP only")
    mode.add_argument("--desktop-check", action="store_true",
                      help="offline J516c desktop test with fixed status markers and graphics")
    load = cli.add_mutually_exclusive_group()
    load.add_argument("--core-bench", action="store_true",
                      help="run the fixed-work XP x64 benchmark after the scheduling probe")
    load.add_argument("--sustain", action="store_true",
                      help="run 64 rounds of the pinned XP x64 CPU workload")
    mode.add_argument("--smp-probe", type=int, choices=(2, 4, 8, 12, 16, 32, 64),
                      help="stage a native scheduling check (i386 also needs smp_stage.py)")
    cli.add_argument("--wow64-check", action="store_true",
                     help="compare native and Win32 PCI inventories during the XP x64 SMP run")
    shell = cli.add_mutually_exclusive_group()
    shell.add_argument("--before-shell", action="store_true",
                       help="run --desktop-check as a one-shot interactive lab service on this private disk")
    shell.add_argument("--observe-shell", action="store_true",
                       help="monitor shell readiness and run the test at normal user Startup")
    cli.add_argument("--glquake", nargs=2, type=Path, metavar=("EXE", "PAK0"),
                     help="stage the known local shareware demo on a private interactive trial only")
    cli.add_argument("--demo", choices=("1", "2", "3"), help="select the bundled GLQuake demo (default 1)")
    cli.add_argument("--game-bsp", action="store_true",
                     help="restrict the XP x64 GLQuake launcher and game to the boot processor")
    cli.add_argument("--benchmark", action="store_true", help="time a bounded OpenGL scene on the desktop")
    cli.add_argument("--gestures", action="store_true", help="allow 90 seconds for the operator input check")
    cli.add_argument("--refresh", action="store_true",
                     help="restage a powered-off lab copy after offline device installation")
    args = cli.parse_args()
    amd64 = args.edition == "xp64"
    physical = amd64 and args.smp_probe in (4, 8, 12, 16)
    gaming = physical and bool(args.glquake)
    if (args.core_bench or args.sustain) and not physical:
        cli.error("CPU benchmarks require xp64 with --smp-probe 4, 8, 12 or 16")
    if args.smp_probe == 12 and not amd64:
        cli.error("--smp-probe 12 requires xp64")
    if args.wow64_check and not (amd64 and args.smp_probe):
        cli.error("--wow64-check requires xp64 and --smp-probe")
    if amd64 and (args.refresh or args.graphics or args.early or args.desktop_check or
                  args.smoke or args.lease_check or args.picker_check):
        cli.error("XP x64 accepts a clean ACPI checkpoint and optional --smp-probe only")
    if not amd64 and args.smp_probe == 64:
        cli.error("64 processors require a native XP x64 probe")
    if (args.before_shell or args.observe_shell) and not args.desktop_check:
        cli.error("shell options require --desktop-check")
    if (args.gestures or ((args.glquake or args.benchmark) and not gaming)) and not args.observe_shell:
        cli.error("game, benchmark and input runs require normal user startup with --observe-shell")
    if args.game_bsp and not gaming:
        cli.error("--game-bsp requires XP x64, a physical SMP profile and --glquake")
    if gaming:
        args.benchmark = True
    if args.picker_check and args.graphics:
        cli.error("the live picker trial must be separate from graphics tests")
    if args.demo and not args.glquake:
        cli.error("--demo requires --glquake")
    if args.desktop_check:
        args.graphics = True
    if args.smp_probe and args.edition == "2000" and args.smp_probe != 2:
        cli.error("Windows 2000 Professional requires a two-processor test")
    if args.refresh and args.early:
        cli.error("early kernel tests require a fresh checkpoint")
    os.umask(0o077)
    name, edition, iso_hash, hal_hash = MEDIA[args.edition]
    for source in (args.checkpoint, args.iso):
        if source.is_symlink() or not source.is_file():
            raise ValueError("only regular input files accepted")
    check_layout(args.checkpoint)
    if digest(args.iso) != iso_hash:
        raise ValueError("wrong installation disc")
    out = args.output.resolve()
    if (
        args.output.is_symlink()
        or any((p / ".git").exists() for p in out.parents)
        or "@@" in str(out)
    ):
        raise ValueError(
            "use a new private directory outside Git with no @@ in the path"
        )
    files = {}
    receipt = {"edition": args.edition, "iso_sha256": iso_hash, "hal_sha256": hal_hash}
    for extra in [False, True] if args.graphics or gaming else [False]:
        archive = BUILD / ("GlassXP-graphics.zip" if extra else "GlassXP.zip")
        if amd64 and not extra:
            archive = BUILD / "GlassXP-x64.zip"
        # Only app-local Win32 rendering files may supplement the AMD64 archive.
        entries = collect(extra, amd64=amd64 and not extra)
        verify(archive, entries)
        receipt[archive.name] = digest(archive)
        files.update(
            {key: value for key, value in entries.items() if key.startswith("GXP/")}
        )
    out.mkdir(mode=0o700)
    if args.smp_probe:
        probe_name = "GXPSMP64.EXE" if amd64 else "GXPSMP.EXE"
        probe = amd64_binary(BUILD / "x64" / probe_name) if amd64 else lab_binary(BUILD / probe_name)
        files["GXP/" + probe_name] = probe
        receipt.update(processors=args.smp_probe, probe_sha256=hashlib.sha256(probe).hexdigest())
        if args.core_bench or args.sustain:
            bench = amd64_binary(BUILD / "x64" / "GXPCORE.EXE")
            files["GXP/GXPCORE.EXE"] = bench
            receipt["corebench_sha256"] = hashlib.sha256(bench).hexdigest()
            if args.sustain:
                receipt["sustain_rounds"] = 64
        if gaming:
            files["GXP/GXPFPS.EXE"] = lab_binary(BUILD / "GXPFPS.EXE")
            script = Path(__file__).with_name("x64play.cmd").read_text(encoding="ascii")
            files["GXP/X64PLAY.CMD"] = script.replace("\n", "\r\n").encode("ascii")
            receipt["play_files"] = {
                path: hashlib.sha256(data).hexdigest() for path, data in files.items()
                if path.startswith("GXP/RENDER/") or
                path in ("GXP/GXP.SYS", "GXP/GXPCTL.EXE", "GXP/GXPDRAW.EXE",
                         "GXP/GXPFPS.EXE", "GXP/X64PLAY.CMD")
            }
        if args.wow64_check:
            script = Path(__file__).with_name("buspair.cmd").read_text(encoding="ascii")
            files["GXP/BUSPAIR.CMD"] = script.replace("\n", "\r\n").encode("ascii")
            receipt["inventory_pair"] = {
                path: hashlib.sha256(files[path]).hexdigest()
                for path in ("GXP/BUSPAIR.CMD", "GXP/GXPBUS64.EXE", "GXP/GXPBUS.EXE")
            }
    if args.desktop_check:
        receipt["extended_graphics"] = all("GXP/RENDER/" + name in files
                                           for name in ("D3D8.DLL", "D3D9.DLL"))
        receipt["interactive_checks"] = args.observe_shell
        receipt["ps1_checks"] = receipt["extended_graphics"]
        receipt["gestures"] = args.gestures
        if args.benchmark:
            bench = lab_binary(BUILD / "GXPFPS.EXE")
            files["GXP/GXPFPS.EXE"] = bench
            receipt["benchmark_sha256"] = hashlib.sha256(bench).hexdigest()
            receipt["clock_pairs"] = True
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        folder = Path(tmp)
        cab = folder / "hal.dl_"
        run(
            "xorriso",
            "-osirrox",
            "on",
            "-indev",
            args.iso.resolve(),
            "-extract",
            "/AMD64/HAL.DL_" if amd64 else "/I386/HAL.DL_",
            cab,
        )
        hal = run("7z", "x", "-so", cab)
        if hashlib.sha256(hal).hexdigest() != hal_hash:
            raise ValueError("HAL extraction mismatch")
        disk = folder / "trial.raw"
        shutil.copyfile(args.checkpoint, disk)
        vol = str(disk) + "@@32256"

        def read(path):
            return run("mtype", "-i", vol, "::/" + path)

        def write(path, data):
            run("mcopy", "-o", "-i", vol, "-", "::/" + path, data=data)
            if read(path) != data:
                raise ValueError("FAT readback mismatch")

        ini = read("BOOT.INI")
        if amd64:
            # NT 5.2 x64 already ships with an ACPI multiprocessor HAL.
            # Do not replace it, inject a Standard PC entry or rewrite BOOT.INI.
            if (ini.count(b'="' + edition + b'"') != 1 or b"/hal=" in ini.lower() or
                    b"/kernel=" in ini.lower() or b"/numproc" in ini.lower() or
                    hashlib.sha256(read("WINNT/system32/ntoskrnl.exe")).hexdigest() !=
                    "eac3a1bedadc4c7bef6cb364f88afa0018e5efe04996b5800fa11b7851ecb2de"):
                raise ValueError("expected the original XP x64 SP2 boot entry and kernel")
            receipt["boot_ini_sha256"] = hashlib.sha256(ini).hexdigest()
        elif args.refresh:
            # Accept only the Standard PC entry generated by this tool.
            plain = ini.replace(b"/hal=GXPHAL.DLL /fastdetect /sos /bootlog", b"/fastdetect")
            if boot_entry(plain, edition) != ini:
                raise ValueError("not a staged Standard PC loader entry")
        else:
            ini = boot_entry(ini, edition)
        system = "WINNT/system32/"
        original = read(system + "hal.dll")
        if amd64 and original != hal:
            raise ValueError("expected the native XP x64 ACPI HAL")
        listing = run("mdir", "-a", "-b", "-i", vol, "::/" + system).lower()
        if args.refresh:
            if read(system + "GXPHAL.DLL") != hal:
                raise ValueError("staged HAL mismatch")
            prior = run("mdir", "-a", "-b", "-i", vol, "::/GXP").lower().splitlines()
            if b"::/gxp/smoke.cmd" not in prior or b"::/gxp/lab.txt" in prior:
                raise ValueError("expected a prepared GXP folder without stale results")
        else:
            if b"gxphal.dll" in listing:
                raise ValueError("HAL override already present")
            run("mmd", "-i", vol, "::/GXP")
        if amd64:
            run("mmd", "-i", vol, "::/GXP/DRIVERS")
        if (args.graphics or gaming) and (not args.refresh or b"::/gxp/render/" not in prior):
            run("mmd", "-i", vol, "::/GXP/RENDER")
        if args.glquake:
            # Never search, download or archive a game, or pick up a user's
            # local config, mods or unrelated files from its directory.
            game = {"GXP/GXPGAME.EXE": lab_binary(BUILD / "GXPGAME.EXE")}
            for path, key, expected in zip(args.glquake, ("Q/GLQUAKE.EXE", "Q/ID1/PAK0.PAK"), (
                    "04862c835c399bc9184f62101ae0390c2a758c21656ec06dcc0384e0f373d588",
                    "35a9c55e5e5a284a159ad2a62e0e8def23d829561fe2f54eb402dbc0a9a946af")):
                if path.is_symlink() or not path.is_file() or path.stat().st_size > 20 << 20:
                    raise ValueError("expected a local shareware game file")
                game[key] = path.read_bytes()
                if hashlib.sha256(game[key]).hexdigest() != expected:
                    raise ValueError("wrong game release")
            for dll in ("OPENGL32.DLL", "GXPGPU.DLL"):
                game["Q/" + dll] = files["GXP/RENDER/" + dll]
            run("mmd", "-i", vol, "::/Q")
            run("mmd", "-i", vol, "::/Q/ID1")
            files.update(game)
            receipt["game_sha256"] = {k: hashlib.sha256(v).hexdigest() for k, v in game.items()}
            receipt["game_demo"] = int(args.demo or "1")
        for path, data in files.items():
            write(path, data)
        if args.early:
            receipt["early_sys_sha256"] = lab_service(folder, vol, read, write)
        if args.smoke or args.lease_check or args.desktop_check or args.picker_check or args.smp_probe:
            startup = "Documents and Settings/All Users/Start Menu/Programs/Startup/"
            existing = run("mdir", "-a", "-b", "-i", vol, "::/" + startup)
            if b"gxplab.cmd" in existing.lower():
                raise ValueError("refusing to overwrite a previous lab launcher")
            # Private disposable guest only. Keep device IDs and addresses off COM1.
            commands = [
                "@echo off",
                r"cd /d C:\GXP || exit /b 2",
                f"echo [NTLAB] SHELL {args.edition} > COM1",
                "GXPNET.EXE /target:pcnet > NUL 2>&1",
                "echo [NTLAB] lease=%ERRORLEVEL% > COM1",
            ] if args.lease_check else [
                "@echo off",
                "setlocal",
                r"cd /d C:\GXP || exit /b 2",
                "if exist LAB.TXT exit /b 2",
                f"echo [NTLAB] START {args.edition} > COM1",
                f"call SMOKE.CMD {args.smoke} serial > LAB.TXT 2>&1",
                "echo [NTLAB] DONE > COM1",
                "endlocal",
            ]
            if args.smp_probe:
                receipt["observer_sha256"] = lab_service(folder, vol, read, write, desktop=True,
                                                         observer=True, amd64=amd64)
                commands = [
                    "@echo off",
                    r"cd /d C:\GXP || exit /b 2",
                    r"C:\WINNT\system32\GXPOBS.EXE /shell",
                    f"{probe_name} {args.smp_probe} > NUL 2>&1",
                ]
                if args.wow64_check:
                    commands.insert(-1, "call BUSPAIR.CMD")
                if args.core_bench or args.sustain:
                    suffix = " /sustain" if args.sustain else ""
                    commands.append(f"GXPCORE.EXE {args.smp_probe}{suffix} > NUL 2>&1")
                if gaming:
                    if args.game_bsp:
                        commands.append('set "GXP_LAB_BSP=1"')
                        receipt["game_bsp"] = True
                    commands.append(f"call X64PLAY.CMD /demo{receipt['game_demo']} > NUL 2>&1")
            if args.picker_check:
                # The firmware already joined. No credentials, profile or
                # scan results go to the disk or serial console.
                commands = [
                    "@echo off",
                    r"cd /d C:\GXP || exit /b 2",
                    "if exist wifistart.sta exit /b 2",
                    "GXPCTL.EXE start >NUL 2>&1",
                    "set RC=%ERRORLEVEL%",
                    ">wifistart.sta echo GXPN5V1 wifistart=%RC%",
                    'if not "%RC%"=="0" goto done',
                    "GXPWIFI.EXE /radiotest >NUL 2>&1",
                    ">picker.sta echo GXPN5V1 picker=%ERRORLEVEL%",
                    "GXPNET.EXE /target:pcnet >NUL 2>&1",
                    ">lease.sta echo GXPN5V1 lease=%ERRORLEVEL%",
                    "GXPCTL.EXE stop >NUL 2>&1",
                    ">wifistop.sta echo GXPN5V1 wifistop=%ERRORLEVEL%",
                    ":done",
                    ">wifiend.sta echo GXPN5V1 wifiend=0",
                ]
            if args.desktop_check:
                commands = [
                    "@echo off",
                    r"cd /d C:\GXP || exit /b 2",
                    "if exist LAB.TXT exit /b 2",
                    "call SMOKE.CMD j516c trace > LAB.TXT 2>&1",
                ]
            if args.before_shell:
                receipt["desktop_service_sha256"] = lab_service(folder, vol, read, write, desktop=True)
            else:
                if args.observe_shell:
                    receipt["observer_sha256"] = lab_service(folder, vol, read, write, desktop=True, observer=True)
                    commands.insert(-1, r"C:\WINNT\system32\GXPOBS.EXE /shell")
                    commands.insert(-1, "set GXP_BENCH=" + ("1" if args.benchmark else ""))
                    commands.insert(-1, "set GXP_GESTURES=" + ("1" if args.gestures else ""))
                    game = f" glquake /demo{receipt['game_demo']}" if args.glquake else ""
                    commands[-1] = f"call SMOKE.CMD j516c trace interactive{game} > LAB.TXT 2>&1"
                write(startup + "GXPLAB.CMD", ("\r\n".join(commands) + "\r\n").encode("ascii"))
        if amd64:
            if read("BOOT.INI") != ini:
                raise ValueError("unexpected change to the ACPI boot entry")
        elif not args.refresh:
            write(system + "GXPHAL.DLL", hal)
            run("mattrib", "-i", vol, "-s", "-h", "-r", "::/BOOT.INI")
            write("BOOT.INI", ini)
        if not amd64:
            run("mattrib", "-i", vol, "+s", "+h", "+r", "::/BOOT.INI")
        if read(system + "hal.dll") != original:
            raise ValueError("unexpected change to original HAL")
        disk.chmod(0o400)
        check_layout(disk)
        receipt.update(
            disk_sha256=digest(disk),
            original_hal_preserved=True,
            files_verified=len(files),
            autostart=bool(args.smoke or args.early or args.lease_check or args.desktop_check or
                           args.picker_check or args.smp_probe),
            picker_check=args.picker_check,
            desktop_check=args.desktop_check,
            refreshed=args.refresh,
            lease_check=args.lease_check,
            smoke=args.smoke,
        )
        disk.rename(out / (name + ".hdd"))
    (out / "receipt.json").write_text(
        json.dumps(receipt, indent=2, sort_keys=True) + "\n"
    )
    print("Verified", name + ".hdd", "and receipt.json")


if __name__ == "__main__":
    main()
