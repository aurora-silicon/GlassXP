# GlassXP Windows XP Professional x64 Edition SP2 (NT 5.2 AMD64) driver build fragment.
# Included from the top-level Makefile (or invoked directly with `make -f tools/x64.mk x64-drivers`).
# Builds genuine PE32+ AMD64 kernel drivers and INFs into build/x64/ from the shared sources.

CC64      ?= x86_64-w64-mingw32-gcc
DLLTOOL64 ?= x86_64-w64-mingw32-dlltool
OBJDUMP64 ?= x86_64-w64-mingw32-objdump
NM64      ?= x86_64-w64-mingw32-nm
CC32      ?= i686-w64-mingw32-gcc
PYTHON    ?= python3

X64_OUT   ?= build/x64
X64_GFX   := drivers/graphics/core
X64_DDK   ?= $(abspath $(dir $(shell $(CC64) -print-file-name=libntoskrnl.a))/../include/ddk)

# _AMD64_=1 is mandatory so MinGW ddk/wdm.h uses 8-byte AMD64 IO_STACK_LOCATION packing.
# Keep default -fasynchronous-unwind-tables so PE32+ images emit valid .pdata / UNWIND_INFO v1.
# -mno-red-zone + -mgeneral-regs-only guarantee zero red-zone and zero FPU/MMX/SSE in Ring 0.
X64_KFLAGS := -isystem "$(X64_DDK)" -std=gnu11 -Os -Wall -Wextra -Werror -Wno-unused-parameter \
              -ffreestanding -fno-stack-protector -mno-red-zone -mgeneral-regs-only \
              -fno-builtin -fno-ident -fno-tree-loop-distribute-patterns \
              -D_AMD64_=1 -D__INTRINSIC_DEFINED___faststorefence=1 \
              -D_WIN32_WINNT=0x0502 -DNTDDI_WINVISTA=0x06000000 \
              -DNTDDI_VERSION=0x05020200 -DWINVER=0x0502

X64_VBE_KFLAGS := -isystem "$(X64_DDK)" -std=c99 -Os -Wall -Wextra -Werror -Wpedantic -Wshadow \
                  -ffreestanding -nostdlib -fno-builtin -fno-stack-protector \
                  -mno-red-zone -mgeneral-regs-only -fno-ident -fno-tree-loop-distribute-patterns \
                  -D_AMD64_=1 -D__INTRINSIC_DEFINED___faststorefence=1 \
                  -D_WIN32_WINNT=0x0502 -DNTDDI_WINVISTA=0x06000000 \
                  -DNTDDI_VERSION=0x05020200 -DWINVER=0x0502

X64_SYSFLAGS := -nostdlib -s \
                -Wl,--subsystem,native:5.2,--entry,DriverEntry \
                -Wl,--image-base,0x140000000,--file-alignment,0x200,--section-alignment,0x1000 \
                -Wl,--major-os-version,5,--minor-os-version,2 \
                -Wl,--major-subsystem-version,5,--minor-subsystem-version,2 \
                -Wl,--enable-reloc-section,--no-insert-timestamp \
                -Wl,--disable-nxcompat,--disable-dynamicbase,--disable-high-entropy-va,--disable-tsaware

X64_EXEFLAGS := -std=gnu11 -Os -Wall -Wextra -Werror -s -ffreestanding -nostdlib \
                -fno-builtin -fno-stack-protector -fno-ident -fno-tree-loop-distribute-patterns \
                -Wl,--entry,entry,--subsystem,console:5.2 \
                -Wl,--major-os-version,5,--minor-os-version,2 \
                -Wl,--major-subsystem-version,5,--minor-subsystem-version,2 \
                -Wl,--no-insert-timestamp,--disable-nxcompat,--disable-dynamicbase,--disable-high-entropy-va

X64_BRIDGE_OBJ := $(X64_OUT)/bridge.o $(X64_OUT)/wifi_kernel.o \
                  $(X64_OUT)/gpu_kernel.o $(X64_OUT)/panel_kernel.o

X64_DRIVER_OUTPUTS := \
	$(X64_OUT)/GXP.SYS \
	$(X64_OUT)/gxpnet.sys \
	$(X64_OUT)/gxpnet.inf \
	$(X64_OUT)/gxpvbe.sys \
	$(X64_OUT)/gxpvbe.inf \
	$(X64_OUT)/GXPCTL.EXE

.PHONY: x64-drivers x64-early x64-verify x64-clean

x64-drivers: $(X64_DRIVER_OUTPUTS)

$(X64_OUT):
	mkdir -p "$@"

