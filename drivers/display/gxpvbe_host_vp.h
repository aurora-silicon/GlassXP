/*
 * Host E2E emulation header for gxpvbe.c (NT 5.0 / NT 5.1 VideoPort ABI).
 * Allows compiling and exercising unmodified gxpvbe.c on the build host.
 */
#ifndef GXP_VBE_HOST_VP_H
#define GXP_VBE_HOST_VP_H

#include <stdint.h>
#include <stddef.h>

#define NTAPI
#define VOID void
#define TRUE 1
#define FALSE 0

typedef uint8_t   UCHAR, *PUCHAR;
typedef uint8_t   BOOLEAN, *PBOOLEAN;
typedef uint16_t  USHORT, *PUSHORT;
typedef wchar_t   WCHAR, *PWSTR;
typedef uint32_t  ULONG, *PULONG;
typedef int32_t   LONG, *PLONG;
typedef int64_t   LONGLONG;
typedef uintptr_t ULONG_PTR;
typedef void     *PVOID;
typedef void     *HANDLE;
typedef LONG      VP_STATUS;

typedef union _PHYSICAL_ADDRESS {
    struct {
        ULONG LowPart;
        LONG  HighPart;
    };
    LONGLONG QuadPart;
} PHYSICAL_ADDRESS, *PPHYSICAL_ADDRESS;

typedef enum _INTERFACE_TYPE {
    PCIBus = 5
} INTERFACE_TYPE;

typedef enum _BUS_DATA_TYPE {
    PCIConfiguration = 4
} BUS_DATA_TYPE;

typedef enum _VIDEO_CHILD_TYPE {
    Monitor = 1,
    NonPrimaryChip,
    VideoChip,
    Other
} VIDEO_CHILD_TYPE, *PVIDEO_CHILD_TYPE;

typedef enum _VIDEO_POWER_STATE {
    VideoPowerUnspecified = 0,
    VideoPowerOn = 1,
    VideoPowerStandBy,
    VideoPowerSuspend,
    VideoPowerOff,
    VideoPowerHibernate,
    VideoPowerShutdown,
    VideoPowerMaximum
} VIDEO_POWER_STATE;

#define NO_ERROR                  0
#define ERROR_INVALID_FUNCTION    1
#define ERROR_NOT_ENOUGH_MEMORY   8
#define ERROR_DEV_NOT_EXIST       55
#define ERROR_INVALID_PARAMETER   87
#define ERROR_INSUFFICIENT_BUFFER 122
#define ERROR_NO_MORE_DEVICES     1248

#define VIDEO_ENUM_NO_MORE_DEVICES ERROR_NO_MORE_DEVICES
#define DISPLAY_ADAPTER_HW_ID      0xFFFFFFFFu

#define VIDEO_MEMORY_SPACE_MEMORY  0x00u
#define VIDEO_MEMORY_SPACE_IO      0x01u
#define VIDEO_MEMORY_SPACE_P6CACHE 0x08u

#define VIDEO_MODE_COLOR           0x0001u
#define VIDEO_MODE_GRAPHICS        0x0002u
#define VIDEO_MODE_NO_OFF_SCREEN   0x0020u
#define VIDEO_MODE_LINEAR          0x0100u

#define VIDEO_MODE_MAP_MEM_LINEAR  0x40000000u
#define VIDEO_MODE_NO_ZERO_MEMORY  0x80000000u

#define VIDEO_DEVICE_COLOR         0x00000001u

#define IOCTL_VIDEO_QUERY_AVAIL_MODES        0x00230400u
#define IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES    0x00230404u
#define IOCTL_VIDEO_QUERY_CURRENT_MODE       0x00230408u
#define IOCTL_VIDEO_SET_CURRENT_MODE         0x0023040Cu
#define IOCTL_VIDEO_RESET_DEVICE             0x00230410u
#define IOCTL_VIDEO_MAP_VIDEO_MEMORY         0x00230458u
#define IOCTL_VIDEO_UNMAP_VIDEO_MEMORY       0x0023045Cu
#define IOCTL_VIDEO_QUERY_COLOR_CAPABILITIES 0x00230468u
#define IOCTL_VIDEO_SET_POWER_MANAGEMENT     0x0023046Cu
#define IOCTL_VIDEO_GET_POWER_MANAGEMENT     0x00230470u

typedef struct _VIDEO_ACCESS_RANGE {
    PHYSICAL_ADDRESS RangeStart;
    ULONG RangeLength;
    UCHAR RangeInIoSpace;
    UCHAR RangeVisible;
    UCHAR RangeShareable;
    UCHAR RangePassive;
} VIDEO_ACCESS_RANGE, *PVIDEO_ACCESS_RANGE;

