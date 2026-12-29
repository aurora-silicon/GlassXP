"""Export and authenticate Mu's opt-in desktop profile before loading any tools."""
import argparse
from hashlib import sha256
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

HERE = Path(__file__).resolve().parent
PIN = "f7f88f02b73211e4451894990981be99b3d84dab"
RECEIPTS = {
    "nt5": "4d28da826944a15b6714d19ab1695a77e162c2e44882215bb8471540cc5fcd48"
}
PKG = Path("Silicon/Apple/AppleSiliconPkg")
CSM = PKG / "Application/AuroraCsm"
TOOLS = Path("Tools/LegacyCsm")
INPUTS = (CSM, PKG / "Application/AuroraBios/AuroraMtpInput.c",
          PKG / "Library/DeviceBootManagerLib/DeviceBootManagerLib.c", TOOLS)


def verify(source, guest):
    # An editable source.json by itself cannot authenticate executable helpers.
    raw = (source / "source.json").read_bytes()
    if sha256(raw).hexdigest() != RECEIPTS[guest]:
        raise ValueError("unexpected Mu export, guest or revision")
    info = json.loads(raw)
    if (info["schema"], info["mu"], info["target"], info["guest"]) != (1, PIN, "j516c", guest):
        raise ValueError("wrong firmware profile")
    files = {}
    for entry in sorted(source.rglob("*")):
        if entry.is_symlink() or not (entry.is_file() or entry.is_dir()):
            raise ValueError("unexpected link or special file in Mu export")
        if entry.is_file() and entry != source / "source.json":
            files[str(entry.relative_to(source))] = sha256(entry.read_bytes()).hexdigest()
    if files != info["files"]:
        raise ValueError("modified Mu export")
    return info


def export(mu, out, guest):
    if out.exists() or out.is_symlink() or any(out.is_relative_to(d)
                                               for d in (mu, HERE.parent)):
        raise ValueError("select a new private directory outside both repositories")
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        tree = Path(tmp) / "mu"
        tree.mkdir(mode=0o700)
        data = subprocess.check_output(["git", "--no-replace-objects", "-C", mu, "archive",
                                        "--format=tar", PIN, *INPUTS])
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            if any(not (item.isfile() or item.isdir()) for item in archive):
                raise ValueError("unexpected link or special file in Mu sources")
            archive.extractall(tree, filter="data")
        subprocess.run([sys.executable, "-B", tree / TOOLS / "export.py", PIN, "j516c", guest],
                       cwd=tree, check=True)
        verify(tree, guest)
        tree.rename(out)


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mu", type=Path)
    parser.add_argument("out", type=Path)
    from backend import backend_args
    args = backend_args(parser, "desktop", "j516c")
    export(args.mu.resolve(), args.out.resolve(), "nt5")
    print(args.out / CSM)
