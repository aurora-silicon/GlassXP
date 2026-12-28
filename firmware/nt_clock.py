#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Conservative fresh-overlay transform for NT Standard PC HAL PIT/IRQ0 timing.

Applies strictly to a fresh AuroraCsm overlay's ``AuroraCsmDevices.c`` so
Windows 2000 Pro SP4 and Windows XP Pro SP3 Standard PC HAL (8259A PIC + 8254
PIT Channel 0, uniprocessor, non-APIC) do not lose PIT/IRQ0 clock and QPC ticks
across long translated frames, synchronous GPU/VGA stalls, thermal sleeps, or
1-bit Master PIC IRR coalescing.

See ``nt_clock.md`` for root cause, pre-implementation failure modes,
assumptions and hardware verification instructions.
"""

from __future__ import annotations

from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
import tempfile

MARKER = "// GlassXP NT Standard PC HAL PIT/IRQ0 clock catch-up v1"
FORBIDDEN_SMC_TOKENS = ("Ftst", "F0Md", "F1Md", "F0Tg", "F1Tg", "smc_write")

MAX_BACKLOG_TICKS = 32
MAX_BACKLOG_MS = 500
MIN_PERIOD_US = 500
MIN_SPACING_US = 250
MAX_SPACING_US = 2000


class NtClockError(ValueError):
    """Fail-closed error raised when a fresh overlay cannot be transformed."""


def _fail(msg: str) -> None:
    raise NtClockError(msg)


def apply(overlay: Path) -> dict:
    """Apply conservative NT Standard PC HAL PIT/IRQ0 catch-up to a fresh overlay.

    Modifies only ``overlay / "AuroraCsmDevices.c"`` fail-closed and returns a
    JSON-serializable summary dictionary suitable for ``prepare.py`` manifests.
    """
    overlay = Path(overlay)
    if overlay.is_symlink() or not overlay.is_dir():
        _fail(f"overlay must be a non-symlink directory: {overlay.name}")

    devices = overlay / "AuroraCsmDevices.c"
    if devices.is_symlink() or not devices.is_file():
        _fail("missing regular AuroraCsmDevices.c in overlay")

    raw = devices.read_bytes()
    if b"\r" in raw:
        _fail("AuroraCsmDevices.c has unexpected CR/CRLF line endings")
    try:
        orig = raw.decode("utf-8")
    except UnicodeDecodeError as exc:
        _fail(f"AuroraCsmDevices.c is not valid UTF-8: {exc}")
    if MARKER in orig or "GXP_PIT0_MAX_BACKLOG_TICKS" in orig:
        _fail("AuroraCsmDevices.c already has the NT PIT/IRQ0 clock transform")

    before_sha = sha256(raw).hexdigest()

    # Apply to a private copy so a failed preimage or postcondition leaves
    # the caller's overlay intact. Keep the C delta readable and reviewable
    # without maintaining duplicate copies of the pinned Mu timer and PIC.
    patch = Path(__file__).resolve().with_suffix(".patch")
    with tempfile.TemporaryDirectory() as work:
        candidate = Path(work) / devices.name
        candidate.write_bytes(raw)
        result = subprocess.run(["git", "apply", "--whitespace=error", str(patch)],
                                cwd=work, capture_output=True)
        if result.returncode:
            _fail("NT clock patch does not match the pinned Mu timer and PIC")
        text = candidate.read_text(encoding="utf-8")

    if text.count("{") - text.count("}") != orig.count("{") - orig.count("}"):
        _fail("internal check failed: brace balance changed in AuroraCsmDevices.c")
    if text.count("(") - text.count(")") != orig.count("(") - orig.count(")"):
        _fail("internal check failed: parenthesis balance changed in AuroraCsmDevices.c")
    if text.count(MARKER) != 1:
        _fail("internal check failed: transform marker count mismatch")
    if text.count("Pit0ClockReset (M, NowNs);") != 4:
        _fail("internal check failed: unexpected Pit0ClockReset call count")
    for token in FORBIDDEN_SMC_TOKENS:
        if token in text and token not in orig:
            _fail(f"safety check failed: forbidden SMC token {token!r} introduced")

    out_bytes = text.encode("utf-8")
    devices.write_bytes(out_bytes)
    after_sha = sha256(out_bytes).hexdigest()
    return {
        "version": 1,
        "target_file": "AuroraCsmDevices.c",
        "max_backlog_ticks": MAX_BACKLOG_TICKS,
        "max_backlog_ms": MAX_BACKLOG_MS,
        "min_period_us": MIN_PERIOD_US,
        "min_spacing_us": MIN_SPACING_US,
        "max_spacing_us": MAX_SPACING_US,
        "sha256_before": before_sha,
        "sha256_after": after_sha,
    }


def main(argv: list[str] | None = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if len(args) != 1:
        print("usage: nt_clock.py <fresh-overlay-dir>", file=sys.stderr)
        return 2
    try:
        meta = apply(Path(args[0]))
    except NtClockError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(meta, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