typedef struct _VIDEO_PORT_CONFIG_INFO {
    ULONG            Length;
    ULONG            NumEmulatorAccessEntries;
    PVOID            EmulatorAccessEntries;
    ULONG_PTR        EmulatorAccessEntriesContext;
    PHYSICAL_ADDRESS VdmPhysicalVideoMemoryAddress;
    ULONG            VdmPhysicalVideoMemoryLength;
    ULONG            HardwareStateSize;
} VIDEO_PORT_CONFIG_INFO, *PVIDEO_PORT_CONFIG_INFO;

#define SIZE_OF_NT4_VIDEO_PORT_CONFIG_INFO sizeof(VIDEO_PORT_CONFIG_INFO)

typedef struct _VIDEO_POWER_MANAGEMENT {
    ULONG Length;
    ULONG DPMSVersion;
    ULONG PowerState;
} VIDEO_POWER_MANAGEMENT, *PVIDEO_POWER_MANAGEMENT;

typedef struct _VIDEO_CHILD_ENUM_INFO {
    ULONG Size;
    ULONG ChildDescriptorSize;
    ULONG ChildIndex;
    ULONG ACPIHwId;
    PVOID ChildHwDeviceExtension;
} VIDEO_CHILD_ENUM_INFO, *PVIDEO_CHILD_ENUM_INFO;

typedef struct _STATUS_BLOCK {
    VP_STATUS Status;
    ULONG_PTR Information;
} STATUS_BLOCK, *PSTATUS_BLOCK;

typedef struct _VIDEO_REQUEST_PACKET {
    ULONG         IoControlCode;
    PSTATUS_BLOCK StatusBlock;
    PVOID         InputBuffer;
    ULONG         InputBufferLength;
    PVOID         OutputBuffer;
    ULONG         OutputBufferLength;
} VIDEO_REQUEST_PACKET, *PVIDEO_REQUEST_PACKET;

typedef struct _VIDEO_MEMORY {
    PVOID RequestedVirtualAddress;
} VIDEO_MEMORY, *PVIDEO_MEMORY;

typedef struct _VIDEO_MEMORY_INFORMATION {
    PVOID VideoRamBase;
    ULONG VideoRamLength;
    PVOID FrameBufferBase;
    ULONG FrameBufferLength;
} VIDEO_MEMORY_INFORMATION, *PVIDEO_MEMORY_INFORMATION;

typedef struct _VIDEO_MODE {
    ULONG RequestedMode;
} VIDEO_MODE, *PVIDEO_MODE;

typedef struct _VIDEO_NUM_MODES {
    ULONG NumModes;
    ULONG ModeInformationLength;
} VIDEO_NUM_MODES, *PVIDEO_NUM_MODES;

typedef struct _VIDEO_MODE_INFORMATION {
    ULONG Length;
    ULONG ModeIndex;
    ULONG VisScreenWidth;
    ULONG VisScreenHeight;
    ULONG ScreenStride;
    ULONG NumberOfPlanes;
    ULONG BitsPerPlane;
    ULONG Frequency;
    ULONG XMillimeter;
    ULONG YMillimeter;
    ULONG NumberRedBits;
    ULONG NumberGreenBits;
    ULONG NumberBlueBits;
    ULONG RedMask;
    ULONG GreenMask;
    ULONG BlueMask;
    ULONG AttributeFlags;
    ULONG VideoMemoryBitmapWidth;
    ULONG VideoMemoryBitmapHeight;
    ULONG DriverSpecificAttributeFlags;
} VIDEO_MODE_INFORMATION, *PVIDEO_MODE_INFORMATION;

typedef struct _VIDEO_COLOR_CAPABILITIES {
    ULONG Length;
    ULONG AttributeFlags;
    LONG  RedPhosphoreDecay;
    LONG  GreenPhosphoreDecay;
    LONG  BluePhosphoreDecay;
    LONG  WhiteChromaticity_x;
    LONG  WhiteChromaticity_y;
    LONG  WhiteChromaticity_Y;
    LONG  RedChromaticity_x;
    LONG  RedChromaticity_y;
    LONG  GreenChromaticity_x;
    LONG  GreenChromaticity_y;
    LONG  BlueChromaticity_x;
    LONG  BlueChromaticity_y;
    LONG  WhiteGamma;
    LONG  RedGamma;
    LONG  GreenGamma;
    LONG  BlueGamma;
} VIDEO_COLOR_CAPABILITIES, *PVIDEO_COLOR_CAPABILITIES;

typedef struct _VIDEO_X86_BIOS_ARGUMENTS {
    ULONG Eax, Ebx, Ecx, Edx, Esi, Edi, Ebp;
} VIDEO_X86_BIOS_ARGUMENTS, *PVIDEO_X86_BIOS_ARGUMENTS;

