# Device catalog, selection, and NT 5 inventory

GlassXP tracks three NT 5 workstation targets as separate verification and admission lanes:

- **Primary**: **Windows 2000 Professional SP4 (x86)** — `win2k-sp4-x86` (`NT 5.0.2195`, SP4, workstation)
- **Preferred XP**: **Windows XP Professional x64 Edition SP2 (amd64)** — `winxp-sp2-amd64` (`NT 5.2.3790`, SP2, workstation)
- **Regression XP**: **Windows XP Professional SP3 (x86)** — `winxp-sp3-x86` (`NT 5.1.2600`, SP3, workstation)

ARM64 firmware owns Apple Silicon controllers; guest Windows only sees the virtual PC devices presented by AuroraCsm. A guest PCI ID cannot identify the Mac or authorize access to physical hardware.

**Every board in this catalog—including J516c—is currently `inventory-only` across all three NT 5 guests (x86 and amd64).** Inclusion in [targets/adt.json](../targets/adt.json) or a bring-up profile in [targets/j516c/target.json](../targets/j516c/target.json) never implies hardware support, x64 qualification, or driver admission. Unknown boards default to `inventory-only` rather than falling back to J516c.

## Tool layout

The catalog and inventory CLI lives under `tools/devices/`:

- [tools/devices/devices.py](../tools/devices/devices.py) — offline catalog validator, board/guest selector, separate live-identity gate, hardware-admission gate, receipt checker (`--check-receipt`), and `GXPBUS` capture validator (`--check-inventory`). Named `devices.py` (never `select.py`) so it does not shadow Python's standard-library `select` module or break `subprocess` and test discovery.
- [tools/devices/inventory.py](../tools/devices/inventory.py) — standalone, deterministic packager for read-only guest inventory ZIPs (`build/GlassXP-<target>[-<guest>][-native]-inventory.zip`). Packages `build/GXPBUS.EXE` (x86 PE32, native on x86 guests and WOW64 on `winxp-sp2-amd64`) or an explicitly supplied amd64 PE32+ probe (`GXPBUS64.EXE`, accepted only for `--guest winxp-sp2-amd64`). Kept strictly independent from baseline and graphics lab packaging.
- [tools/devices/import_adts.py](../tools/devices/import_adts.py) — Git-object importer and verifier for [targets/adt.json](../targets/adt.json) from pinned `adt-collection` and `Glass` commits.
- [tools/devices/verify.py](../tools/devices/verify.py) — repeatable end-to-end verification harness (offline and full upstream provenance modes, including malformed cases and x86-as-x64 refusal checks).

## NT 5 guest profile names

Each NT 5 edition and architecture is named explicitly and must be tested, captured, and admitted separately. `tools/devices/devices.py` normalizes aliases to canonical IDs in JSON output and receipts:

| Canonical profile (`--guest`) | Role | Accepted aliases | Guest OS | NT version / build | Arch | Inventory probe modes |
| --- | --- | --- | --- | --- | --- | --- |
| `win2k-sp4-x86` | `primary` | `win2000`, `win2k` | Windows 2000 Professional SP4 | NT 5.0 (build 2195, SP4, workstation) | `x86` | `native-x86` (`GXPBUS.EXE`) |
| `winxp-sp2-amd64` | `preferred-xp` | `winxp`, `winxp-x64`, `winxp-amd64` | Windows XP Professional x64 Edition SP2 | NT 5.2 (build 3790, SP2, workstation) | `amd64` | `wow64-x86` (`GXPBUS.EXE`), `native-amd64` (`GXPBUS64.EXE`) |
| `winxp-sp3-x86` | `regression-xp` | `winxp-x86` | Windows XP Professional SP3 | NT 5.1 (build 2600, SP3, workstation) | `x86` | `native-x86` (`GXPBUS.EXE`) |
| `shared` *(default when omitted)* | — | — | All three NT 5 targets above | NT 5.0 / 5.2 / 5.1 | `x86` + `amd64` (WOW64) | Shared read-only `GXPBUS.EXE` inventory archives only; refused for hardware admission and `--check-inventory` |

