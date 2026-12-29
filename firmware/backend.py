# SPDX-License-Identifier: MIT
"""Select a reviewed lab implementation. Live firmware verifies the hardware again."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/devices"))
from devices import TARGETS, load_catalog, load_profile, validate_target_slug

# Hardware-specific implementations must opt in to each board they can drive.
REQUIRED_NODES = {
    "j516c": {"aic", "dart-dcp", "dart-disp0", "dcp", "gfx-asc", "mtp", "sgx", "smc"},
    "bcm4388-j516c": {"aic", "smc"},
    "dcp-j516c": {"dcp", "dart-dcp", "dart-disp0"},
    "g15c": {"gfx-asc", "sgx"},
}


def lab_target(target, component, implementation):
    name = validate_target_slug(target)
    catalog = load_catalog()
    row = catalog["targets"].get(name)
    path = TARGETS / name / "target.json"
    if not row or not path.is_file():
        raise ValueError(f"{name}: missing live board profile, inventory only")
    profile = load_profile(path, catalog["targets"])
    if (profile.get("lab", {}).get(component) != implementation
            or not REQUIRED_NODES[implementation].issubset(profile["required_nodes"])
            or row.get("glass_family") != row["soc"]):
        raise ValueError(f"{name}: no reviewed {implementation} backend for {component}")
    return dict(target=name, soc=row["soc"], model=row["model"], board_id=row["board_id"],
                revision=catalog["revision"], glass_revision=catalog["glass_revision"],
                backend=implementation)


def backend_args(parser, component, implementation):
    parser.add_argument("--target", required=True)
    args = parser.parse_args()
    try:
        args.device = lab_target(args.target, component, implementation)
        args.target = args.device["target"]
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    return args
