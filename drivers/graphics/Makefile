CC32        ?= i686-w64-mingw32-gcc
DLLTOOL     ?= i686-w64-mingw32-dlltool
WINDRES     ?= i686-w64-mingw32-windres
OBJDUMP     ?= i686-w64-mingw32-objdump
NM          ?= i686-w64-mingw32-nm
HOST_CC     ?= cc
PYTHON      ?= python3

CORE_DIR    := core
BUILDDIR    := ../../build/graphics

DDK_INC ?= $(shell $(CC32) -print-search-dirs | awk '/^libraries:/{sub(/^libraries: =/,""); split($$0,a,":"); for(i in a){print a[i]"../include/ddk"}}' | while read p; do if [ -f "$$p/ntddk.h" ]; then (cd "$$p" && pwd); break; fi; done)

NT5_DEFS := -DWINVER=0x0500 -D_WIN32_WINNT=0x0500 -DWIN32_LEAN_AND_MEAN

BASE_CFLAGS := -Os -march=i486 -mtune=i486 -mno-sse -mno-mmx \
               -Wall -Wextra -Werror \
               -ffreestanding -fno-builtin -fno-stack-protector \
               -fno-asynchronous-unwind-tables -fno-unwind-tables \
               -fno-ident -fno-tree-loop-distribute-patterns

KERNEL_CFLAGS := -std=gnu99 $(BASE_CFLAGS) -msoft-float -mno-80387 \
                 -I"$(DDK_INC)" -I"$(CORE_DIR)"

USER_CFLAGS := -std=gnu99 $(BASE_CFLAGS) -Wconversion -Wshadow $(NT5_DEFS) \
               -I"$(CORE_DIR)"

GL_CFLAGS := -std=c99 $(BASE_CFLAGS) -Wpedantic -Wconversion -Wshadow $(NT5_DEFS) \
             -I"$(CORE_DIR)/gl" -I"$(CORE_DIR)"

D3D_CFLAGS := -std=gnu99 $(BASE_CFLAGS) -Wconversion -Wshadow $(NT5_DEFS) \
              -I"$(CORE_DIR)/d3d" -I"$(CORE_DIR)"

DDRAW_CFLAGS := -std=gnu99 $(BASE_CFLAGS) -Wconversion -Wshadow $(NT5_DEFS) \
                -I"$(CORE_DIR)/ddraw" -I"$(CORE_DIR)"

COMMON_GUI_LD := -nostdlib -s \
                 -Wl,--subsystem,windows:5.0 \
                 -Wl,--major-os-version,5,--minor-os-version,0 \
                 -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
                 -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat

COMMON_CON_LD := -nostdlib -s \
                 -Wl,--subsystem,console:5.0 \
                 -Wl,--major-os-version,5,--minor-os-version,0 \
                 -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
                 -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat

EXTRA_WGL_EXPORTS := \
  wglCopyContext@12 \
  wglCreateLayerContext@8 \
  wglDescribeLayerPlane@20 \
  wglGetDefaultProcAddress@4 \
  wglGetLayerPaletteEntries@20 \
  wglRealizeLayerPalette@12 \
  wglSetLayerPaletteEntries@20 \
  wglShareLists@8 \
  wglSwapLayerBuffers@8 \
  wglSwapMultipleBuffers@8 \
  wglUseFontBitmapsA@16 \
  wglUseFontBitmapsW@16 \
  wglUseFontOutlinesA@32 \
  wglUseFontOutlinesW@32

KERNEL_OBJ   := $(BUILDDIR)/gpu_kernel.o
GPU_DLL      := $(BUILDDIR)/GXPGPU.DLL
GPU_LIB      := $(BUILDDIR)/libgxpgpu.a
G9GL_DLL     := $(BUILDDIR)/G9XGL.DLL
G9GL_LIB     := $(BUILDDIR)/libg9xgl.a
OGL32_DLL    := $(BUILDDIR)/OPENGL32.DLL
D3D_DLL      := $(BUILDDIR)/G9XD3D.DLL
D3D_LIB      := $(BUILDDIR)/libg9xd3d.a
DDRAW_VER_O  := $(BUILDDIR)/ddraw_ver.o
DDRAW_DLL    := $(BUILDDIR)/DDRAW.DLL
DDRAW_LIB    := $(BUILDDIR)/libddraw.a
PROBE_EXE    := $(BUILDDIR)/GXPGPU.EXE
GLCHK_EXE    := $(BUILDDIR)/GXPGLCHK.EXE
DDCHK_EXE    := $(BUILDDIR)/GXPDDCHK.EXE
E2E_BIN      := $(BUILDDIR)/host_e2e
E2E_STACK    := $(BUILDDIR)/host_stack_e2e
E2E_REPORT   := $(BUILDDIR)/e2e_report.json