Any other guest profile (`win98se`, `winme`, `winxp-sp2-x86`, `winxp-sp1-amd64`, `win2k3-x64`, `win2003`, `winvista`, `win7`, etc.) is rejected. Windows Server 2003 (`NT 5.2.3790` server/domain-controller) is rejected both as a `--guest` name and in `--check-inventory` capture validation.

## Select a board and enforce live identity separately

The checked-in index [targets/adt.json](../targets/adt.json) works offline. Board names and aliases are case-insensitive; CLI flags (`--target`, `--guest`) take precedence over `GLASSXP_TARGET` and `GLASSXP_GUEST`.

```sh
# Cataloged target lookup (inventory-only; does NOT prove live hardware identity)
python3 -B tools/devices/devices.py --list
python3 -B tools/devices/devices.py --target j516c
python3 -B tools/devices/devices.py --target mbp16-m3max --guest win2k-sp4-x86
python3 -B tools/devices/devices.py --target j516c --guest winxp-sp2-amd64
python3 -B tools/devices/devices.py --target j813 --guest winxp-sp3-x86

# Unknown or omitted boards default to inventory-only (never falling back to j516c)
python3 -B tools/devices/devices.py
python3 -B tools/devices/devices.py --target j999
python3 -B tools/devices/devices.py --chip-id 0x6031 --board-id 0x0

# Separate live identity check (requires live --chip-id + --board-id OR a pinned live --adt)
python3 -B tools/devices/devices.py --chip-id 0x6031 --board-id 0x46 --require-live-identity
python3 -B tools/devices/devices.py --adt "$ADT/live/27.2/t6031-j516c.txt" --require-live-identity
```

Policy rules enforced by `devices.py`:

1. **Default inventory-only for unknown boards**: omitting `--target`, passing `--target unknown`, passing an uncataloged valid board slug (such as `j999`), or supplying an uncataloged live `(chip-id, board-id)` pair resolves to `cataloged: false`, `profile: "inventory-only"`, `soc: null`, `board_id: null`, and `admitted_backends: []`. Uncataloged numeric pairs are preserved separately under `observed_chip_id` and `observed_board_id` so downstream code never confuses them with verified catalog entries.
2. **Live identity enforced separately**: `--require-live-identity` fails closed unless the board is cataloged with a live ADT, the input is **not** a restore-image (`extracted`) ADT, and the caller supplied actual live identity (`--chip-id` + `--board-id` or a pinned `live` `--adt`). Passing only `--target j516c` (or passing `--check-inventory`) fails `--require-live-identity`. Even when host-side live identity succeeds, every receipt records `runtime_check_required: true` and `guest_pci_cannot_prove_identity: true`: ARM64 firmware must still verify live `/chosen/chip-id`, `/chosen/board-id`, and controller nodes at boot.
3. **No implicit hardware admission**: `--require <backend>` (`audio`, `baseline`, `display`, `graphics`, `input`, `network`, `panel`, `radio`, `smc`, `storage`, `usb`) requires a single explicit `--guest` (`win2k-sp4-x86`, `winxp-sp2-amd64`, or `winxp-sp3-x86`), passes `--require-live-identity` first, rejects unresolved `soc`/`glass_family` conflicts, validates `targets/<board>/target.json` (including guest roles and rejecting `hardware-verified` without admitted backends), and requires an explicit code-side binding in `ADMITTED_BACKENDS` in `tools/devices/devices.py`. Because no NT 5 hardware backend (x86 or amd64) is qualified yet, `ADMITTED_BACKENDS` is empty and all hardware admissions fail closed.
4. **Receipt verification (`--check-receipt`)**: verifies a saved `TARGET.JSN` receipt against the current board selector, guest profile (`win2k-sp4-x86` vs `winxp-sp2-amd64` vs `winxp-sp3-x86` vs `shared`), `guest_details` (architecture, NT version, build, SP, product type, role), `guest_policy`, `inventory_probe` compatibility, admission policy, and (when combined with `--require-live-identity`) live identity evidence. Reusing an x86 or `shared` receipt for `winxp-sp2-amd64`, reusing an x64 receipt for an x86 target, or reusing a receipt across boards fails closed.
5. **Guest inventory capture validation (`--check-inventory`)**: validates a captured `PCIBUS.TXT` from [tools/gxpbus.c](../tools/gxpbus.c) against one explicit `--guest`. Enforces `NT PCI registry`, exact `OS major=... minor=... build=... sp=... prod=...`, consistent `ARCH native=... proc=... wow64=...`, valid `XXXX:YYYY` PCI IDs, and `Enumeration complete`. Rejects x86 captures submitted for `winxp-sp2-amd64` (and vice versa), rejects Windows Server 2003 (`prod=SERVER`/`DC`) and XP x64 SP1 as `winxp-sp2-amd64`, rejects compatibility-shimmed or inconsistent WOW64 lines, rejects legacy captures missing `OS`/`ARCH` lines, and cross-checks probe mode when combined with `--check-receipt`. Passing `--check-inventory` never proves live hardware identity (`proves_live_identity: false`) and never admits hardware (`admits_hardware: false`).

