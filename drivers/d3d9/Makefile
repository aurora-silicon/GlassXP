CC32        ?= i686-w64-mingw32-gcc
OBJDUMP     ?= i686-w64-mingw32-objdump
HOST_CC     ?= cc
PYTHON      ?= python3

CORE_DIR    := ../graphics/core
BUILDDIR    ?= ../../build/graphics
GPU_LIB     ?= $(BUILDDIR)/libgxpgpu.a
D3D9_DLL    := $(BUILDDIR)/D3D9.DLL

NT5_DEFS := -DWINVER=0x0500 -D_WIN32_WINNT=0x0500 -DWIN32_LEAN_AND_MEAN \
            -DCOBJMACROS -DCONST_VTABLE -DD3D_DISABLE_9EX

D3D9_CFLAGS := -std=gnu99 -Os -march=i486 -mtune=i486 -mno-sse -mno-mmx \
               -Wall -Wextra -Werror -Wconversion -Wshadow \
               -ffreestanding -fno-builtin -fno-stack-protector \
               -fno-asynchronous-unwind-tables -fno-unwind-tables \
               -fno-ident -fno-tree-loop-distribute-patterns \
               $(NT5_DEFS) -I"$(CORE_DIR)/d3d" -I"$(CORE_DIR)"

D3D9_LD := -nostdlib -s \
           -Wl,--subsystem,windows:5.0 \
           -Wl,--major-os-version,5,--minor-os-version,0 \
           -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
           -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
           -Wl,--image-base,0x69700000 \
           -Wl,--kill-at -Wl,-e,_DllMain@12

.PHONY: all verify e2e clean

all: $(D3D9_DLL)

$(D3D9_DLL): d3d9.c d3d9.def ../graphics/gxp_ps1.h $(GPU_LIB) \
             $(CORE_DIR)/protocol.h $(CORE_DIR)/draw_types.h \
             $(CORE_DIR)/geometry.h $(CORE_DIR)/geometry_light.h \
             $(CORE_DIR)/g9xgpu.h $(CORE_DIR)/sampling.h \
             $(CORE_DIR)/sample_math.h $(CORE_DIR)/lighting_math.h \
             $(CORE_DIR)/d3d/g9xd3d_pipe.h Makefile
	@test -f "$(GPU_LIB)" || \
	  { echo "ERROR: missing $(GPU_LIB); build drivers/graphics first"; exit 1; }
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(D3D9_CFLAGS) -shared d3d9.c d3d9.def -o $@ $(D3D9_LD) \
	  "$(GPU_LIB)" -lgdi32 -luser32 -lkernel32

verify: $(D3D9_DLL)
	$(PYTHON) -B verify_d3d9.py \
	  --build-dir "$(BUILDDIR)" \
	  --core-dir "$(CORE_DIR)" \
	  --cc32 "$(CC32)" \
	  --objdump "$(OBJDUMP)"

e2e: $(D3D9_DLL)
	@set -e; \
	umask 077; \
	tmp="$$(mktemp -d)"; \
	trap 'rm -rf "$$tmp"' EXIT; \
	$(HOST_CC) -std=gnu99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -Wall -Wextra -Werror -DG9D3D9_HOST_E2E \
	  -I. -I../graphics -I../../include -I"$(CORE_DIR)" -I"$(CORE_DIR)/d3d" \
	  host_e2e.c d3d9.c -lm -o "$$tmp/d3d9_host_e2e"; \
	$(PYTHON) -B verify_d3d9.py \
	  --build-dir "$(BUILDDIR)" \
	  --core-dir "$(CORE_DIR)" \
	  --cc32 "$(CC32)" \
	  --objdump "$(OBJDUMP)" \
	  --run-e2e "$$tmp/d3d9_host_e2e" \
	  --report-json "$$tmp/d3d9_e2e_report.json"; \
	cp "$$tmp/d3d9_e2e_report.json" "$(BUILDDIR)/d3d9_e2e_report.json"; \
	cat "$$tmp/d3d9_e2e_report.json"

clean:
	rm -f "$(D3D9_DLL)" "$(BUILDDIR)/d3d9_e2e_report.json"
