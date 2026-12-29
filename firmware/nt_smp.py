# SPDX-License-Identifier: MIT
"""NT 5 SMP on a disposable offline desktop overlay only."""

from pathlib import Path
import subprocess


def _edit(path: Path, old: str, new: str) -> None:
    text = path.read_text()
    if text.count(old) != 1:
        raise ValueError(f"unexpected multiprocessor preimage in {path.name}")
    path.write_text(text.replace(old, new))


def _workers(overlay: Path, count: int, source: Path) -> None:
    if count not in (2, 4, 8, 12, 16, 32, 64):
        raise ValueError("unsupported processor count")
    host = (overlay / "AuroraCsmUefiHost.c").read_text()
    if not all(sig in host for sig in (
        "ScratchBytes, BootMode, WantTso, FALSE))", "  ReqVcpus = 1u;",
        "WantHwMmu = FALSE;", "GxpDesktopCheck (InBuf, Len);",
        "GxpSeedRamDiskFromXfer", "GlassXP offline: suppress",
        "H->CsmNicEnable = H->CsmPxeEnable = H->CsmAudioEnable = FALSE;",
        "(VOID)G9Startup;", "(VOID)G9BootJoin;",
    )):
        raise ValueError("expected the offline interpreter desktop profile")
    # prepare.py owns and discards the entire staging directory on failure.
    patch = Path(__file__).resolve().with_suffix(".patch")
    status = subprocess.run(["git", "apply", "--whitespace=error", str(patch)],
                            cwd=overlay, capture_output=True, text=True)
    if status.returncode:
        raise ValueError(f"Mu SMP overlay mismatch: {status.stderr.strip()}")
    _edit(overlay / "AuroraCsmMachine.h", "#define AURORA_CSM_MACHINE_H_",
          f"#define AURORA_CSM_MACHINE_H_\n#define GXP_NCPU {count}u")
    # No translated blocks are dispatched in this profile. Do not reserve
    # a full code cache or static translation tables per virtual processor.
    jit = "AuroraCsmJitA64.c"
    (overlay / jit).write_bytes((source / jit).read_bytes())
    _edit(overlay / jit, "#if defined(__aarch64__) || defined(_M_ARM64)\n#define CSM_JIT_AARCH64 1",
          "#if !defined(GXP_NCPU) && (defined(__aarch64__) || defined(_M_ARM64))\n#define CSM_JIT_AARCH64 1")
    native = ("  Ctx->ExCount          = 0u;\n  Ctx->GlobalCrossCount = 0u;\n"
              "  Ctx->LocalCrossCount  = 0u;\n")
    _edit(overlay / jit, native, "#if CSM_JIT_AARCH64\n" + native + "#endif\n")


def configure_ide(overlay: Path, source: Path, *, amd64: bool) -> None:
    """Retain the installer's controller identity and exact NT disk capacity."""
    # The 3 GiB NT volume ends in the last partial 16x63 cylinder.
    # Report exact ATA geometry (12288x16x32) so NT can read the tail,
    # including fragmented SysWOW64 directory clusters. Leave the MBR,
    # BIOS translation, LBA capacity and storage bounds unchanged.
    storage = overlay / "AuroraCsmStorage.c"
    if not storage.exists():
        storage.write_bytes((source / storage.name).read_bytes())
    _edit(storage, "CSM_MIN (Sectors, 63ULL);",
          "CSM_MIN (Sectors, Sectors == 6291456ULL ? 32ULL : 63ULL);")
    if amd64:
        # Preserve the virtual PIIX3 IDE subsystem used by the installer.
        # NT 5.2 otherwise creates a new PCI instance before mounting C:.
        marker = "    // Enable Primary & Secondary IDE decode in PIIX3 IDETIM registers"
        _edit(overlay / "AuroraCsmDevices.c", marker,
              "    CsmWriteLe16 (D->Cfg + 0x2C, 0x1AF4u);\n"
              "    CsmWriteLe16 (D->Cfg + 0x2E, 0x1100u);\n" + marker)