## Build a standalone read-only inventory archive

[tools/gxpbus.c](../tools/gxpbus.c) compiles under the existing `make build/GXPBUS.EXE` rule as a deterministic Windows 2000-compatible x86 PE32 console executable (`subsystem 5.0`, zero timestamp). Static imports use only Windows 2000 `KERNEL32.DLL` and `ADVAPI32.DLL` entry points, while dynamically resolving `GetNativeSystemInfo` and `IsWow64Process` via `GetModuleHandleA`/`GetProcAddress` at runtime so WOW64 execution on **Windows XP Professional x64 Edition SP2** reports true native `amd64`, `proc=x86`, `wow64=1`, and `OS major=5 minor=2 build=3790 sp=2.0 prod=WORKSTATION` (using `KEY_WOW64_64KEY` only when `wow64=1`). The same source also compiles cleanly as a native amd64 PE32+ console executable (`GXPBUS64.EXE`, `subsystem 5.2`) when explicitly built and passed to `inventory.py --guest winxp-sp2-amd64 --probe ...`.

`tools/devices/inventory.py` packages only the validated probe (`GXP/GXPBUS.EXE`, or `GXP/GXPBUS64.EXE` for an amd64-only native probe), a `TARGET.JSN` receipt (including `inventory_probe` metadata), guest instructions (`README.TXT`), and `SHA256.TXT` into a deterministic ZIP with atomic write and readback verification. It does not bundle drivers, kernel modules, or graphics libraries.

```sh
# Build the Win2k-compatible x86 PE32 probe (native on x86 guests, WOW64 on winxp-sp2-amd64)
make build/GXPBUS.EXE

# Shared NT 5 inventory (covers win2k-sp4-x86, winxp-sp2-amd64 via WOW64, and winxp-sp3-x86)
python3 -B tools/devices/inventory.py --target j516c
python3 -B tools/devices/inventory.py --target j813
python3 -B tools/devices/inventory.py --target j999
python3 -B tools/devices/inventory.py

# Edition-scoped inventory (separate archive and TARGET.JSN per NT 5 edition/architecture)
python3 -B tools/devices/inventory.py --target j516c --guest win2k-sp4-x86
python3 -B tools/devices/inventory.py --target j516c --guest winxp-sp2-amd64
python3 -B tools/devices/inventory.py --target j516c --guest winxp-sp3-x86

# Keep the native XP x64 probe separate from the WOW64 archive above.
make inventory-xp64 GLASSXP_TARGET=j516c

# Live-identity-gated inventory
python3 -B tools/devices/inventory.py --chip-id 0x6031 --board-id 0x46 --guest winxp-sp2-amd64 --require-live-identity

# Inspect the embedded receipt and checksum manifest
unzip -p build/GlassXP-j516c-winxp-sp2-amd64-inventory.zip TARGET.JSN
unzip -p build/GlassXP-j516c-winxp-sp2-amd64-inventory.zip SHA256.TXT
```

Inside an existing disposable guest matching `TARGET.JSN`, extract `GXP\` to `C:\` and run separately per edition and architecture:

```bat
C:\GXP\GXPBUS.EXE > C:\GXP\PCIBUS.TXT
TYPE C:\GXP\PCIBUS.TXT
```

Validate the captured `PCIBUS.TXT` on the host against its edition and receipt:

```sh
python3 -B tools/devices/devices.py --target j516c --guest winxp-sp2-amd64 \
  --check-receipt TARGET.JSN --check-inventory PCIBUS.TXT
