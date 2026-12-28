# Private NT 5 installation media

Use separate licensed media and private offline answer files for each architecture. Check the channel and service pack before choosing a disc. An archive hash identifies the bytes used for a run. It cannot establish a publisher signature or license.

| System | Archive.org item and file | Bytes | SHA-256 |
| --- | --- | ---: | --- |
| Windows XP Professional x64 Edition SP2, English volume | [X13-41611](https://archive.org/details/en_win_xp_pro_x64_with_sp2_vl_x13-41611_202502) | 628168704 | `ace108a116ed33ddbfd6b7e2c5f21bcef9b3ba777ca9a8052730138341a3d67d` |
| Windows 2000 Professional SP4, English retail, ZRMPFPP_EN | [Windows2000ProfessionalSP4.ISO](https://archive.org/details/win_2000_professional_sp4_english_202605) | 386859008 | `e3816f6e80b66ff686ead03eeafffe9daf020a5e4717b8bd4736b7c51733ba22` |
| Windows XP Professional SP3, English volume, GRTMPVOL_EN | [X14-73974](https://archive.org/details/WinXPProSP3x86) | 617754624 | `fd8c8d42c1581e8767217fe800bfc0d5649c0ad20d754c927d6c763e446d1927` |

Compare the local files with `shasum -a 256`. The [NT 5 audit](../tools/media/README.md) extracts selected exports and setup records from a read-only image. Run from the repository root after building.

```sh
umask 077
python3.12 -B tools/media/nt5_media_audit.py \
  --w2k-iso "$PRIVATE/2000.iso" --xp-iso "$PRIVATE/xp.iso" \
  --guest build --inventory-net --inventory-storage \
  --json "$PRIVATE/audit.json" --markdown "$PRIVATE/audit.md"
python3.12 -B tools/media/audit_x64.py --xp64-iso "$PRIVATE/xp64.iso" \
  --guest build/x64 --strict-warnings --json "$PRIVATE/amd64-abi.json"
python3.12 -B tools/media/verify_e2e.py --artifact-dir "$PRIVATE/media-results" \
  --w2k-iso "$PRIVATE/2000.iso" --xp-iso "$PRIVATE/xp.iso" \
  --xp64-iso "$PRIVATE/xp64.iso"
```

Install only to new files in a private directory. Keep each answer floppy and disk confidential, including after Setup has finished. Remove the installer and floppy before testing a fresh copy. Never attach host storage, give the guest an external network or boot a physical PC from these disks. See the [test software inventory](references.md).

## Windows 2000 component setup

Several copies restarted while completing the Windows component installation.
A repeatable starting point is the **text-mode setup checkpoint**, taken at the
first restart and kept read-only. The following settings took the GUI stage
past component configuration on the Apple silicon lab host with QEMU 11.1.4.
Use an expendable copy. Keep the installation CD attached. These settings are
specific to the installation lab. They do not describe the performance or
hardware of the J516c firmware.

```sh
qemu-system-i386 -M pc-i440fx-10.0,acpi=off,hpet=off \
  -accel tcg,tb-size=256 -cpu pentium2,-tsc -m 192 -smp 1 \
  -icount shift=5,align=off,sleep=off -vga cirrus -nic none \
  -global ide-hd.win2k-install-hack=on -global ide-hd.write-cache=off \
  -drive file="$PRIVATE/trial.raw",format=raw,if=ide,index=0,cache=writethrough \
  -drive file="$PRIVATE/2000.iso",format=raw,if=ide,index=2,media=cdrom,readonly=on \
  -boot order=c -rtc clock=vm,base=2005-10-01T12:00:00
```

The run used an era-appropriate clock in the isolated VM and alternating
one-unit relative mouse movements at approximately 18 ms intervals during
GUI setup. A [legacy installation discussion](https://www.betaarchive.com/forum/viewtopic.php?t=44461)
suggested trying input during component installation. The trial varied
several settings together. Its outcome cannot establish a unique root cause.
Do not set the host clock back. At the next boot, let Plug and Play finish,
check the installation log, shut down and preserve a new clean checkpoint.
