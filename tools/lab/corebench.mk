# SPDX-License-Identifier: MIT
# Opt-in native AMD64 PE32+ CPU scaling benchmark and sustained CPU exercise
# for Windows XP Pro x64 SP2 (NT 5.2).
# Build from repository root:
#   make -f tools/lab/corebench.mk
# Verify cross-build, PE32+ ABI, scalar code, markers, CLI, and workload determinism:
#   make -f tools/lab/corebench.mk verify

CC64      ?= x86_64-w64-mingw32-gcc
OBJDUMP64 ?= x86_64-w64-mingw32-objdump
NM64      ?= x86_64-w64-mingw32-nm
HOST_CC   ?= cc
PYTHON    ?= python3

COREBENCH_BIN    := build/x64/GXPCORE.EXE
COREBENCH_SRC    := tools/lab/corebench.c
COREBENCH_MK     := tools/lab/corebench.mk
COREBENCH_VERIFY := tools/lab/verify_corebench.py
COREBENCH_REPORT := build/x64/corebench-report.json

COREBENCH_CFLAGS := -std=gnu11 -O2 -march=x86-64 -mtune=generic \
  -mno-red-zone -mgeneral-regs-only -D__INTRINSIC_DEFINED___faststorefence=1 \
  -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-ident \
  -fno-tree-loop-distribute-patterns -nostdlib
COREBENCH_LDFLAGS := -Wl,--entry,entry,--subsystem,console:5.2 \
  -Wl,--major-os-version,5,--minor-os-version,2 \
  -Wl,--major-subsystem-version,5,--minor-subsystem-version,2 \
  -Wl,--no-insert-timestamp,--disable-high-entropy-va,--disable-dynamicbase,--nxcompat

export COREBENCH_BIN COREBENCH_SRC COREBENCH_REPORT CC64 OBJDUMP64 NM64 HOST_CC COREBENCH_CFLAGS COREBENCH_LDFLAGS

.PHONY: corebench verify clean
corebench: $(COREBENCH_BIN)

$(COREBENCH_BIN): $(COREBENCH_SRC) $(COREBENCH_MK)
	mkdir -p $(dir $@)
	$(CC64) $(COREBENCH_CFLAGS) $(COREBENCH_LDFLAGS) -o $@ $< -lkernel32

verify: $(COREBENCH_BIN) $(COREBENCH_VERIFY)
	$(PYTHON) -B $(COREBENCH_VERIFY)

clean:
	rm -f $(COREBENCH_BIN) $(COREBENCH_REPORT)