```

Record the OS edition, build, service pack, CPU architecture, AuroraCsm firmware commit, guest RAM, and probe SHA-256 alongside `PCIBUS.TXT`. Inspect all reports locally for identifiers before sharing.

## ADT coverage and provenance

[targets/adt.json](../targets/adt.json) pins **34 live** and **209 restore-image (`extracted`)** public text ADTs (**243 trees total**) across **68 Apple Silicon targets** from [aurora-silicon/adt-collection](https://github.com/aurora-silicon/adt-collection/tree/95ab72681e49537014eccc4dcb8ae57774313e9b) (`95ab72681e49537014eccc4dcb8ae57774313e9b`), plus **60 SKU routing hints** (`glass_family`, `form_factor`, and **60 non-conflicting aliases**) from [aurora-silicon/Glass](https://github.com/aurora-silicon/Glass/blob/e9671ea3a5915aa8f95ff465dbcf0c067b2fc381/tools/profiles/skus.json) (`e9671ea3a5915aa8f95ff465dbcf0c067b2fc381`).

Only exact pinned file SHA-256 digests match `--adt`. Only allowlisted direct `/arm-io` node names present in every indexed live capture of a board are retained; addresses, raw trees, credentials, and private captures stay out of Git.

| SoC | Live ADT available (26 boards) | Restore-image evidence only (42 boards) |
| --- | --- | --- |
| t6000 | j316s | j314s |
| t6001 | — | j314c, j316c, j375c |
| t6002 | — | j375d |
| t6020 | j414s | j416s, j474s |
| t6021 | — | j414c, j416c, j475c |
| t6022 | — | j180d, j475d |
| t6030 | j514s, j516s | — |
| t6031 | j516c | j514c |
| t6032 | — | j575d |
| t6034 | — | j514m, j516m |
| t6040 | j614s, j616s, j773s | — |
| t6041 | j616c | j575c, j614c |
| t6050 | j714s, j716c, j873s, k114s, k116s | j714c, j716s, j775c, j775d, k114c, k116c |
| t8027 | — | j273, j273a, t485 |
| t8103 | j274, j313 | j293, j456, j457 |
| t8112 | j413, j473 | j415, j493 |
| t8122 | j615 | j433, j434, j504, j613 |
| t8132 | j713, j773g | j604, j623, j624, j715 |
| t8140 | j700 | — |
| t8142 | j813, j815 | j704 |
| t8152 | j804, j873g | j833ct |

Windows 11 driver lists and qualification status from Glass do not transfer to NT 5. For **j714c, j716c, and j775c**, Glass records `glass_family: "t6051"` while `adt-collection` records `soc: "t6050"`. The index keeps both fields, omits aliases for those three boards, and blocks hardware profiles and admission until reconciled. Restore images have placeholder `/chosen` fields, so boards without live captures keep `board_id: null`.

## Add a board or refresh pins

1. Review public redacted trees in `adt-collection` and SKU hints in `Glass`. Never commit private captures, raw ADT dumps, or calibration blobs.
2. Refresh `targets/adt.json` only from reviewed full 40-hex commit IDs (`import_adts.py` reads Git objects directly and ignores uncommitted local changes):
   ```sh
   python3 -B tools/devices/import_adts.py "$ADT" "$GLASS" \
     --update "$ADT_COMMIT" --glass-revision "$GLASS_COMMIT"
   ```
3. For a board already in the catalog, build the same discovery tools used on J516c. This example uses J514s, a board with a live ADT. Verify the board identity and the nodes relevant to the intended port first.

   ```sh
   make inventory inventory-xp64 GLASSXP_TARGET=j514s PYTHON=python3.12
   python3.12 -B tools/devices/profiles.py --new j514s --node aic --node smc --node dcp --node sgx
   python3.12 -B tools/devices/devices.py --target j514s --guest winxp-sp2-amd64
   ```

   The [profile tool](../tools/devices/profiles.py) creates a new `targets/<board>/target.json` with all three guest roles and no hardware permissions. It refuses existing files, absent nodes, aliases, restore-only boards and conflicting families. Rebuild the inventory ZIPs after adding the profile so their receipts record its presence. See [J813](../targets/j813/target.json) for a completed inventory example.
4. Keep common IOCTLs and request layouts in [the NT ABI](../include/gxp.h). Share driver implementations across all boards. Put measured quirks behind controller or capability checks. New controllers need their own resource and teardown checks. Never route an unknown panel, radio, GPU or thermal controller to a sibling by default.
5. For a reviewed volatile experiment, pair the board's optional `lab` map with an exact chip, board, model and backend entry in `LAB_BINDINGS` in [devices.py](../tools/devices/devices.py). Each [firmware implementation](../firmware/backend.py) checks its selected name and required nodes. J516c is the only implemented desktop path. Review its bound trackpad firmware, CPU topology, panel, cooling, DMA and GPU resources separately before extending that path.

   ```sh
   python3.12 -B tools/devices/profiles.py --update-header
   python3.12 -B tools/devices/profiles.py --check
   make verify PYTHON=python3.12
   ```

   Review the generated [NT board checks](../include/gxp_boards.h). All x86 and AMD64 builds use the same checked-in table. An inventory-only profile cannot change it. The live BIOS descriptor must still match the chip and board. No physical device is enabled just by generating a header.
6. Run Windows 2000 SP4, XP x64 SP2 and XP SP3 separately on disposable disks. Check boot, power, thermal release, input, display, graphics, network isolation and recovery. Record failures alongside the exact board, guest and build. Admit a hardware backend in `ADMITTED_BACKENDS` only for each verified `(board, backend, guest)` tuple.

## Reproducible E2E verification (including malformed cases)

Run the offline E2E suite after building both probes (no external repos or network required):

```sh
make build/GXPBUS.EXE build/x64/GXPBUS64.EXE
python3.12 -B tools/devices/verify.py > build/devices-offline.json
```

With local clones of `adt-collection` and `Glass` containing the pinned commits, run full upstream provenance verification across all 243 public trees and synthetic malformed importer repos:

```sh
python3 -B tools/devices/import_adts.py "$ADT" "$GLASS"
python3 -B tools/devices/verify.py "$ADT" "$GLASS" > build/devices.json
```

To reproduce individual fail-closed malformed and policy cases directly from the shell (each exits with status `2`):

```sh
# Malformed target selectors and numeric IDs
python3 -B tools/devices/devices.py --target "../j516c"
python3 -B tools/devices/devices.py --target=-j516c
python3 -B tools/devices/devices.py --chip-id 0x6031
python3 -B tools/devices/devices.py --chip-id 0x10000 --board-id 0x46

