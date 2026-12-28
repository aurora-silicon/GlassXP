CC32 ?= i686-w64-mingw32-gcc

build/GXPBUS.EXE: tools/gxpbus.c
	mkdir -p build
	$(CC32) -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -nostdlib \
	  -Wl,--entry,_entry,--subsystem,console:4.0,--major-os-version,4,--minor-os-version,0 \
	  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
	  -o $@ $< -ladvapi32 -lkernel32
