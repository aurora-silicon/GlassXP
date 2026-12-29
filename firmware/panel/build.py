"""Link the Glass display session into a private J516c G15C lab overlay."""

import argparse
import runpy
import json
import os
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from backend import backend_args

from volatile import CSM, TOOLS, verify


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("glass", "overlay", "out"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--exercise", action="store_true", help="measure swaps and restore brightness")
    parser.add_argument("--csm", type=Path, required=True)
    parser.add_argument("--core", type=Path, required=True)
    args = backend_args(parser, "panel", "dcp-j516c")
    csm = args.csm.resolve()
    source = csm.parents[len(CSM.parts) - 1]
    if csm != source / CSM or args.core.resolve() != csm / "AuroraCsmCore.c":
        parser.error("use the core from the same verified Mu export")
    verify(source, "nt5")
    panel = runpy.run_path(str(source / TOOLS / "graphics/panel.py"))
    try:
        receipt = panel["build"](
            args.glass, args.overlay, args.out, board_dir=HERE, csm=csm,
            core=args.core, device=args.device, exercise=args.exercise,
            forbidden_roots=(HERE.parents[1], source), extra_sources=[Path(__file__)],
        )
    except ValueError as exc:
        parser.error(str(exc))
    print(json.dumps(receipt, indent=2, sort_keys=True))


if __name__ == "__main__":
    os.umask(0o077)
    main()
