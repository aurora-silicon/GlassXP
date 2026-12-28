"""Build the G9R1 triangle kernel with an external Aurora Mesa native-tools build."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
GLASSXP_ROOT = HERE.parents[2]
KERNEL = HERE / "triangle.cl"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("incompatible asahi_clc source near " + old[:40])
    return text.replace(old, new)


def specialize(source):
    # Restrict the private compiler to our one kernel on the actual G15C
    # profile. No edits to upstream's globally shipped libagx kernel table.
    text = source.read_text()
    targets = re.search(r"const char \*targets\[\] = \{[^;]+;", text)
    if not targets or not any(marker in text for marker in (
        "AGX_ISA_ENCODING_AGX3B", "agx_chip_native_agx3(target_chip(target))"
    )):
        raise ValueError("expected Aurora Mesa with native AGX3B support")
    text = replace_once(text, targets[0], 'const char *targets[] = {"g15c"};')
    chip = "target_chip(const char *target)\n{"
    text = replace_once(
        text, chip, chip + '\n   if (!strcmp(target, "g15c")) return AGX_CHIP_G15C;'
    )
    match = "target_supports_program(const char *target, const nir_function *func)\n{"
    return replace_once(
        text,
        match,
        match + '\n   if (!strcmp(target, "g15c")) return !strcmp(func->name, "g9_triangle");',
    )


def pack(work, out, source, builddir, cc):
    # The Mesa linker also depends on the full Gallium device. Use only its
    # standalone helper-table and lead builders with the same chip headers.
    lib = source.parent.parent / "lib"
    generated = builddir / "src" / lib.parent.name
    text = (lib / "agx_linker.c").read_text()
    parts = []
    for start, end in (
        ("#define AGX3_CONTAINER_LEAD", "agx3_fill_helper_table("),
        ("static void\nagx3_fill_helper_terminals(", "agx3_fill_helper_terminals("),
        ("void\nagx3_build_container_lead(", "agx3_build_container_lead("),
        ("void\nagx3_build_usc_base_page(", "agx3_build_usc_base_page("),
    ):
        first = text.index(start)
        stop = text.index("\n}", text.index(end, first))
        parts.append(("static " if start.startswith("void") else "") + text[first : stop + 2])
    (work / "mesa_lead.h").write_text("\n".join(parts) + "\n")
    # Reuse the compiler configuration for both sides of the generated ABI.
    packer = work / "pack"
    flags = cc[: cc.index("-MD")]
    subprocess.run(
        [
            *flags,
            "-I",
            work,
            "-I",
            out,
            "-I",
            lib,
            "-I",
            source.parent.parent / "compiler",
            "-I",
            HERE,
            HERE / "pack_g15c.c",
            "-I", generated / "genxml",
            "-I", lib.parent / "genxml",
            *sorted(lib.glob("agx_ioto*_core.c")),
            *sorted(lib.glob("agx3*_core.c")),
            generated / "compiler/libasahi_compiler.a",
            "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections",
            "-o",
            packer,
        ],
        cwd=builddir,
        check=True,
    )
    return json.loads(subprocess.check_output([packer], cwd=out))


def build(tools, out):
    builddir = tools / "build"
    (source,) = (tools / "src/src").glob("*/clc/asahi_clc.c")
    target = "src/" + source.parent.relative_to(tools / "src/src").as_posix() + "/asahi_clc"
    obj = target + ".p/asahi_clc.c.o"
    ninja = os.environ.get("NINJA", "ninja")
    commands = subprocess.check_output([ninja, "-t", "commands", target], cwd=builddir, text=True)
    cc, ld = [shlex.split(line) for line in commands.splitlines() if obj in line]
    if cc[cc.index("-o") + 1] != obj or ld[ld.index("-o") + 1] != target or obj not in ld:
        raise ValueError("unexpected Mesa native compiler rules")
    if any(out.is_relative_to(root) for root in (tools, GLASSXP_ROOT)):
        raise ValueError("choose a new directory outside GlassXP and Mesa")
    out.mkdir(mode=0o700)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        work = Path(tmp)
        copy = work / "g9_clc.c"
        copy.write_text(specialize(source))
        # Use the configured Mesa headers, static libraries and LLVM flags.
        # Only the single CLC translation unit and executable are rebuilt.
        paths = {obj: work / "g9.o", obj + ".d": work / "g9.d", target: work / "g9_clc"}
        original = cc[cc.index("-c") + 1]
        if (builddir / original).resolve() != source:
            raise ValueError("source and Meson build tree disagree")
        paths[original] = copy
        for cmd in (cc, ld):
            subprocess.run([paths.get(arg, arg) for arg in cmd], cwd=builddir, check=True)
        spirv = out / "triangle.spv"
        header = out / "libagx_shaders.h"
        blob = out / "libagx_shaders.c"
        subprocess.run(
            [tools / "bin/mesa_clc", "-o", spirv, KERNEL, "--", "-cl-std=CL1.2"], check=True
        )
        subprocess.run([paths[target], spirv, header, blob], check=True)
        code = blob.read_text()
        words = re.search(r"uint32_t g9_triangle_0_g15c\[(\d+)\] =", code)
        if (
            not words
            or int(words[1]) <= 32
            or "[G9_TRIANGLE] = g9_triangle_0_g15c," not in code
            or "libagx_g15c[" not in code
            or "uint64_t packet;" not in header.read_text()
        ):
            raise ValueError("missing G15C executable or incompatible argument layout")
        image = pack(work, out, source, builddir, cc)
        receipt = {
            "image": image,
            "chip": "G15C",
            "executed_on_device": False,
            "kernel_sha256": digest(KERNEL),
            "mesa_clc_source_sha256": digest(source),
            "program_words_including_header": int(words[1]),
            "outputs": {
                p.name: digest(p)
                for p in (spirv, header, blob, out / "triangle.code", out / "usc.page",
                          out / "loader.bin", out / "launch.bin")
            },
        }
        (out / "build.json").write_text(json.dumps(receipt, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "tools", type=Path, help="trusted native-tools root with bin, build and src"
    )
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    os.umask(0o077)
    build(args.tools.resolve(), args.out.resolve())
