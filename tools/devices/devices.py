# SPDX-License-Identifier: MIT
"""Resolve GlassXP NT 5 boards, enforce separate live identity, and gate hardware admission."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import stat

ROOT = Path(__file__).resolve().parents[2]
TARGETS = ROOT / "targets"
CATALOG_NAME = "adt.json"
RECEIPT_SCHEMA = 1
TARGET_SCHEMA = 1
MAX_ADT_BYTES = 16 << 20
MAX_RECEIPT_BYTES = 1 << 20

PRIMARY_GUEST = "win2k-sp4-x86"
PREFERRED_XP_GUEST = "winxp-sp2-amd64"
REGRESSION_XP_GUEST = "winxp-sp3-x86"

GUESTS = {
    "win2k-sp4-x86": {
        "id": "win2k-sp4-x86",
        "name": "Windows 2000 Professional SP4 (x86)",
        "nt_version": "5.0",
        "major": 5,
        "minor": 0,
        "build": 2195,
        "service_pack": 4,
        "service_pack_minor": 0,
        "product_type": "workstation",
        "arch": "x86",
        "role": "primary",
        "allowed_probe_modes": ["native-x86"],
    },
    "winxp-sp2-amd64": {
        "id": "winxp-sp2-amd64",
        "name": "Windows XP Professional x64 Edition SP2 (amd64)",
        "nt_version": "5.2",
        "major": 5,
        "minor": 2,
        "build": 3790,
        "service_pack": 2,
        "service_pack_minor": 0,
        "product_type": "workstation",
        "arch": "amd64",
        "role": "preferred-xp",
        "allowed_probe_modes": ["wow64-x86", "native-amd64"],
    },
    "winxp-sp3-x86": {
        "id": "winxp-sp3-x86",
        "name": "Windows XP Professional SP3 (x86)",
        "nt_version": "5.1",
        "major": 5,
        "minor": 1,
        "build": 2600,
        "service_pack": 3,
        "service_pack_minor": 0,
        "product_type": "workstation",
        "arch": "x86",
        "role": "regression-xp",
        "allowed_probe_modes": ["native-x86"],
    },
}
GUEST_ORDER = (PRIMARY_GUEST, PREFERRED_XP_GUEST, REGRESSION_XP_GUEST)
GUEST_POLICY = {
    "primary": PRIMARY_GUEST,
    "preferred_xp": PREFERRED_XP_GUEST,
    "regression_xp": REGRESSION_XP_GUEST,
}
GUEST_ALIASES = {
    "win2000": "win2k-sp4-x86",
    "win2k": "win2k-sp4-x86",
    "winxp": "winxp-sp2-amd64",
    "winxp-x64": "winxp-sp2-amd64",
    "winxp-amd64": "winxp-sp2-amd64",
    "winxp-x86": "winxp-sp3-x86",
}
BACKENDS = (
    "audio", "baseline", "display", "graphics", "input",
    "network", "panel", "radio", "smc", "storage", "usb",
)

# Hardware admission is explicit in code and per (target, backend, guest).
# No NT 5 hardware backend (x86 or amd64) is qualified yet; editing target.json alone cannot admit one.
ADMITTED_BACKENDS = {}

# A reviewed volatile experiment is separate from hardware qualification.
# Keep the exact ADT identity and implementation pair locked together. A
# copied profile or a new family alias must not select another Mac's drivers.
LAB_BINDINGS = {
    ("j516c", "t6031", 0x46, "Mac15,9"): {
        "desktop": "j516c", "graphics": "g15c",
        "panel": "dcp-j516c", "radio": "bcm4388-j516c",
    },
}

TARGET_RE = re.compile(r"^[a-z](?:[a-z0-9-]{0,30}[a-z0-9])?$")
BOARD_RE = re.compile(r"^[jkt][0-9]+[a-z]*$")
SOC_RE = re.compile(r"^t[0-9a-f]{4}$")
SHA1_RE = re.compile(r"^[0-9a-f]{40}$")
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
INT_RE = re.compile(r"^(?:0[xX][0-9a-fA-F]+|[0-9]+)$")
PCI_ID_RE = re.compile(r"^[0-9A-Fa-f]{4}:[0-9A-Fa-f]{4}$")
OS_LINE_RE = re.compile(
    r"^OS major=([0-9]+) minor=([0-9]+) build=([0-9]+) "
    r"sp=([0-9]+)\.([0-9]+) prod=(WORKSTATION|DC|SERVER|OTHER)$"
)
ARCH_LINE_RE = re.compile(
    r"^ARCH native=(x86|amd64|ia64|other|unknown) "
    r"proc=(x86|amd64) wow64=(0|1|unknown)$"
)
VER_RE = re.compile(r"^[0-9]+\.[0-9]+$")

ROW_KEYS = {
    "soc", "model", "board_id", "live", "extracted",
    "live_nodes", "glass_family", "form_factor", "aliases",
}
PROFILE_KEYS = {
    "schema_version", "target", "soc", "board_id", "model",
    "status", "guests", "live_identity_required", "required_nodes",
}
PROFILE_STATUSES = ("inventory-only", "bringup", "qualified")
GUEST_STATUSES = ("unverified", "host-built", "emulated", "hardware-verified")
PROBE_KEYS = {
    "filename", "machine", "arch", "format",
    "os_version", "subsystem_version", "execution_modes", "sha256",
}


def _is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def _read_regular(path, max_bytes, label):
    try:
        st = path.stat()
    except OSError as exc:
        raise ValueError(f"cannot read {label}: {exc}") from exc
    if not stat.S_ISREG(st.st_mode):
        raise ValueError(f"{label} must be a regular file")
    if st.st_size > max_bytes:
        raise ValueError(f"{label} exceeds size limit")
    try:
        return path.read_bytes()
    except OSError as exc:
        raise ValueError(f"cannot read {label}: {exc}") from exc


def parse_uint(raw, *, max_val, label):
    if not isinstance(raw, str) or not raw.isascii() or not INT_RE.fullmatch(raw):
        raise ValueError(f"malformed {label}: {raw!r}")
    value = int(raw, 0)
    if not 0 <= value <= max_val:
        raise ValueError(f"{label} out of range: {raw!r}")
    return value


def validate_target_slug(raw):
    if not isinstance(raw, str) or not raw.isascii():
        raise ValueError(f"malformed target selector: {raw!r}")
    slug = raw.lower()
    if not TARGET_RE.fullmatch(slug):
        raise ValueError(f"malformed target selector: {raw!r}")
    return slug


def normalize_guests(raw):
    if raw is None or raw == "shared":
        return list(GUEST_ORDER)
    expected = (
        "win2k-sp4-x86 (win2000/win2k), "
        "winxp-sp2-amd64 (winxp/winxp-x64/winxp-amd64), "
        "winxp-sp3-x86 (winxp-x86), or shared"
    )
    if not isinstance(raw, str):
        raise ValueError(f"unsupported NT 5 guest {raw!r}; expected {expected}")
    key = GUEST_ALIASES.get(raw, raw)
    if key not in GUESTS:
        raise ValueError(f"unsupported NT 5 guest {raw!r}; expected {expected}")
    return [key]


def load_profile(path, rows):
    if path.parent.is_symlink() or path.is_symlink():
        raise ValueError(f"{path.parent.name}: symlinked target profile")
    try:
        profile = json.loads(_read_regular(path, MAX_RECEIPT_BYTES, "target profile"))
    except json.JSONDecodeError as exc:
        raise ValueError(f"{path.parent.name}: malformed target.json: {exc}") from exc
    name = path.parent.name
    if not isinstance(profile, dict) or set(profile) - {"lab"} != PROFILE_KEYS:
        raise ValueError(f"{name}: invalid target.json schema")
    if not _is_int(profile["schema_version"]) or profile["schema_version"] != TARGET_SCHEMA:
        raise ValueError(f"{name}: unsupported target.json schema_version")
    row = rows.get(name)
    if (profile["target"] != name or not row or not row["live"]
            or row.get("glass_family", row["soc"]) != row["soc"]
            or profile["soc"] != row["soc"]
            or not _is_int(profile["board_id"]) or profile["board_id"] != row["board_id"]
            or profile["model"] != row["model"]):
        raise ValueError(f"{name}: profile disagrees with live ADT evidence")
    if profile["live_identity_required"] is not True:
        raise ValueError(f"{name}: target.json must enforce live_identity_required=true")
    if profile["status"] not in PROFILE_STATUSES:
        raise ValueError(f"{name}: invalid profile status")
    nodes = profile["required_nodes"]
    if (not isinstance(nodes, list) or not nodes
            or not all(isinstance(n, str) for n in nodes)
            or len(set(nodes)) != len(nodes)
            or not set(nodes).issubset(row["live_nodes"])):
        raise ValueError(f"{name}: required_nodes disagrees with live ADT nodes")
    if "lab" in profile:
        key = (name, row["soc"], row["board_id"], row["model"])
        if key not in LAB_BINDINGS or profile["lab"] != LAB_BINDINGS[key]:
            raise ValueError(f"{name}: unapproved lab binding")
    guests = profile["guests"]
    if not isinstance(guests, dict) or set(guests) != set(GUEST_ORDER):
        raise ValueError(
            f"{name}: target.json must declare win2k-sp4-x86, winxp-sp2-amd64, and winxp-sp3-x86"
        )
    claimed_any = False
    for guest_id, entry in guests.items():
        if not isinstance(entry, dict) or set(entry) != {"role", "status", "backends"}:
            raise ValueError(f"{name}: malformed guest profile for {guest_id}")
        if entry["role"] != GUESTS[guest_id]["role"]:
            raise ValueError(
                f"{name}: guest {guest_id} role must be {GUESTS[guest_id]['role']!r}"
            )
        if entry["status"] not in GUEST_STATUSES:
            raise ValueError(f"{name}: invalid guest status for {guest_id}")
        backends = entry["backends"]
        if not isinstance(backends, dict):
            raise ValueError(f"{name}: invalid backends map for {guest_id}")
        guest_claimed = False
        for comp, impl in backends.items():
            if comp not in BACKENDS or not isinstance(impl, str) or not impl:
                raise ValueError(f"{name}: invalid backend entry {comp!r} for {guest_id}")
            if ADMITTED_BACKENDS.get((name, comp, guest_id)) != impl:
                raise ValueError(
                    f"{name}: unadmitted {comp} backend for {guest_id}; no implicit hardware admission"
                )
            claimed_any = True
            guest_claimed = True
        if entry["status"] == "hardware-verified" and not guest_claimed:
            raise ValueError(
                f"{name}: guest {guest_id} cannot claim hardware-verified without admitted backends"
            )
    if profile["status"] != "inventory-only" and not claimed_any:
        raise ValueError(f"{name}: non-inventory profile status without admitted backends")
    return profile


def load_catalog(data=None, *, targets_dir=TARGETS, check_profiles=True):
    targets_dir = Path(targets_dir)
    if data is None:
        raw = _read_regular(targets_dir / CATALOG_NAME, MAX_ADT_BYTES, "ADT catalog")
        try:
            data = json.loads(raw)
        except json.JSONDecodeError as exc:
            raise ValueError(f"malformed ADT catalog: {exc}") from exc
    if not isinstance(data, dict) or set(data) != {"revision", "glass_revision", "targets"}:
        raise ValueError("invalid ADT index structure")
    if (not isinstance(data["revision"], str) or not SHA1_RE.fullmatch(data["revision"])
            or not isinstance(data["glass_revision"], str)
            or not SHA1_RE.fullmatch(data["glass_revision"])):
        raise ValueError("invalid ADT index revision")
    rows = data["targets"]
    if not isinstance(rows, dict) or not rows:
        raise ValueError("invalid ADT index targets")
    ids, hashes, names = set(), {}, set(rows)
    for name, row in rows.items():
        if (not isinstance(name, str) or not BOARD_RE.fullmatch(name)
                or not isinstance(row, dict) or not set(row).issubset(ROW_KEYS)):
            raise ValueError(f"{name!r}: invalid ADT identity")
        if not isinstance(row.get("soc"), str) or not SOC_RE.fullmatch(row["soc"]):
            raise ValueError(f"{name}: invalid SoC")
        model = row.get("model")
        if model is not None and (not isinstance(model, str) or not model):
            raise ValueError(f"{name}: invalid model")
        glass_family = row.get("glass_family")
        if glass_family is not None and (not isinstance(glass_family, str)
                                         or not SOC_RE.fullmatch(glass_family)):
            raise ValueError(f"{name}: invalid glass_family")
        aliases = row.get("aliases")
        if aliases is not None:
            if not isinstance(aliases, list):
                raise ValueError(f"{name}: invalid aliases")
            if glass_family is not None and glass_family != row["soc"] and aliases:
                raise ValueError(f"{name}: aliases forbidden when glass_family disagrees with soc")
            for alias in aliases:
                if (not isinstance(alias, str) or alias in names
                        or not TARGET_RE.fullmatch(alias)):
                    raise ValueError(f"{name}: invalid or ambiguous Glass alias")
                names.add(alias)
        live = row.get("live")
        extracted = row.get("extracted")
        if not isinstance(live, dict) or not isinstance(extracted, dict):
            raise ValueError(f"{name}: invalid ADT tree maps")
        board_id = row.get("board_id")
        if live:
            if not _is_int(board_id) or not 0 <= board_id <= 0xffffffff or not model:
                raise ValueError(f"{name}: invalid live identity")
            pair = (row["soc"], board_id)
            if pair in ids:
                raise ValueError(f"{name}: ambiguous live identity")
            ids.add(pair)
            nodes = row.get("live_nodes")
            if (not isinstance(nodes, list) or not all(isinstance(n, str) for n in nodes)
                    or nodes != sorted(set(nodes))):
                raise ValueError(f"{name}: invalid live_nodes")
        else:
            if board_id is not None or not extracted or "live_nodes" in row:
                raise ValueError(f"{name}: invalid restore-only identity")
        for kind, trees in (("live", live), ("extracted", extracted)):
            for release, digest in trees.items():
                if (not isinstance(release, str) or not release
                        or not isinstance(digest, str) or not SHA256_RE.fullmatch(digest)
                        or hashes.setdefault(digest, (name, kind)) != (name, kind)):
                    raise ValueError(f"{name}: invalid or ambiguous ADT digest")
    if check_profiles and targets_dir.is_dir():
        for path in sorted(targets_dir.glob("*/target.json")):
            load_profile(path, rows)
    return data


def selection_args(parser):
    parser.add_argument(
        "--target",
        default=None,
        help="board name or alias (overrides GLASSXP_TARGET; unknown boards default to inventory-only)",
    )
    parser.add_argument(
        "--adt",
        type=Path,
        default=None,
        help="exact public text ADT from the pinned adt-collection",
    )
    parser.add_argument(
        "--chip-id",
        default=None,
        help="live /chosen/chip-id (decimal or 0x hex; must be paired with --board-id)",
    )
    parser.add_argument(
        "--board-id",
        default=None,
        help="live /chosen/board-id (decimal or 0x hex; must be paired with --chip-id)",
    )
    parser.add_argument(
        "--guest",
        default=None,
        help=(
            "NT 5 target: win2k-sp4-x86 (primary), winxp-sp2-amd64 (preferred XP), "
            "winxp-sp3-x86 (regression XP), or shared (overrides GLASSXP_GUEST)"
        ),
    )
    parser.add_argument(
        "--targets-dir",
        type=Path,
        default=TARGETS,
        help=argparse.SUPPRESS,
    )


def resolve(args, *, targets_dir=None):
    tdir = Path(targets_dir if targets_dir is not None else getattr(args, "targets_dir", TARGETS))
    data = load_catalog(targets_dir=tdir)
    rows = data["targets"]

    raw_target = args.target
    if raw_target is None:
        env_target = os.environ.get("GLASSXP_TARGET")
        if env_target is not None and env_target != "":
            raw_target = env_target
    target_slug = validate_target_slug(raw_target) if raw_target is not None else None

    raw_guest = getattr(args, "guest", None)
    if raw_guest is None:
        env_guest = os.environ.get("GLASSXP_GUEST")
        if env_guest is not None and env_guest != "":
            raw_guest = env_guest
    guests = normalize_guests(raw_guest)

    target_board = None
    if target_slug is not None:
        if target_slug in rows:
            target_board = target_slug
        else:
            target_board = next(
                (key for key, row in rows.items() if target_slug in row.get("aliases", ())),
                None,
            )

    adt_board = adt_kind = adt_sha256 = None
    adt_releases = None
    if getattr(args, "adt", None) is not None:
        blob = _read_regular(args.adt, MAX_ADT_BYTES, "ADT file")
        adt_sha256 = sha256(blob).hexdigest()
        match = next(
            (
                (key, kind, sorted(rel for rel, d in row[kind].items() if d == adt_sha256))
                for key, row in rows.items()
                for kind in ("live", "extracted")
                if adt_sha256 in row[kind].values()
            ),
            None,
        )
        if not match:
            raise ValueError("unknown or modified ADT; only exact pinned public trees match")
        adt_board, adt_kind, adt_releases = match
        if target_slug is not None and target_board != adt_board:
            raise ValueError("target selector disagrees with pinned ADT")

    pair_board = None
    observed_chip = observed_board = None
    raw_chip = getattr(args, "chip_id", None)
    raw_board = getattr(args, "board_id", None)
    if raw_chip is not None or raw_board is not None:
        if raw_chip is None or raw_board is None:
            raise ValueError("supply both live --chip-id and --board-id")
        chip_id = parse_uint(str(raw_chip), max_val=0xffff, label="chip-id")
        board_id = parse_uint(str(raw_board), max_val=0xffffffff, label="board-id")
        pair_soc = f"t{chip_id:04x}"
        pair_board = next(
            (
                key for key, row in rows.items()
                if row["live"] and (row["soc"], row["board_id"]) == (pair_soc, board_id)
            ),
            None,
        )
        if pair_board is not None:
            if target_slug is not None and target_board != pair_board:
                raise ValueError("target selector conflicts with live chip/board pair")
            if adt_board is not None and adt_board != pair_board:
                raise ValueError("pinned ADT conflicts with live chip/board pair")
        else:
            if target_slug is not None or adt_board is not None:
                raise ValueError("unknown or conflicting live chip/board pair")
            observed_chip = f"0x{chip_id:04x}"
            observed_board = board_id

    board = pair_board or adt_board or target_board
    if board is not None:
        row = rows[board]
        family_conflict = bool(row.get("glass_family") and row["glass_family"] != row["soc"])
        catalog_has_live = bool(row["live"])
        selector_verified = (adt_kind != "extracted") and (
            pair_board is not None or adt_kind == "live"
        )
        if selector_verified:
            if pair_board is not None and adt_kind == "live":
                evidence = "live-chip-board-pair+pinned-live-adt"
            elif pair_board is not None:
                evidence = "live-chip-board-pair"
            else:
                evidence = "pinned-live-adt"
        elif adt_kind == "extracted":
            evidence = "restore-image-adt"
        else:
            evidence = "catalog-selector-only"
        admitted = sorted(
            comp
            for comp in BACKENDS
            if all((board, comp, g) in ADMITTED_BACKENDS for g in guests)
        )
        result = {
            "schema_version": RECEIPT_SCHEMA,
            "target": board,
            "cataloged": True,
            "profile": "inventory-only" if not admitted else "admitted",
            "soc": row["soc"],
            "model": row["model"],
            "board_id": row["board_id"],
            "form_factor": row.get("form_factor"),
            "glass_family": row.get("glass_family"),
            "family_conflict": family_conflict,
            "revision": data["revision"],
            "glass_revision": data["glass_revision"],
            "guests": guests,
            "guest_details": {g: GUESTS[g] for g in guests},
            "guest_policy": dict(GUEST_POLICY),
            "admitted_backends": admitted,
            "live_identity": {
                "catalog_has_live": catalog_has_live,
                "selector_verified": selector_verified,
                "evidence": evidence,
                "runtime_check_required": True,
                "guest_pci_cannot_prove_identity": True,
            },
        }
        if adt_sha256 is not None:
            result["adt_kind"] = adt_kind
            result["adt_sha256"] = adt_sha256
            result["adt_releases"] = adt_releases
        profile_path = tdir / board / "target.json"
        result["has_target_profile"] = profile_path.is_file()
        return result

    # Unknown board: default to inventory-only with zero hardware admission.
    unknown_name = target_slug if target_slug is not None else "unknown"
    result = {
        "schema_version": RECEIPT_SCHEMA,
        "target": unknown_name,
        "cataloged": False,
        "profile": "inventory-only",
        "soc": None,
        "model": None,
        "board_id": None,
        "form_factor": None,
        "glass_family": None,
        "family_conflict": False,
        "revision": data["revision"],
        "glass_revision": data["glass_revision"],
        "guests": guests,
        "guest_details": {g: GUESTS[g] for g in guests},
        "guest_policy": dict(GUEST_POLICY),
        "admitted_backends": [],
        "has_target_profile": False,
        "live_identity": {
            "catalog_has_live": False,
            "selector_verified": False,
            "evidence": "uncataloged-live-pair" if observed_chip is not None else "none",
            "runtime_check_required": True,
            "guest_pci_cannot_prove_identity": True,
        },
    }
    if observed_chip is not None:
        result["observed_chip_id"] = observed_chip
        result["observed_board_id"] = observed_board
    return result


def require_live_identity(device):
    """Enforce live identity separately from target names, restore-image ADTs, and guest PCI IDs."""
    name = device["target"]
    if not device["cataloged"]:
        raise ValueError(
            f"{name}: unknown board is inventory-only; live identity required separately"
        )
    live = device["live_identity"]
    if not live["catalog_has_live"] or device["board_id"] is None or not device["model"]:
        raise ValueError(f"{name}: restore-image only; no live ADT identity in catalog")
    if device.get("adt_kind") == "extracted":
        raise ValueError(
            f"{name}: restore-image ADTs are inventory-only and cannot satisfy live identity"
        )
    if not live["selector_verified"]:
        raise ValueError(
            f"{name}: live identity required separately; pass --chip-id and --board-id "
            "or a pinned live --adt"
        )


def require_backend(device, component, *, targets_dir=TARGETS):
    """Fail closed unless guest edition, live identity, target.json, and code binding all agree."""
    if component not in BACKENDS:
        raise ValueError(f"unknown hardware backend {component!r}")
    if len(device["guests"]) != 1:
        raise ValueError(
            "hardware admission requires an explicit --guest "
            "(win2k-sp4-x86, winxp-sp2-amd64, or winxp-sp3-x86)"
        )
    guest = device["guests"][0]
    require_live_identity(device)
    name = device["target"]
    if device["family_conflict"]:
        raise ValueError(
            f"{name}: unresolved SoC/Glass family conflict "
            f"({device['soc']} vs {device['glass_family']}); hardware admission blocked"
        )
    path = Path(targets_dir) / name / "target.json"
    profile = json.loads(path.read_bytes()) if path.is_file() else {}
    expected = ADMITTED_BACKENDS.get((name, component, guest))
    declared = profile.get("guests", {}).get(guest, {}).get("backends", {}).get(component)
    if not expected or declared != expected:
        raise ValueError(
            f"{name}: no admitted {component} backend for {guest}; board is inventory-only"
        )


def backend_args(parser, component):
    """Parse selection flags and enforce separate live identity + explicit backend admission."""
    selection_args(parser)
    args = parser.parse_args()
    try:
        args.device = resolve(args)
        require_backend(args.device, component, targets_dir=args.targets_dir)
    except ValueError as exc:
        parser.error(str(exc))
    return args


def _validate_receipt_probe(probe, guests):
    if not isinstance(probe, dict) or set(probe) != PROBE_KEYS:
        raise ValueError("receipt has malformed inventory_probe metadata")
    if not isinstance(probe["sha256"], str) or not SHA256_RE.fullmatch(probe["sha256"]):
        raise ValueError("receipt inventory_probe has invalid sha256")
    for ver_field in ("os_version", "subsystem_version"):
        if not isinstance(probe[ver_field], str) or not VER_RE.fullmatch(probe[ver_field]):
            raise ValueError(f"receipt inventory_probe has invalid {ver_field}")
    modes = probe["execution_modes"]
    if not isinstance(modes, dict) or set(modes) != set(guests):
        raise ValueError("receipt inventory_probe execution_modes disagrees with guests")
    arch = probe["arch"]
    if arch == "x86":
        if (probe["machine"] != "i386" or probe["format"] != "PE32"
                or probe["filename"] != "GXP/GXPBUS.EXE"):
            raise ValueError("receipt inventory_probe has inconsistent x86 metadata")
        for g in guests:
            expected_mode = "wow64-x86" if GUESTS[g]["arch"] == "amd64" else "native-x86"
            if modes[g] != expected_mode or expected_mode not in GUESTS[g]["allowed_probe_modes"]:
                raise ValueError(f"receipt inventory_probe execution mode invalid for {g}")
    elif arch == "amd64":
        if (probe["machine"] != "amd64" or probe["format"] != "PE32+"
                or probe["filename"] != "GXP/GXPBUS64.EXE"):
            raise ValueError("receipt inventory_probe has inconsistent amd64 metadata")
        for g in guests:
            if GUESTS[g]["arch"] != "amd64" or modes[g] != "native-amd64":
                raise ValueError(f"receipt amd64 inventory_probe cannot target {g}")
    else:
        raise ValueError(f"receipt inventory_probe has unsupported arch {arch!r}")


def verify_receipt(receipt_path, device, *, require_live=False):
    """Verify a saved TARGET.JSN receipt matches the selected board, guest OS/arch, and policy."""
    raw = _read_regular(Path(receipt_path), MAX_RECEIPT_BYTES, "receipt")
    try:
        receipt = json.loads(raw)
    except json.JSONDecodeError as exc:
        raise ValueError(f"malformed receipt JSON: {exc}") from exc
    if not isinstance(receipt, dict):
        raise ValueError("receipt must be a JSON object")
    required = {
        "schema_version", "target", "cataloged", "profile",
        "soc", "board_id", "model", "guests", "guest_details",
        "guest_policy", "admitted_backends", "live_identity",
    }
    if not required.issubset(receipt):
        raise ValueError("receipt missing required fields")
    if not _is_int(receipt["schema_version"]) or receipt["schema_version"] != RECEIPT_SCHEMA:
        raise ValueError("unsupported receipt schema_version")
    for field in ("target", "cataloged", "profile", "soc", "board_id", "model",
                  "observed_chip_id", "observed_board_id"):
        if receipt.get(field) != device.get(field):
            raise ValueError(f"receipt disagrees on {field}")
    if receipt["guests"] != device["guests"]:
        if device["guests"] == [PREFERRED_XP_GUEST]:
            raise ValueError(
                "receipt belongs to a different NT 5 guest target; "
                "refusing x86 or shared receipt for winxp-sp2-amd64"
            )
        raise ValueError("receipt belongs to a different NT 5 guest target")
    if receipt["guest_details"] != device["guest_details"]:
        raise ValueError("receipt guest_details disagrees with selected NT 5 guest architecture/OS")
    if receipt["guest_policy"] != device["guest_policy"]:
        raise ValueError("receipt guest_policy disagrees with catalog policy")
    admitted = receipt["admitted_backends"]
    if not isinstance(admitted, list) or admitted != device["admitted_backends"]:
        raise ValueError("receipt hardware admission disagrees with policy")
    live = receipt["live_identity"]
    if (not isinstance(live, dict)
            or live.get("runtime_check_required") is not True
            or live.get("guest_pci_cannot_prove_identity") is not True):
        raise ValueError("receipt missing mandatory runtime live-identity policy")
    if "inventory_probe" in receipt:
        _validate_receipt_probe(receipt["inventory_probe"], device["guests"])
    if require_live:
        require_live_identity(device)
        if live.get("selector_verified") is not True or receipt.get("adt_kind") == "extracted":
            raise ValueError("receipt does not carry verified live identity")
    return receipt


def verify_inventory_capture(capture_path, device, *, require_live=False, receipt=None):
    """Validate a captured GXPBUS PCIBUS.TXT log against the selected NT 5 guest edition/arch.

    Rejects x86 evidence for x64 targets (and vice versa), rejects Server 2003 as XP x64,
    rejects missing OS/ARCH lines or inconsistent WOW64 flags, and never admits hardware
    or satisfies live hardware identity.
    """
    if len(device["guests"]) != 1:
        raise ValueError(
            "inventory capture validation requires an explicit --guest "
            "(win2k-sp4-x86, winxp-sp2-amd64, or winxp-sp3-x86)"
        )
    if require_live:
        require_live_identity(device)

    guest_id = device["guests"][0]
    spec = GUESTS[guest_id]
    raw = _read_regular(Path(capture_path), MAX_RECEIPT_BYTES, "inventory capture")
    try:
        text = raw.decode("ascii")
    except UnicodeDecodeError as exc:
        raise ValueError("inventory capture must be plain ASCII text") from exc

    lines = text.splitlines()
    if len(lines) < 5:
        raise ValueError(
            "incomplete inventory capture; expected NT PCI registry, OS, ARCH, PCI IDs, "
            "and Enumeration complete"
        )
    if lines[0] != "NT PCI registry":
        raise ValueError("inventory capture missing 'NT PCI registry' header")
    os_match = OS_LINE_RE.fullmatch(lines[1])
    if not os_match:
        raise ValueError(
            "inventory capture missing valid OS version evidence line "
            "(rebuild/rerun GXPBUS.EXE for OS/ARCH evidence)"
        )
    arch_match = ARCH_LINE_RE.fullmatch(lines[2])
    if not arch_match:
        raise ValueError("inventory capture missing valid ARCH/WOW64 evidence line")
    if lines[-1] != "Enumeration complete":
        raise ValueError("inventory capture did not finish with 'Enumeration complete'")

    pci_lines = lines[3:-1]
    if not pci_lines:
        raise ValueError("inventory capture contains no PCI IDs")
    pci_ids = []
    for entry in pci_lines:
        if not PCI_ID_RE.fullmatch(entry):
            raise ValueError(f"malformed PCI ID line in inventory capture: {entry!r}")
        pci_ids.append(entry.upper())

    major, minor, build, sp_major, sp_minor = (int(os_match.group(i)) for i in range(1, 6))
    prod = os_match.group(6)
    native_arch, proc_arch, wow64_raw = arch_match.groups()

    if native_arch not in ("x86", "amd64") or wow64_raw not in ("0", "1"):
        raise ValueError(
            f"unresolved architecture/WOW64 evidence in capture "
            f"(native={native_arch}, proc={proc_arch}, wow64={wow64_raw})"
        )
    wow64 = wow64_raw == "1"

    if proc_arch == "amd64":
        if native_arch != "amd64" or wow64:
            raise ValueError(
                f"inconsistent amd64 process evidence "
                f"(native={native_arch}, proc={proc_arch}, wow64={wow64_raw})"
            )
        execution_mode = "native-amd64"
    elif native_arch == "x86":
        if wow64:
            raise ValueError(
                "inconsistent WOW64 evidence: native=x86 cannot report wow64=1"
            )
        execution_mode = "native-x86"
    else:
        if not wow64:
            raise ValueError(
                "inconsistent WOW64 evidence: x86 probe on amd64 must report wow64=1"
            )
        execution_mode = "wow64-x86"

    if native_arch != spec["arch"]:
        raise ValueError(
            f"architecture mismatch: refusing {native_arch} capture "
            f"(proc={proc_arch}, wow64={wow64_raw}) as {guest_id} ({spec['arch']})"
        )
    if execution_mode not in spec["allowed_probe_modes"]:
        raise ValueError(f"probe execution mode {execution_mode} not permitted for {guest_id}")
    if (major, minor) != (spec["major"], spec["minor"]):
        raise ValueError(
            f"OS version mismatch: capture reports NT {major}.{minor}, "
            f"expected NT {spec['major']}.{spec['minor']} for {guest_id}"
        )
    if build != spec["build"]:
        raise ValueError(
            f"OS build mismatch: capture reports build {build}, "
            f"expected {spec['build']} for {guest_id}"
        )
    if (sp_major, sp_minor) != (spec["service_pack"], spec["service_pack_minor"]):
        raise ValueError(
            f"service pack mismatch: capture reports SP {sp_major}.{sp_minor}, "
            f"expected SP {spec['service_pack']}.{spec['service_pack_minor']} for {guest_id}"
        )
    if prod.lower() != spec["product_type"]:
        raise ValueError(
            f"product type mismatch: capture reports {prod}, "
            f"expected {spec['product_type'].upper()} for {guest_id}"
        )

    if receipt is not None and "inventory_probe" in receipt:
        probe = receipt["inventory_probe"]
        if (probe["arch"] != proc_arch
                or probe["execution_modes"].get(guest_id) != execution_mode):
            raise ValueError(
                f"inventory capture probe mode ({execution_mode}) disagrees with "
                f"receipt inventory_probe ({probe['execution_modes'].get(guest_id)})"
            )

    return {
        "sha256": sha256(raw).hexdigest(),
        "guest": guest_id,
        "os_version": f"{major}.{minor}",
        "build": build,
        "service_pack": f"{sp_major}.{sp_minor}",
        "product_type": prod.lower(),
        "native_arch": native_arch,
        "process_arch": proc_arch,
        "wow64": wow64,
        "execution_mode": execution_mode,
        "pci_id_count": len(pci_ids),
        "unique_pci_id_count": len(set(pci_ids)),
        "proves_live_identity": False,
        "admits_hardware": False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    selection_args(parser)
    parser.add_argument(
        "--require-live-identity",
        action="store_true",
        help="fail unless live identity was verified separately via live chip/board pair or live ADT",
    )
    parser.add_argument(
        "--require",
        choices=BACKENDS,
        default=None,
        help="require an explicitly admitted hardware backend for a single NT 5 guest edition",
    )
    parser.add_argument(
        "--check-receipt",
        type=Path,
        default=None,
        help="verify a saved TARGET.JSN receipt against the current board and guest selection",
    )
    parser.add_argument(
        "--check-inventory",
        type=Path,
        default=None,
        help="verify a captured GXPBUS PCIBUS.TXT log against the selected NT 5 guest OS/arch",
    )
    parser.add_argument(
        "--list",
        action="store_true",
        help="print the validated ADT catalog as JSON",
    )
    args = parser.parse_args()
    try:
        if args.list:
            if any((
                args.target is not None,
                args.adt is not None,
                args.chip_id is not None,
                args.board_id is not None,
                args.guest is not None,
                args.require_live_identity,
                args.require is not None,
                args.check_receipt is not None,
                args.check_inventory is not None,
            )):
                raise ValueError("--list cannot be combined with selection or admission flags")
            output = load_catalog(targets_dir=args.targets_dir)
        else:
            device = resolve(args)
            if args.require_live_identity:
                require_live_identity(device)
            if args.require is not None:
                require_backend(device, args.require, targets_dir=args.targets_dir)
            receipt = None
            if args.check_receipt is not None:
                receipt = verify_receipt(
                    args.check_receipt, device, require_live=args.require_live_identity
                )
            if args.check_inventory is not None:
                device["inventory_capture"] = verify_inventory_capture(
                    args.check_inventory,
                    device,
                    require_live=args.require_live_identity,
                    receipt=receipt,
                )
            output = device
        print(json.dumps(output, indent=2, sort_keys=True))
    except ValueError as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