def _yield_on_pause(overlay: Path) -> None:
    # On oversubscribed MPS boots, an idle processor can otherwise keep
    # the worker for 2,048 instructions while another CPU needs disk I/O.
    # F3 90 is a hint. Retire it normally, then rotate through the usual
    # timer and interrupt checks. No change to guest time or HLT state.
    irq = "  CSM_U32        IrqCheckPending;"
    _edit(overlay / "AuroraCsmMachine.h", irq, "  CSM_U32        GxpPause;\n" + irq)
    nop = "        // 0x90 without REX.B"
    _edit(overlay / "AuroraCsmCpu.c", nop, "        if (Rep == 0xF3u) Cpu->GxpPause = 1u;\n" + nop)
    step = "          if (!CsmCpuStepOne(M)) break;"
    _edit(overlay / "AuroraCsmCore.c", step, step + """
          if (Cpu->GxpPause) {
            Cpu->GxpPause = 0u;
            if (N >= 32u && Stride < M->NumVcpus - 1u) break;
          }""")


def apply(overlay: Path, count: int, base: Path, *, amd64: bool = False,
          physical: bool = False, stream: bool = False) -> dict:
    if __package__:
        from . import nt_topology
    else:
        import nt_topology
    source = base / "Silicon/Apple/AppleSiliconPkg/Application/AuroraCsm"
    if count > 32 and not amd64:
        raise ValueError("an i386 processor mask cannot address more than 32 CPUs")
    if physical and (not amd64 or count not in (4, 8, 12, 16)):
        raise ValueError("unsupported physical processor profile")
    if stream and not physical:
        raise ValueError("SMP graphics streaming requires the physical XP x64 profile")
    _workers(overlay, count, source)
    configure_ide(overlay, source, amd64=amd64)
    # Large NT guests bring many CPUs online between SMC samples. Limit
    # the burst before the first hot sample, retaining all higher delays.
    host = overlay / "AuroraCsmUefiHost.c"
    if not physical:
        _edit(host,
              "MIN (GXP_NCPU, EFI_PAGE_SIZE / sizeof (UEFI_AP_BOOT_BLOCK))",
              "MIN (MIN (GXP_NCPU, 4u), EFI_PAGE_SIZE / sizeof (UEFI_AP_BOOT_BLOCK))")
    if count > 2:
        timer = "  if ((H->PowerDelay != 0ULL) && (H->PowerTimer == NULL)) {"
        _edit(host, timer, "  H->PowerDelay = MAX (H->PowerDelay, 20000ULL);\n" + timer)
        # Observe cooling requests after each context, even if the worker
        # owns many vCPUs. Resume the same rotation to prevent starvation.
        core = overlay / "AuroraCsmCore.c"
        next_cpu = "      CSM_AP_VCPU *Peer = CsmGetApVcpu(M, I);"
        _edit(core, next_cpu, """#if defined(__aarch64__) || defined(_M_ARM64)
      while (__atomic_load_n(&M->GxpCooling, __ATOMIC_ACQUIRE) &&
             __atomic_load_n(&M->Running, __ATOMIC_ACQUIRE))
        __asm__ volatile ("wfe" : : : "memory");
#endif
""" + next_cpu)
    # The ACPI HAL reads the MADT instead of the MPS table. Both must
    # advertise the same I/O APIC, distinct from all processor IDs.
    acpi = overlay / "AuroraCsmAcpi.c"
    if not acpi.exists():
        acpi.write_bytes((source / acpi.name).read_bytes())
    _edit(acpi, "Madt[MadtLen + 2] = 0;                            // I/O APIC ID",
          "Madt[MadtLen + 2] = GXP_NCPU;                     // I/O APIC ID")
    rotate_on_pause = not amd64 and count > 4
    if rotate_on_pause:
        _yield_on_pause(overlay)
    if physical:
        patches = ["nt_physical.patch"]
        if stream:
            patches.append("nt_play.patch")
        for name in patches:
            patch = Path(__file__).resolve().with_name(name)
            status = subprocess.run(["git", "apply", "--whitespace=error", str(patch)],
                                    cwd=overlay, capture_output=True, text=True)
            if status.returncode:
                raise ValueError(f"{name} mismatch: {status.stderr.strip()}")
    topology = nt_topology.apply(overlay, count)
    return {"vcpus": count, "interpreter": True, "hal": "acpi" if amd64 else "mps",
            "worker_limit": count if physical else min(4, count), "rotate_on_pause": rotate_on_pause,
            "physical_cores": physical, "graphics_stream": stream,
            "ioapic_id": count, "topology": topology}
