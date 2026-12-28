"""Compose a J516c desktop overlay from the public Mu export and local build inputs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

from backend import backend_args
from volatile import CSM, PIN

HERE = Path(__file__).resolve().parent
GRAPHICS = HERE / "graphics"
PANEL = HERE / "panel"


def run(script, *args, **kwargs):
    subprocess.run([sys.executable, "-B", script, *args], check=True, **kwargs)


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"unexpected CSM profile near {old!r}")
    return text.replace(old, new)


def compose(args):
    source = args.source.resolve()
    out = args.out.resolve()
    inputs = (source, args.radio.resolve(), args.glass.resolve(), HERE.parent)
    if out.exists() or any(out.is_relative_to(d) for d in inputs):
        raise ValueError("use a new output directory outside the inputs")
    info = json.loads((source / "source.json").read_bytes())
    if info["mu"] != PIN or info["target"] != args.target:
        raise ValueError("wrong Mu source or board")
    for name, digest in info["files"].items():
        file = source / name
        if not file.resolve().is_relative_to(source) or hashlib.sha256(file.read_bytes()).hexdigest() != digest:
            raise ValueError("modified Mu export")
    csm = source / CSM
    out.mkdir(mode=0o700)
    run(HERE / "radio/build.py", args.glass, args.radio, out / "wireless",
        "--target", args.target, "--csm", csm, "--autojoin")
    run(GRAPHICS / "overlay.py", out / "wireless/overlay", out / "graphics",
        "--stream-cpu", csm / "AuroraCsmCpu.c")
    run(HERE / "agx/firmware/attach.py", out / "graphics", args.gpu, out / "agx", "--target", args.target,
        *(["--game-render"] if args.game_render else []),
        *(["--depth-probe"] if args.depth_probe else ["--render-probe"] if args.render_probe else []),
        *(["--compare-groups"] if args.compare_groups else ["--compare"] if args.compare else []))
    host = out / "agx/AuroraCsmUefiHost.c"
    run(HERE / "cooling/patch_cooling.py", host)
    text = host.read_text()
    # No automatic frame uploads, even during a disk-only recovery test.
    if "STATIC BOOLEAN CaptureOff = TRUE;" not in text or "CaptureOff = FALSE;" in text:
        raise ValueError("automatic frame upload must remain disabled")
    if args.offline:
        text = replace(text, "  G9Startup(H);\n  G9BootJoin(H);",
                       "  (VOID)G9Startup;\n  (VOID)G9BootJoin;")
        if args.offline_pcnet:
            # The offline TCP/IP provider needs its bound adapter even for local
            # sockets. Expose the same PCI function with no external transport.
            anchor = "  Ops.HwMmuVecPage    = H->HwMmuVecPage;"
            text = replace(text, anchor, """  // Use Mu's in-memory lab network for DHCP. No boot file, PXE,
  // radio, SNP or host network forwarding. GetOps replaces every callback
  // and sets its own context (never pass that context to UefiGetTicksNs).
  STATIC CSM_PXE_TEST_SERVER OfflineNetwork;
  CsmPxeTestServerInit(&OfflineNetwork, "", NULL, 0);
  CsmPxeTestServerGetOps(&OfflineNetwork, &Ops.Net);
  Ops.UsePcnet = 1;
  Ops.DisableNic = 0;
  Ops.DisablePxe = 1;
""" + anchor)
    if args.jit:
        if not args.offline or "  WantHwMmu = FALSE;" not in text or "  ReqVcpus = 1u;" not in text:
            raise ValueError("JIT requires the single-CPU offline software-MMU profile")
        text = replace(text, "ScratchBytes, BootMode, WantTso, FALSE))",
                       "ScratchBytes, BootMode, WantTso, TRUE))")
        if args.game_render:
            # Snapshot cumulative counters at the existing five-second cadence.
            # Include only the time actually spent in the thermal delay loop.
            anchor = "static BOOLEAN G9GpuAdmitted;"
            text = replace(text, anchor, anchor + """
static UINT64 G9WaitNs;
extern UINT64 G9Translated(CSM_MACHINE *);
extern void g9_hw_profile(UINT64 *, UINT64 *, UINT64 *);""")
            anchor = "      H->Machine->LastPollNs = NowNs;"
            text = replace(text, anchor, "      G9WaitNs += NowNs - StartNs;\n" + anchor)
            anchor = "    H->LastStatNs    = NowNs;"
            text = replace(text, anchor, r"""    if (G9GpuAdmitted) {
      UINT64 Draw, Submit, Copy;
      g9_hw_profile(&Draw, &Submit, &Copy);
      DEBUG ((DEBUG_ERROR, "[G9PROFILE] elapsed_ns=%lu insns=%lu native=%lu wait_ns=%lu draw_ticks=%lu submit_ticks=%lu copy_ticks=%lu\r\n",
              NowNs - H->StartNs, TotInsns, G9Translated(M), G9WaitNs, Draw, Submit, Copy));
    }
""" + anchor)
    host.write_text(text)
    with (out / "panel.json").open("x") as report:
        run(PANEL / "build.py", args.glass, out / "agx", out / "overlay",
            "--target", args.target, "--csm", csm, "--core", csm / "AuroraCsmCore.c",
            stdout=report)
    if args.jit:
        jit = "AuroraCsmJitA64.c"
        run(GRAPHICS / "jit.py", csm / jit, out / "overlay" / jit,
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