typedef VP_STATUS (NTAPI *PVIDEO_HW_FIND_ADAPTER)(
    PVOID, PVOID, PWSTR, PVIDEO_PORT_CONFIG_INFO, PUCHAR);
typedef BOOLEAN (NTAPI *PVIDEO_HW_INITIALIZE)(PVOID);
typedef BOOLEAN (NTAPI *PVIDEO_HW_INTERRUPT)(PVOID);
typedef BOOLEAN (NTAPI *PVIDEO_HW_START_IO)(PVOID, PVIDEO_REQUEST_PACKET);
typedef BOOLEAN (NTAPI *PVIDEO_HW_RESET_HW)(PVOID, ULONG, ULONG);
typedef VOID (NTAPI *PVIDEO_HW_TIMER)(PVOID);
typedef VP_STATUS (NTAPI *PVIDEO_HW_POWER_SET)(PVOID, ULONG, PVIDEO_POWER_MANAGEMENT);
typedef VP_STATUS (NTAPI *PVIDEO_HW_POWER_GET)(PVOID, ULONG, PVIDEO_POWER_MANAGEMENT);
typedef VP_STATUS (NTAPI *PVIDEO_HW_GET_CHILD_DESCRIPTOR)(
    PVOID, PVIDEO_CHILD_ENUM_INFO, PVIDEO_CHILD_TYPE, PUCHAR, PULONG, PULONG);

typedef struct _VIDEO_HW_INITIALIZATION_DATA {
    ULONG                         HwInitDataSize;
    INTERFACE_TYPE                AdapterInterfaceType;
    PVIDEO_HW_FIND_ADAPTER        HwFindAdapter;
    PVIDEO_HW_INITIALIZE          HwInitialize;
    PVIDEO_HW_INTERRUPT           HwInterrupt;
    PVIDEO_HW_START_IO            HwStartIO;
    ULONG                         HwDeviceExtensionSize;
    ULONG                         StartingDeviceNumber;
    PVIDEO_HW_RESET_HW            HwResetHw;
    PVIDEO_HW_TIMER               HwTimer;
    PVOID                         HwStartDma;
    PVIDEO_HW_POWER_SET           HwSetPowerState;
    PVIDEO_HW_POWER_GET           HwGetPowerState;
    PVIDEO_HW_GET_CHILD_DESCRIPTOR HwGetVideoChildDescriptor;
    PVOID                         HwQueryInterface;
    ULONG                         HwChildDeviceExtensionSize;
    PVIDEO_ACCESS_RANGE           HwLegacyResourceList;
    ULONG                         HwLegacyResourceCount;
    PVOID                         HwGetLegacyResources;
    BOOLEAN                       AllowEarlyEnumeration;
    ULONG                         Reserved;
} VIDEO_HW_INITIALIZATION_DATA, *PVIDEO_HW_INITIALIZATION_DATA;

#define SIZE_OF_W2K_VIDEO_HW_INITIALIZATION_DATA offsetof(VIDEO_HW_INITIALIZATION_DATA, Reserved)
#define SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA sizeof(VIDEO_HW_INITIALIZATION_DATA)

ULONG VideoPortInitialize(PVOID, PVOID, PVIDEO_HW_INITIALIZATION_DATA, PVOID);
VOID VideoPortZeroMemory(PVOID, ULONG);
ULONG VideoPortGetBusData(PVOID, BUS_DATA_TYPE, ULONG, PVOID, ULONG, ULONG);
VP_STATUS VideoPortGetAccessRanges(PVOID, ULONG, PVOID, ULONG, PVIDEO_ACCESS_RANGE, PVOID, PVOID, PULONG);
VP_STATUS VideoPortVerifyAccessRanges(PVOID, ULONG, PVIDEO_ACCESS_RANGE);
PVOID VideoPortGetDeviceBase(PVOID, PHYSICAL_ADDRESS, ULONG, UCHAR);
VOID VideoPortFreeDeviceBase(PVOID, PVOID);
VP_STATUS VideoPortMapMemory(PVOID, PHYSICAL_ADDRESS, PULONG, PULONG, PVOID *);
VP_STATUS VideoPortUnmapMemory(PVOID, PVOID, HANDLE);
USHORT VideoPortReadPortUshort(PUSHORT);
VOID VideoPortWritePortUshort(PUSHORT, USHORT);
VP_STATUS VideoPortSetRegistryParameters(PVOID, PWSTR, PVOID, ULONG);
VP_STATUS VideoPortInt10(PVOID, PVIDEO_X86_BIOS_ARGUMENTS);

#endif /* GXP_VBE_HOST_VP_H */
