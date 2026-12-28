"""Export the J516c RAM-only build inputs from a pinned public Mu commit."""
import argparse
from hashlib import sha256
import io
import json
import os
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile

from backend import backend_args

HERE = Path(__file__).resolve().parent
PIN = "b74d4ae8663e7285572f005f0f6b9e4f8d8c3594"
PKG = Path("Silicon/Apple/AppleSiliconPkg")
CSM = PKG / "Application/AuroraCsm"
INPUTS = (CSM, PKG / "Application/AuroraBios/AuroraMtpInput.c",
          PKG / "Library/DeviceBootManagerLib/DeviceBootManagerLib.c")


def rom(csm, kind, source, scratch):
    """Replace just the ROM array. The patch contains assembly and symbol offsets."""
    binary = scratch / (kind + ".bin")
    subprocess.run(["nasm", "-f", "bin", "-o", binary, csm / "roms" / source], check=True)
    image = binary.read_bytes()
    if len(image) != 8192 or sum(image) % 256:
        raise ValueError(f"{kind} ROM length or checksum mismatch")
    if kind == "Vga" and image[0xeef:0xef7] != bytes.fromhex("00ffffffffffff00"):
        raise ValueError("unexpected VGA EDID location")
    header = csm / f"AuroraCsm{kind}Rom.h"
    text = header.read_text()
    begin = text.index("{", text.index(f"gAuroraCsm{kind}Rom[")) + 1
    end = text.index("};", begin)
    byte = re.compile(r"0x[0-9a-fA-F]{2}\b")
    if len(byte.findall(text, begin, end)) != len(image):
        raise ValueError(f"{kind} ROM initializer size mismatch")
    values = iter(image)
    array = byte.sub(lambda _: f"0x{next(values):02X}", text[begin:end])
    header.write_text(text[:begin] + array + text[end:])


def export(mu, out, target):
    if out.exists() or out.is_symlink() or any(out.is_relative_to(d)
                                               for d in (mu, HERE.parent)):
        raise ValueError("select a new private directory outside both repositories")
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        scratch = Path(tmp)
        tree = scratch / "mu"
        tree.mkdir(mode=0o700)
        data = subprocess.check_output(["git", "-C", mu, "archive", "--format=tar",
                                        PIN, *INPUTS])
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            if any(not (item.isfile() or item.isdir()) for item in archive):
                raise ValueError("unexpected link or special file in Mu sources")
            archive.extractall(tree, filter="data")
        patch = HERE / "volatile.patch"
        subprocess.run(["git", "apply", "--whitespace=error", patch], cwd=tree, check=True)
        rom(tree / CSM, "Bios", "csm_bios.asm", scratch)
        rom(tree / CSM, "Vga", "csm_vgabios.asm", scratch)
        files = {str(p.relative_to(tree)): sha256(p.read_bytes()).hexdigest()
                 for p in sorted(tree.rglob("*")) if p.is_file()}
        record = dict(target=target, mu=PIN, csm=str(CSM), files=files,
                      patch=sha256(patch.read_bytes()).hexdigest())
        (tree / "source.json").write_text(json.dumps(record, indent=2) + "\n")
        tree.rename(out)


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mu", type=Path)
    parser.add_argument("out", type=Path)
    args = backend_args(parser, "desktop", "j516c")
    export(args.mu.resolve(), args.out.resolve(), args.target)
    print(args.out / CSM)
