ifeq ($(origin CC),default)
CC := i686-w64-mingw32-gcc
endif
OBJDUMP ?= i686-w64-mingw32-objdump
NM      ?= i686-w64-mingw32-nm
HOST_CC ?= cc
PYTHON  ?= python3

OUT      ?= ../../build/GXPPANEL.EXE
TEST_DIR ?= $(abspath ../../build/test/panel)
BRIDGE_OUT ?= $(TEST_DIR)/bridge

DDK_INC := $(dir $(shell $(CC) -print-file-name=libntoskrnl.a))../include/ddk

USER_CFLAGS := -std=c99 -Os -march=i486 -mtune=i686 -mno-sse -mno-mmx \
               -Wall -Wextra -Werror -Wpedantic -Wconversion -Wshadow \
               -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables \
               -fno-unwind-tables -fno-ident -fno-tree-loop-distribute-patterns \
               -DWINVER=0x0500 -D_WIN32_WINNT=0x0500 -DWIN32_LEAN_AND_MEAN \
               -I.

USER_LDFLAGS := -nostdlib -s \
                -Wl,--entry,_entry \
                -Wl,--subsystem,console:5.0 \
                -Wl,--major-os-version,5,--minor-os-version,0 \
                -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
                -Wl,--no-insert-timestamp \
                -Wl,--disable-dynamicbase,--disable-nxcompat

USER_LIBS := -lkernel32

KERN_CFLAGS := -isystem "$(DDK_INC)" -Os -march=i586 -mno-sse -mno-mmx -msoft-float \
               -mpreferred-stack-boundary=2 -mincoming-stack-boundary=2 \
               -Wall -Wextra -Werror -Wconversion -Wshadow -ffreestanding \
               -fno-ident -fno-stack-protector -fno-builtin \
               -fno-tree-loop-distribute-patterns \
               -fno-asynchronous-unwind-tables -fno-unwind-tables \
               -D_X86_=1 -D_WIN32_WINNT=0x0500 -DNTDDI_WINVISTA=0x06000000 \
               -DNTDDI_VERSION=0x05000400 -DWINVER=0x0500 -I.

# Strict Windows 2000 SP4 / XP SP3 x86 imported-symbol allowlist (KERNEL32.dll only).
WIN2K_ALLOWED_IMPORTS := \
	CloseHandle CreateFileA DeviceIoControl ExitProcess \
	FlushFileBuffers GetCommandLineA GetLastError GetModuleHandleA \
	GetProcAddress GetStdHandle GetSystemInfo \
	GetTickCount GetVersionExA SetErrorMode SetLastError \
	Sleep WriteFile

.PHONY: all verify verify-user verify-kernel test e2e clean

all: $(OUT)

$(OUT): gxppanel.c panel_abi.h ../../include/gxp.h ../../include/gxp_os.h Makefile ../../include/gxp_boards.h
	mkdir -p "$(dir $(OUT))"
	$(CC) $(USER_CFLAGS) gxppanel.c -o "$(OUT).tmp" $(USER_LDFLAGS) $(USER_LIBS)
	mv -f "$(OUT).tmp" "$(OUT)"

