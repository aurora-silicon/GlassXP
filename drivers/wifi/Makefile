ifeq ($(origin CC),default)
CC := i686-w64-mingw32-gcc
endif
OBJDUMP ?= i686-w64-mingw32-objdump
NM      ?= i686-w64-mingw32-nm
HOST_CC ?= cc

OUT      ?= ../../build/GXPWIFI.EXE
TEST_DIR ?= $(abspath ../../build/test/wifi)

DDK_INC := $(dir $(shell $(CC) -print-file-name=libntoskrnl.a))../include/ddk

USER_SRCS := gxpwifi.c wifi_logic.c bridge.c tray.c traytest.c radiotest.c
USER_HDRS := wifi_abi.h wifi_logic.h bridge.h tray.h traytest.h radiotest.h ../../include/gxp.h

USER_CFLAGS := -std=c99 -Os -march=i386 -mtune=i686 -mno-sse -mno-mmx \
               -Wall -Wextra -Werror \
               -fno-ident -fno-stack-protector -fno-builtin \
               -fno-tree-loop-distribute-patterns \
               -fno-asynchronous-unwind-tables -fno-unwind-tables \
               -DWINVER=0x0500 -D_WIN32_WINNT=0x0500 -DWIN32_LEAN_AND_MEAN \
               -I.

USER_LDFLAGS := -mwindows -s -march=i386 -nostdlib \
                -Wl,--subsystem,windows:5.0 \
                -Wl,--major-os-version,5,--minor-os-version,0 \
                -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
                -Wl,--no-insert-timestamp \
                -Wl,--disable-dynamicbase,--disable-nxcompat \
                -Wl,-e,_WinMainCRTStartup

USER_LIBS := -lkernel32 -luser32 -lgdi32 -lshell32

KERN_CFLAGS := -Os -march=i386 -mtune=i686 -mno-sse -mno-mmx \
               -Wall -Wextra -Werror -ffreestanding \
               -fno-ident -fno-stack-protector -fno-builtin \
               -fno-tree-loop-distribute-patterns \
               -fno-asynchronous-unwind-tables -fno-unwind-tables \
               -I"$(DDK_INC)" -I.

# Strict Windows 2000 SP4 / XP SP3 x86 imported-symbol allowlist (no CRT, no XP-only APIs).
WIN2K_ALLOWED_IMPORTS := \
	CloseHandle CreateFileA CreateMutexA DeviceIoControl ExitProcess \
	GetCommandLineA GetLastError GetModuleHandleA GetTickCount \
	SetErrorMode Sleep \
	lstrcmpA lstrcpynA lstrlenA \
	CreateSolidBrush DeleteObject ExtTextOutA GetStockObject \
	GetTextMetricsA SelectObject \
	AppendMenuA CreateIcon CreatePopupMenu CreateWindowExA DefWindowProcA \
	DestroyIcon DestroyMenu DestroyWindow DispatchMessageA DrawFocusRect \
	EnableWindow FillRect FindWindowA FindWindowExA FrameRect GetClientRect \
	GetCursorPos GetDC GetFocus GetMessageA GetSysColor GetSysColorBrush \
	GetSystemMetrics GetWindowRect GetWindowTextA GetWindowTextLengthA \
	InvalidateRect IsChild IsDialogMessageA IsIconic IsWindow \
	IsWindowEnabled IsWindowVisible KillTimer LoadCursorA LoadIconA \
	MessageBoxA MoveWindow PeekMessageA PostMessageA PostQuitMessage \
	RegisterClassA RegisterWindowMessageA ReleaseDC SendMessageA SendMessageTimeoutA SetBkColor \
	SetFocus SetForegroundWindow SetTextColor SetTimer SetWindowTextA \
	ShowWindow SystemParametersInfoA TrackPopupMenu TranslateMessage \
	UpdateWindow wsprintfA \
	Shell_NotifyIconA

.PHONY: all verify verify-user verify-kernel test clean

all: $(OUT)