# Unsupported NT 5 guest editions (including Server 2003 and XP x64 SP1)
python3 -B tools/devices/devices.py --target j516c --guest win98se
python3 -B tools/devices/devices.py --target j516c --guest win2k3-x64
python3 -B tools/devices/devices.py --target j516c --guest winxp-sp1-amd64

# Live identity enforced separately (bare target name, unknown board, restore-image ADT)
python3 -B tools/devices/devices.py --target j516c --require-live-identity
python3 -B tools/devices/devices.py --target j999 --require-live-identity
python3 -B tools/devices/devices.py --chip-id 0x6031 --board-id 0x0 --require-live-identity

# No implicit hardware admission (even with live J516c identity + explicit NT 5 edition)
python3 -B tools/devices/devices.py --chip-id 0x6031 --board-id 0x46 --require graphics
python3 -B tools/devices/devices.py --chip-id 0x6031 --board-id 0x46 --guest win2k-sp4-x86 --require graphics
python3 -B tools/devices/devices.py --chip-id 0x6031 --board-id 0x46 --guest winxp-sp2-amd64 --require graphics
python3 -B tools/devices/devices.py --chip-id 0x6031 --board-id 0x46 --guest winxp-sp3-x86 --require baseline
```

## Host verification on 29 December 2026

Verified on macOS (`Darwin 27.2.0 arm64`) with Python 3.12.16, `i686-w64-mingw32-gcc` 16.2.0, and `x86_64-w64-mingw32-gcc` 16.2.0. The offline run covered 34 verification groups. The upstream run covered 39 groups and checked 209 extracted and 34 live trees.

| Artifact | SHA-256 |
| --- | --- |
| `targets/adt.json` | `2d1379ad6991c2d687d92509b4f6a2716d517b25290eea141b820663ea5dc28b` |
| `targets/j516c/target.json` | `c20dc351208b9c319bfc40601c3249aa0239746d999a3fa8f54e24245aba78cb` |
| `targets/j813/target.json` | `4f391c96f5e16c050a64e4a11760ec6caef6a777082b96494dfee0a38ea51d03` |
| `build/GXPBUS.EXE` | `c983031b9d9021945e4ae5be2051f1210adc500c1ff3ba04302c39fd9741de42` |
| `build/GlassXP-j516c-inventory.zip` | `2382ce94f6ea4ef792a88563a513678cb3c4b5eb72965cea0068353f1d2a88d0` |
| `build/GlassXP-j516c-winxp-sp2-amd64-inventory.zip` | `4b660fe574d6330350534ce5f6ac897a8c3f40c39b701b6cb4f93dd8e11b9670` |
| `build/GlassXP-j516c-winxp-sp2-amd64-native-inventory.zip` | `91db6e7af320473a6ac389fe1b7fe41984d849d80a9c07b40e8b89e6b4746ea3` |
| `build/devices-offline.json` (offline E2E) | `5085e797e0abca7558deaedb41024f27dd25a917899087512d310bdab0823cc9` |

The J313, J514s, J516c and J813 inventory archives contained byte-identical probes per architecture and distinct board receipts. A copied J516c lab binding on J813 was rejected. These checks ran on the build host. No other Mac was booted for this exercise.

Checks confirmed on host:
- `build/GXPBUS.EXE` is a deterministic PE32 (`i386`, `os 5.0`, `subsystem 5.0`, zero timestamp, valid checksum, zero `pe_audit` findings for `win2000` and `winxp`) that imports only Windows 2000-present `KERNEL32.DLL`/`ADVAPI32.DLL` functions and resolves `IsWow64Process` and `GetNativeSystemInfo` dynamically at runtime.
- `tools/gxpbus.c` also cross-compiled cleanly with `x86_64-w64-mingw32-gcc` (`PE32+`, `amd64`, `os 5.2`, `subsystem 5.2`, zero timestamp) and passed `inventory.py` + `--check-receipt` validation when scoped to `--guest winxp-sp2-amd64`.
- All 68 cataloged boards, 60 Glass aliases, and 26 live `(chip-id, board-id)` pairs resolved deterministically across the three-guest policy (`primary: win2k-sp4-x86`, `preferred_xp: winxp-sp2-amd64`, `regression_xp: winxp-sp3-x86`).
- Unset selectors, empty `GLASSXP_TARGET`, `--target unknown`, uncataloged slugs (`j999`), and uncataloged numeric pairs (`0x6031:0x0`) all defaulted to `inventory-only` and refused `--require-live-identity` and hardware admission across all three NT 5 guests.
- All 11 hardware backend gates failed closed on J516c across `win2k-sp4-x86`, `winxp-sp2-amd64`, and `winxp-sp3-x86`, even with verified live chip/board identity.
- All 34 offline E2E verification and fail-closed refusal groups passed: PE32/Win2k static import guard, native-amd64 probe scoping, cross-guest/x86-as-x64 receipt refusals, `--check-inventory` capture validation (rejecting x86 evidence as x64, x64 evidence as x86, Server 2003 as XP x64, XP x64 SP1, compatibility-shimmed captures, inconsistent WOW64 flags, legacy captures without OS/ARCH lines, receipt/capture probe mismatches, and confirming captures never satisfy `--require-live-identity`), malformed CLI/selector/probe inputs, and tampered `adt.json`/`target.json` fixtures (including blocking false `hardware-verified` guest status and swapped guest roles).

**Qualification boundary**: this verifies host-side catalog integrity, selection policy, deterministic inventory packaging, PE structure/imports, and fail-closed receipt and capture validation only. See the [J516c lab results](j516c.md) for individual experimental boots and workloads. Those runs do not grant backend admission through the catalog.
