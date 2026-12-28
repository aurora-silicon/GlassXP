# SPDX-License-Identifier: MIT
"""Regenerate or verify targets/adt.json from pinned adt-collection and Glass commits."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import tarfile

from devices import CATALOG_NAME, TARGETS, load_catalog

# Only allowlisted direct /arm-io child names and basic identity fields leave the collection.
NODES = {
    "aic", "dcp", "dart-dcp", "dart-disp0", "gfx-asc", "mtp", "sgx", "smc",
    "usb-drd0", "usb-drd1", "usb-drd2", "usb-drd3",
}
PATH_RE = re.compile(r"(live|extracted)/(\d+(?:\.\d+)+)/(t[0-9a-f]{4})-([jkt]\d+[a-z]*)\.txt")
REDACTED_RE = re.compile(r"zeroes\(0x[0-9a-f]+\)")
MODEL_RE = re.compile(r"(?:Mac(?:Book(?:Pro|Air)?|mini|Pro)?|iMac(?:Pro)?)\d+,\d+")
SHA1_RE = re.compile(r"[0-9a-f]{40}")


def subtree(text, name):
    marker = "\n    " + name + " {\n"
    if text.count(marker) != 1:
        raise ValueError(f"missing or duplicate /{name}")
    return text.split(marker, 1)[1].split("\n    }", 1)[0]


def field(text, indent, name):
    values = re.findall("^" + " " * indent + name + " = (.+)$", text, re.M)
    if len(values) != 1:
        raise ValueError(f"missing or duplicate {name}")
    return values[0]


def ingest(boards, path, data):
    match = PATH_RE.fullmatch(path)
    if not match:
        raise ValueError(f"unexpected tree path {path}")
    kind, release, soc, name = match.groups()
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise ValueError(f"{path}: expected UTF-8 text tree") from exc
    if not text.startswith("device-tree {\n"):
        raise ValueError(f"{path}: expected a public text tree")
    target = field(text, 4, "target-type")
    model = field(text, 4, "model")
    if target.lower() != name and not REDACTED_RE.fullmatch(target):
        raise ValueError(f"{path}: conflicting target")
    if REDACTED_RE.fullmatch(model):
        model = None
    elif not MODEL_RE.fullmatch(model):
        raise ValueError(f"{path}: unrecognized model format")
    row = boards.setdefault(
        name,
        {"soc": soc, "model": model, "board_id": None, "live": {}, "extracted": {}},
    )
    if (row["soc"], row["model"]) != (soc, model) or release in row[kind]:
        raise ValueError(f"{path}: inconsistent or repeated identity")
    row[kind][release] = sha256(data).hexdigest()
    # Extracted restore images have placeholder /chosen fields; only live trees carry board-id.
    if kind == "live":
        chosen = subtree(text, "chosen")
        chip = int(field(chosen, 8, "chip-id"))
        board = int(field(chosen, 8, "board-id"))
        if (chip != int(soc[1:], 16) or not 0 <= board <= 0xffffffff
                or row["board_id"] not in (None, board)
                or target.lower() != name or not model):
            raise ValueError(f"{path}: conflicting live identity")
        row["board_id"] = board
        nodes = set(re.findall(r"^        ([a-z0-9-]+) \{$", subtree(text, "arm-io"), re.M)) & NODES
        row["live_nodes"] = sorted(nodes.intersection(row.get("live_nodes", nodes)))


def generate(repo, revision):
    if not SHA1_RE.fullmatch(revision):
        raise ValueError("expected a full 40-hex commit ID")
    boards = {}
    cmd = ["git", "-C", str(repo), "archive", "--format=tar", revision, "live", "extracted"]
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
        try:
            with tarfile.open(fileobj=proc.stdout, mode="r|") as archive:
                for entry in archive:
                    if entry.isdir():
                        continue
                    if not entry.isfile() or entry.size > 16 << 20:
                        raise ValueError(f"unexpected archive entry {entry.name}")
                    ingest(boards, entry.name, archive.extractfile(entry).read())
        except tarfile.TarError as exc:
            proc.kill()
            proc.wait()
            raise ValueError("cannot read the pinned adt-collection revision") from exc
        stderr = proc.stderr.read().decode("utf-8", "replace").strip()
        if proc.wait():
            raise ValueError(stderr or "cannot read the pinned adt-collection revision")
    return {"revision": revision, "targets": boards}


def add_glass_profiles(result, glass, revision):
    """Import routing hints only; Windows 11 driver lists and status do not transfer to NT 5."""
    if not SHA1_RE.fullmatch(revision):
        raise ValueError("expected a full 40-hex Glass commit ID")
    try:
        raw = subprocess.check_output(
            ["git", "-C", str(glass), "show", revision + ":tools/profiles/skus.json"],
            stderr=subprocess.PIPE,
        )
    except subprocess.CalledProcessError as exc:
        raise ValueError("cannot read tools/profiles/skus.json at pinned Glass revision") from exc
    profiles = json.loads(raw)
    if profiles.get("schema_version") != 1:
        raise ValueError("unsupported Glass profile schema")
    result["glass_revision"] = revision
    rows = result["targets"]
    for sku in profiles["skus"]:
        name = sku["sku"]
        if name not in rows:
            raise ValueError(f"{name}: missing public ADT, review the Glass update")
        row = rows[name]
        if "glass_family" in row:
            raise ValueError(f"{name}: repeated Glass profile")
        row["glass_family"] = sku["family"]
        row["form_factor"] = sku["form_factor"]
        # Keep both fields on silicon-family conflict without emitting unverified aliases.
        if row["soc"] == sku["family"]:
            row["aliases"] = sorted(sku.get("aliases", []))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("collection", type=Path, help="local git clone of adt-collection")
    parser.add_argument("glass", type=Path, help="local git clone of Glass")
    parser.add_argument("--update", metavar="FULL_SHA", help="update catalog to this adt-collection SHA")
    parser.add_argument("--glass-revision", metavar="FULL_SHA", help="use together with --update")
    parser.add_argument("--targets-dir", type=Path, default=TARGETS, help=argparse.SUPPRESS)
    args = parser.parse_args()
    try:
        if bool(args.update) != bool(args.glass_revision):
            raise ValueError("pin both --update and --glass-revision together")
        catalog_path = args.targets_dir / CATALOG_NAME
        pins = {} if args.update else json.loads(catalog_path.read_bytes())
        rev = args.update or pins["revision"]
        glass_rev = args.glass_revision or pins["glass_revision"]
        result = generate(args.collection, rev)
        add_glass_profiles(result, args.glass, glass_rev)
        load_catalog(result, targets_dir=args.targets_dir, check_profiles=not args.update)
        encoded = (json.dumps(result, indent=2, sort_keys=True) + "\n").encode("ascii")
        if args.update:
            catalog_path.parent.mkdir(parents=True, exist_ok=True)
            catalog_path.write_bytes(encoded)
            load_catalog(targets_dir=args.targets_dir)
        elif catalog_path.read_bytes() != encoded:
            raise ValueError("ADT catalog differs from the pinned collection")
        rows = result["targets"]
        summary = {
            "revision": rev,
            "glass_revision": glass_rev,
            "targets": len(rows),
            "live": sum(len(t["live"]) for t in rows.values()),
            "extracted": sum(len(t["extracted"]) for t in rows.values()),
            "sha256": sha256(encoded).hexdigest(),
        }
        print(json.dumps(summary, indent=2, sort_keys=True))
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
