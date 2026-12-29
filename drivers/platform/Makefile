CC32 ?= i686-w64-mingw32-gcc
OBJDUMP32 ?= i686-w64-mingw32-objdump

TARGET := ../../build/GXPPNP.EXE

CFLAGS := -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -nostdlib \
          -fno-tree-loop-distribute-patterns
LDFLAGS := -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
           -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat
LIBS := -lsetupapi -ladvapi32 -lkernel32

.PHONY: all clean check

all: $(TARGET)

$(TARGET): gxppnp.c
	mkdir -p ../../build
	$(CC32) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f $(TARGET)

check: $(TARGET)
	@hdrs=$$($(OBJDUMP32) -p $(TARGET)); \
	printf '%s\n' "$$hdrs" | grep -q "file format pei-i386" || { echo "FAIL: not pei-i386"; exit 1; }; \
	printf '%s\n' "$$hdrs" | grep -Eq "MajorOSystemVersion[[:space:]]+5$$" || { echo "FAIL: OS major != 5"; exit 1; }; \
	printf '%s\n' "$$hdrs" | grep -Eq "MinorOSystemVersion[[:space:]]+0$$" || { echo "FAIL: OS minor != 0"; exit 1; }; \
	printf '%s\n' "$$hdrs" | grep -Eq "MajorSubsystemVersion[[:space:]]+5$$" || { echo "FAIL: subsystem major != 5"; exit 1; }; \
	printf '%s\n' "$$hdrs" | grep -Eq "MinorSubsystemVersion[[:space:]]+0$$" || { echo "FAIL: subsystem minor != 0"; exit 1; }; \
	printf '%s\n' "$$hdrs" | grep -Eq "DllCharacteristics[[:space:]]+00000000$$" || { echo "FAIL: DllCharacteristics != 0"; exit 1; }; \
	dlls=$$(printf '%s\n' "$$hdrs" | awk '/DLL Name:/ {print $$3}' | sort); \
	expected=$$(printf 'ADVAPI32.dll\nKERNEL32.dll\nSETUPAPI.dll'); \
	[ "$$dlls" = "$$expected" ] || { echo "FAIL: unexpected DLL imports:"; printf '%s\n' "$$dlls"; exit 1; }; \
	if printf '%s\n' "$$hdrs" | grep -Eq "(CM_Get_Device_ID|SetupDiGetDeviceInstanceId|CM_Free_Log_Conf([[:space:]]|$$)|CM_Free_Res_Des([[:space:]]|$$)|RegSet|RegCreate|RegDelete|RegGetValue|CreateFile|DeviceIoControl|GetComputerName|GetUserName|CM_MapCrToWin32Err|SetupDiGetDeviceProperty|CM_Get_DevNode_Property)"; then \
		echo "FAIL: forbidden or non-NT5.0 import detected"; \
		exit 1; \
	fi; \
	echo "OK: PE32 i386 NT5.0 header and read-only privacy-safe import audit passed"
