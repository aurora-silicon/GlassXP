#!/usr/bin/env python3
"""Compile real G15C native VS/FS/BG/EOT shaders with external Aurora Mesa native-tools.

Strictly read-only with respect to Mesa native-tools and GlassXP:
  1. Compiles shaders/g9_raster.{vert,frag} to SPIR-V with glslangValidator and
     validates both modules with spirv-val.
  2. Generates AGX3b disassembler C source from Mesa's AGX3b.xml in a scratch
     build directory (zero edits to native-tools).
  3. Builds and runs g9_render_compiler against Mesa's prebuilt libvtn.a,
     libnir.a, libasahi_compiler.a, libcompiler.a, libmesa_util.a, producing
     real G15C AGX3B code containers, USC helper page, linked VIT, four Ioto
     stage programs, AGX3B disassemblies, g9_render_bundle.h, and build.json
     in the caller-chosen output directory outside the repository trees.
"""

from __future__ import annotations

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
GLASSXP_ROOT = HERE.parents[2]
VS_SRC = HERE / "shaders" / "g9_raster.vert"
FS_SRC = HERE / "shaders" / "g9_raster.frag"


def digest(path: Path) -> str:
    return sha256(path.read_bytes()).hexdigest()


def resolve_tool(env_name: str, candidates: tuple[str, ...]) -> str:
    env_val = os.environ.get(env_name)
    if env_val:
        found = shutil.which(env_val) or (env_val if Path(env_val).is_file() else None)
        if found:
            return found
        raise RuntimeError(f"{env_name}={env_val!r} not executable")
    for cand in candidates:
        p = Path(cand)
        if p.is_absolute():
            if p.is_file() and os.access(p, os.X_OK):
                return str(p)
        else:
            found = shutil.which(cand)
            if found:
                return found
    raise RuntimeError(f"missing tool for {env_name}: {candidates}")


def run_checked(cmd: list[str], cwd: Path | None = None) -> str:
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        detail = (res.stdout + "\n" + res.stderr).strip()
        raise RuntimeError(f"command failed (rc={res.returncode}): {' '.join(cmd)}\n{detail}")
    return res.stdout


def extract_mesa_lead(asahi_lib: Path, dest: Path) -> None:
    """Extract only the standalone G15C container-lead and USC base-page helpers."""
    text = (asahi_lib / "agx_linker.c").read_text(encoding="utf-8")
    parts = []
    for start, end in (
        ("#define AGX3_CONTAINER_LEAD", "agx3_fill_helper_table("),
        ("static void\nagx3_fill_helper_terminals(", "agx3_fill_helper_terminals("),
        ("void\nagx3_build_container_lead(", "agx3_build_container_lead("),
        ("void\nagx3_build_usc_base_page(", "agx3_build_usc_base_page("),
    ):
        first = text.index(start)
        stop = text.index("\n}", text.index(end, first))
        chunk = ("static " if start.startswith("void") else "") + text[first : stop + 2]
        parts.append(chunk)
    dest.write_text("\n".join(parts) + "\n", encoding="utf-8")


def generate_agx3b_disasm(tools: Path, dest_c: Path) -> None:
    isa_dir = tools / "src" / "src" / "asahi" / "isa"
    gen = isa_dir / "gen-disasm.py"
    xml = isa_dir / "AGX3b.xml"
    if not gen.is_file() or not xml.is_file():
        raise RuntimeError(f"missing AGX3B disassembler generator or XML under {isa_dir}")
    # Inspect gen-disasm.py CLI convention: gen-disasm.py <xml> [prefix]
    src = run_checked([sys.executable, str(gen), str(xml), "--prefix", "agx3b_"])
    dest_c.write_text(src, encoding="utf-8")


