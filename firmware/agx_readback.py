#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build the NT5 readback variant with the local GlassXP G15C AGX builder."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def adapt(platform: Path) -> None:
    source = platform.read_bytes()
    # Reviewed GlassXP firmware/agx/firmware/platform.c (Glass9x f4977c97...
    # with #include "protocol.h" resolved from drivers/graphics/core).
    if hashlib.sha256(source).hexdigest() != "ff8e04f534326928dc17142022b9df588a3ac84a6d09f8bcc021d9918fd25f47":
        raise ValueError("unreviewed AGX platform, check memory types and retirement before rebasing")
    code = source.decode()

    def edit(old, new, count=1):
        nonlocal code
        if code.count(old) != count:
            raise ValueError("AGX source anchor mismatch: " + old)
        code = code.replace(old, new)

    helper = Path(__file__).with_suffix(".inc").read_text()
    start = "static uint64_t dirty_resolve_plane("
    edit(start, helper + "\n" + start)
    edit("memcpy(dst_cpu, src_raw, bytes);",
         "gxp_read_words(dst_cpu, (const uint32_t *)src_raw, bytes / 4);")
    edit("memcpy(dst_cpu + run_start, src_raw + off, bytes);",
         "gxp_read_words(dst_cpu + run_start, (const uint32_t *)(src_raw + off), bytes / 4);", 2)
    # Keep the full comparison independent from the dirty span check, and
    # still read the entire hardware result back into the live surface.
    edit("""        for (unsigned i=0; i<n; ++i) {
            uint32_t pixel=data[i];""", """        for (unsigned base=0; base<n; base+=128u) {
          _Alignas(16) uint32_t rgba[128], z[128];
          unsigned run = n-base < 128u ? n-base : 128u;
          gxp_read_words(rgba, data+base, run);
          if (flags & 6u) gxp_read_words(z, data+n+base, run);
          for (unsigned j=0; j<run; ++j) {
            unsigned i = base+j;
            uint32_t pixel=rgba[j];""")
    edit("data[n+i]", "z[j]", 2)
    edit("            changed += pixel!=pixels[i];", "            changed += pixel!=pixels[i];\n          }")
    edit("memcpy(pixels,PTR(dst),n*sizeof(*pixels));",
         "gxp_read_words(pixels, (const uint32_t *)PTR(dst), n);")
    edit("memcpy(depth,PTR(dst)+n*4,n*4);",
         "gxp_read_words(depth, (const uint32_t *)PTR(dst) + n, n);")
    platform.write_text(code)


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("glass", "engine", "shader", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    out = args.output.resolve()
    if any(out.is_relative_to(p.resolve()) for p in
           (args.glass, root, args.engine, args.shader)):
        parser.error("choose a private output directory outside the source trees and inputs")
    src = root / "firmware/agx"
    protocol = root / "drivers/graphics/core/protocol.h"
    if not protocol.is_file() or protocol.is_symlink():
        parser.error(f"missing shared graphics core header: {protocol}")
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        agx = Path(tmp) / "firmware/agx"
        for name in ("include", "firmware", "render", "submit", "dispatch"):
            shutil.copytree(src / name, agx / name, ignore=shutil.ignore_patterns("__pycache__"))
        core = Path(tmp) / "drivers/graphics/core"
        core.mkdir(parents=True)
        shutil.copyfile(protocol, core / "protocol.h")
        platform = agx / "firmware/platform.c"
        adapt(platform)
        subprocess.run([sys.executable, "-B", agx / "firmware/build.py", args.glass,
                        args.engine, args.shader, out, "--game-render", "--sampler"], check=True)
        manifest = out / "gpu.json"
        receipt = json.loads(manifest.read_bytes())
        if receipt["source"]["platform.c"] != hashlib.sha256(platform.read_bytes()).hexdigest():
            raise ValueError("wrong readback source in GPU receipt")
        if receipt["source"]["protocol.h"] != hashlib.sha256(protocol.read_bytes()).hexdigest():
            raise ValueError("wrong protocol header in GPU receipt")
        receipt["nt5_wide_readback"] = True
        manifest.write_text(json.dumps(receipt, indent=2) + "\n")


if __name__ == "__main__":
    main()
