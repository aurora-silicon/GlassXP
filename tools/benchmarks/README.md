# GlassXP Benchmark and Conformance Manifest Tools

Reproducible offline fetching and cryptographic verification for era-appropriate **Windows 2000 SP4 x86** and **Windows XP SP3 x86** conformance suites, graphics/CPU/memory/system/disk benchmarks, diagnostics, and DirectX 9.0c runtime prerequisites archived on `archive.org`.

> [!IMPORTANT]
> Keep all downloaded binaries, installers, SDKs, conformance ISOs, and verification receipts **outside Git** in a private (`0700`) directory. Never commit third-party archives, OS installation media, product keys, cracks, or local machine paths to this repository. Never execute downloaded installers on the build host; copy verified originals read-only into disposable offline guest disk images.

## Files

- [`manifest.json`](manifest.json) — Machine-readable inventory of verified Archive.org artifacts (size, MD5, SHA-1, SHA-256, details/download URLs, kind, category, license with source notes, Windows 2000 SP4 vs. Windows XP SP3 compatibility, and explicit blockers/metadata-only references).
- [`fetch_benchmarks.py`](fetch_benchmarks.py) — Python 3 standard-library-only fetcher and verifier (`summary`, `check-metadata`, `fetch`, `verify`).

## Failure modes to detect

Before relying on fetched test material or modifying the manifest, verify these failure classes:

1. **Corrupted, truncated, or drifted downloads** — `fetch` streams directly into a `.part` temporary file and rejects any artifact whose byte length, MD5, SHA-1, or SHA-256 differs from `manifest.json` before atomically moving it into place. `check-metadata` checks remote `archive.org/metadata/<item>` records against pinned sizes, MD5, and SHA-1.
2. **Budget overrun** — `fetch` and `verify` enforce the `3 GiB` (`3,221,225,472` bytes) total payload cap before writing files and during verification.
3. **Accidental Git pollution or lax permissions** — `fetch` refuses destination paths inside any Git repository by default, enforces `umask 077`, sets `0700` on created directories, and sets `0400` (read-only) on verified payload files.
4. **Archive corruption or unwanted contents (cracks/keys/serials)** — `verify` performs read-only structural checks (`zipfile.testzip()` on ZIPs, `xorriso` directory traversal on ISOs, MZ/OLE magic-header checks on EXEs/MSIs) and flags suspicious crack/keygen/serial filenames without executing any binary.
5. **Target OS / API mismatch** — Several XP SP3 tools drop Windows 2000 SP4 (for example, Application Verifier 4.0, PCMark05, CrystalDiskMark 3.0.3, FurMark 1.17, Unigine Sanctuary/Tropics, and DirectX June 2010 runtimes), while Windows 2000 SP4 ships with DirectX 7.0 and requires DirectX 9.0c runtimes before running D3D8/D3D9 tests. Use `--os-target win2000_sp4` or `--os-target winxp_sp3` to filter accurately.
6. **Conflating benchmarks with conformance** — Every entry declares `kind` (`conformance`, `benchmark`, `diagnostic`, or `prerequisite`). Running a benchmark does not establish WHQL, Direct3D, OpenGL, or Win32 API conformance.

## Usage

All commands run from the `GlassXP` repository root with Python 3 (no third-party packages required):

```sh
# Inspect manifest totals and category breakdown
python3 tools/benchmarks/fetch_benchmarks.py summary

# Check live Archive.org metadata against pinned hashes and sizes
python3 tools/benchmarks/fetch_benchmarks.py check-metadata

# Fetch into a private directory outside Git (optionally reusing verified local archives)
python3 tools/benchmarks/fetch_benchmarks.py fetch /path/to/private/benchmarks \
  --local-cache /path/to/existing/win9x-benchmarks \
  --write-receipts

# Filter by OS target or kind (example: Windows 2000 SP4 conformance suites only)
python3 tools/benchmarks/fetch_benchmarks.py summary --os-target win2000_sp4 --kind conformance

# Re-verify an already-fetched private directory and regenerate SHA256SUMS + VERIFICATION.json
python3 tools/benchmarks/fetch_benchmarks.py verify /path/to/private/benchmarks --write-receipts
```

To independently verify checksums inside the private storage directory without Python:

```sh
(cd /path/to/private/benchmarks && shasum -a 256 -c SHA256SUMS)
```

See [`../../docs/references.md`](../../docs/references.md) for the human-readable catalog, license verification, OS requirements, conformance vs. benchmark classification, and documented blockers.
