#!/usr/bin/env python3
"""Single-guest DHCP and ping peer on a local QEMU Unix stream. No uplink."""

import argparse
from collections import Counter
import json
import os
from pathlib import Path
import socket
import struct
import time

# RFC 5737 TEST-NET-1. No interface on the host is configured or accessed.
SERVER = bytes.fromhex("c0000201")
CLIENT = bytes.fromhex("c0000214")
MAC = bytes.fromhex("020000000001")
BROADCAST = b"\xff" * 6
COOKIE = b"\x63\x82\x53\x63"


def checksum(packet):
    packet += b"\0" * (len(packet) % 2)
    n = sum(struct.unpack("!%dH" % (len(packet) // 2), packet))
    while n > 65535:
        n = (n >> 16) + (n & 65535)
    return n ^ 65535


def ipv4(to, proto, dst, payload):
    header = b"\x45\0" + struct.pack("!HHHBBH", 20 + len(payload), 1, 0, 64, proto, 0)
    header += SERVER + dst
    return (
        to
        + MAC
        + b"\x08\0"
        + header[:10]
        + struct.pack("!H", checksum(header))
        + header[12:]
        + payload
    )


def message_type(options):
    while options and options[0] != 255:
        if options[0] == 0:
            options = options[1:]
            continue
        if len(options) < 2 or len(options) < 2 + options[1]:
            return None
        if options[:2] == b"\x35\x01":
            return options[2]
        options = options[2 + options[1] :]
    return None


def reply(p):
    src = p[6:12]
    if p[12:22] == bytes.fromhex("08060001080006040001") and p[38:42] == SERVER:
        return "arp", src + MAC + p[12:20] + b"\0\2" + MAC + SERVER + src + p[28:32]
    if len(p) < 42 or p[12:15] != b"\x08\0\x45" or checksum(p[14:34]):
        return None
    length = int.from_bytes(p[16:18], "big")
    if (
        length < 28
        or length > len(p) - 14
        or (int.from_bytes(p[20:22], "big") & 0x3FFF)
    ):
        return None
    payload = p[34 : 14 + length]
    if (
        p[23] == 1
        and p[26:34] == CLIENT + SERVER
        and payload[:2] == b"\x08\0"
        and checksum(payload) == 0
    ):
        echo = bytes(4) + payload[4:]
        return "echo", ipv4(
            src, 1, CLIENT, bytes(2) + struct.pack("!H", checksum(echo)) + echo[4:]
        )
    if p[23] != 17 or payload[:4] != struct.pack("!HH", 68, 67):
        return None
    b = payload[8:]
    if b[:3] != b"\1\1\6" or b[28:34] != src or b[236:240] != COOKIE:
        return None
    kind = message_type(b[240:])
    if kind not in (1, 3):
        return None
    msg = 2 if kind == 1 else 5
    bootp = b"\2" + b[1:10] + b"\x80\0" + bytes(4) + CLIENT + SERVER + bytes(4)
    bootp += b[28:44] + bytes(192) + COOKIE
    options = (
        bytes([53, 1, msg, 54, 4]) + SERVER + bytes([51, 4]) + struct.pack("!I", 3600)
    )
    options += bytes([1, 4, 255, 255, 255, 0, 3, 4]) + SERVER + b"\xff"
    out = (bootp + options).ljust(300, b"\0")
    udp = struct.pack("!4H", 67, 68, len(out) + 8, 0) + out
    return ("offer" if kind == 1 else "ack"), ipv4(BROADCAST, 17, bytes([255]) * 4, udp)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("socket", type=Path)
    parser.add_argument("receipt", type=Path)
    args = parser.parse_args()
    os.umask(0o077)
    count = Counter()
    deadline = time.monotonic() + 900
    with args.receipt.open("x") as report, socket.socket(
        socket.AF_UNIX, socket.SOCK_STREAM
    ) as link:
        link.connect(str(args.socket))
        with link.makefile("rb") as stream:
            while time.monotonic() < deadline:
                link.settimeout(max(1, deadline - time.monotonic()))
                header = stream.read(4)
                if not header:
                    break
                (size,) = struct.unpack("!I", header)
                if not 14 <= size <= 2000:
                    raise ValueError("invalid Ethernet length")
                packet = stream.read(size)
                if len(packet) != size:
                    raise ValueError("truncated Ethernet frame")
                result = reply(packet)
                if result:
                    event, frame = result
                    frame = frame.ljust(60, b"\0")
                    link.sendall(struct.pack("!I", len(frame)) + frame)
                    count[event] += 1
                    print(event, flush=True)
        json.dump(dict(count), report, sort_keys=True)
        report.write("\n")
    if not count["ack"] or count["echo"] < 2:
        raise SystemExit("incomplete DHCP or echo exchange")


if __name__ == "__main__":
    main()
