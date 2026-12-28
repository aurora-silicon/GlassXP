# SPDX-License-Identifier: MIT
"""End-to-end verification for GlassXP NT 5 device selection, inventory, and malformed cases."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

from devices import (
    BACKENDS,
    GUEST_ORDER,
    GUEST_POLICY,
    GUESTS,
    PREFERRED_XP_GUEST,
    PRIMARY_GUEST,
    REGRESSION_XP_GUEST,
)

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / "build"
PROBE = BUILD / "GXPBUS.EXE"


def run(script, *args, reject=None, env_overrides=None):
    env = os.environ.copy()
    env.pop("GLASSXP_TARGET", None)
    env.pop("GLASSXP_GUEST", None)
    if env_overrides:
        env.update(env_overrides)
    cmd = [sys.executable, "-B", str(HERE / script), *(str(a) for a in args)]
    proc = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if reject is not None:
        if proc.returncode != 2 or reject.lower() not in proc.stderr.lower():
            raise RuntimeError(
                f"expected refusal ({reject!r}): {cmd}\n"
                f"rc={proc.returncode}\nstdout={proc.stdout}\nstderr={proc.stderr}"
            )
        return proc.stderr
    if proc.returncode != 0:
        raise RuntimeError(f"command failed: {cmd}\nstdout={proc.stdout}\nstderr={proc.stderr}")
    return proc.stdout


def parse_pe32_imports(blob):
    """Parse minimal PE32 headers and import table to verify Win2k loadability of GXPBUS.EXE."""
    if not blob.startswith(b"MZ"):
        raise ValueError("probe missing MZ header")
    pe_off = struct.unpack_from("<I", blob, 0x3C)[0]
    if blob[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise ValueError("probe missing PE signature")
    machine, num_sec, timestamp, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", blob, pe_off + 4)
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", blob, opt_off)[0]
    os_major, os_minor = struct.unpack_from("<HH", blob, opt_off + 40)
    sub_major, sub_minor = struct.unpack_from("<HH", blob, opt_off + 48)
    subsystem = struct.unpack_from("<H", blob, opt_off + 68)[0]
    imp_rva, _imp_size = struct.unpack_from("<II", blob, opt_off + 104)

    sections = []
    sec_off = opt_off + opt_size
    for i in range(num_sec):
        vsize, vaddr, rsize, roff = struct.unpack_from("<IIII", blob, sec_off + i * 40 + 8)
        sections.append((vaddr, max(vsize, rsize), roff, rsize))

    def rva_to_off(rva):
        for vaddr, span, roff, rsize in sections:
            if vaddr <= rva < vaddr + span:
                delta = rva - vaddr
                return roff + delta if delta < rsize else None
        return None

    def read_cstr(off):
        end = blob.index(b"\x00", off)
        return blob[off:end].decode("ascii")

    imports = {}
    if imp_rva:
        cur = rva_to_off(imp_rva)
        while cur is not None and cur + 20 <= len(blob):
            oft, _, _, name_rva, ft = struct.unpack_from("<IIIII", blob, cur)
            cur += 20
            if oft == 0 and name_rva == 0 and ft == 0:
                break
            dll = read_cstr(rva_to_off(name_rva)).upper()
            thunk_off = rva_to_off(oft or ft)
            syms = imports.setdefault(dll, set())
            while thunk_off is not None and thunk_off + 4 <= len(blob):
                val = struct.unpack_from("<I", blob, thunk_off)[0]
                thunk_off += 4
                if val == 0:
                    break
                if not (val & 0x80000000):
                    syms.add(read_cstr(rva_to_off(val) + 2))

    return {
        "machine": machine,
        "magic": magic,
        "timestamp": timestamp,
        "os_version": (os_major, os_minor),
        "subsystem_version": (sub_major, sub_minor),
        "subsystem": subsystem,
        "imports": imports,
    }


def verify_default_probe(probe_bytes):
    info = parse_pe32_imports(probe_bytes)
    if (info["machine"] != 0x014C or info["magic"] != 0x010B
            or info["timestamp"] != 0
            or info["os_version"] != (5, 0)
            or info["subsystem_version"] != (5, 0)
            or info["subsystem"] != 3):
        raise ValueError(f"build/GXPBUS.EXE PE32/Win2k header mismatch: {info}")
    imports = info["imports"]
    if set(imports) != {"ADVAPI32.DLL", "KERNEL32.DLL"}:
        raise ValueError(f"unexpected DLL imports in GXPBUS.EXE: {sorted(imports)}")
    k32 = imports["KERNEL32.DLL"]
    for forbidden in ("IsWow64Process", "GetNativeSystemInfo"):
        if forbidden in k32:
            raise ValueError(f"GXPBUS.EXE must not statically import {forbidden} (breaks Win2k)")
    required_k32 = {
        "ExitProcess", "GetCurrentProcess", "GetModuleHandleA",
        "GetProcAddress", "GetStdHandle", "GetSystemInfo",
        "GetVersionExA", "WriteFile", "lstrcmpiA", "lstrlenA",
    }
    if not required_k32.issubset(k32):
        raise ValueError(f"GXPBUS.EXE missing required Win2k imports: {sorted(required_k32 - k32)}")
    for token in (b"IsWow64Process\x00", b"GetNativeSystemInfo\x00"):
        if token not in probe_bytes:
            raise ValueError(f"GXPBUS.EXE missing dynamic WOW64 lookup string {token!r}")


def verify_inventory_zip(
    archive_path,
    *,
    target,
    guests,
    cataloged,
    probe_bytes,
    probe_filename="GXP/GXPBUS.EXE",
    probe_arch="x86",
):
    with zipfile.ZipFile(archive_path) as zf:
        expected_names = sorted([probe_filename, "README.TXT", "SHA256.TXT", "TARGET.JSN"])
        if sorted(zf.namelist()) != expected_names:
            raise ValueError(f"{target}: unexpected inventory members {zf.namelist()}")
        if zf.read(probe_filename) != probe_bytes:
            raise ValueError(f"{target}: {probe_filename} bytes diverged")
        receipt = json.loads(zf.read("TARGET.JSN"))
        if (receipt["target"] != target
                or receipt["cataloged"] is not cataloged
                or receipt["guests"] != list(guests)
                or receipt["guest_policy"] != GUEST_POLICY
                or receipt["profile"] != "inventory-only"
                or receipt["admitted_backends"] != []
                or receipt["live_identity"]["runtime_check_required"] is not True
                or receipt["live_identity"]["guest_pci_cannot_prove_identity"] is not True):
            raise ValueError(f"{target}: invalid TARGET.JSN policy or identity")
        probe_meta = receipt.get("inventory_probe")
        if (not isinstance(probe_meta, dict)
                or probe_meta.get("filename") != probe_filename
                or probe_meta.get("arch") != probe_arch
                or probe_meta.get("sha256") != sha256(probe_bytes).hexdigest()):
            raise ValueError(f"{target}: invalid inventory_probe metadata in TARGET.JSN")
        expected_modes = {
            g: (
                "native-amd64"
                if probe_arch == "amd64"
                else ("wow64-x86" if GUESTS[g]["arch"] == "amd64" else "native-x86")
            )
            for g in guests
        }
        if probe_meta.get("execution_modes") != expected_modes:
            raise ValueError(
                f"{target}: unexpected execution_modes {probe_meta.get('execution_modes')}"
            )
        manifest = "".join(
            f"{sha256(zf.read(name)).hexdigest()}  {name}\r\n"
            for name in sorted((probe_filename, "README.TXT", "TARGET.JSN"))
        ).encode("ascii")
        if zf.read("SHA256.TXT") != manifest:
            raise ValueError(f"{target}: SHA256.TXT mismatch")
        readme = zf.read("README.TXT").decode("ascii")
        for marker in ("win2k-sp4-x86", "winxp-sp2-amd64", "winxp-sp3-x86", "WOW64"):
            if marker not in readme:
                raise ValueError(f"{target}: README.TXT missing {marker}")
    return sha256(archive_path.read_bytes()).hexdigest(), receipt


def make_fake_pe(
    machine,
    *,
    magic=None,
    os_ver=(5, 0),
    subsys_ver=(5, 0),
    subsystem=3,
    opt_size=0xE0,
):
    if magic is None:
        magic = 0x020B if machine == 0x8664 else 0x010B
    buf = bytearray(0x200)
    buf[0:2] = b"MZ"
    pe_off = 0x80
    struct.pack_into("<I", buf, 0x3C, pe_off)
    buf[pe_off:pe_off + 4] = b"PE\x00\x00"
    struct.pack_into("<H", buf, pe_off + 4, machine)
    struct.pack_into("<H", buf, pe_off + 20, opt_size)
    opt_off = pe_off + 24
    struct.pack_into("<H", buf, opt_off, magic)
    struct.pack_into("<HH", buf, opt_off + 40, os_ver[0], os_ver[1])
    struct.pack_into("<HH", buf, opt_off + 48, subsys_ver[0], subsys_ver[1])
    struct.pack_into("<H", buf, opt_off + 68, subsystem)
    return bytes(buf)


def make_capture(os_line, arch_line, pci_ids=("8086:7190", "1022:2000"), *,
                 header="NT PCI registry", footer="Enumeration complete"):
    lines = []
    if header is not None:
        lines.append(header)
    if os_line is not None:
        lines.append(os_line)
    if arch_line is not None:
        lines.append(arch_line)
    lines.extend(pci_ids)
    if footer is not None:
        lines.append(footer)
    return ("\r\n".join(lines) + "\r\n").encode("ascii")


def verify_inventory_captures(tmp_root, receipts, native64_receipt_path):
    """Exercise --check-inventory across valid x86/WOW64/x64 captures and fail-closed rejections."""
    checked = []

    cap_w2k = tmp_root / "pcibus-w2k.txt"
    cap_w2k.write_bytes(make_capture(
        "OS major=5 minor=0 build=2195 sp=4.0 prod=WORKSTATION",
        "ARCH native=x86 proc=x86 wow64=0",
    ))
    cap_xpx86 = tmp_root / "pcibus-xpx86.txt"
    cap_xpx86.write_bytes(make_capture(
        "OS major=5 minor=1 build=2600 sp=3.0 prod=WORKSTATION",
        "ARCH native=x86 proc=x86 wow64=0",
    ))
    cap_xpx64_wow64 = tmp_root / "pcibus-xpx64-wow64.txt"
    cap_xpx64_wow64.write_bytes(make_capture(
        "OS major=5 minor=2 build=3790 sp=2.0 prod=WORKSTATION",
        "ARCH native=amd64 proc=x86 wow64=1",
    ))
    cap_xpx64_native = tmp_root / "pcibus-xpx64-native.txt"
    cap_xpx64_native.write_bytes(make_capture(
        "OS major=5 minor=2 build=3790 sp=2.0 prod=WORKSTATION",
        "ARCH native=amd64 proc=amd64 wow64=0",
    ))

    # Valid captures pass for their matching edition/arch and keep inventory-only policy.
    for guest, cap, receipt_path, exp_mode, exp_wow64 in (
        (PRIMARY_GUEST, cap_w2k, receipts[PRIMARY_GUEST], "native-x86", False),
        (REGRESSION_XP_GUEST, cap_xpx86, receipts[REGRESSION_XP_GUEST], "native-x86", False),
        (PREFERRED_XP_GUEST, cap_xpx64_wow64, receipts[PREFERRED_XP_GUEST], "wow64-x86", True),
        (PREFERRED_XP_GUEST, cap_xpx64_native, native64_receipt_path, "native-amd64", False),
    ):
        out = json.loads(run(
            "devices.py", "--target", "j516c", "--guest", guest,
            "--check-receipt", receipt_path, "--check-inventory", cap,
        ))
        ev = out["inventory_capture"]
        if (out["profile"] != "inventory-only"
                or out["admitted_backends"] != []
                or ev["guest"] != guest
                or ev["execution_mode"] != exp_mode
                or ev["wow64"] is not exp_wow64
                or ev["pci_id_count"] != 2
                or ev["proves_live_identity"] is not False
                or ev["admits_hardware"] is not False):
            raise ValueError(f"{guest}: invalid inventory_capture summary: {ev}")

    # Preferred XP alias `winxp` accepts WOW64 x64 capture and still refuses live-identity alone.
    aliased_out = json.loads(run(
        "devices.py", "--target", "j516c", "--guest", "winxp",
        "--check-inventory", cap_xpx64_wow64,
    ))
    if aliased_out["guests"] != [PREFERRED_XP_GUEST]:
        raise ValueError("winxp alias did not resolve to preferred XP winxp-sp2-amd64")

    # Guest capture NEVER satisfies --require-live-identity on its own.
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_xpx64_wow64, "--require-live-identity",
        reject="live identity required separately")
    live_cap_out = json.loads(run(
        "devices.py", "--chip-id", "0x6031", "--board-id", "0x46",
        "--guest", PREFERRED_XP_GUEST, "--check-inventory", cap_xpx64_wow64,
        "--require-live-identity",
    ))
    if (live_cap_out["profile"] != "inventory-only"
            or live_cap_out["admitted_backends"] != []
            or live_cap_out["inventory_capture"]["proves_live_identity"] is not False):
        raise ValueError("live-identity + capture must still stay inventory-only")
    checked.append("inventory_capture_valid_and_no_live_identity_bypass")

    # Shared guest must be refused for single-capture validation.
    run("devices.py", "--target", "j516c", "--check-inventory", cap_xpx64_wow64,
        reject="explicit --guest")
    run("devices.py", "--target", "j516c", "--guest", "shared",
        "--check-inventory", cap_w2k, reject="explicit --guest")

    # Reject x86 evidence as x64 (winxp-sp2-amd64 and winxp alias) and x64 evidence as x86!
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_xpx86, reject="architecture mismatch")
    run("devices.py", "--target", "j516c", "--guest", "winxp",
        "--check-inventory", cap_xpx86, reject="architecture mismatch")
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_w2k, reject="architecture mismatch")
    cap_nt52_x86 = tmp_root / "pcibus-nt52-x86.txt"
    cap_nt52_x86.write_bytes(make_capture(
        "OS major=5 minor=2 build=3790 sp=2.0 prod=WORKSTATION",
        "ARCH native=x86 proc=x86 wow64=0",
    ))
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_nt52_x86, reject="architecture mismatch")
    run("devices.py", "--target", "j516c", "--guest", REGRESSION_XP_GUEST,
        "--check-inventory", cap_xpx64_wow64, reject="architecture mismatch")
    run("devices.py", "--target", "j516c", "--guest", REGRESSION_XP_GUEST,
        "--check-inventory", cap_xpx64_native, reject="architecture mismatch")
    run("devices.py", "--target", "j516c", "--guest", PRIMARY_GUEST,
        "--check-inventory", cap_xpx64_wow64, reject="architecture mismatch")
    run("devices.py", "--target", "j516c", "--guest", PRIMARY_GUEST,
        "--check-inventory", cap_xpx86, reject="os version mismatch")
    run("devices.py", "--target", "j516c", "--guest", REGRESSION_XP_GUEST,
        "--check-inventory", cap_w2k, reject="os version mismatch")
    checked.append("inventory_capture_x86_as_x64_and_cross_os_refused")

    # Reject Windows Server 2003 x64 SP2 (SERVER / DC) and XP x64 SP1 as winxp-sp2-amd64.
    for prod in ("SERVER", "DC"):
        cap_srv = tmp_root / f"pcibus-srv2003-{prod}.txt"
        cap_srv.write_bytes(make_capture(
            f"OS major=5 minor=2 build=3790 sp=2.0 prod={prod}",
            "ARCH native=amd64 proc=x86 wow64=1",
        ))
        run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--check-inventory", cap_srv, reject="product type mismatch")
    cap_sp1 = tmp_root / "pcibus-xpx64-sp1.txt"
    cap_sp1.write_bytes(make_capture(
        "OS major=5 minor=2 build=3790 sp=1.0 prod=WORKSTATION",
        "ARCH native=amd64 proc=x86 wow64=1",
    ))
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_sp1, reject="service pack mismatch")
    checked.append("inventory_capture_server2003_and_wrong_sp_refused")

    # Reject compatibility-shimmed captures (XP SP3 version + amd64 WOW64) on both XP targets.
    cap_shim = tmp_root / "pcibus-shim.txt"
    cap_shim.write_bytes(make_capture(
        "OS major=5 minor=1 build=2600 sp=3.0 prod=WORKSTATION",
        "ARCH native=amd64 proc=x86 wow64=1",
    ))
    run("devices.py", "--target", "j516c", "--guest", REGRESSION_XP_GUEST,
        "--check-inventory", cap_shim, reject="architecture mismatch")
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_shim, reject="os version mismatch")

    # Reject inconsistent WOW64 / arch combinations and unknown values.
    for tag, arch_line, msg in (
        ("amd64-x86-nowow", "ARCH native=amd64 proc=x86 wow64=0", "inconsistent wow64"),
        ("x86-x86-wow", "ARCH native=x86 proc=x86 wow64=1", "inconsistent wow64"),
        ("amd64-amd64-wow", "ARCH native=amd64 proc=amd64 wow64=1", "inconsistent amd64"),
        ("x86-amd64", "ARCH native=x86 proc=amd64 wow64=0", "inconsistent amd64"),
        ("native-unk", "ARCH native=unknown proc=x86 wow64=1", "unresolved architecture"),
        ("wow-unk", "ARCH native=amd64 proc=x86 wow64=unknown", "unresolved architecture"),
    ):
        bad = tmp_root / f"pcibus-{tag}.txt"
        bad.write_bytes(make_capture(
            "OS major=5 minor=2 build=3790 sp=2.0 prod=WORKSTATION", arch_line,
        ))
        run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--check-inventory", bad, reject=msg)

    # Receipt-vs-capture probe mode mismatch must fail closed.
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-receipt", receipts[PREFERRED_XP_GUEST],
        "--check-inventory", cap_xpx64_native, reject="disagrees with receipt")
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-receipt", native64_receipt_path,
        "--check-inventory", cap_xpx64_wow64, reject="disagrees with receipt")
    checked.append("inventory_capture_wow64_consistency_and_receipt_binding")

    # Reject legacy captures without OS/ARCH lines and malformed captures.
    cap_legacy = tmp_root / "pcibus-legacy.txt"
    cap_legacy.write_bytes(make_capture(None, None))
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_legacy, reject="incomplete inventory capture")
    cap_legacy_long = tmp_root / "pcibus-legacy-long.txt"
    cap_legacy_long.write_bytes(make_capture(
        None, None, pci_ids=("8086:7190", "8086:7191", "1022:2000", "1234:1111"),
    ))
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_legacy_long, reject="missing valid os version")
    cap_no_pci = tmp_root / "pcibus-nopci.txt"
    cap_no_pci.write_bytes(make_capture(
        "OS major=5 minor=2 build=3790 sp=2.0 prod=WORKSTATION",
        "ARCH native=amd64 proc=x86 wow64=1",
        pci_ids=(),
        footer="No PCI IDs found",
    ))
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_no_pci, reject="incomplete inventory capture")
    cap_bad_pci = tmp_root / "pcibus-badpci.txt"
    cap_bad_pci.write_bytes(make_capture(
        "OS major=5 minor=2 build=3790 sp=2.0 prod=WORKSTATION",
        "ARCH native=amd64 proc=x86 wow64=1",
        pci_ids=("NOT_A_PCI_ID",),
    ))
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_bad_pci, reject="malformed pci id")
    cap_nonascii = tmp_root / "pcibus-nonascii.txt"
    cap_nonascii.write_bytes(b"\xff\xfeNT PCI registry\r\n")
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", cap_nonascii, reject="plain ascii")
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", tmp_root, reject="regular file")
    run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
        "--check-inventory", tmp_root / "missing-pcibus.txt", reject="cannot read")
    checked.append("inventory_capture_legacy_and_malformed_refused")

    return checked


def verify_malformed_catalogs(tmp_root):
    """Exercise tampered targets/adt.json and targets/*/target.json fixtures via real CLI."""
    checked = []

    def copy_targets(tag):
        dst = tmp_root / f"targets-{tag}"
        shutil.copytree(ROOT / "targets", dst)
        return dst

    # 1. Broken JSON in adt.json
    d = copy_targets("bad-json")
    (d / "adt.json").write_text("{not json", encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="malformed adt catalog")
    checked.append("catalog_malformed_json")

    # 2. Invalid revision SHA
    d = copy_targets("bad-rev")
    cat = json.loads((d / "adt.json").read_bytes())
    cat["revision"] = "deadbeef"
    (d / "adt.json").write_text(json.dumps(cat), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="invalid adt index revision")
    checked.append("catalog_bad_revision")

    # 3. Duplicate live (soc, board_id)
    d = copy_targets("dup-live")
    cat = json.loads((d / "adt.json").read_bytes())
    cat["targets"]["j514c"]["live"] = {"27.2": "0" * 64}
    cat["targets"]["j514c"]["board_id"] = cat["targets"]["j516c"]["board_id"]
    cat["targets"]["j514c"]["live_nodes"] = ["aic"]
    (d / "adt.json").write_text(json.dumps(cat), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="ambiguous live identity")
    checked.append("catalog_duplicate_live_pair")

    # 4. Restore-only board with non-null board_id
    d = copy_targets("restore-bid")
    cat = json.loads((d / "adt.json").read_bytes())
    cat["targets"]["j514c"]["board_id"] = 71
    (d / "adt.json").write_text(json.dumps(cat), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="invalid restore-only identity")
    checked.append("catalog_restore_only_board_id")

    # 5. Alias collision
    d = copy_targets("alias-dup")
    cat = json.loads((d / "adt.json").read_bytes())
    cat["targets"]["j514c"]["aliases"] = ["mbp16-m3max"]
    (d / "adt.json").write_text(json.dumps(cat), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="ambiguous glass alias")
    checked.append("catalog_alias_collision")

    # 6. Alias attached to SoC/Glass-family conflict board (j716c)
    d = copy_targets("conflict-alias")
    cat = json.loads((d / "adt.json").read_bytes())
    cat["targets"]["j716c"]["aliases"] = ["mbp16-conflict"]
    (d / "adt.json").write_text(json.dumps(cat), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="aliases forbidden")
    checked.append("catalog_conflict_alias_blocked")

    # 7. Forged hardware backend inside j516c/target.json (x86 and amd64)
    for guest in (REGRESSION_XP_GUEST, PREFERRED_XP_GUEST):
        d = copy_targets(f"forged-backend-{guest}")
        prof = json.loads((d / "j516c/target.json").read_bytes())
        prof["guests"][guest]["backends"]["graphics"] = "g15c"
        (d / "j516c/target.json").write_text(json.dumps(prof), encoding="ascii")
        run("devices.py", "--list", "--targets-dir", d, reject="no implicit hardware admission")
    checked.append("profile_forged_backend_blocked")

    # 8. Forged hardware-verified guest status without admitted backends (x64 false claim guard)
    d = copy_targets("fake-x64-hw")
    prof = json.loads((d / "j516c/target.json").read_bytes())
    prof["guests"][PREFERRED_XP_GUEST]["status"] = "hardware-verified"
    (d / "j516c/target.json").write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="cannot claim hardware-verified")
    checked.append("profile_false_x64_hardware_verified_blocked")

    # 9. target.json disabling live_identity_required
    d = copy_targets("no-live-req")
    prof = json.loads((d / "j516c/target.json").read_bytes())
    prof["live_identity_required"] = False
    (d / "j516c/target.json").write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="live_identity_required=true")
    checked.append("profile_live_identity_flag_enforced")

    # 10. target.json claiming qualified without admitted backends
    d = copy_targets("fake-qualified")
    prof = json.loads((d / "j516c/target.json").read_bytes())
    prof["status"] = "qualified"
    (d / "j516c/target.json").write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="without admitted backends")
    checked.append("profile_status_without_backends_blocked")

    # 11. target.json with unverified required_nodes entry
    d = copy_targets("bad-node")
    prof = json.loads((d / "j516c/target.json").read_bytes())
    prof["required_nodes"].append("fake-controller")
    (d / "j516c/target.json").write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="required_nodes disagrees")
    checked.append("profile_unknown_required_node_blocked")

    # 12. target.json with mismatched board_id
    d = copy_targets("bad-bid")
    prof = json.loads((d / "j516c/target.json").read_bytes())
    prof["board_id"] = 71
    (d / "j516c/target.json").write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="disagrees with live adt")
    checked.append("profile_board_id_mismatch_blocked")

    # 13. target.json omitting any required NT 5 guest (primary, preferred XP, or regression XP)
    for omitted in GUEST_ORDER:
        d = copy_targets(f"missing-{omitted}")
        prof = json.loads((d / "j516c/target.json").read_bytes())
        del prof["guests"][omitted]
        (d / "j516c/target.json").write_text(json.dumps(prof), encoding="ascii")
        run("devices.py", "--list", "--targets-dir", d,
            reject="win2k-sp4-x86, winxp-sp2-amd64, and winxp-sp3-x86")
    checked.append("profile_missing_nt5_guest_blocked")

    # 14. target.json swapping guest role (cannot demote primary or preferred XP)
    d = copy_targets("bad-role")
    prof = json.loads((d / "j516c/target.json").read_bytes())
    prof["guests"][REGRESSION_XP_GUEST]["role"] = "preferred-xp"
    (d / "j516c/target.json").write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="role must be")
    checked.append("profile_swapped_guest_role_blocked")

    # 15. Copied target.json placed under restore-only sibling j514c
    d = copy_targets("copy-j514c")
    (d / "j514c").mkdir()
    prof = json.loads((d / "j516c/target.json").read_bytes())
    prof.update(target="j514c", model="Mac15,8", board_id=None)
    (d / "j514c/target.json").write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="disagrees with live adt")
    checked.append("profile_restore_only_sibling_blocked")

    # 16. Copied target.json placed under family-conflict board j716c
    d = copy_targets("copy-j716c")
    (d / "j716c").mkdir()
    prof = json.loads((d / "j516c/target.json").read_bytes())
    prof.update(target="j716c", soc="t6050", board_id=14, model="Mac17,6")
    (d / "j716c/target.json").write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="disagrees with live adt")
    checked.append("profile_family_conflict_board_blocked")

    # A real second board can share every required node without sharing the
    # J516c's DMA windows, cooling protocol or panel resources.
    d = copy_targets("borrowed-lab")
    other = d / "j813/target.json"
    prof = json.loads(other.read_bytes())
    prof["lab"] = json.loads((d / "j516c/target.json").read_bytes())["lab"]
    other.write_text(json.dumps(prof), encoding="ascii")
    run("devices.py", "--list", "--targets-dir", d, reject="unapproved lab binding")
    checked.append("profile_borrowed_lab_backend_blocked")

    return checked


def verify_malformed_importer(tmp_root, glass_repo, glass_rev):
    """Exercise import_adts.py rejection on malformed synthetic Git ADT repositories."""
    checked = []

    def make_repo(name, files):
        repo = tmp_root / f"adt-repo-{name}"
        repo.mkdir()
        subprocess.run(["git", "-C", str(repo), "init", "-q"], check=True)
        for rel, content in files.items():
            full = repo / rel
            full.parent.mkdir(parents=True, exist_ok=True)
            full.write_bytes(content)
        subprocess.run(["git", "-C", str(repo), "add", "."], check=True)
        env = os.environ.copy()
        env.update(
            GIT_AUTHOR_NAME="GlassXP Test",
            GIT_AUTHOR_EMAIL="test@example.invalid",
            GIT_COMMITTER_NAME="GlassXP Test",
            GIT_COMMITTER_EMAIL="test@example.invalid",
        )
        subprocess.run(["git", "-C", str(repo), "commit", "-q", "-m", name], check=True, env=env)
        return repo, subprocess.check_output(
            ["git", "-C", str(repo), "rev-parse", "HEAD"], text=True
        ).strip()

    dummy_targets = tmp_root / "import-out"
    dummy_targets.mkdir()
    valid_extracted = (
        "device-tree {\n"
        "    target-type = J514c\n"
        "    model = Mac15,8\n"
        "}\n"
    ).encode("utf-8")

    repo, sha = make_repo("bad-path", {
        "extracted/27.2/t6031-j514c.txt": valid_extracted,
        "live/27.2/not-a-board.txt": b"device-tree {\n}\n",
    })
    run("import_adts.py", repo, glass_repo, "--update", sha, "--glass-revision", glass_rev,
        "--targets-dir", dummy_targets, reject="unexpected tree path")
    checked.append("import_bad_tree_path")

    repo, sha = make_repo("bad-header", {
        "extracted/27.2/t6031-j514c.txt": valid_extracted,
        "live/27.2/t6031-j516c.txt": b"not-a-tree\n",
    })
    run("import_adts.py", repo, glass_repo, "--update", sha, "--glass-revision", glass_rev,
        "--targets-dir", dummy_targets, reject="expected a public text tree")
    checked.append("import_bad_header")

    bad_live = (
        "device-tree {\n"
        "    target-type = J516c\n"
        "    model = Mac15,9\n"
        "    chosen {\n"
        "        chip-id = 24624\n"
        "        board-id = 70\n"
        "    }\n"
        "    arm-io {\n"
        "        aic {\n"
        "        }\n"
        "    }\n"
        "}\n"
    ).encode("utf-8")
    repo, sha = make_repo("bad-chip", {
        "extracted/27.2/t6031-j514c.txt": valid_extracted,
        "live/27.2/t6031-j516c.txt": bad_live,
    })
    run("import_adts.py", repo, glass_repo, "--update", sha, "--glass-revision", glass_rev,
        "--targets-dir", dummy_targets, reject="conflicting live identity")
    checked.append("import_conflicting_live_chip_id")

    run("import_adts.py", repo, glass_repo, "--update", sha, reject="pin both")
    run("import_adts.py", repo, glass_repo, "--update", "1234", "--glass-revision", glass_rev,
        reject="full 40-hex")
    checked.append("import_cli_pin_guards")

    return checked


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("collection", nargs="?", type=Path,
                        help="optional local adt-collection clone for full upstream verification")
    parser.add_argument("glass", nargs="?", type=Path,
                        help="optional local Glass clone for full upstream verification")
    args = parser.parse_args()
    if bool(args.collection) != bool(args.glass):
        parser.error("provide both adt-collection and Glass paths together, or omit both for offline mode")

    if not PROBE.is_file():
        parser.error(f"missing {PROBE}; run `make build/GXPBUS.EXE` first")
    probe_bytes = PROBE.read_bytes()
    probe_sha256 = sha256(probe_bytes).hexdigest()
    verify_default_probe(probe_bytes)

    upstream_summary = None
    if args.collection is not None:
        upstream_summary = json.loads(run("import_adts.py", args.collection, args.glass))

    catalog = json.loads(run("devices.py", "--list"))
    rows = catalog["targets"]
    inventory_sha256 = {}
    live_targets = []
    alias_count = 0
    malformed_checks = ["gxpbus_win2k_pe32_and_wow64_dynamic_imports"]

    # --list refuses selection/admission/check combinations
    run("devices.py", "--list", "--target", "j516c", reject="cannot be combined")
    run("devices.py", "--list", "--require", "graphics", reject="cannot be combined")
    run("devices.py", "--list", "--require-live-identity", reject="cannot be combined")
    run("devices.py", "--list", "--check-inventory", PROBE, reject="cannot be combined")
    malformed_checks.append("list_flag_combinations")

    with tempfile.TemporaryDirectory() as tmp_str:
        tmp = Path(tmp_str)
        zip_dir = tmp / "zips"
        zip_dir.mkdir()
        probe_snap = tmp / "GXPBUS.EXE"
        probe_snap.write_bytes(probe_bytes)

        # 1. Verify every cataloged board, alias, live pair, and zero implicit hardware admission.
        for name, row in sorted(rows.items()):
            out_zip = zip_dir / f"GlassXP-{name}-inventory.zip"
            run("inventory.py", "--target", name, "--probe", probe_snap, "--output", out_zip)
            digest, receipt = verify_inventory_zip(
                out_zip, target=name, guests=GUEST_ORDER, cataloged=True, probe_bytes=probe_bytes
            )
            inventory_sha256[name] = digest
            if receipt["live_identity"]["selector_verified"] is not False:
                raise ValueError(f"{name}: target-only selector must not mark live identity verified")

            run("devices.py", "--target", name, "--require-live-identity",
                reject="live identity" if row["live"] else "restore-image only")

            for alias in [name.upper(), *row.get("aliases", [])]:
                if alias != name.upper():
                    alias_count += 1
                alias_zip = zip_dir / f"alias-{name}-{alias}.zip"
                run("inventory.py", "--target", alias, "--probe", probe_snap, "--output", alias_zip)
                alias_digest, _ = verify_inventory_zip(
                    alias_zip, target=name, guests=GUEST_ORDER, cataloged=True, probe_bytes=probe_bytes
                )
                if alias_digest != digest:
                    raise ValueError(f"{name}: archive diverged via alias {alias}")

            if row["live"]:
                live_targets.append(name)
                pair = ("--chip-id", "0x" + row["soc"][1:], "--board-id", str(row["board_id"]))
                resolved = json.loads(run("devices.py", *pair, "--require-live-identity"))
                if (resolved["target"] != name
                        or resolved["live_identity"]["selector_verified"] is not True):
                    raise ValueError(f"{name}: live chip/board resolution failed")
                run("devices.py", *pair, "--require", "graphics", reject="explicit --guest")
                expected_refusal = (
                    "family conflict"
                    if row.get("glass_family") and row["glass_family"] != row["soc"]
                    else "no admitted"
                )
                for guest in GUEST_ORDER:
                    run("devices.py", *pair, "--guest", guest, "--require", "graphics",
                        reject=expected_refusal)
            else:
                for guest in GUEST_ORDER:
                    run("devices.py", "--target", name, "--guest", guest, "--require", "graphics",
                        reject="restore-image only")

        # Verify every backend fails closed on j516c across all three NT 5 editions even with live pair.
        for guest in GUEST_ORDER:
            for backend in BACKENDS:
                run("devices.py", "--chip-id", "0x6031", "--board-id", "0x46",
                    "--guest", guest, "--require", backend, reject="no admitted")
        malformed_checks.append("j516c_all_backends_refused_all_three_nt5_editions")

        # Verify default inventory output paths (shared and preferred XP winxp-sp2-amd64).
        run("inventory.py", "--target", "j516c", "--probe", probe_snap)
        default_j516c = BUILD / "GlassXP-j516c-inventory.zip"
        default_digest, _ = verify_inventory_zip(
            default_j516c, target="j516c", guests=GUEST_ORDER, cataloged=True, probe_bytes=probe_bytes
        )
        if default_digest != inventory_sha256["j516c"]:
            raise ValueError("default build/GlassXP-j516c-inventory.zip diverged")

        run("inventory.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST, "--probe", probe_snap)
        default_x64 = BUILD / f"GlassXP-j516c-{PREFERRED_XP_GUEST}-inventory.zip"
        default_x64_digest, _ = verify_inventory_zip(
            default_x64, target="j516c", guests=[PREFERRED_XP_GUEST],
            cataloged=True, probe_bytes=probe_bytes,
        )

        # Exercise both default names when the native probe is built. A WOW64
        # inventory must not replace the native archive or vice versa.
        native_probe = BUILD / "x64" / "GXPBUS64.EXE"
        if native_probe.is_file():
            run("inventory.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
                "--probe", native_probe)
            verify_inventory_zip(
                BUILD / f"GlassXP-j516c-{PREFERRED_XP_GUEST}-native-inventory.zip",
                target="j516c", guests=[PREFERRED_XP_GUEST], cataloged=True,
                probe_bytes=native_probe.read_bytes(), probe_filename="GXP/GXPBUS64.EXE",
                probe_arch="amd64",
            )
            if sha256(default_x64.read_bytes()).hexdigest() != default_x64_digest:
                raise ValueError("native inventory replaced the WOW64 package")

        # Verify guest profile aliases and roles (Win2k primary, XP x64 preferred XP, XP x86 regression).
        for alias, canonical in (
            ("win2000", PRIMARY_GUEST),
            ("win2k", PRIMARY_GUEST),
            ("winxp", PREFERRED_XP_GUEST),
            ("winxp-x64", PREFERRED_XP_GUEST),
            ("winxp-amd64", PREFERRED_XP_GUEST),
            ("winxp-x86", REGRESSION_XP_GUEST),
        ):
            aliased = json.loads(run("devices.py", "--target", "j516c", "--guest", alias))
            if aliased["guests"] != [canonical]:
                raise ValueError(f"guest alias {alias} did not normalize to {canonical}")
            if aliased["guest_policy"] != GUEST_POLICY:
                raise ValueError(f"guest_policy mismatch for {alias}")

        # Verify GLASSXP_TARGET / GLASSXP_GUEST env handling and CLI precedence.
        env_out = json.loads(run(
            "devices.py",
            env_overrides={"GLASSXP_TARGET": "j813", "GLASSXP_GUEST": PREFERRED_XP_GUEST},
        ))
        if env_out["target"] != "j813" or env_out["guests"] != [PREFERRED_XP_GUEST]:
            raise ValueError("environment selector variables did not apply")
        cli_override = json.loads(
            run("devices.py", "--target", "j516c", "--guest", REGRESSION_XP_GUEST,
                env_overrides={"GLASSXP_TARGET": "j813", "GLASSXP_GUEST": PREFERRED_XP_GUEST})
        )
        if cli_override["target"] != "j516c" or cli_override["guests"] != [REGRESSION_XP_GUEST]:
            raise ValueError("CLI flags must override environment variables")

        # 2. Verify unknown boards default to inventory-only (never defaulting to j516c).
        unknown_inventory = {}
        for label, sel_args, env_ovr, exp_target in (
            ("unset", (), None, "unknown"),
            ("empty-env", (), {"GLASSXP_TARGET": ""}, "unknown"),
            ("explicit-unknown", ("--target", "unknown"), None, "unknown"),
            ("uncataloged-slug", ("--target", "j999"), None, "j999"),
            ("uncataloged-pair", ("--chip-id", "0x6031", "--board-id", "0x0"), None, "unknown"),
        ):
            out_zip = zip_dir / f"unknown-{label}.zip"
            run("inventory.py", *sel_args, "--probe", probe_snap, "--output", out_zip,
                env_overrides=env_ovr)
            digest, receipt = verify_inventory_zip(
                out_zip, target=exp_target, guests=GUEST_ORDER, cataloged=False, probe_bytes=probe_bytes
            )
            if receipt["soc"] is not None or receipt["board_id"] is not None:
                raise ValueError(f"{label}: unknown board must keep soc/board_id null")
            if label == "uncataloged-pair":
                if receipt.get("observed_chip_id") != "0x6031" or receipt.get("observed_board_id") != 0:
                    raise ValueError("uncataloged pair must preserve observed chip/board separately")
            unknown_inventory[label] = digest
            run("devices.py", *sel_args, "--require-live-identity", env_overrides=env_ovr,
                reject="unknown board is inventory-only")
            for guest in GUEST_ORDER:
                run("devices.py", *sel_args, "--guest", guest, "--require", "baseline",
                    env_overrides=env_ovr, reject="unknown board is inventory-only")
            run("inventory.py", *sel_args, "--require-live-identity", "--probe", probe_snap,
                "--output", out_zip, env_overrides=env_ovr,
                reject="unknown board is inventory-only")

        # 3. Verify edition-scoped NT 5 packaging (WOW64 + native amd64) & receipt cross-check refusals.
        guest_inventory = {}
        receipts = {}
        for guest in GUEST_ORDER:
            g_zip = zip_dir / f"GlassXP-j516c-{guest}-inventory.zip"
            run("inventory.py", "--target", "j516c", "--guest", guest, "--probe", probe_snap,
                "--output", g_zip)
            digest, receipt = verify_inventory_zip(
                g_zip, target="j516c", guests=[guest], cataloged=True, probe_bytes=probe_bytes
            )
            guest_inventory[guest] = digest
            r_path = tmp / f"receipt-{guest}.json"
            r_path.write_text(json.dumps(receipt), encoding="ascii")
            receipts[guest] = r_path
            run("devices.py", "--target", "j516c", "--guest", guest, "--check-receipt", r_path)

        if default_x64_digest != guest_inventory[PREFERRED_XP_GUEST]:
            raise ValueError("default build/GlassXP-j516c-winxp-sp2-amd64-inventory.zip diverged")

        # Shared receipt saved for cross-guest rejection checks.
        shared_receipt_path = tmp / "receipt-shared.json"
        shared_receipt_path.write_text(
            run("devices.py", "--target", "j516c"), encoding="ascii"
        )

        # Native PE32+ AMD64 probe is accepted ONLY for winxp-sp2-amd64 and rejected elsewhere.
        valid_x64_probe = tmp / "GXPBUS64.EXE"
        valid_x64_bytes = make_fake_pe(0x8664, magic=0x020B, os_ver=(5, 2), subsys_ver=(5, 2))
        valid_x64_probe.write_bytes(valid_x64_bytes)
        native64_zip = zip_dir / "GlassXP-j516c-winxp-sp2-amd64-native64.zip"
        run("inventory.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--probe", valid_x64_probe, "--output", native64_zip)
        _, native64_receipt = verify_inventory_zip(
            native64_zip,
            target="j516c",
            guests=[PREFERRED_XP_GUEST],
            cataloged=True,
            probe_bytes=valid_x64_bytes,
            probe_filename="GXP/GXPBUS64.EXE",
            probe_arch="amd64",
        )
        native64_receipt_path = tmp / "receipt-winxp-sp2-amd64-native64.json"
        native64_receipt_path.write_text(json.dumps(native64_receipt), encoding="ascii")
        run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--check-receipt", native64_receipt_path)
        for non_x64_guest in ("shared", PRIMARY_GUEST, REGRESSION_XP_GUEST):
            run("inventory.py", "--target", "j516c", "--guest", non_x64_guest,
                "--probe", valid_x64_probe, "--output", zip_dir / f"bad-x64-{non_x64_guest}.zip",
                reject="amd64 pe32+ probe cannot target")
        malformed_checks.append("native_amd64_probe_scoped_to_winxp_sp2_amd64_only")

        # Cross-OS, x86-as-x64, x64-as-x86, shared, and cross-board receipt reuse must fail closed.
        for target_guest in GUEST_ORDER:
            for other_guest in GUEST_ORDER:
                if other_guest != target_guest:
                    run("devices.py", "--target", "j516c", "--guest", target_guest,
                        "--check-receipt", receipts[other_guest], reject="different nt 5 guest")
            run("devices.py", "--target", "j516c", "--guest", target_guest,
                "--check-receipt", shared_receipt_path, reject="different nt 5 guest")
            run("devices.py", "--target", "j516c", "--guest", "shared",
                "--check-receipt", receipts[target_guest], reject="different nt 5 guest")
        # Explicit alias check: `winxp` (preferred XP x64) rejects x86 XP SP3 receipt.
        run("devices.py", "--target", "j516c", "--guest", "winxp",
            "--check-receipt", receipts[REGRESSION_XP_GUEST], reject="refusing x86 or shared")
        run("devices.py", "--target", "j514c", "--guest", PRIMARY_GUEST,
            "--check-receipt", receipts[PRIMARY_GUEST], reject="disagrees on target")
        run("devices.py", "--target", "j999", "--guest", PREFERRED_XP_GUEST,
            "--check-receipt", receipts[PREFERRED_XP_GUEST], reject="disagrees on target")

        # Live-identity receipt check enforces live evidence in BOTH selector and receipt.
        for guest in (PRIMARY_GUEST, PREFERRED_XP_GUEST):
            run("devices.py", "--chip-id", "0x6031", "--board-id", "0x46", "--guest", guest,
                "--require-live-identity", "--check-receipt", receipts[guest],
                reject="does not carry verified live identity")
            live_zip = zip_dir / f"j516c-live-{guest}.zip"
            run("inventory.py", "--chip-id", "0x6031", "--board-id", "0x46", "--guest", guest,
                "--require-live-identity", "--probe", probe_snap, "--output", live_zip)
            _, live_receipt = verify_inventory_zip(
                live_zip, target="j516c", guests=[guest], cataloged=True, probe_bytes=probe_bytes
            )
            live_receipt_path = tmp / f"receipt-live-{guest}.json"
            live_receipt_path.write_text(json.dumps(live_receipt), encoding="ascii")
            run("devices.py", "--chip-id", "0x6031", "--board-id", "0x46", "--guest", guest,
                "--require-live-identity", "--check-receipt", live_receipt_path)
        malformed_checks.append("receipt_cross_os_x86_as_x64_cross_board_and_live_enforcement")

        # 4. E2E --check-inventory capture validation (valid + x86-as-x64 & malformed refusals).
        malformed_checks.extend(verify_inventory_captures(tmp, receipts, native64_receipt_path))

        # 5. Malformed CLI, selector, receipt, and probe cases.
        for bad_target in (
            "", "../j516c", "j516c/x", "j516c.json", "-j516c", "j516c-",
            " j516c", "j516c;id", "123board", "a" * 33, "j516\u00e9",
        ):
            run("devices.py", f"--target={bad_target}", reject="malformed target")
        run("devices.py", env_overrides={"GLASSXP_TARGET": "   "}, reject="malformed target")
        run("devices.py", env_overrides={"GLASSXP_TARGET": "../j516c"}, reject="malformed target")
        malformed_checks.append("malformed_target_selectors")

        run("devices.py", "--chip-id", "0x6031", reject="supply both")
        run("devices.py", "--board-id", "0x46", reject="supply both")
        run("devices.py", "--chip-id", "xyz", "--board-id", "0x46", reject="malformed chip-id")
        run("devices.py", "--chip-id=-1", "--board-id", "0x46", reject="malformed chip-id")
        run("devices.py", "--chip-id", "0x60_31", "--board-id", "0x46", reject="malformed chip-id")
        run("devices.py", "--chip-id", "0x10000", "--board-id", "0x46", reject="out of range")
        run("devices.py", "--chip-id", "0x6031", "--board-id", "0x100000000", reject="out of range")
        malformed_checks.append("malformed_numeric_ids")

        for bad_guest in (
            "", "win98se", "winme", "winxp-sp2-x86", "winxp-sp1-amd64",
            "win2k3-x64", "win2003", "winvista", "win7",
        ):
            run("devices.py", "--target", "j516c", "--guest", bad_guest, reject="unsupported nt 5 guest")
        run("devices.py", "--target", "j516c", "--require", "nonexistent", reject="invalid choice")
        malformed_checks.append("malformed_guest_and_backend_names")

        # Conflicting multi-selector combinations
        run("devices.py", "--target", "j516c", "--chip-id", "0x6031", "--board-id", "0x0",
            reject="conflicting live")
        run("devices.py", "--target", "j813", "--chip-id", "0x6031", "--board-id", "0x46",
            reject="conflicts with live")
        run("devices.py", "--target", "j514c", "--chip-id", "0x6031", "--board-id", "0x46",
            reject="conflicts with live")
        run("devices.py", "--target", "j999", "--chip-id", "0x6031", "--board-id", "0x46",
            reject="conflicts with live")
        malformed_checks.append("conflicting_selector_combinations")

        # Malformed --adt paths
        run("devices.py", "--adt", tmp / "missing.txt", reject="cannot read adt")
        run("devices.py", "--adt", tmp, reject="regular file")
        bogus_adt = tmp / "bogus.txt"
        bogus_adt.write_bytes(b"device-tree {\n}\n")
        run("devices.py", "--adt", bogus_adt, reject="unknown or modified adt")
        malformed_checks.append("malformed_adt_files")

        # Malformed/tampered receipts (including forged x86 guest_details/probe under amd64)
        bad_receipt = tmp / "bad-receipt.json"
        bad_receipt.write_text("{broken", encoding="ascii")
        run("devices.py", "--target", "j516c", "--check-receipt", bad_receipt, reject="malformed receipt")
        bad_receipt.write_text("[]", encoding="ascii")
        run("devices.py", "--target", "j516c", "--check-receipt", bad_receipt, reject="json object")
        bad_receipt.write_text("{}", encoding="ascii")
        run("devices.py", "--target", "j516c", "--check-receipt", bad_receipt, reject="missing required")

        forged = json.loads(receipts[PRIMARY_GUEST].read_text(encoding="ascii"))
        forged["admitted_backends"] = ["graphics"]
        bad_receipt.write_text(json.dumps(forged), encoding="ascii")
        run("devices.py", "--target", "j516c", "--guest", PRIMARY_GUEST,
            "--check-receipt", bad_receipt, reject="hardware admission disagrees")

        forged = json.loads(receipts[PREFERRED_XP_GUEST].read_text(encoding="ascii"))
        forged["guest_details"][PREFERRED_XP_GUEST]["arch"] = "x86"
        bad_receipt.write_text(json.dumps(forged), encoding="ascii")
        run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--check-receipt", bad_receipt, reject="guest_details disagrees")

        forged = json.loads(receipts[PREFERRED_XP_GUEST].read_text(encoding="ascii"))
        forged["inventory_probe"]["execution_modes"][PREFERRED_XP_GUEST] = "native-amd64"
        bad_receipt.write_text(json.dumps(forged), encoding="ascii")
        run("devices.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--check-receipt", bad_receipt, reject="execution mode invalid")

        forged = json.loads(receipts[PRIMARY_GUEST].read_text(encoding="ascii"))
        forged["live_identity"]["runtime_check_required"] = False
        bad_receipt.write_text(json.dumps(forged), encoding="ascii")
        run("devices.py", "--target", "j516c", "--guest", PRIMARY_GUEST,
            "--check-receipt", bad_receipt, reject="runtime live-identity policy")
        malformed_checks.append("malformed_and_forged_receipts")

        # Malformed probes & unsafe output paths in inventory.py
        run("inventory.py", "--target", "j516c", "--probe", tmp / "missing.exe", reject="missing guest probe")
        bad_probe = tmp / "bad-probe.exe"
        bad_probe.write_bytes(b"not a PE file" * 10)
        run("inventory.py", "--target", "j516c", "--probe", bad_probe, reject="not a pe executable")
        bad_probe.write_bytes(make_fake_pe(0xAA64, magic=0x020B, os_ver=(5, 2), subsys_ver=(5, 2)))
        run("inventory.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--probe", bad_probe, reject="x86 pe32 or")
        bad_probe.write_bytes(make_fake_pe(0x8664, magic=0x010B, os_ver=(5, 2), subsys_ver=(5, 2)))
        run("inventory.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--probe", bad_probe, reject="must be pe32+")
        bad_probe.write_bytes(make_fake_pe(0x8664, magic=0x020B, os_ver=(6, 0), subsys_ver=(6, 0)))
        run("inventory.py", "--target", "j516c", "--guest", PREFERRED_XP_GUEST,
            "--probe", bad_probe, reject="subsystem 6.0 incompatible")
        bad_probe.write_bytes(make_fake_pe(0x014C, magic=0x010B, os_ver=(5, 1), subsys_ver=(5, 1)))
        run("inventory.py", "--target", "j516c", "--guest", PRIMARY_GUEST,
            "--probe", bad_probe, reject="subsystem 5.1 incompatible")
        bad_probe.write_bytes(make_fake_pe(0x014C, magic=0x010B, os_ver=(5, 0), subsys_ver=(5, 0), subsystem=2))
        run("inventory.py", "--target", "j516c", "--probe", bad_probe, reject="console executable")
        symlink_out = tmp / "link.zip"
        symlink_out.symlink_to(tmp / "target.zip")
        run("inventory.py", "--target", "j516c", "--output", symlink_out, reject="non-regular output")
        run("inventory.py", "--target", "j516c", "--output", tmp, reject="non-regular output")
        malformed_checks.append("malformed_probe_and_unsafe_output")

        # 6. Malformed targets/ catalog & target.json fixtures
        malformed_checks.extend(verify_malformed_catalogs(tmp))

        # 7. Full upstream provenance mode (when adt-collection + Glass clones are provided)
        upstream_trees_checked = {"live": 0, "extracted": 0}
        if args.collection is not None:
            sample = tmp / "tree.txt"
            last_board = None
            for name, row in sorted(rows.items()):
                for kind in ("live", "extracted"):
                    for version in sorted(row[kind]):
                        rel_path = f"{kind}/{version}/{row['soc']}-{name}.txt"
                        blob = subprocess.check_output([
                            "git", "-C", str(args.collection), "show",
                            catalog["revision"] + ":" + rel_path,
                        ])
                        sample.write_bytes(blob)
                        tree_zip = zip_dir / f"adt-{kind}-{name}.zip"
                        run("inventory.py", "--adt", sample, "--probe", probe_snap, "--output", tree_zip)
                        _, receipt = verify_inventory_zip(
                            tree_zip, target=name, guests=GUEST_ORDER,
                            cataloged=True, probe_bytes=probe_bytes,
                        )
                        if (receipt.get("adt_sha256") != sha256(blob).hexdigest()
                                or receipt.get("adt_kind") != kind):
                            raise ValueError(f"{rel_path}: incorrect ADT receipt")
                        if kind == "live":
                            run("devices.py", "--adt", sample, "--require-live-identity")
                            expected_refusal = (
                                "family conflict"
                                if row.get("glass_family") and row["glass_family"] != row["soc"]
                                else "no admitted"
                            )
                            run("devices.py", "--adt", sample, "--guest", PREFERRED_XP_GUEST,
                                "--require", "graphics", reject=expected_refusal)
                        else:
                            run("devices.py", "--adt", sample, "--require-live-identity",
                                reject="restore-image")
                            run("inventory.py", "--adt", sample, "--require-live-identity",
                                "--probe", probe_snap, "--output", tree_zip, reject="restore-image")
                            run("devices.py", "--adt", sample, "--guest", PREFERRED_XP_GUEST,
                                "--require", "graphics", reject="restore-image")
                        upstream_trees_checked[kind] += 1
                        last_board = name

            other = "j516c" if last_board != "j516c" else "j813"
            run("inventory.py", "--adt", sample, "--target", other, "--probe", probe_snap,
                "--output", zip_dir / "mismatch.zip", reject="disagrees with pinned adt")
            sample.write_bytes(sample.read_bytes() + b"\n")
            run("inventory.py", "--adt", sample, "--probe", probe_snap,
                "--output", zip_dir / "tampered.zip", reject="unknown or modified adt")
            malformed_checks.append("upstream_adt_mismatch_and_tamper")
            malformed_checks.extend(
                verify_malformed_importer(tmp, args.glass, catalog["glass_revision"])
            )

    report = {
        "mode": "full-upstream" if args.collection is not None else "offline",
        "revision": catalog["revision"],
        "glass_revision": catalog["glass_revision"],
        "catalog_sha256": sha256((ROOT / "targets/adt.json").read_bytes()).hexdigest(),
        "j516c_profile_sha256": sha256((ROOT / "targets/j516c/target.json").read_bytes()).hexdigest(),
        "probe_sha256": probe_sha256,
        "guests": list(GUEST_ORDER),
        "guest_policy": dict(GUEST_POLICY),
        "targets": len(rows),
        "live_targets": live_targets,
        "live_trees": sum(len(r["live"]) for r in rows.values()),
        "extracted_trees": sum(len(r["extracted"]) for r in rows.values()),
        "aliases": alias_count,
        "inventory_sha256": inventory_sha256,
        "guest_inventory_sha256": guest_inventory,
        "unknown_inventory_sha256": unknown_inventory,
        "malformed_checks": malformed_checks,
    }
    if upstream_summary is not None:
        report["upstream_import"] = upstream_summary
        report["upstream_trees_checked"] = upstream_trees_checked
    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