$(OUT): $(USER_SRCS) $(USER_HDRS) Makefile
	mkdir -p "$(dir $(OUT))"
	$(CC) $(USER_CFLAGS) $(USER_SRCS) -o "$(OUT).tmp" $(USER_LDFLAGS) $(USER_LIBS)
	mv -f "$(OUT).tmp" "$(OUT)"

verify-user: $(OUT)
	@set -e; \
	hdr="$$($(OBJDUMP) -p "$(OUT)")"; \
	echo "$$hdr" | grep -q 'file format pei-i386'; \
	echo "$$hdr" | grep -q 'Windows GUI'; \
	echo "$$hdr" | grep -Eq 'MajorOSystemVersion[[:space:]]+5$$'; \
	echo "$$hdr" | grep -Eq 'MinorOSystemVersion[[:space:]]+0$$'; \
	echo "$$hdr" | grep -Eq 'MajorSubsystemVersion[[:space:]]+5$$'; \
	echo "$$hdr" | grep -Eq 'MinorSubsystemVersion[[:space:]]+0$$'; \
	dlls="$$(echo "$$hdr" | awk '/DLL Name:/{print $$3}' | sort)"; \
	test "$$dlls" = "$$(printf 'GDI32.dll\nKERNEL32.dll\nSHELL32.dll\nUSER32.dll')" || \
		{ echo "ERROR: Unexpected DLLs: $$dlls"; exit 1; }; \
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
	if echo "$$dis" | grep -Eiq '\t(in|out|insb|insw|insl|outsb|outsw|outsl)\b'; then \
		echo "ERROR: Ring-3 port I/O instruction found in $(OUT)"; exit 1; \
	fi; \
	if echo "$$dis" | grep -Eiq '\b(cmov[a-z]+|rdtsc|cpuid|fcomi[a-z]*|fucomi[a-z]*|ud2|emms|sysenter|syscall|movd|movq|pxor|xmm[0-7]|mm[0-7])\b'; then \
		echo "ERROR: Unsupported ISA instruction found in $(OUT)"; exit 1; \
	fi; \
	echo "Verified $(OUT): NT 5.0 PE32 GUI, no CRT, strict Win2000/XP imports, zero ring-3 port I/O"

verify-kernel: wifi_kernel.c wifi_kernel.h wifi_abi.h ../../include/gxp.h Makefile
	@set -e; \
	mkdir -p "$(TEST_DIR)"; \
	for std in -std=c99 -std=gnu99; do \
		obj="$(TEST_DIR)/wifi_kernel.o"; \
		$(CC) $$std $(KERN_CFLAGS) -c wifi_kernel.c -o "$$obj"; \
		syms="$$($(NM) "$$obj")"; \
		echo "$$syms" | grep -q ' T _GxpWifi$$'; \
		echo "$$syms" | grep -q ' T _GxpWifiClose$$'; \
		undef="$$($(NM) -u "$$obj")"; \
		test -z "$$undef" || { echo "ERROR: Undefined symbols in wifi_kernel.o ($$std): $$undef"; exit 1; }; \
		rm -f "$$obj"; \
	done; \
	echo "Verified wifi_kernel.c: clean i686 DDK compile (c99/gnu99), exports _GxpWifi/_GxpWifiClose, zero external imports"

verify: verify-user verify-kernel

test: e2e_host_test.c wifi_kernel.c bridge.c wifi_logic.c radiotest.c wifi_abi.h wifi_kernel.h bridge.h wifi_logic.h radiotest.h ../../include/gxp.h
	mkdir -p "$(TEST_DIR)"
	$(HOST_CC) -std=c99 -O2 -Wall -Wextra -Werror \
		-DGXP_WIFI_HOST_TEST -I./test_inc -I. \
		e2e_host_test.c wifi_kernel.c bridge.c wifi_logic.c radiotest.c \
		-o "$(TEST_DIR)/e2e_host_test"
	"$(TEST_DIR)/e2e_host_test" --report "$(TEST_DIR)/e2e-host-report.json"

clean:
	rm -f "$(OUT)" "$(OUT).tmp"
