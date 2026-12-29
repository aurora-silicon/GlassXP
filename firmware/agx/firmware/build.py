"""Bind the freestanding Glass engine, G15C-only shader and polled BSP."""

from pathlib import Path
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import tempfile

AGX = Path(__file__).resolve().parents[1]
ROOT = AGX.parents[1]
CORE = ROOT / "drivers/graphics/core"


def llvm_tool(env_name, name):
    val = os.environ.get(env_name)
    if val:
        return val
    brew = Path("/opt/homebrew/opt/llvm/bin") / name
    if brew.is_file() and os.access(brew, os.X_OK):
        return str(brew)
    return shutil.which(name) or name


def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def require(value, message):
    if not value:
        raise ValueError(message)


def embed(name, code):
    rows = (",".join(str(b) for b in code[i : i + 24]) for i in range(0, len(code), 24))
    return (
        f"static _Alignas(64) const unsigned char {name}[] = {{\n"
        + ",\n".join(rows)
        + "};\n"
    )


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ("glass", "engine", "shader", "output"):
        ap.add_argument(name, type=Path)
    ap.add_argument(
        "--probe", action="store_true", help="boot and power down without dispatch"
    )
    ap.add_argument("--game-render", action="store_true", help="use native G15C TA and FS for G9R1")
    ap.add_argument("--render-probe", action="store_true",
                    help="boot with a separate, fixed G15C TA/fragment self-test")
    ap.add_argument("--depth-probe", action="store_true", help="fixed-function Z32F boot probe")
    ap.add_argument("--sampler", action="store_true", help="game renderer with nearest hardware texelFetch")
    args = ap.parse_args()
    if args.sampler and not args.game_render:
        ap.error("--sampler requires --game-render")
    if sum((args.game_render, args.render_probe, args.depth_probe, args.probe)) > 1:
        ap.error("choose one GPU mode")
    args.render_probe |= args.depth_probe
    args.probe |= args.render_probe
    os.umask(0o077)
    out = args.output.resolve()
    require(
        not out.is_relative_to(ROOT) and not out.is_relative_to(args.glass.resolve()),
        "use a private output directory",
    )
    if not args.probe:
        require((CORE / "protocol.h").is_file(), f"missing shared graphics core header: {CORE / 'protocol.h'}")
    out.mkdir(mode=0o700, parents=True, exist_ok=True)
    require(not (out / "gpu.lib").exists(), "choose an unused output")
    manifest = json.loads((args.engine / "manifest.json").read_bytes())
    lib = args.engine / "lib/G9AgxG15c.lib"
    require(
        digest(lib) == manifest["artifacts"]["lib"]["sha256"], "engine archive changed"
    )
    for source, expected in manifest["upstream"]["referenced_files"].items():
        require(
            digest(args.glass / source) == expected,
            "rebuild engine for this Glass tree",
        )
    arch = manifest["cflags"]
    require("--target=aarch64-windows-msvc" in arch, "wrong engine target")
    cc = llvm_tool("CLANG", "clang")
    llvm = llvm_tool("LLVM_LIB", "llvm-lib")
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        work = Path(tmp)
        inc = [
            AGX / "include/freestanding",
            AGX / "include",
            CORE,
            args.glass / "drivers/AppleAgxWddm/core",
            AGX / "submit",
            AGX / "dispatch",
            work,
        ]
        sources = [AGX / "firmware/platform.c"]
        if args.probe or args.game_render:
            if args.probe:
                arch += ["-DG9_BOOT_PROBE", "-Wno-unused-but-set-global"]
            if args.render_probe or args.game_render:
                render = AGX / "render"
                bundle = args.shader / "g9_render_bundle.h"
                receipt = json.loads((args.shader / "render_shaders.json").read_bytes())
                vertex = render / "shaders/g9_raster.vert"
                fragment = render / ("shaders/g9_surface.frag" if args.game_render else "shaders/g9_raster.frag")
                helper = render / "shaders/g9_game.frag"
                pinned = ("1487e333e6bad134122658ac314cbd1a6e38879e16d0492751dffbb2711db86e"
                          if args.sampler else
                          "c9fd09caf6dc0ce25fdb2424c2115c16f9136f73526031e6661018eff9c858ec"
                          if args.game_render else
                          "9e76630aa03ab4de9c087f120f2df383453c127d4096c241abc9a21cb0cddc02")
                require(
                    receipt["schema"] == "g9-render-shaders-v1"
                    and receipt["chip"] == "G15C"
                    and receipt.get("sampler", False) == args.sampler
                    and receipt["vs_source_sha256"] == digest(vertex)
                    and receipt["fs_source_sha256"] == digest(fragment)
                    and receipt.get("game_include_sha256") == (digest(helper) if args.game_render else None)
                    and digest(bundle) == receipt["outputs"][bundle.name] == pinned,
                    "regenerate and requalify the G15C render bundle",
                )
                (work / bundle.name).write_bytes(bundle.read_bytes())
                arch.append("-DG9_GAME_RENDER" if args.game_render else "-DG9_RENDER_PROBE")
                inc.append(render)
                sources += [render / "g9_depth.c", render / "g9_render_encode.c", render / "g9_render_submit.c"]
                if args.depth_probe:
                    arch.append("-DG9_DEPTH_PROBE")
                    sources.append(render / "g9_depth_probe.c")
                if args.sampler:
                    arch.append("-DG9_HW_TEXEL")
                    sources.append(render / "g9_sampler.c")
        else:
            d = json.loads((args.shader / "build.json").read_bytes())
            shader = args.shader / "triangle.code"
            require(
                d["chip"] == "G15C"
                and d["kernel_sha256"] == digest(AGX / "dispatch/triangle.cl")
                and digest(shader) == d["outputs"][shader.name],
                "incompatible kernel",
            )
            # The loader is specialized to this exact kernel's GPR count,
            # constants, workgroup size and entry point. Never silently reuse
            # a descriptor with a different compiler binary.
            outputs = {
                "triangle.code": (
                    "g9_code",
                    "e2a170066e7b1265b67b93dd9b1287a73e012e3b0299e677583cc97bbf818fa9",
                ),
                "usc.page": (
                    "g9_usc_page",
                    "cd0ec53481cb7b759debb77a589313a80e8c9df20619c3ff30315b14b86829f1",
                ),
                "loader.bin": (
                    "g9_loader",
                    "7db36e1e5e78196c1901cd5acfb0dcf5d58903bb0c55b3f123ac6eb921d61a25",
                ),
                "launch.bin": (
                    "g9_launch",
                    "445e6a25beba3d1185a40f5ac14cd9eecc4e611344b4511caea833aa1795b3e4",
                ),
            }
            header = ""
            for name, (symbol, fingerprint) in outputs.items():
                path = args.shader / name
                require(
                    digest(path) == d["outputs"][name] == fingerprint,
                    f"regenerate and requalify the G15C {name}",
                )
                header += embed(symbol, path.read_bytes())
            (work / "g9_code.h").write_text(header)
            sources += [AGX / "submit/g9_submit.c", AGX / "dispatch/g9_dispatch.c"]
        objs = []
        for src in sources:
            obj = work / (src.stem + ".obj")
            subprocess.run(
                [
                    cc,
                    *arch,
                    "-march=armv8.5-a",
                    *["-I" + str(p) for p in inc],
                    "-c",
                    src,
                    "-o",
                    obj,
                ],
                check=True,
            )
            objs.append(obj)
        subprocess.run([llvm, "/out:" + str(work / "gpu.lib"), *objs, lib], check=True)
        (work / "gpu.lib").rename(out / "gpu.lib")
        inputs = sources if args.probe else [*sources, AGX / "firmware/readback.h",
                                             CORE / "protocol.h"]
        if args.render_probe or args.game_render:
            glue = AGX / "firmware" / ("game_render.inc" if args.game_render else "render_probe.inc")
            inputs = [*inputs, glue, render / "g9_render.h", render / "g9_depth.h",
                      render / "g9_render_submit.h", vertex, fragment, bundle]
            if args.game_render:
                inputs.append(helper)
            if args.depth_probe:
                inputs.append(render / "g9_depth_probe.h")
            if args.sampler:
                inputs.append(render / "g9_sampler.h")
        evidence = dict(
            sampler=args.sampler,
            game_render=args.game_render,
            game_group_limit=60 if args.game_render else None,
            render_probe=args.render_probe,
            depth_probe=args.depth_probe,
            probe=args.probe,
            glass_commit=manifest["upstream"]["git_head"],
            engine=digest(lib),
            source={s.name: digest(s) for s in inputs},
            kernel=None if args.probe or args.game_render else digest(shader),
            usc_base=None if args.probe or args.game_render else digest(args.shader / "usc.page"),
            loader=None if args.probe or args.game_render else digest(args.shader / "loader.bin"),
            launch=None if args.probe or args.game_render else digest(args.shader / "launch.bin"),
            library=digest(out / "gpu.lib"),
        )
        (out / "gpu.json").write_text(json.dumps(evidence, indent=2) + "\n")


if __name__ == "__main__":
    main()