.PHONY: all verify e2e clean

all: $(KERNEL_OBJ) $(GPU_DLL) $(GPU_LIB) $(G9GL_DLL) $(G9GL_LIB) \
     $(OGL32_DLL) $(D3D_DLL) $(D3D_LIB) $(DDRAW_DLL) $(DDRAW_LIB) \
     $(PROBE_EXE) $(GLCHK_EXE) $(DDCHK_EXE)

$(KERNEL_OBJ): gpu_kernel.c gpu_kernel.h gxp_gpu_abi.h ../../include/gxp.h \
               $(CORE_DIR)/protocol.h $(CORE_DIR)/draw_types.h \
               $(CORE_DIR)/geometry.h $(CORE_DIR)/geometry_light.h Makefile
	@test -n "$(DDK_INC)" && test -f "$(DDK_INC)/ntddk.h" || \
	  { echo "ERROR: Could not locate MinGW include/ddk/ntddk.h (set DDK_INC=...)"; exit 1; }
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(KERNEL_CFLAGS) -c gpu_kernel.c -o $@

$(GPU_DLL): gxp_gpu_client.c gxp_gpu_abi.h gxpgpu.def ../../include/gxp.h \
            $(CORE_DIR)/protocol.h $(CORE_DIR)/g9xgpu.h \
            $(CORE_DIR)/draw_types.h $(CORE_DIR)/geometry.h \
            $(CORE_DIR)/geometry_light.h Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(USER_CFLAGS) -shared gxp_gpu_client.c gxpgpu.def -o $@ \
	  $(COMMON_GUI_LD) -Wl,--image-base,0x6f240000 \
	  -Wl,--entry,_DllMainCRTStartup@12,--out-implib,$(GPU_LIB) \
	  -lgdi32 -lkernel32

$(GPU_LIB): $(GPU_DLL) gxpgpu.def
	@test -s "$@" || $(DLLTOOL) -d gxpgpu.def -D GXPGPU.DLL -l "$@"

# Apply the NT 5 DirectDraw patch to a build-directory copy of the local core
# source so both the NT DLL and the host stack exercise share the exact output.
$(BUILDDIR)/ddraw.c: $(CORE_DIR)/ddraw/ddraw.c ddraw_nt5.patch ddraw_blit.inc
	mkdir -p "$(BUILDDIR)"
	cp "$<" "$@.tmp"
	chmod u+w "$@.tmp"
	patch -s -F 0 "$@.tmp" < ddraw_nt5.patch
	mv "$@.tmp" "$@"

$(BUILDDIR)/ddraw_ver.rc: $(CORE_DIR)/ddraw/ddraw_ver.rc
	mkdir -p "$(BUILDDIR)"
	sed 's/Glass9x/GlassXP/g' "$<" > "$@"