verify-user: $(OUT)
	@set -e; \
	hdr="$$($(OBJDUMP) -p "$(OUT)")"; \
	echo "$$hdr" | grep -q 'file format pei-i386'; \
	echo "$$hdr" | grep -Eq 'BaseOfData[[:space:]]+0*[1-9a-fA-F]'; \
	echo "$$hdr" | grep -q 'Windows CUI'; \
	echo "$$hdr" | grep -Eq 'MajorOSystemVersion[[:space:]]+5$$'; \
	echo "$$hdr" | grep -Eq 'MinorOSystemVersion[[:space:]]+0$$'; \
	echo "$$hdr" | grep -Eq 'MajorSubsystemVersion[[:space:]]+5$$'; \
	echo "$$hdr" | grep -Eq 'MinorSubsystemVersion[[:space:]]+0$$'; \
	dlls="$$(echo "$$hdr" | awk '/DLL Name:/{print $$3}' | sort)"; \
	test "$$dlls" = "KERNEL32.dll" || { echo "ERROR: Unexpected DLLs: $$dlls"; exit 1; }; \
	imps="$$(echo "$$hdr" | awk '/^[[:space:]]+[0-9a-fA-F]+[[:space:]]+<none>[[:space:]]+[0-9a-fA-F]+[[:space:]]+[A-Za-z_][A-Za-z0-9_]*$$/{print $$4}')"; \
	test -n "$$imps" || { echo "ERROR: Failed to parse PE imports"; exit 1; }; \
	if echo "$$hdr" | awk '/The Import Tables/,/PE File Base Relocations/ { if (NF >= 3 && $$3 == "<none>" && $$2 != "<none>") exit 0 } END { exit 1 }'; then \
		echo "ERROR: Unexpected ordinal-only import in $(OUT)"; exit 1; \
	fi; \
	allowed=" $(WIN2K_ALLOWED_IMPORTS) "; \
	for sym in $$imps; do \
		case "$$allowed" in \
			*" $$sym "*) ;; \
			*) echo "ERROR: Unapproved/post-Win2000 import in $(OUT): $$sym"; exit 1 ;; \
		esac; \
	done; \
	dis="$$($(OBJDUMP) -d "$(OUT)")"; \
	if echo "$$dis" | grep -Eiq '\t(in[bwl]?|out[bwl]?|ins[bwd]?|outs[bwd]?)[[:space:]]'; then \
		echo "ERROR: Ring-3 port I/O instruction found in $(OUT)"; exit 1; \
	fi; \
	if echo "$$dis" | grep -Eiq '\b(cmov[a-z]+|rdtsc|cpuid|fcomi[a-z]*|fucomi[a-z]*|ud2|emms|sysenter|syscall|movd|movq|pxor|xmm[0-7]|mm[0-7])\b'; then \
		echo "ERROR: Non-i486 instruction found in $(OUT)"; exit 1; \
	fi; \
	echo "Verified $(OUT): NT 5.0 PE32 CUI, KERNEL32-only, zero CRT, zero ring-3 port I/O"

verify-kernel: panel_kernel.c panel_kernel.h panel_abi.h ../../include/gxp.h Makefile
	@set -e; \
	mkdir -p "$(TEST_DIR)"; \
	for std in -std=c99 -std=gnu11; do \
		obj="$(TEST_DIR)/panel_kernel.o"; \
		$(CC) $$std $(KERN_CFLAGS) -c panel_kernel.c -o "$$obj"; \
		syms="$$($(NM) "$$obj")"; \
		echo "$$syms" | grep -q ' T _GxpPanelStatus$$'; \
		echo "$$syms" | grep -q ' T _GxpPanelStep$$'; \
		echo "$$syms" | grep -q ' T _GxpPanelClose$$'; \
		undef="$$($(NM) -u "$$obj" | awk '{print $$2}' | sort)"; \
		for sym in $$undef; do \
			case "$$sym" in \
				__imp__KeGetCurrentIrql@0|__imp__READ_PORT_ULONG@4|__imp__WRITE_PORT_ULONG@8) ;; \
				*) echo "ERROR: Unexpected kernel import in panel_kernel.o ($$std): $$sym"; exit 1 ;; \
			esac; \
		done; \
		rm -f "$$obj"; \
	done; \
	echo "Verified panel_kernel.c: clean i686 DDK compile (c99/gnu11), HAL-only 32-bit port imports"

verify: verify-user verify-kernel

test: e2e

e2e: verify e2e_host_test.c panel_kernel.c gxppanel.c panel_abi.h panel_kernel.h ../../include/gxp.h verify_panel.py ../../include/gxp_boards.h
	$(PYTHON) -B verify_panel.py \
		--binary "$(OUT)" \
		--host-cc "$(HOST_CC)" \
		--work-dir "$(TEST_DIR)" \
		$(if $(BRIDGE_SYS),--bridge-sys "$(BRIDGE_SYS)",) \
		$(if $(REPORT),--report "$(REPORT)",)

clean:
	rm -f "$(OUT)" "$(OUT).tmp"
