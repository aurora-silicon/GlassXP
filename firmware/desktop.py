"""Compose a J516c desktop overlay from the public Mu export and local build inputs."""
import argparse
import runpy
import os
from pathlib import Path
import subprocess
import sys

from backend import backend_args
from volatile import CSM, TOOLS, verify

HERE = Path(__file__).resolve().parent
GRAPHICS = HERE / "graphics"
PANEL = HERE / "panel"


def run(script, *args, **kwargs):
    subprocess.run([sys.executable, "-B", script, *args], check=True, **kwargs)


def compose(args):
    source = args.source.resolve()
    out = args.out.resolve()
    inputs = (source, args.radio.resolve(), args.glass.resolve(), HERE.parent)
    if out.exists() or any(out.is_relative_to(d) for d in inputs):
        raise ValueError("use a new output directory outside the inputs")
    verify(source, "nt5")
    services = source / TOOLS
    csm = source / CSM
    out.mkdir(mode=0o700)
    run(HERE / "radio/build.py", args.glass, args.radio, out / "wireless",
        "--target", args.target, "--csm", csm, "--autojoin")
    run(services / "graphics/overlay.py", out / "wireless/overlay", out / "graphics",
        "--core", HERE.parent / "drivers/graphics/core",
        "--stream-cpu", csm / "AuroraCsmCpu.c")
    run(HERE / "agx/firmware/attach.py", out / "graphics", args.gpu, out / "agx", "--target", args.target,
        *(["--game-render"] if args.game_render else []),
        *(["--depth-probe"] if args.depth_probe else ["--render-probe"] if args.render_probe else []),
        *(["--compare-groups"] if args.compare_groups else ["--compare"] if args.compare else []))
    host = out / "agx/AuroraCsmUefiHost.c"
    run(services / "patch_cooling.py", host)
    configure = runpy.run_path(str(services / "services.py"))["configure"]
    configure(host, offline=args.offline, pcnet=args.offline_pcnet,
              jit=args.jit, render=args.game_render)
    with (out / "panel.json").open("x") as report:
        run(PANEL / "build.py", args.glass, out / "agx", out / "overlay",
            "--target", args.target, "--csm", csm, "--core", csm / "AuroraCsmCore.c",
            stdout=report)
    if args.jit:
        jit = "AuroraCsmJitA64.c"
        run(services / "jit.py", csm / jit, out / "overlay" / jit,
            *(["--x87"] if args.jit_x87 else []))
        if args.game_render:
            with (out / "overlay" / jit).open("a") as output:
                output.write("""
CSM_U64 G9Translated(CSM_MACHINE *M) {
  CSM_JIT_CTX *Ctx = *CsmCurJitSlot(M);
  return Ctx ? Ctx->Translated : 0;
}
""")


if __name__ == "__main__":
    os.umask(0o077)
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "glass", "radio", "gpu", "out"):
        p.add_argument(name, type=Path)
    p.add_argument("--compare", action="store_true", help="check AGX output against the reference")
    p.add_argument("--compare-groups", action="store_true",
                   help="compare ordered AGX batches against the reference")
    p.add_argument("--offline", action="store_true", help="omit radio startup and Keychain handoff")
    p.add_argument("--jit", action="store_true", help="experimentally enable ARM64 JIT on offline boots")
    p.add_argument("--jit-x87", action="store_true", help="also translate selected x87 operations in offline games")
    p.add_argument("--offline-pcnet", action="store_true",
                   help="use only the in-memory PCnet lab network for local Winsock and DHCP")
    p.add_argument("--render-probe", action="store_true",
                   help="offline G15C render self-test before CPU-only guest graphics")
    p.add_argument("--game-render", action="store_true",
                   help="route guest G9R1 through offline G15C TA and fragment queues")
    p.add_argument("--depth-probe", action="store_true", help="offline Z32F test before CPU-only guest graphics")
    args = backend_args(p, "desktop", "j516c")
    if args.jit_x87 and not (args.jit and args.game_render):
        p.error("--jit-x87 requires --jit --game-render")
    if args.depth_probe and args.render_probe:
        p.error("choose one render probe")
    args.render_probe |= args.depth_probe
    if args.game_render and (not args.offline or args.render_probe):
        p.error("--game-render requires --offline without a boot probe")
    if args.render_probe and (not args.offline or args.jit or args.compare or args.compare_groups):
        p.error("--render-probe requires --offline without guest GPU comparisons or JIT")
    if args.offline_pcnet and not args.offline:
        p.error("--offline-pcnet requires --offline")
    if args.jit and not args.offline:
        p.error("--jit requires --offline")
    compose(args)
