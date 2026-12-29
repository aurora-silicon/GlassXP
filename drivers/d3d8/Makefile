CC32    ?= i686-w64-mingw32-gcc
DLLTOOL ?= i686-w64-mingw32-dlltool
WINDRES ?= i686-w64-mingw32-windres
OBJDUMP ?= i686-w64-mingw32-objdump
HOST_CC ?= cc
PYTHON  ?= python3

CORE_DIR    := ../graphics/core
BUILDDIR    ?= ../../build/graphics
GPU_LIB     ?= ../../build/graphics/libgxpgpu.a

MINGW_INC ?= $(shell $(CC32) -print-search-dirs | awk '/^libraries:/{sub(/^libraries: =/,""); split($$0,a,":"); for(i in a){print a[i]"../include"}}' | while read p; do if [ -f "$$p/d3d8.h" ]; then (cd "$$p" && pwd); break; fi; done)

NT5_DEFS := -DWINVER=0x0500 -D_WIN32_WINNT=0x0500 -DWIN32_LEAN_AND_MEAN

BASE_CFLAGS := -Os -march=i486 -mtune=i486 -mno-sse -mno-mmx \
               -Wall -Wextra -Werror -Wconversion -Wshadow \
               -ffreestanding -fno-builtin -fno-stack-protector \
               -fno-asynchronous-unwind-tables -fno-unwind-tables \
               -fno-ident -fno-tree-loop-distribute-patterns

D3D7_CFLAGS := -std=gnu99 $(BASE_CFLAGS) $(NT5_DEFS) \
               -I. -I"$(CORE_DIR)/d3d" -I"$(CORE_DIR)"

D3D8_CFLAGS := -std=gnu99 $(BASE_CFLAGS) $(NT5_DEFS) \
               -I. -I"$(CORE_DIR)"

DLL_LDFLAGS := -shared -nostdlib -s \
               -Wl,--subsystem,windows:5.0 \
               -Wl,--major-os-version,5,--minor-os-version,0 \
               -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
               -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
               -Wl,--image-base,0x69600000 \
               -Wl,--kill-at -Wl,-e,_DllMain@12

D3D7_OBJ   := $(BUILDDIR)/d3d8_core7.o
D3D8_OBJ   := $(BUILDDIR)/d3d8_front.o
VER_OBJ    := $(BUILDDIR)/d3d8_ver.o
D3D8_DLL   := $(BUILDDIR)/D3D8.DLL
D3D8_LIB   := $(BUILDDIR)/libd3d8.a

G9_D3D7_DEPS := \
    $(CORE_DIR)/d3d/g9xd3d.c \
    $(CORE_DIR)/d3d/g9xd3d.h \
    $(CORE_DIR)/d3d/g9xd3d_pipe.h \
    $(CORE_DIR)/d3d/g9xd3d_lighting.h \
    $(CORE_DIR)/d3d/g9xd3d_stateblock.h \
    $(CORE_DIR)/g9xgpu.h \
    $(CORE_DIR)/rgb565.h \
    $(CORE_DIR)/sampling.h \
    $(CORE_DIR)/sample_math.h \
    $(CORE_DIR)/geometry.h \
    $(CORE_DIR)/geometry_light.h \
    $(CORE_DIR)/draw_types.h \
    $(CORE_DIR)/protocol.h \
    $(CORE_DIR)/lighting_math.h

.PHONY: all verify e2e clean

all: $(D3D8_DLL)

$(D3D7_OBJ): d3d7_core.c d3d7_bridge.h $(G9_D3D7_DEPS) Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(D3D7_CFLAGS) -c d3d7_core.c -o $@

$(D3D8_OBJ): d3d8.c d3d7_bridge.h ../graphics/gxp_ps1.h $(CORE_DIR)/g9xgpu.h Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(D3D8_CFLAGS) -c d3d8.c -o $@

$(VER_OBJ): d3d8_ver.rc Makefile
	mkdir -p "$(BUILDDIR)"
	$(WINDRES) -O coff -i d3d8_ver.rc -o $@

