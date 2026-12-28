"""Make a fresh bootable diagnostic image, never modify an existing file."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    out = parser.parse_args().output
    os.umask(0o077)
    out.mkdir(mode=0o700)
    binary = out / "check.bin"
    subprocess.run(["nasm", "-f", "bin", str(Path(__file__).with_suffix(".asm")),
                    "-o", str(binary)], check=True)
    data = binary.read_bytes()
    if len(data) != 1024 or data[510:512] != b"\x55\xaa":
        raise ValueError("unexpected diagnostic image")
    size = 3072 << 20
    with (out / "probe.hdd").open("xb") as hdd:
        hdd.write(data[:512])
        hdd.seek(size-512)
        hdd.write(data[512:])
    (out / "probe.hdd").chmod(0o400)
    receipt = {"size": size, "first_and_last_sha256": hashlib.sha256(data).hexdigest()}
    (out / "probe.json").write_text(json.dumps(receipt, indent=2) + "\n")

if __name__ == "__main__":
    main()
