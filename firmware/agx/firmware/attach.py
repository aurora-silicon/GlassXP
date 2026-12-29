"""Attach the J516c G15C BSP and library to a private G9R1 CSM overlay."""

from pathlib import Path
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
FIRMWARE = Path(__file__).resolve().parents[2]
ROOT = Path(__file__).resolve().parents[3]
CORE = ROOT / "drivers/graphics/core"
sys.path.insert(0, str(FIRMWARE))
from backend import backend_args


def llvm_lib():
    val = os.environ.get("LLVM_LIB")
    if val:
        return val
    found = shutil.which("llvm-lib")
    if found:
        return found
    brew = Path("/opt/homebrew/opt/llvm/bin/llvm-lib")
    return str(brew) if brew.is_file() and os.access(brew, os.X_OK) else "llvm-lib"



def replace(body, anchor, replacement):
    if body.count(anchor) != 1:
        raise ValueError("incompatible G9R1 overlay near " + anchor[:50])
    return body.replace(anchor, replacement)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("overlay", type=Path)
    p.add_argument("library", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--probe", action="store_true")
    p.add_argument("--game-render", action="store_true", help="use native G15C TA and FS for G9R1")
    p.add_argument("--render-probe", action="store_true")
    p.add_argument("--depth-probe", action="store_true")
    p.add_argument("--compare", action="store_true")
    p.add_argument("--compare-groups", action="store_true",
                   help="verify each ordered batch against the scalar reference")
    args = backend_args(p, "graphics", "g15c")
    if args.device.get("target") != "j516c" or args.device.get("backend") != "g15c":
        p.error("AGX G15C attachment requires target j516c with graphics backend g15c")
    args.compare |= args.compare_groups
    if sum((args.game_render, args.render_probe, args.depth_probe, args.probe)) > 1:
        p.error("choose one GPU mode")
    args.render_probe |= args.depth_probe
    args.probe |= args.render_probe
    os.umask(0o077)
    src = args.overlay.resolve()
    dest = args.output.resolve()
    if dest.exists() or dest.is_relative_to(src) or dest.is_relative_to(ROOT):
        p.error("choose a new output directory outside the input and GlassXP")
    if args.compare and args.probe:
        p.error("boot probe does not render")
    receipt = args.library.with_name("gpu.json")
    if (args.render_probe or args.game_render) and not receipt.is_file():
        p.error("native rendering requires a build receipt")
    if receipt.is_file():
        build = json.loads(receipt.read_bytes())
        if (
            build["probe"] != args.probe
            or build.get("game_render", False) != args.game_render
            or build.get("render_probe", False) != args.render_probe
            or build.get("depth_probe", False) != args.depth_probe
            or build["library"] != hashlib.sha256(args.library.read_bytes()).hexdigest()
        ):
            p.error("GPU archive and mode must match the build receipt")
    if any(q.is_symlink() for q in src.rglob("*")):
        p.error("refusing links inside the overlay")
    hdr = (src / "AuroraCsmMachine.h").read_text()
    if "G9Surface G9;" not in hdr:
        p.error("apply graphics/overlay.py first")
    if args.game_render:
        protocol_path = CORE / "protocol.h"
        if not protocol_path.is_file():
            p.error(f"missing shared graphics core header: {protocol_path}")
        protocol = protocol_path.read_bytes()
        if (build.get("game_group_limit") != 60 or
                build["source"].get("protocol.h") != hashlib.sha256(protocol).hexdigest()):
            p.error("game renderer and CSM must use the same queue layout")
        hdr = replace(hdr, protocol.decode(), "#define G9_GAME_RENDER 1\n" + protocol.decode())
    host = (src / "AuroraCsmUefiHost.c").read_text()
    hook = '#include "G9Radio.inc"'
    host = replace(host, hook, hook + "\n" + (HERE / "host.inc").read_text())
    hook = "  G9Startup(H);"
    startup = "  G9GpuStart (H);\n"
    if args.render_probe:
        startup += ("  if (G9GpuAdmitted) {\n"
                    "    extern void g9_hw_render_probe (void);\n"
                    "    g9_hw_render_probe ();\n"
                    "  }\n")
    if args.probe:
        startup += "  g9_hw_stop ();\n"
    host = replace(host, hook, startup + hook)
    hook = "  PollLegacyPower (H, NowNs);"
    host = replace(host, hook, hook + "\n  if (G9GpuAdmitted) g9_hw_idle ();")
    # The normal GCD guard does not cover T6031 at 0x408000000. The fallback
    # descriptor walk can include that window, so split at the GPU boundary.
    # Preserve the coarse-window and active-device checks. Apply the guard
    # to the portions on either side of the live GPU window separately.
    begin = "          if (!EFI_ERROR (CpuArch->SetMemoryAttributes (\n                                     CpuArch, GBase, GLen,"
    end = "            GuardedCount++;\n          }"
    start = host.index(begin)
    block = host[start : host.index(end, start) + len(end)]
    guard = "\n".join("  " + line for line in block.splitlines())
    host = replace(
        host,
        block,
        """          UINT64 End = REnd;
          UINT64 Start = GBase;
          BOOLEAN Split = G9GpuAdmitted && Start < 0x40a46c000ULL && End > 0x408000000ULL;
          for (UINTN Part = 0; Part <= (UINTN)Split && GuardedCount < 32u; ++Part) {
            GBase = Part == 0 ? Start : 0x40a46c000ULL;
            REnd = (Split && Part == 0) ? 0x408000000ULL : End;
            if (GBase >= REnd) continue;
            GLen = REnd - GBase;
"""
        + guard
        + "\n          }",
    )
    for indent in ("    ", "  "):
        hook = "\n" + indent + "CloseLegacyPower (H);"
        host = replace(host, hook, "\n" + indent + "g9_hw_stop ();" + hook)
    # A failed checkpoint parks forever and bypasses normal teardown.
    # Keep the GPU running through successful in-guest restarts and the
    # final framebuffer present on ordinary shutdown.
    park = "\n        for (;;) CpuPause ();"
    host = replace(host, park, "\n        g9_hw_stop ();" + park)
    dev = (src / "AuroraCsmDevices.c").read_text()
    if args.probe:
        hook = "#ifndef G9_STORAGE"
        dev = replace(dev, hook, "extern void *g9_probe_storage(unsigned size);\n"
                      "#define G9_STORAGE() ((G9Storage *)g9_probe_storage(sizeof(G9Storage)))\n" + hook)
    else:
        raster_path = CORE / "raster.h"
        if not raster_path.is_file():
            p.error(f"missing shared graphics core header: {raster_path}")
        reference = raster_path.read_text()
        shim = (HERE / "draw.h").read_text()
        if args.compare:
            shim = (
                ("#define G9_CHECK_GROUPS 1\n" if args.compare_groups else "")
                + "#define G9Raster G9Reference\n"
                + reference
                + "\n#undef G9Raster\n#define G9_VERIFY_PIXELS 1\n"
                + shim
            )
        dev = replace(dev, reference, shim)
        # Expand planar mode 12 in one GPU dispatch. Retain the original VGA
        # console if the GPU is unavailable. A draw failure remains fatal to
        # the graphics qualification checker. No readback leaves the device.
        start = "      for (CSM_U32 Y = 0; Y < 480u; Y++) {"
        present = "      M->Host.PresentFb (M->Host.Ctx, Dst, 640u, 480u, 640u);"
        before = """      extern int g9_hw_desktop(const unsigned char *, const unsigned *, unsigned *, int);
"""
        if args.compare:
            dev = replace(dev, present, before +
                "      g9_hw_desktop(M->Vram, Pal16, Dst, 1);\n" + present)
        else:
            dev = replace(dev, start, before +
                "      if (!g9_hw_desktop(M->Vram, Pal16, Dst, 0))\n" + start)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        work = Path(tmp) / "overlay"
        shutil.copytree(src, work)
        if args.game_render:
            (work / "AuroraCsmMachine.h").write_text(hdr)
        (work / "AuroraCsmUefiHost.c").write_text(host)
        (work / "AuroraCsmDevices.c").write_text(dev)
        # Keep the Mu source manifest unchanged. Only replace the aggregate
        # link archive in this private copy, using the original radio objects.
        subprocess.run(
            [
                llvm_lib(),
                "/out:" + str(work / "G9Wifi.lib"),
                str(src / "G9Wifi.lib"),
                str(args.library.resolve()),
            ],
            check=True,
        )
        work.rename(dest)


if __name__ == "__main__":
    main()
