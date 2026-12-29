CC32 ?= i686-w64-mingw32-gcc
OUT ?= ../../build
GFX := ../graphics/core
DDK ?= $(dir $(shell $(CC32) -print-file-name=libntoskrnl.a))../include/ddk
# MinGW-w64 14 checks NTDDI_WINVISTA, an alias absent from sdkddkver.h.
# Set it explicitly to preserve the pre-Vista IO_STACK_LOCATION declaration.
KFLAGS := -isystem $(DDK) -std=gnu11 -Os -Wall -Wextra -Werror -Wno-unused-parameter -ffreestanding \
  -fno-stack-protector -fno-asynchronous-unwind-tables -mno-sse -mno-mmx -msoft-float \
  -fno-builtin -mno-80387 -fno-tree-loop-distribute-patterns \
  -march=i586 -mpreferred-stack-boundary=2 -mincoming-stack-boundary=2 \
  -D_X86_=1 -D_WIN32_WINNT=0x0500 -DNTDDI_WINVISTA=0x06000000 -DNTDDI_VERSION=0x05000400 -DWINVER=0x0500
SYSFLAGS := -nostdlib -shared -Wl,--subsystem,native:5.0,--entry,_DriverEntry@8,--image-base,0x10000 \
  -Wl,--major-os-version,5,--minor-os-version,0,--disable-nxcompat,--disable-dynamicbase,--no-insert-timestamp
OBJ := $(OUT)/bridge.o $(OUT)/wifi_kernel.o $(OUT)/gpu_kernel.o $(OUT)/panel_kernel.o
.PHONY: all
all: $(OUT)/GXP.SYS
$(OUT):
	mkdir -p $@
$(OUT)/bridge.o: bridge.c ../graphics/gpu_kernel.h ../graphics/gxp_gpu_abi.h ../wifi/wifi_kernel.h ../panel/panel_kernel.h ../../include/gxp.h Makefile ../../include/gxp_boards.h | $(OUT)
	$(CC32) $(KFLAGS) -c $< -o $@
$(OUT)/wifi_kernel.o: ../wifi/wifi_kernel.c $(wildcard ../wifi/*.h) ../../include/gxp.h Makefile | $(OUT)
	$(CC32) $(KFLAGS) -c $< -o $@
$(OUT)/panel_kernel.o: ../panel/panel_kernel.c ../panel/panel_abi.h ../panel/panel_kernel.h ../../include/gxp.h Makefile | $(OUT)
	$(CC32) $(KFLAGS) -c $< -o $@
$(OUT)/gpu_kernel.o: ../graphics/gpu_kernel.c $(wildcard ../graphics/*.h) $(wildcard $(GFX)/*.h) ../../include/gxp.h Makefile | $(OUT)
	$(CC32) $(KFLAGS) -I"$(GFX)" -c $< -o $@
$(OUT)/GXP.SYS: $(OBJ)
	$(CC32) $(SYSFLAGS) -o $@ $^ -lntoskrnl -lhal -lgcc
all: $(OUT)/GXPCTL.EXE
$(OUT)/GXPCTL.EXE: ctl.c ../../include/gxp.h ../../include/gxp_os.h Makefile ../../include/gxp_boards.h | $(OUT)
	$(CC32) -std=gnu11 -Os -Wall -Wextra -Werror -march=i586 -s -ffreestanding -nostdlib -Wl,--entry,_entry \
	  -Wl,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
	  -Wl,--no-insert-timestamp,--disable-nxcompat,--disable-dynamicbase \
	  -o $@ ctl.c -ladvapi32 -lshell32 -luser32 -lkernel32

# Optional offline kernel exercise. Never ship it in the desktop packages.
.PHONY: early
early: $(OUT)/GXPLAB.SYS
$(OUT)/GXPLAB.SYS: ../../tools/lab/early.c $(OBJ) ../graphics/gxp_gpu_abi.h $(wildcard $(GFX)/*.h) Makefile ../../include/gxp_boards.h
	$(CC32) $(KFLAGS) -I"$(GFX)" $(subst _DriverEntry@8,_LabEntry@8,$(SYSFLAGS)) \
	  -o $@ $< $(OBJ) -lntoskrnl -lhal -lgcc
