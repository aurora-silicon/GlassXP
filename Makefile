CC32 ?= i686-w64-mingw32-gcc
PYTHON ?= python3
GLASSXP_TARGET ?= unknown
export CC32 PYTHON
export PYTHONDONTWRITEBYTECODE := 1
COMPONENTS := bridge smc input network wifi display platform panel
.PHONY: all $(COMPONENTS) render graphics package graphics-package inventory devices early verify

all: build/GXPBUS.EXE $(COMPONENTS) render

include tools/lab/smp64.mk
include tools/x64.mk

.PHONY: xp64
xp64: build/GXPBUS.EXE build/x64/GXPBUS64.EXE $(COMPONENTS) render x64-drivers smp64
	$(PYTHON) -B tools/package.py --amd64
	$(PYTHON) -B tools/package.py --amd64 --verify

.PHONY: desktop-check
desktop-check: build/GXPDESK.EXE build/GXPOBS.EXE build/GXPGAME.EXE build/GXPFPS.EXE build/GXPSMP.EXE

build/GXPSMP.EXE: tools/lab/smp.c Makefile
	mkdir -p build
	$(CC32) -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -fno-builtin -nostdlib \
	  -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
	  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
	  -o $@ $< -lkernel32 -luser32

build/GXPFPS.EXE: tools/lab/bench.c include/gxp_os.h Makefile
	mkdir -p build
	$(CC32) -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -nostdlib \
	  -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
	  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
	  -o $@ $< -lkernel32 -luser32 -lgdi32

build/GXPGAME.EXE: tools/lab/game.c include/gxp_os.h Makefile
	mkdir -p build
	$(CC32) -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -nostdlib \
	  -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
	  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
	  -o $@ $< -lkernel32 -luser32

build/GXPOBS.EXE: CPPFLAGS += -DGXP_OBSERVER
build/GXPDESK.EXE build/GXPOBS.EXE: tools/lab/desktop.c Makefile
	mkdir -p build
	$(CC32) -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -nostdlib \
	  -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
	  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
	  $(CPPFLAGS) -o $@ $< -ladvapi32 -lkernel32 -luser32

build/GXPBUS.EXE: tools/gxpbus.c Makefile
	mkdir -p build
	$(CC32) -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -nostdlib \
	  -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
	  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
	  -o $@ $< -ladvapi32 -lkernel32

build/x64/GXPBUS64.EXE: tools/gxpbus.c Makefile
	mkdir -p $(dir $@)
	$(CC64) -Os -Wall -Wextra -Werror -ffreestanding -nostdlib -mno-red-zone \
	  -Wl,--entry,entry,--subsystem,console:5.2,--major-os-version,5,--minor-os-version,2 \
	  -Wl,--no-insert-timestamp,--disable-high-entropy-va,--disable-dynamicbase,--nxcompat \
	  -o $@ $< -ladvapi32 -lkernel32

$(COMPONENTS) graphics:
	$(MAKE) -C drivers/$@ all

render:
	$(MAKE) -C tools/render all

package: all
	$(PYTHON) -B tools/package.py

.PHONY: d3d8 d3d9
d3d8 d3d9: graphics
	$(MAKE) -C drivers/$@ all

graphics-package: d3d8 d3d9
	$(PYTHON) -B tools/package.py --graphics

devices:
	$(PYTHON) -B tools/devices/devices.py --target "$(GLASSXP_TARGET)"

inventory: build/GXPBUS.EXE
	$(PYTHON) -B tools/devices/inventory.py --target "$(GLASSXP_TARGET)"

.PHONY: inventory-xp64
inventory-xp64: build/x64/GXPBUS64.EXE
	$(PYTHON) -B tools/devices/inventory.py --target "$(GLASSXP_TARGET)" \
	  --guest winxp-sp2-amd64 --probe $<

early: bridge
	$(MAKE) -C drivers/bridge early

verify: package graphics-package early desktop-check xp64 x64-verify
	$(PYTHON) -B tools/devices/profiles.py --check
	$(PYTHON) -B tools/package.py --verify
	$(PYTHON) -B tools/package.py --graphics --verify
	$(MAKE) -C drivers/platform check
	$(MAKE) -C drivers/input verify
	$(PYTHON) -B drivers/input/run_e2e.py --work-dir results/input
	$(MAKE) -C drivers/network e2e REPORT="$(abspath build/network-report.json)"
	$(MAKE) -C drivers/smc e2e REPORT="$(abspath build/smc-report.json)"
	$(MAKE) -C drivers/display verify
	$(MAKE) -C drivers/panel e2e TEST_DIR="$(abspath results/panel)" BRIDGE_SYS="$(abspath build/GXP.SYS)"
	$(MAKE) -C drivers/wifi verify test TEST_DIR="$(abspath results/wifi)"
	$(MAKE) -C drivers/graphics e2e
	$(MAKE) -C drivers/d3d8 e2e
	$(MAKE) -C drivers/d3d9 e2e
	$(MAKE) -C tools/render verify