# --- Central kernel bridge (GXP.SYS) ---
$(X64_OUT)/bridge.o: drivers/bridge/bridge.c drivers/graphics/gpu_kernel.h include/gxp_boards.h \
                     drivers/graphics/gxp_gpu_abi.h drivers/wifi/wifi_kernel.h \
                     drivers/panel/panel_kernel.h include/gxp.h tools/x64.mk | $(X64_OUT)
	$(CC64) $(X64_KFLAGS) -c $< -o $@

$(X64_OUT)/wifi_kernel.o: drivers/wifi/wifi_kernel.c $(wildcard drivers/wifi/*.h) \
                          include/gxp.h tools/x64.mk | $(X64_OUT)
	$(CC64) $(X64_KFLAGS) -c $< -o $@

$(X64_OUT)/panel_kernel.o: drivers/panel/panel_kernel.c drivers/panel/panel_abi.h \
                           drivers/panel/panel_kernel.h include/gxp.h tools/x64.mk | $(X64_OUT)
	$(CC64) $(X64_KFLAGS) -c $< -o $@

$(X64_OUT)/gpu_kernel.o: drivers/graphics/gpu_kernel.c $(wildcard drivers/graphics/*.h) \
                         $(wildcard $(X64_GFX)/*.h) \
                         include/gxp.h tools/x64.mk | $(X64_OUT)
	$(CC64) $(X64_KFLAGS) -I"$(X64_GFX)" -c $< -o $@

$(X64_OUT)/GXP.SYS: $(X64_BRIDGE_OBJ) tools/x64.mk
	$(CC64) $(X64_SYSFLAGS) -o $@ $(X64_BRIDGE_OBJ) -lntoskrnl -lhal

# --- Native PE32+ AMD64 bridge service controller (companion to WOW64 x86 GXPCTL.EXE) ---
$(X64_OUT)/GXPCTL.EXE: drivers/bridge/ctl.c include/gxp.h include/gxp_os.h tools/x64.mk include/gxp_boards.h | $(X64_OUT)
	$(CC64) $(X64_EXEFLAGS) -o $@ $< -ladvapi32 -lshell32 -luser32 -lkernel32

# --- NDIS 5.1 Ethernet miniport (AMD PCnet 1022:2000 + Intel 82540EM 8086:100E) ---
$(X64_OUT)/gxpnet_drv.o: drivers/network/gxpnet_drv.c drivers/network/ndis5_abi.h tools/x64.mk | $(X64_OUT)
	$(CC64) $(X64_KFLAGS) -c $< -o $@

$(X64_OUT)/gxpnet.sys: $(X64_OUT)/gxpnet_drv.o tools/x64.mk
	$(CC64) $(X64_SYSFLAGS) -o $@ $< -lndis -lhal

$(X64_OUT)/gxpnet.inf: drivers/network/gxpnet.inf | $(X64_OUT)
	cp $< $@

# --- Opt-in bounded Bochs VBE display miniport (PCI 1234:1111 + inbox x64 framebuf.dll) ---
$(X64_OUT)/libvideoprt.a: drivers/display/videoprt_x64.def tools/x64.mk | $(X64_OUT)
	$(DLLTOOL64) -d $< -l $@

$(X64_OUT)/gxpvbe.sys: drivers/display/gxpvbe.c drivers/display/gxpdisp_abi.h \
                       $(X64_OUT)/libvideoprt.a tools/x64.mk | $(X64_OUT)
	$(CC64) $(X64_VBE_KFLAGS) $< -o $@ $(X64_SYSFLAGS) $(X64_OUT)/libvideoprt.a

$(X64_OUT)/gxpvbe.inf: drivers/display/gxpvbe_x64.inf | $(X64_OUT)
	cp $< $@

# --- Optional offline early bridge exercise (never shipped in desktop packages) ---
x64-early: $(X64_OUT)/GXPLAB.SYS

$(X64_OUT)/GXPLAB.SYS: tools/lab/early.c $(X64_BRIDGE_OBJ) drivers/graphics/gxp_gpu_abi.h include/gxp_boards.h \
                       $(wildcard $(X64_GFX)/*.h) include/gxp.h tools/x64.mk | $(X64_OUT)
	$(CC64) $(X64_KFLAGS) -I"$(X64_GFX)" $(subst DriverEntry,LabEntry,$(X64_SYSFLAGS)) \
	  -o $@ $< $(X64_BRIDGE_OBJ) -lntoskrnl -lhal

# --- Repeatable end-to-end PE32+ / disassembly / import / INF / shared-source verifier ---
x64-verify: x64-drivers x64-early
	$(PYTHON) -B drivers/verify_x64.py \
	  --out-dir "$(X64_OUT)" \
	  --cc64 "$(CC64)" \
	  --cc32 "$(CC32)" \
	  --objdump64 "$(OBJDUMP64)" \
	  --ddk64 "$(X64_DDK)" \
	  --report "$(X64_OUT)/x64-drivers-report.json"

x64-clean:
	rm -rf "$(X64_OUT)"