$(G9GL_DLL): gl_nt5.c $(GPU_LIB) $(CORE_DIR)/gl/g9xgl.c $(CORE_DIR)/gl/g9xgl.def \
             $(CORE_DIR)/g9xgpu.h $(CORE_DIR)/protocol.h $(CORE_DIR)/sampling.h \
             $(CORE_DIR)/sample_math.h $(CORE_DIR)/geometry.h \
             $(CORE_DIR)/geometry_light.h $(CORE_DIR)/draw_types.h \
             $(CORE_DIR)/lighting_math.h $(wildcard $(CORE_DIR)/gl/*.h) Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(GL_CFLAGS) -shared "gl_nt5.c" "$(CORE_DIR)/gl/g9xgl.def" \
	  -o $@ $(COMMON_GUI_LD) -Wl,--image-base,0x69200000 \
	  -Wl,--kill-at -Wl,-e,_DllMainCRTStartup@12 \
	  $(GPU_LIB) -lgdi32 -luser32 -lkernel32

$(G9GL_LIB): $(CORE_DIR)/gl/g9xgl.def Makefile
	mkdir -p "$(BUILDDIR)"
	$(DLLTOOL) --kill-at -d "$(CORE_DIR)/gl/g9xgl.def" -D G9XGL.DLL -l $@

$(OGL32_DLL): gl_nt5.c $(GPU_LIB) $(CORE_DIR)/gl/g9xgl.c $(CORE_DIR)/gl/g9xgl.def \
              $(CORE_DIR)/compat/compat_wgl.c $(CORE_DIR)/g9xgpu.h \
              $(CORE_DIR)/protocol.h $(CORE_DIR)/sampling.h \
              $(CORE_DIR)/sample_math.h $(CORE_DIR)/geometry.h \
              $(CORE_DIR)/geometry_light.h $(CORE_DIR)/draw_types.h \
              $(CORE_DIR)/lighting_math.h $(wildcard $(CORE_DIR)/gl/*.h) Makefile
	mkdir -p "$(BUILDDIR)"
	@set -e; \
	tmp="$$(mktemp -d)"; \
	trap 'rm -rf "$$tmp"' EXIT; \
	awk -v extra="$(EXTRA_WGL_EXPORTS)" ' \
	  BEGIN { \
	    print "LIBRARY OPENGL32.DLL"; \
	    print "EXPORTS"; \
	    n_extra = split(extra, ex, /[ \t]+/); \
	  } \
	  { \
	    line = $$0; sub(/\r$$/, "", line); \
	    if (line ~ /^[ \t]*$$/ || line ~ /^[ \t]*;/ || line ~ /^[ \t]*(LIBRARY|EXPORTS)([ \t]|$$)/) next; \
	    gsub(/^[ \t]+|[ \t]+$$/, "", line); \
	    sym = line; sub(/@[0-9]+$$/, "", sym); \
	    if (sym ~ /^g9gl/) next; \
	    seen[sym] = 1; \
	    print "  " line; \
	  } \
	  END { \
	    for (i = 1; i <= n_extra; i++) { \
	      if (ex[i] == "") continue; \
	      sym = ex[i]; sub(/@[0-9]+$$/, "", sym); \
	      if (!(sym in seen)) { \
	        print "  " ex[i]; \
	        print "#define COMPAT_NEED_" sym " 1" > hdr; \
	      } \
	    } \
	  } \
	' hdr="$$tmp/compat_wgl_defs.h" "$(CORE_DIR)/gl/g9xgl.def" > "$$tmp/opengl32.def"; \
	touch "$$tmp/compat_wgl_defs.h"; \
	$(CC32) $(GL_CFLAGS) -I"$$tmp" \
	  "gl_nt5.c" "$(CORE_DIR)/compat/compat_wgl.c" "$$tmp/opengl32.def" \
	  -o "$@" -shared $(COMMON_GUI_LD) -Wl,--image-base,0x69400000 \
	  -Wl,--kill-at -Wl,-e,_DllMainCRTStartup@12 \
	  $(GPU_LIB) -lgdi32 -luser32 -lkernel32

$(D3D_DLL): $(GPU_LIB) $(CORE_DIR)/d3d/g9xd3d.c $(CORE_DIR)/d3d/g9xd3d.def \
            $(CORE_DIR)/g9xgpu.h $(CORE_DIR)/rgb565.h $(CORE_DIR)/sampling.h \
            $(CORE_DIR)/sample_math.h $(CORE_DIR)/geometry.h \
            $(CORE_DIR)/geometry_light.h $(CORE_DIR)/draw_types.h \
            $(CORE_DIR)/protocol.h $(CORE_DIR)/lighting_math.h \
            $(wildcard $(CORE_DIR)/d3d/*.h) Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(D3D_CFLAGS) -shared "$(CORE_DIR)/d3d/g9xd3d.c" "$(CORE_DIR)/d3d/g9xd3d.def" \
	  -o $@ $(COMMON_GUI_LD) -Wl,--image-base,0x69300000 \
	  -Wl,--kill-at -Wl,-e,_DllMain@12 \
	  $(GPU_LIB) -lkernel32

$(D3D_LIB): $(CORE_DIR)/d3d/g9xd3d.def Makefile
	mkdir -p "$(BUILDDIR)"
	$(DLLTOOL) -k -d "$(CORE_DIR)/d3d/g9xd3d.def" -D G9XD3D.DLL -l $@

$(DDRAW_VER_O): $(BUILDDIR)/ddraw_ver.rc $(CORE_DIR)/ddraw/ddraw_ver.rc Makefile
	mkdir -p "$(BUILDDIR)"
	$(WINDRES) -O coff -i "$(BUILDDIR)/ddraw_ver.rc" -o $@

$(DDRAW_DLL): $(BUILDDIR)/ddraw.c $(GPU_LIB) $(DDRAW_VER_O) \
              $(CORE_DIR)/ddraw/ddraw.c $(CORE_DIR)/ddraw/vidmem.c \
              $(CORE_DIR)/ddraw/ddraw.def $(CORE_DIR)/rgb565.h \
              $(CORE_DIR)/ddraw/surface_legacy.inc $(CORE_DIR)/ddraw/ddraw4.inc \
              $(CORE_DIR)/ddraw/d3d3_legacy.inc $(CORE_DIR)/g9xgpu.h \
              $(CORE_DIR)/d3d/g9xd3d.h $(wildcard $(CORE_DIR)/ddraw/*.h) Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(DDRAW_CFLAGS) -I. -shared "$(BUILDDIR)/ddraw.c" \
	  "$(CORE_DIR)/ddraw/vidmem.c" $(DDRAW_VER_O) "$(CORE_DIR)/ddraw/ddraw.def" \
	  -o $@ $(COMMON_GUI_LD) -Wl,--image-base,0x69500000 \
	  -Wl,--kill-at -Wl,-e,_DllMain@12 \
	  $(GPU_LIB) -lgdi32 -luser32 -lkernel32

$(DDRAW_LIB): $(CORE_DIR)/ddraw/ddraw.def Makefile
	mkdir -p "$(BUILDDIR)"
	$(DLLTOOL) -k -d "$(CORE_DIR)/ddraw/ddraw.def" -D DDRAW.DLL -l $@

$(PROBE_EXE): gxp_probe.c gxp_gpu_abi.h ../../include/gxp.h ../../include/gxp_os.h \
              $(CORE_DIR)/protocol.h $(CORE_DIR)/g9xgpu.h Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) $(USER_CFLAGS) gxp_probe.c -o $@ \
	  $(COMMON_CON_LD) -Wl,--entry,_entry \
	  -lgdi32 -luser32 -lkernel32

$(GLCHK_EXE): gxp_glchk.c ../../include/gxp_os.h Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) -std=gnu99 $(BASE_CFLAGS) -Wconversion -Wshadow $(NT5_DEFS) \
	  gxp_glchk.c -o $@ $(COMMON_CON_LD) -Wl,--entry,_entry \
	  -lopengl32 -lgdi32 -luser32 -lkernel32

$(DDCHK_EXE): $(DDRAW_LIB) gxp_ddchk.c ../../include/gxp_os.h Makefile
	mkdir -p "$(BUILDDIR)"
	$(CC32) -std=gnu99 $(BASE_CFLAGS) -Wconversion -Wshadow $(NT5_DEFS) \
	  gxp_ddchk.c -o $@ $(COMMON_CON_LD) -Wl,--entry,_entry \
	  $(DDRAW_LIB) -luser32 -lkernel32

verify: all
	$(PYTHON) -B verify_build.py \
	  --build-dir "$(BUILDDIR)" \
	  --core-dir "$(CORE_DIR)" \
	  --cc32 "$(CC32)" \
	  --objdump "$(OBJDUMP)" \
	  --nm "$(NM)" \
	  --ddk-inc "$(DDK_INC)"

$(E2E_BIN): host_e2e.c gpu_kernel.c gpu_kernel.h gxp_gpu_client.c \
            gxp_gpu_abi.h ../../include/gxp.h \
            $(CORE_DIR)/protocol.h $(CORE_DIR)/draw_types.h \
            $(CORE_DIR)/geometry.h $(CORE_DIR)/geometry_light.h \
            $(CORE_DIR)/geometry_clip.h $(CORE_DIR)/geometry_engine.h \
            $(CORE_DIR)/state.h $(CORE_DIR)/raster.h $(CORE_DIR)/render.h \
            $(CORE_DIR)/sample_math.h $(CORE_DIR)/g9xgpu.h Makefile
	mkdir -p "$(BUILDDIR)"
	$(HOST_CC) -std=gnu99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -Wall -Wextra -Werror -I"$(CORE_DIR)" \
	  host_e2e.c -o $@

$(E2E_STACK): $(BUILDDIR)/ddraw.c host_stack_e2e.c gpu_kernel.c gpu_kernel.h gxp_gpu_client.c \
              gxp_gpu_abi.h ../../include/gxp.h \
              $(CORE_DIR)/ddraw/ddraw.c $(CORE_DIR)/ddraw/host_win32_shim.h \
              $(CORE_DIR)/protocol.h $(CORE_DIR)/state.h \
              $(CORE_DIR)/raster.h $(CORE_DIR)/render.h Makefile
	mkdir -p "$(BUILDDIR)"
	$(HOST_CC) -std=gnu99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -Wall -Wextra -Werror \
	  -I"$(BUILDDIR)" -I. -I"$(CORE_DIR)" -I"$(CORE_DIR)/ddraw" \
	  host_stack_e2e.c -o $@

e2e: verify $(E2E_BIN) $(E2E_STACK)
	$(PYTHON) -B verify_build.py \
	  --build-dir "$(BUILDDIR)" \
	  --core-dir "$(CORE_DIR)" \
	  --cc32 "$(CC32)" \
	  --objdump "$(OBJDUMP)" \
	  --nm "$(NM)" \
	  --ddk-inc "$(DDK_INC)" \
	  --run-e2e "$(E2E_BIN)" \
	  --run-stack-e2e "$(E2E_STACK)" \
	  --report-json "$(E2E_REPORT)"

clean:
	rm -rf "$(BUILDDIR)"
