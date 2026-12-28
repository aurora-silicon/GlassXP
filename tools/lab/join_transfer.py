# SPDX-License-Identifier: MIT
"""Deliver an approved profile once, through an isolated Aura transfer."""
import subprocess

from aura.hv import xfer

PROFILE = "g9join.buf"
RADIO = "j516wifi.bin"
SIZE = 80


def supply(helper, target):
    """Use an anonymous pipe. Refuse partial results and never format the data."""
    with subprocess.Popen([helper, "boot-pipe"], stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as proc:
        try:
            if proc.wait(timeout=7) or proc.stdout.readinto(target) != SIZE or proc.stdout.read(1):
                return False
            return target[:4] == b"G9W1" and target[-8:] == b"G9W1-END" and 1 <= target[4] <= 32
        finally:
            if proc.poll() is None:
                proc.kill()


def pinned_transfer(serve, helper):
    """Only one pre-OS read immediately after the verified radio transfer."""
    class BootTransfer(xfer.XferHostDevice):
        state = "radio"
        window = None

        def _dispatch(self, transport, cmd, tag, off, length, win_phys, win_size,
                      name_phys, foff=0):
            window = (win_phys, win_size)
            if self.state == "read":
                self.state = "closed"
                stream = self.streams.get(5)
                if (cmd == xfer.CMD_PREAD and tag == 5 and stream is not None and
                        stream.name == PROFILE and stream.size == SIZE and
                        window == self.window and not off and not foff and
                        length == SIZE and win_size >= SIZE and
                        isinstance(transport, xfer.ProxyTransport) and
                        not getattr(transport.iface, "debug", True)):
                    payload = bytearray(SIZE)
                    try:
                        if supply(helper, payload):
                            transport.writemem(win_phys, payload)
                            stream.bytes_served = SIZE
                            stream.record["served"] = SIZE
                            self.bytes_out += SIZE
                            return xfer.ST_OK, SIZE, None, PROFILE, SIZE
                    except Exception:
                        # Keep all data and transport exception details out of logs.
                        pass
                    finally:
                        payload[:] = bytes(SIZE)
            result = super()._dispatch(transport, cmd, tag, off, length, win_phys,
                                       win_size, name_phys, foff)
            status, count, _, name, _ = result
            if self.state == "open":
                self.state = "closed"
                if (cmd == xfer.CMD_OPEN_BLK and tag == 5 and status == xfer.ST_OK and
                        name == PROFILE and count == SIZE and window == self.window):
                    self.state = "read"
            elif self.state == "radio" and cmd == xfer.CMD_CLOSE and tag == 4:
                self.state = "closed"
                if (status == xfer.ST_OK and name == RADIO and self.serve_dir == serve and
                        count == (serve / RADIO).stat().st_size and
                        all(record["direction"] == "blk-read" for record in self.records)):
                    self.window = window
                    self.state = "open"
            return result
    return BootTransfer
