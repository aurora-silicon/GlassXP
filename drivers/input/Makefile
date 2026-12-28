CC32    ?= i686-w64-mingw32-gcc
ifeq ($(origin CC),default)
CC      := $(CC32)
endif
OBJDUMP ?= i686-w64-mingw32-objdump
OUT     ?= ../../build/GXPINPUT.EXE

CFLAGS  := -std=c99 -Os -march=i486 -mtune=i586 -mno-sse -mno-mmx \
           -Wall -Wextra -Werror -Wpedantic -Wconversion -Wshadow \
           -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables \
           -fno-unwind-tables -fno-ident -fno-tree-loop-distribute-patterns \
           -DWINVER=0x0500 -D_WIN32_WINNT=0x0500 -DWIN32_LEAN_AND_MEAN

LDFLAGS := -nostdlib -s \
           -Wl,--subsystem,windows:5.0 \
           -Wl,--major-os-version,5,--minor-os-version,0 \
           -Wl,--major-subsystem-version,5,--minor-subsystem-version,0 \
           -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
           -Wl,-e,_WinMainCRTStartup

LIBS    := -lkernel32 -luser32 -lgdi32 -lshell32 -ladvapi32

# Strict Windows 2000 Pro SP4 (NT 5.0.2195) / Windows XP Pro SP3 (NT 5.1.2600)
# imported-symbol allowlist. Zero CRT, zero IsBadReadPtr, zero XP-only static
# imports (AttachConsole is resolved dynamically via GetProcAddress).
NT50_ALLOWED_IMPORTS := \
	RegCloseKey RegOpenKeyExA RegQueryValueExA \
	GetStockObject \
	CloseHandle CreateFileA CreateMutexA DeviceIoControl ExitProcess \
	FreeConsole GetCommandLineA GetFileAttributesA GetFileType GetLastError \
	GetModuleFileNameA GetModuleHandleA GetPrivateProfileStringA \
	GetProcAddress GetStdHandle GetTickCount GetVersionExA \
	GetWindowsDirectoryA Sleep WriteFile WritePrivateProfileStringA \
	Shell_NotifyIconA \
	AdjustWindowRectEx AppendMenuA CallNextHookEx ClientToScreen CreateIcon \
	CreatePopupMenu CreateWindowExA DefWindowProcA DestroyIcon DestroyMenu \
	DestroyWindow DispatchMessageA EnableWindow FindWindowA \
	GetAsyncKeyState GetClassNameA GetClientRect GetCursorPos GetDlgItem \
	GetKeyboardType GetMessageA GetParent GetScrollInfo GetSystemMetrics \
	GetWindow GetWindowLongA GetWindowRect IsDialogMessageA IsIconic \
	IsWindowEnabled IsWindowVisible KillTimer LoadCursorA MessageBoxA \
	PeekMessageA PostMessageA PostQuitMessage RegisterClassA RegisterHotKey \
	RegisterWindowMessageA SendMessageA SendMessageTimeoutA SetFocus \
	SetForegroundWindow SetTimer SetWindowTextA SetWindowsHookExA \
	ShowWindow SystemParametersInfoA TrackPopupMenu TranslateMessage \
	UnhookWindowsHookEx UnregisterHotKey UpdateWindow WindowFromPoint

.PHONY: all verify clean

all: $(OUT)

$(OUT): gxpinput.c ../../include/gxp.h Makefile
	mkdir -p "$(dir $(OUT))"
	$(CC) $(CFLAGS) gxpinput.c -o $@ $(LDFLAGS) $(LIBS)

verify: $(OUT)
	@$(OBJDUMP) -p "$(OUT)" | grep -E '(file format|BaseOfData|Subsystem|OSystemVersion|DLL Name:)'
	@set -e; \
	hdr="$$($(OBJDUMP) -p "$(OUT)")"; \
	echo "$$hdr" | grep -q 'file format pei-i386'; \
	echo "$$hdr" | grep -Eq 'BaseOfData[[:space:]]+0*[1-9a-fA-F]'; \
	echo "$$hdr" | grep -Eq 'MajorOSystemVersion[[:space:]]+5$$'; \
	echo "$$hdr" | grep -Eq 'MinorOSystemVersion[[:space:]]+0$$'; \
	echo "$$hdr" | grep -Eq 'MajorSubsystemVersion[[:space:]]+5$$'; \
	echo "$$hdr" | grep -Eq 'MinorSubsystemVersion[[:space:]]+0$$'; \
	echo "$$hdr" | grep -q 'Windows GUI'; \
	dlls="$$(echo "$$hdr" | awk '/DLL Name:/{print $$3}' | sort)"; \
	test "$$dlls" = "$$(printf 'ADVAPI32.dll\nGDI32.dll\nKERNEL32.dll\nSHELL32.dll\nUSER32.dll')" || { echo "Unexpected DLLs: $$dlls"; exit 1; }; \
	imps="$$(echo "$$hdr" | awk '/^[[:space:]]+[0-9a-fA-F]+[[:space:]]+<none>[[:space:]]+[0-9a-fA-F]+[[:space:]]+[A-Za-z_][A-Za-z0-9_]*$$/{print $$4}')"; \
	test -n "$$imps" || { echo "ERROR: Failed to parse PE imports"; exit 1; }; \
	if echo "$$hdr" | awk '/The Import Tables/,/PE File Base Relocations/ { if (NF >= 3 && $$3 == "<none>" && $$2 != "<none>") exit 0 } END { exit 1 }'; then \
		echo "ERROR: Unexpected ordinal-only import found in $(OUT)"; exit 1; \
	fi; \
	allowed=" $(NT50_ALLOWED_IMPORTS) "; \
	for sym in $$imps; do \
		case "$$allowed" in \
			*" $$sym "*) ;; \
			*) echo "ERROR: Unapproved/post-Win2k import found: $$sym"; exit 1 ;; \
		esac; \
	done; \
	if $(OBJDUMP) -d "$(OUT)" | grep -Eiq '\b(cmov[a-z]+|rdtsc|cpuid|fcomi[a-z]*|fucomi[a-z]*|ud2|emms|sysenter|syscall|movd|movq|pxor|xmm[0-7]|mm[0-7])\b'; then \
		echo "ERROR: Non-i486 instruction found in $(OUT)"; exit 1; \
	fi; \
	if $(OBJDUMP) -d "$(OUT)" | awk -F'\t' 'NF >= 3 { print $$3 }' | grep -Eiq '(^|[[:space:]])(in|out|ins|outs)[bwl]?([[:space:]]|$$)'; then \
		echo "ERROR: Direct x86 port I/O instruction found in $(OUT)"; exit 1; \
	fi; \
	echo "Verified $(OUT) (NT 5.0 Win2000 SP4 / WinXP SP3 i486 PE32, no CRT, no port I/O, strict Win2k imports)"

clean:
	rm -f "$(OUT)"
