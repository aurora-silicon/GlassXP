CC32 ?= i686-w64-mingw32-gcc
PYTHON ?= python3
OBJDUMP32 ?= i686-w64-mingw32-objdump

TARGET := ../../build/GXPDRAW.EXE
SRCS := main.c util.c scene.c gl11.c ddraw_d3d7.c d3d8.c d3d9.c seh.S

CFLAGS := -Os -march=i386 -mno-sse -mno-mmx -Wall -Wextra -Werror \
          -ffreestanding -nostdlib -fno-tree-loop-distribute-patterns \
          -fno-asynchronous-unwind-tables -fno-unwind-tables
LDFLAGS := -Wl,--entry,_entry,--subsystem,console:4.0,--major-os-version,4,--minor-os-version,0 \
           -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat
LIBS := -lkernel32 -luser32 -lgdi32

.PHONY: all clean verify

all: $(TARGET)

$(TARGET): $(SRCS) gxpdraw.h
	mkdir -p ../../build
	$(CC32) $(CFLAGS) $(LDFLAGS) -o $@ $(SRCS) $(LIBS)

verify: $(TARGET)
	@echo "=== PE Headers & Imports ==="
	$(OBJDUMP32) -p $(TARGET) | grep -E 'DLL Name:|MajorSubsystem|MinorSubsystem|MajorOperatingSystem|MinorOperatingSystem|Load Configuration' -A 1
	@echo "=== Checking no SSE/MMX instructions ==="
	@if $(OBJDUMP32) -d $(TARGET) | grep -E '\b(xmm|mm[0-7]|movaps|movups|movss|movsd|cmov)\b'; then \
		echo "ERROR: non-i386/SIMD instruction found"; exit 1; \
	else \
		echo "OK: pure i386 + x87 instructions only"; \
	fi
	@echo "=== SHA-256 ==="
	$(PYTHON) -B -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest(),sys.argv[1])' "$(TARGET)"

clean:
	rm -f $(TARGET)
