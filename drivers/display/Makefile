CC32      ?= i686-w64-mingw32-gcc
OBJDUMP32 ?= i686-w64-mingw32-objdump
HOST_CC   ?= cc
PYTHON    ?= python3

BUILD_DIR    ?= ../../build
DISPLAY_DIR  := $(BUILD_DIR)/display
OUT_EXE      := $(BUILD_DIR)/GXPDISP.EXE
OUT_SYS      := $(DISPLAY_DIR)/gxpvbe.sys
OUT_INF      := $(DISPLAY_DIR)/gxpvbe.inf
OUT_REPORT   := $(DISPLAY_DIR)/verify-report.json
HOST_E2E_SYS := $(DISPLAY_DIR)/test_e2e_miniport
HOST_E2E_EXE := $(DISPLAY_DIR)/test_e2e_disp

COMMON_CFLAGS := -std=c99 -Os -march=i386 -mno-sse -mno-mmx \
                 -Wall -Wextra -Werror -Wpedantic -Wshadow \
                 -ffreestanding -nostdlib -fno-builtin -fno-stack-protector \
                 -fno-asynchronous-unwind-tables -fno-unwind-tables \
                 -fno-ident -fno-tree-loop-distribute-patterns

EXE_LDFLAGS   := -s \
                 -Wl,--entry,_entry,--subsystem,console:5.0 \
                 -Wl,--major-os-version,5,--minor-os-version,0 \
                 -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
                 -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat,--disable-tsaware

SYS_LDFLAGS   := -s \
                 -Wl,--entry,_DriverEntry@8,--subsystem,native:5.0 \
                 -Wl,--major-os-version,5,--minor-os-version,0 \
                 -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
                 -Wl,--image-base,0x10000,--file-alignment,0x200,--section-alignment,0x1000 \
                 -Wl,--enable-reloc-section,--no-insert-timestamp \
                 -Wl,--disable-dynamicbase,--disable-nxcompat,--disable-tsaware

HOST_CFLAGS   := -std=c99 -O2 -Wall -Wextra -Werror

.PHONY: all verify clean

all: $(OUT_EXE) $(OUT_SYS) $(OUT_INF)

$(OUT_EXE): gxpdisp.c gxpdisp_abi.h ../../include/gxp_os.h Makefile
	mkdir -p "$(BUILD_DIR)"
	$(CC32) $(COMMON_CFLAGS) gxpdisp.c -o $@ $(EXE_LDFLAGS) -lkernel32 -luser32 -lgdi32 -ladvapi32

$(OUT_SYS): gxpvbe.c gxpdisp_abi.h verify_display.py Makefile
	mkdir -p "$(DISPLAY_DIR)"
	$(CC32) $(COMMON_CFLAGS) gxpvbe.c -o $@ $(SYS_LDFLAGS) -lvideoprt
	$(PYTHON) verify_display.py --fix-checksum $@

$(OUT_INF): gxpvbe.inf
	mkdir -p "$(DISPLAY_DIR)"
	cp gxpvbe.inf $@

$(HOST_E2E_SYS): test_e2e_miniport.c gxpvbe.c gxpvbe_host_vp.h gxpdisp_abi.h Makefile
	mkdir -p "$(DISPLAY_DIR)"
	$(HOST_CC) $(HOST_CFLAGS) test_e2e_miniport.c -o $@

$(HOST_E2E_EXE): test_e2e_disp.c gxpdisp.c gxpdisp_host_win32.h gxpdisp_abi.h Makefile
	mkdir -p "$(DISPLAY_DIR)"
	$(HOST_CC) $(HOST_CFLAGS) test_e2e_disp.c -o $@

verify: all $(HOST_E2E_SYS) $(HOST_E2E_EXE)
	$(PYTHON) verify_display.py --verify \
	  --cc "$(CC32)" --objdump "$(OBJDUMP32)" \
	  --exe "$(OUT_EXE)" --sys "$(OUT_SYS)" \
	  --src-inf gxpvbe.inf --staged-inf "$(OUT_INF)" \
	  --e2e-miniport "$(HOST_E2E_SYS)" --e2e-disp "$(HOST_E2E_EXE)" \
	  --report "$(OUT_REPORT)"

clean:
	rm -f "$(OUT_EXE)" "$(OUT_SYS)" "$(OUT_INF)" "$(OUT_REPORT)" "$(HOST_E2E_SYS)" "$(HOST_E2E_EXE)"
