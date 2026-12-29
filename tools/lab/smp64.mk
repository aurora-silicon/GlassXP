# SPDX-License-Identifier: MIT
# Native AMD64 PE32+ SMP probe build for Windows XP Professional x64 Edition SP2 (NT 5.2).
# Included by the top-level Makefile; also builds standalone via `make -f tools/lab/smp64.mk`.

CC64 ?= x86_64-w64-mingw32-gcc
SMP64_BIN := build/x64/GXPSMP64.EXE
SMP64_SRC := tools/lab/smp.c
SMP64_MK  := tools/lab/smp64.mk

.PHONY: smp64
smp64: $(SMP64_BIN) build/x64/GXPOBS.EXE

# SCM and the shell both execute this from native System32. Keep the
# observer independent of WOW64 redirection and startup ordering.
build/x64/GXPOBS.EXE: tools/lab/desktop.c $(SMP64_MK)
	mkdir -p $(dir $@)
	$(CC64) -Os -march=x86-64 -mno-red-zone -DGXP_OBSERVER \
	  -Wall -Wextra -Werror -ffreestanding -fno-builtin -nostdlib \
	  -Wl,--entry,entry,--subsystem,console:5.2,--major-os-version,5,--minor-os-version,2 \
	  -Wl,--no-insert-timestamp,--disable-high-entropy-va,--disable-dynamicbase,--nxcompat \
	  -o $@ $< -ladvapi32 -lkernel32 -luser32

$(SMP64_BIN): $(SMP64_SRC) $(SMP64_MK)
	mkdir -p $(dir $@)
	$(CC64) -Os -march=x86-64 -mtune=generic -mno-red-zone \
	  -Wall -Wextra -Werror -ffreestanding -fno-builtin -nostdlib \
	  -Wl,--entry,entry,--subsystem,console:5.2,--major-os-version,5,--minor-os-version,2 \
	  -Wl,--no-insert-timestamp,--disable-high-entropy-va,--disable-dynamicbase,--nxcompat \
	  -o $@ $< -lkernel32
