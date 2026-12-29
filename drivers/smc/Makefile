ifeq ($(origin CC),default)
CC      := i686-w64-mingw32-gcc
endif
OBJDUMP ?= i686-w64-mingw32-objdump
PYTHON  ?= python3
HOST_CC ?= cc
OUT     ?= ../../build/GXPSMC.EXE

CFLAGS  := -std=c99 -Os -march=i486 -mtune=i686 -mno-sse -mno-mmx \
           -Wall -Wextra -Werror -Wpedantic -Wconversion -Wshadow \
           -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables \
           -fno-unwind-tables -fno-ident -fno-tree-loop-distribute-patterns \
           -DWINVER=0x0500 -D_WIN32_WINNT=0x0500 -DWIN32_LEAN_AND_MEAN

LDFLAGS := -nostdlib -s \
           -Wl,--entry,_entry \
           -Wl,--subsystem,console:5.0 \
           -Wl,--major-os-version,5,--minor-os-version,0 \
           -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
           -Wl,--no-insert-timestamp \
           -Wl,--disable-dynamicbase,--disable-nxcompat

LIBS    := -lkernel32 -luser32 -lgdi32 -lshell32

.PHONY: all verify e2e clean

all: $(OUT)

$(OUT): gxpsmc.c ../../include/gxp.h ../../include/gxp_os.h Makefile
	mkdir -p "$(dir $(OUT))"
	$(CC) $(CFLAGS) gxpsmc.c -o $@ $(LDFLAGS) $(LIBS)

verify: $(OUT)
	@$(OBJDUMP) -p "$(OUT)" | grep -E '(file format|BaseOfData|Subsystem|OSystemVersion|DllCharacteristics|DLL Name:)'
	@set -e; \
	hdr="$$($(OBJDUMP) -p "$(OUT)")"; \
	echo "$$hdr" | grep -q 'file format pei-i386'; \
	echo "$$hdr" | grep -Eq 'BaseOfData[[:space:]]+0*[1-9a-fA-F]'; \
	echo "$$hdr" | grep -Eq 'MajorOSystemVersion[[:space:]]+5$$'; \
	echo "$$hdr" | grep -Eq 'MinorOSystemVersion[[:space:]]+0$$'; \
	echo "$$hdr" | grep -Eq 'MajorSubsystemVersion[[:space:]]+5$$'; \
	echo "$$hdr" | grep -Eq 'MinorSubsystemVersion[[:space:]]+0$$'; \
	echo "$$hdr" | grep -q 'Windows CUI'; \
	dlls="$$(echo "$$hdr" | awk '/DLL Name:/{print $$3}' | sort)"; \
	test "$$dlls" = "$$(printf 'GDI32.dll\nKERNEL32.dll\nSHELL32.dll\nUSER32.dll')" || { echo "Unexpected DLLs: $$dlls"; exit 1; }; \
	if echo "$$hdr" | grep -Eq '\b(AttachConsole|GetTickCount64|IsWow64Process|GetNativeSystemInfo|WTSRegisterSessionNotification|RegGetValueA|msvcrt)\b'; then \
		echo "ERROR: Post-Win2000 or CRT import found in $(OUT)"; exit 1; \
	fi; \
	dis="$$($(OBJDUMP) -d "$(OUT)")"; \
	if echo "$$dis" | grep -Eiq '\b(cmov[a-z]+|rdtsc|cpuid|fcomi[a-z]*|fucomi[a-z]*|ud2|emms|sysenter|syscall|movd|movq|pxor|xmm[0-7]|mm[0-7])\b'; then \
		echo "ERROR: Non-i486 instruction found in $(OUT)"; exit 1; \
	fi; \
	if echo "$$dis" | grep -Eiq '\t(in[bwl]?|out[bwl]?|ins[bwd]?|outs[bwd]?)[[:space:]]'; then \
		echo "ERROR: Direct port I/O instruction found in $(OUT)"; exit 1; \
	fi; \
	echo "Verified $(OUT) (Win2000 SP4 + XP SP3 i486 PE32, no CRT, read-only IOCTL)"

e2e: verify
	$(PYTHON) -B verify_smc.py --host-cc "$(HOST_CC)" --binary "$(OUT)" $(if $(REPORT),--report "$(REPORT)",)

clean:
	rm -f "$(OUT)"
