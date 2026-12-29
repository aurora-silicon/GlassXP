"""Link the Glass display session into a private J516c G15C lab overlay."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from backend import backend_args

GROUPS = {
    "common/display": "DisplayDirectSession DisplayDirectScanout DisplayDirect DisplayMode",
    "common/dcp": "DcpRtkitTransport DcpAfkTransport DcpDcpep DcpDcpepRuntime DcpIomfb DcpIomfbV26Client DcpIomfbV26 DcpIomfbV27 DcpSystemV26",
    "drivers/AppleDart": "Dart DartHandoff DartT8110HandoffMmio",
    "drivers/AppleRtkit": "Asc Rtkit RtkitRuntime Afk AfkRuntime",
}


def replace(text, key, new):
    if text.count(key) != 1:
        raise ValueError("unexpected source near " + key[:45])
    return text.replace(key, new)


def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("glass", "overlay", "out"):
        parser.add_argument(arg, type=Path)
    parser.add_argument(
        "--exercise", action="store_true", help="measure panel swaps and restore brightness"
    )
    parser.add_argument("--csm", type=Path, required=True)
    parser.add_argument("--core", type=Path, required=True)
    args = backend_args(parser, "panel", "dcp-j516c")
    out = args.out.resolve()
    src = args.overlay.resolve()
    if out.exists() or out.is_relative_to(src) or out.is_relative_to(HERE.parents[1]):
        parser.error("choose a new private output outside GlassXP and the input")
    if any(f.is_symlink() for f in src.rglob("*")):
        parser.error("no symlinks in a firmware overlay")
    glass = args.glass.resolve()
    cc = os.environ.get("CLANG", "clang")
    lib = os.environ.get("LLVM_LIB", "llvm-lib")
    flags = [
        "--target=aarch64-windows-msvc",
        "-std=c11",
        "-O2",
        "-ffreestanding",
        "-fshort-wchar",
        "-fno-builtin",
        "-fno-stack-protector",
        "-mno-stack-arg-probe",
        "-mstrict-align",
        "-ffunction-sections",
        "-fdata-sections",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-I" + str(HERE / "include"),
        "-I" + str(glass / "common/display"),
    ]
    sources = [
        glass / folder / f"Apple{name}Core.c"
        for folder, names in GROUPS.items()
        for name in names.split()
    ]
    if args.exercise:
        flags.append("-DG9_PANEL_EXERCISE")
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        dst = Path(tmp) / "overlay"
        shutil.copytree(src, dst)
        objs = []
        for path in sources + [HERE / "panel.c"]:
            obj = Path(tmp) / (path.stem + ".obj")
            subprocess.run([cc, *flags, "-c", path, "-o", obj], check=True)
            objs.append(obj)
        subprocess.run(
            [lib, "/out:" + str(dst / "G9Wifi.lib"), src / "G9Wifi.lib", *objs], check=True
        )
        host = dst / "AuroraCsmUefiHost.c"
        s = host.read_text()
        key = "static VOID G9GpuStart (UEFI_CSM_HOST_CTX *H) {"
        s = replace(s, key, (HERE / "panel.inc").read_text() + "\n" + key)
        key = "  G9GpuStart (H);"
        s = replace(s, key, key + "\n  G9PanelStart (H);")
        key = "  if (G9GpuAdmitted) g9_hw_idle ();"
        s = replace(s, key, key + "\n  if (G9PanelReady) G9Steps=g9_panel_service (G9Steps);")
        core = args.core.read_text()
        # A single x86 port operation can synchronously compare an entire
        # surface. A 65,536-instruction burst kept DCP from being polled for
        # 1.77 s on 98 SE. Return to the normal host poll loop more often
        # during reference draws, without re-entering it from the GPU callback.
        devices = dst / "AuroraCsmDevices.c"
        if devices.is_file() and "#define G9_VERIFY_PIXELS 1" in devices.read_text().splitlines():
            key = "    CSM_U32 Budget = (M->NumVcpus > 1u) ? 16384u : kBurstInsns;"
            core = replace(core, key, key + "\n    if (M->G9.width && Budget > 1024u) Budget = 1024u;")
        key = "static const CSM_U64 kFrameIntervalNs     = 16666667ULL;  // 60 Hz display present"
        core = replace(
            core,
            key,
            "extern unsigned g9_panel_rate(void);\n  const CSM_U64 kFrameIntervalNs = g9_panel_rate()==120 ? 8333333ULL : 16666667ULL;",
        )
        (dst / "AuroraCsmCore.c").write_text(core)
        machine = dst / "AuroraCsmMachine.h"
        header = machine.read_text()
        small = "CSM_GPA_LFB_SIZE       0x01000000ULL"
        large = "CSM_GPA_LFB_SIZE       0x02000000ULL"
        if header.count(small) + header.count(large) != 1:
            raise ValueError("unexpected framebuffer aperture")
        machine.write_text(header.replace(small, large))
        dev = dst / "AuroraCsmDevices.c"
        dev.write_text(
            replace(
                dev.read_text(),
                "CSM_U64  Phase = GetNowNs (M) % 16666667ULL;",
                "extern unsigned g9_panel_rate(void);\n      CSM_U64 Phase = GetNowNs (M) % (g9_panel_rate()==120 ? 8333333ULL : 16666667ULL);",
            ).replace("synthesize 60 Hz VSync", "synthesize panel VSync").replace(
                "#define G9_REFRESH() 60u",
                "extern unsigned g9_panel_rate(void);\n#define G9_REFRESH() (g9_panel_rate()==120 ? 120u : 60u)",
            )
        )
        bridge = (args.csm / "AuroraCsmBridgeDeps.c").read_text()
        mtp = (args.csm.parent / "AuroraBios/AuroraMtpInput.c").read_text()
        mtp = replace(
            mtp, '#include "AuroraMtpInput.h"', '#include "../AuroraBios/AuroraMtpInput.h"'
        )
        mtp = replace(
            mtp,
            "    MTP_COPY (Kb->PrevKeys, Keys, 6u);",
            "    G9PanelKeys (Kb->PrevKeys, Keys, PayloadLen>=9 && (Payload[8]&2)!=0);",
        )
        bridge = replace(
            bridge,
            '#include "../AuroraBios/AuroraMtpInput.c"',
            "extern VOID G9PanelKeys (UINT8 *, CONST UINT8 *, BOOLEAN);\n" + mtp,
        )
        (dst / "AuroraCsmBridgeDeps.c").write_text(bridge.rstrip() + "\n")
        if s.count("1280u * 1024u") != 2:
            raise ValueError("expected matching allocation and shadow frame capacity")
        s = s.replace("1280u * 1024u", "3456u * 2234u").replace(
            "5 MiB cached shadow", "native cached shadow"
        )
        key = "    Host->PresentCount++;"
        s = replace(
            s, key, "    extern void g9_panel_dirty (void);\n    g9_panel_dirty ();\n" + key
        )
        key = "static BOOLEAN G9PanelReady;"
        s = replace(s, key, (HERE / "keys.inc").read_text() + "\n" + key)
        if args.exercise:
            key = "static VOID G9PanelStart (UEFI_CSM_HOST_CTX *H) {"
            s = replace(s, key, (HERE / "exercise.inc").read_text() + "\n" + key)
            key = "  G9PanelStart (H);"
            s = replace(s, key, key + "\n  if (G9PanelReady) G9PanelExercise ();")
        host.write_text(s)
        receipt = {
            "device": args.device,
            "exercise": args.exercise,
            "glass": subprocess.check_output(
                ["git", "rev-parse", "HEAD"], cwd=glass, text=True
            ).strip(),
            "sources": {
                p.name: digest(p)
                for p in sources
                + [
                    HERE / "panel.c",
                    HERE / "panel.inc",
                    HERE / "keys.inc",
                    HERE / "exercise.inc",
                    HERE / "build.py",
                ]
            },
            "overlay": {p.name: digest(p) for p in dst.iterdir() if p.is_file()},
        }
        dst.rename(out)
    print(json.dumps(receipt, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
