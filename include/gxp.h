/* Shared Windows 2000 SP4 / XP SP3 x86 / XP Pro x64 SP2 (NT 5.2 AMD64 + WOW64) ABI.
 * Include windows.h or ntddk.h first.
 * No guest pointers, user-selected I/O addresses or arbitrary physical reads.
 * All requests are METHOD_BUFFERED and require an appropriate handle.
 * Every structure below uses fixed 32-bit ULONG fields so 32-bit x86 WOW64
 * clients share the exact binary layout of the AMD64 kernel driver. */
#ifndef GLASSXP_GXP_H
#define GLASSXP_GXP_H
#define GXP_PATH "\\\\.\\GlassXP"
#define GXP_READ(n) ((0x22u << 16) | (1u << 14) | ((n) << 2))
#define GXP_RDWR(n) ((0x22u << 16) | (3u << 14) | ((n) << 2))
#define GXP_IOCTL_SMC      GXP_READ(0x800u) /* no input, 32 byte G9SM */
#define GXP_IOCTL_TRACKPAD GXP_READ(0x801u) /* no input, 16 byte G9TP */
#define GXP_IOCTL_WIFI         GXP_RDWR(0x802u)
#define GXP_IOCTL_GPU          GXP_RDWR(0x803u)
#define GXP_IOCTL_INFO         GXP_READ(0x804u)
#define GXP_IOCTL_PANEL_STATUS GXP_READ(0x805u) /* no input, 32 byte GXP_PANEL_STATUS */
#define GXP_IOCTL_PANEL_STEP   GXP_RDWR(0x806u) /* 16 byte GXP_PANEL_STEP_REQ, 32 byte GXP_PANEL_STATUS */
#define GXP_VERSION 1u
#define GXP_CAP_SMC 1u
#define GXP_CAP_TRACKPAD 2u
#define GXP_CAP_WIFI 4u
#define GXP_CAP_GPU 8u
typedef struct {
    ULONG version, size, chip, board, capabilities;
} GXP_INFO;
typedef char gxp_abi_check_ulong_32[(sizeof(ULONG) == 4u) ? 1 : -1];
typedef char gxp_abi_check_info_size[(sizeof(GXP_INFO) == 20u) ? 1 : -1];
#endif