$(D3D8_DLL): $(D3D7_OBJ) $(D3D8_OBJ) $(VER_OBJ) d3d8.def $(GPU_LIB) Makefile
	@test -f "$(GPU_LIB)" || { echo "ERROR: Missing $(GPU_LIB) (build drivers/graphics first)"; exit 1; }
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(D3D8_OBJ) $(D3D7_OBJ) $(VER_OBJ) d3d8.def \
	  -o $@ $(DLL_LDFLAGS) "$(GPU_LIB)" -luser32 -lkernel32

$(D3D8_LIB): d3d8.def Makefile
	mkdir -p "$(BUILDDIR)"
	$(DLLTOOL) -k -d d3d8.def -D D3D8.DLL -l $@

verify: all
	$(PYTHON) -B verify_build.py \
	  --dll "$(D3D8_DLL)" \
	  --core-dir "$(CORE_DIR)" \
	  --objdump "$(OBJDUMP)"

HOST_E2E_CFLAGS := -std=gnu99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
                   -Wall -Wextra -Werror -Wno-unused-function -Ihost_inc -idirafter "$(MINGW_INC)"

HOST_E2E_BIN := $(BUILDDIR)/d3d8_host_e2e

$(HOST_E2E_BIN): d3d7_core.c d3d8.c d3d7_bridge.h ../graphics/gxp_ps1.h host_e2e.c \
                 host_inc/windows.h host_inc/objbase.h \
                 ../../tools/render/d3d8.c ../../tools/render/scene.c ../../tools/render/gxpdraw.h \
                 ../graphics/gpu_kernel.c ../graphics/gxp_gpu_client.c ../graphics/gxp_gpu_abi.h \
                 $(G9_D3D7_DEPS) $(CORE_DIR)/state.h $(CORE_DIR)/raster.h $(CORE_DIR)/render.h Makefile
	@test -n "$(MINGW_INC)" && test -f "$(MINGW_INC)/d3d8.h" || \
	  { echo "ERROR: Could not locate MinGW d3d8.h (set MINGW_INC=...)"; exit 1; }
	mkdir -p "$(BUILDDIR)"
	$(HOST_CC) $(HOST_E2E_CFLAGS) -I. -I"$(CORE_DIR)/d3d" -I"$(CORE_DIR)" \
	  -c d3d7_core.c -o "$(BUILDDIR)/host_d3d7_core.o"
	$(HOST_CC) $(HOST_E2E_CFLAGS) -I. -I"$(CORE_DIR)" \
	  -c d3d8.c -o "$(BUILDDIR)/host_d3d8_front.o"
	$(HOST_CC) $(HOST_E2E_CFLAGS) -I../../tools/render \
	  -c ../../tools/render/d3d8.c -o "$(BUILDDIR)/host_render_d3d8.o"
	$(HOST_CC) $(HOST_E2E_CFLAGS) -I../../tools/render \
	  -c ../../tools/render/scene.c -o "$(BUILDDIR)/host_render_scene.o"
	$(HOST_CC) $(HOST_E2E_CFLAGS) -I. -I../../tools/render -I../graphics -I"$(CORE_DIR)" \
	  -c host_e2e.c -o "$(BUILDDIR)/host_e2e.o"
	$(HOST_CC) -fsanitize=address,undefined \
	  "$(BUILDDIR)/host_e2e.o" "$(BUILDDIR)/host_d3d8_front.o" "$(BUILDDIR)/host_d3d7_core.o" \
	  "$(BUILDDIR)/host_render_d3d8.o" "$(BUILDDIR)/host_render_scene.o" \
	  -lm -o $@

e2e: verify $(HOST_E2E_BIN)
	@set -e; umask 077; \
	"$(HOST_E2E_BIN)" >"$(BUILDDIR)/d3d8_e2e_report.txt"; \
	cat "$(BUILDDIR)/d3d8_e2e_report.txt"

clean:
	rm -f "$(D3D7_OBJ)" "$(D3D8_OBJ)" "$(VER_OBJ)" "$(D3D8_DLL)" "$(D3D8_LIB)" \
	      "$(BUILDDIR)/host_d3d7_core.o" "$(BUILDDIR)/host_d3d8_front.o" \
	      "$(BUILDDIR)/host_render_d3d8.o" "$(BUILDDIR)/host_render_scene.o" \
	      "$(BUILDDIR)/host_e2e.o" "$(HOST_E2E_BIN)" "$(BUILDDIR)/d3d8_e2e_report.txt"
