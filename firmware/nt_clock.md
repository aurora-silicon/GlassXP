# NT 5 timer recovery

For single-processor Windows 2000 SP4 and XP SP3, pass `--nt-clock` with a fresh offline `--desktop-check` build. Compare the guest clock to the firmware interval between the first and last benchmark clear. Preserve all 30 frame markers and readbacks in the private test record. The SMP profile uses a different interrupt controller and rejects this option.

Mu owns [PIT recovery and its failure modes](https://github.com/aurora-silicon/mu/blob/f868b59b1eaf0139c66b9bb896fa5cf1a0cae5de/Tools/LegacyCsm/nt/nt_clock.md). GlassXP owns the [build procedure](../docs/firmware.md) and [J516c measurements](../docs/j516c.md).
