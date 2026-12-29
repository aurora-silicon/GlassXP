/* SPDX-License-Identifier: MIT
 * The G15C program, loader and direct launch come from the same offline
 * Mesa invocation. The guest never supplies instructions or GPU addresses.
 */
#include "g9_dispatch.h"
#include "g9_submit.h"
#include "protocol.h"
#include "g9_code.h"
#include <string.h>

_Static_assert(sizeof(g9_code) <= G9_LOADER_OFF, "kernel overlaps loader");
_Static_assert(G9_LOADER_OFF + sizeof(g9_loader) <= G9_USC_HELPER_PA_OFFSET,
               "loader overlaps the USC helper");
_Static_assert(sizeof(g9_usc_page) == G9_USC_HELPER_SIZE, "invalid helper");
_Static_assert(sizeof(g9_launch) == 44, "unexpected launch template");
_Static_assert(G9_ARGS_OFF + 24 <= G9_ARENA_SIZE, "kernel arguments");
_Static_assert(1280u*800*8 <= G9_DST_SIZE, "color and depth");
_Static_assert((G9_COMMAND_OFFSET + G9_GROUP_LIMIT * G9_WORDS)*4 <= G9_PACKET_SIZE,
               "packet, texels and ordered draw records");
_Static_assert(G9_GROUP_LIMIT == 16 && G9_WORDS == 24 && G9_COMMAND_OFFSET == 131096,
               "G15C kernel layout");

/* Little endian AArch64. The objects are distinct page-aligned allocations
 * owned by the BSP. The command layout is checked at all five test shapes
 * by the offline compiler before it emits the immutable template. */
void g9_install_program(void *usc)
{
    uint8_t *program = usc;
    memcpy(program, g9_code, sizeof(g9_code));
    memcpy(program + G9_LOADER_OFF, g9_loader, sizeof(g9_loader));
    memcpy(program + G9_USC_HELPER_PA_OFFSET, g9_usc_page, sizeof(g9_usc_page));
}

int g9_dispatch(void *arena, unsigned width, unsigned height,
                unsigned grid_w, unsigned grid_h, void *payload, uint32_t *bytes)
{
    if (!arena || !payload || !bytes || *bytes < 200 ||
        !grid_w || !grid_h || grid_w > width || grid_h > height ||
        width > 1280 || height > 800) return -1;
    uint8_t *cmd = arena;
    const uint64_t args[3] = {G9_PACKET_VA, G9_DST_VA, width | ((uint64_t)height << 32)};
    const uint32_t end = 0x40000000;
    memcpy(cmd + G9_ARGS_OFF, args, sizeof(args));
    memcpy(cmd, g9_launch, sizeof(g9_launch));
    memcpy(cmd + 16, &grid_w, 4);
    memcpy(cmd + 20, &grid_h, 4);
    memcpy(cmd + sizeof(g9_launch), &end, sizeof(end));
    const uint64_t bounds[2] = {G9_ARENA_VA, G9_ARENA_VA + 48};
    *bytes = 200;
    memset(payload, 0, *bytes);
    memcpy((uint8_t *)payload + 8, bounds, sizeof(bounds));
    return 0;
}