def build(tools: Path, out: Path, force: bool = False, *, game: bool = False, sampler: bool = False) -> dict:
    tools = tools.resolve()
    out = out.resolve()
    builddir = tools / "build"
    src_root = tools / "src" / "src"
    asahi_dir = src_root / "asahi"
    asahi_lib = asahi_dir / "lib"
    asahi_layout = asahi_dir / "layout"
    asahi_compiler = asahi_dir / "compiler"
    asahi_isa = asahi_dir / "isa"
    asahi_genxml = builddir / "src" / "asahi" / "genxml"

    for forbidden in (tools, GLASSXP_ROOT):
        if out == forbidden or out.is_relative_to(forbidden):
            raise RuntimeError(f"refusing output directory inside repo/tools tree: {out}")
    if out.exists():
        if not force:
            raise RuntimeError(f"output directory exists (pass --force): {out}")
        shutil.rmtree(out)
    out.mkdir(parents=True)

    glslang = resolve_tool("GLSLANG", ("/opt/homebrew/bin/glslangValidator", "glslangValidator"))
    spirv_val = resolve_tool("SPIRV_VAL", ("/opt/homebrew/bin/spirv-val", "spirv-val"))
    ninja = resolve_tool("NINJA", ("/opt/homebrew/bin/ninja", "ninja"))

    # 1. Compile and validate real Vulkan 1.2 SPIR-V shaders.
    vs_spv = out / "g9_raster.vert.spv"
    fs_spv = out / "g9_raster.frag.spv"
    fragment = HERE / "shaders/g9_surface.frag" if game else FS_SRC
    run_checked([glslang, "-V", "--target-env", "vulkan1.2", "-o", str(vs_spv), str(VS_SRC)])
    run_checked([glslang, "-V", "--target-env", "vulkan1.2", "-o", str(fs_spv),
                 *(["-DG9_HW_TEXEL=1"] if sampler else []), str(fragment)])
    run_checked([spirv_val, "--target-env", "vulkan1.2", str(vs_spv)])
    run_checked([spirv_val, "--target-env", "vulkan1.2", str(fs_spv)])

    # 2. Extract configured Mesa compiler/linker flags from native-tools build.
    (clc_src,) = src_root.glob("*/clc/asahi_clc.c")
    clc_target = "src/" + clc_src.parent.relative_to(src_root).as_posix() + "/asahi_clc"
    clc_obj = clc_target + ".p/asahi_clc.c.o"
    commands = run_checked([ninja, "-t", "commands", clc_target], cwd=builddir)
    cc_cmd = next(
        shlex.split(line) for line in commands.splitlines()
        if clc_obj in line and "-c" in shlex.split(line)
    )
    ld_cmd = next(
        shlex.split(line) for line in commands.splitlines()
        if clc_obj in line and "-c" not in shlex.split(line)
    )
    spv_ld_flags = [
        tok for tok in ld_cmd
        if "SPIRV" in tok or tok.startswith("-L") or tok in ("-lc++", "-lstdc++", "-lzstd")
    ]
    cc_flags = cc_cmd[: cc_cmd.index("-MD")]
    # Drop warnings-as-errors or object flags if any; keep exact Mesa defines & includes.
    cc_flags = [f for f in cc_flags if f != "-Werror"]

    with tempfile.TemporaryDirectory(dir=out) as tmp:
        work = Path(tmp)
        extract_mesa_lead(asahi_lib, work / "mesa_lead.h")
        (work / "libagx_shaders.h").write_text(
            "#pragma once\n"
            "#include <stdint.h>\n"
            "struct libagx_decompress_args {\n"
            "   uint64_t images;\n"
            "   uint64_t metadata;\n"
            "   uint32_t metadata_layer_stride_tl;\n"
            "   uint16_t metadata_width_tl;\n"
            "   uint16_t metadata_height_tl;\n"
            "   uint8_t tile_uncompressed;\n"
            "};\n",
            encoding="utf-8",
        )
        disasm_c = out / "agx3b_disasm.c"
        generate_agx3b_disasm(tools, disasm_c)

        mesa_extra_srcs = [
            asahi_lib / "agx_nir_lower_uvs.c",
            asahi_lib / "agx_tilebuffer.c",
            asahi_lib / "agx_nir_lower_tilebuffer.c",
            asahi_lib / "agx_bg_eot_key.c",
            asahi_layout / "formats.c",
            *sorted(asahi_lib.glob("agx_ioto*_core.c")),
            *sorted(asahi_lib.glob("agx3*_core.c")),
            *sorted(asahi_lib.glob("agx_vdm_*_core.c")),
            *sorted(asahi_lib.glob("agx_ppp_*_core.c")),
            asahi_lib / "agx_pbe_agx3_core.c",
            disasm_c,
        ]
        # Filter out any duplicate or non-existent paths while preserving order.
        seen: set[Path] = set()
        unique_srcs: list[str] = []
        for s in mesa_extra_srcs:
            rp = s.resolve()
            if rp.is_file() and rp not in seen:
                seen.add(rp)
                unique_srcs.append(str(rp))

        mesa_libs = [
            builddir / "src/asahi/compiler/libasahi_compiler.a",
            builddir / "src/asahi/isa/libagx2_disasm.a",
            builddir / "src/asahi/isa/libagx3c_disasm.a",
            builddir / "src/asahi/isa/libagx3d_disasm.a",
            builddir / "src/compiler/spirv/libvtn.a",
            builddir / "src/compiler/nir/libnir.a",
            builddir / "src/compiler/libcompiler.a",
            builddir / "src/util/libmesa_util.a",
            builddir / "src/util/libmesa_util_simd.a",
            builddir / "src/c11/impl/libmesa_util_c11.a",
            builddir / "src/util/blake3/libblake3.a",
        ]

        compiler_bin = work / "g9_render_compiler"
        build_cmd = [
            *cc_flags,
            "-I", str(work),
            "-I", str(HERE),
            "-I", str(src_root),
            "-I", str(tools / "src" / "include"),
            "-I", str(asahi_dir),
            "-I", str(asahi_lib),
            "-I", str(asahi_compiler),
            "-I", str(asahi_layout),
            "-I", str(asahi_isa),
            "-I", str(asahi_dir / "genxml"),
            "-I", str(asahi_genxml),
            "-I", str(builddir / "src/compiler/nir"),
            "-I", str(builddir / "src/compiler/spirv"),
            "-I", str(builddir / "src/util/format"),
            *(["-DG9_GAME_SHADER"] if game else []),
            str(HERE / "g9_render_compiler.c"),
            *unique_srcs,
            *(str(lib) for lib in mesa_libs),
            *spv_ld_flags,
            "-lc++" if sys.platform == "darwin" else "-lstdc++",
            "-lm",
            "-lz",
            "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections",
            "-o", str(compiler_bin),
        ]
        run_checked(build_cmd, cwd=builddir)
        shader_info = json.loads(
            run_checked([str(compiler_bin), str(vs_spv), str(fs_spv), str(out)])
        )

    outputs = [
        "g9_raster.vert.spv",
        "g9_raster.frag.spv",
        "usc_helper.page",
        "usc_code.bin",
        "vit.bin",
        "g9_render_bundle.h",
        "vs.agx3b.asm",
        "fs.agx3b.asm",
        "bg_clear.agx3b.asm",
        "eot_store.agx3b.asm",
        "agx3b_disasm.c",
    ]
    fs = shader_info["fs"]
    if (bool(fs["uses_txf"]) != sampler or bool(fs["smp_fetch_count"]) != sampler
            or fs["fs_ioto_ranges"] != int(sampler) or fs["uses_sampler_heap"]):
        raise RuntimeError("unexpected G15C texture resources")
    receipt = {
        "schema": "g9-render-shaders-v1",
        "chip": "G15C",
        "executed_on_device": False,
        "vs_source_sha256": digest(VS_SRC),
        "fs_source_sha256": digest(fragment),
        "game_include_sha256": digest(HERE / "shaders/g9_game.frag") if game else None,
        "sampler": sampler,
        "shaders": shader_info,
        "outputs": {name: digest(out / name) for name in outputs},
    }
    (out / "render_shaders.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return receipt


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("tools", type=Path, help="Mesa native-tools root (bin, build, src)")
    ap.add_argument("out", type=Path, help="output directory outside repo trees")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--game", action="store_true", help="compile the ordered G9R1 game shader")
    ap.add_argument("--sampler", action="store_true", help="use hardware texelFetch for nearest filtering")
    args = ap.parse_args()
    if args.sampler and not args.game:
        ap.error("--sampler requires --game")
    os.umask(0o077)
    rep = build(args.tools, args.out, force=args.force, game=args.game, sampler=args.sampler)
    s = rep["shaders"]
    print(
        f"OK G15C AGX3B render shaders: "
        f"VS={s['vs']['main_bytes']}B ({s['vs']['agx3b_instrs']} insns, UVS={s['vs']['uvs_size']}), "
        f"FS={s['fs']['main_bytes']}B ({s['fs']['agx3b_instrs']} insns, CF={s['fs']['cf_bindings']}), "
        f"BG={s['bg_clear']['main_bytes']}B ({s['bg_clear']['agx3b_instrs']} insns), "
        f"EOT={s['eot_store']['main_bytes']}B ({s['eot_store']['agx3b_instrs']} insns)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
