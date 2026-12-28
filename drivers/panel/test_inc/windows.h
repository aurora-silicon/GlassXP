/* Minimal host-test Win32 shim for compiling gxppanel.c verbatim on host. */
#ifndef GXP_PANEL_TEST_WINDOWS_H
#define GXP_PANEL_TEST_WINDOWS_H

#include <stdint.h>
#include <stddef.h>

typedef uint8_t     BYTE;
typedef uint16_t    WORD;
typedef uint32_t    DWORD;
#ifndef GXP_PANEL_TEST_NTDDK_H
typedef uint32_t    ULONG;
typedef void       *PVOID;
#endif
typedef uint32_t    UINT;
typedef uint32_t   *LPDWORD;
typedef int         BOOL;
typedef int        *PBOOL;
typedef void       *HANDLE;
typedef void       *HMODULE;
typedef void       *LPVOID;
typedef intptr_t    INT_PTR;
typedef void      (*FARPROC)(void);
typedef const char *LPCSTR;
typedef char        CHAR;
#define VOID void
#define WINAPI

#define TRUE  1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

#define GENERIC_READ              0x80000000u
#define GENERIC_WRITE             0x40000000u
#define FILE_SHARE_READ           0x00000001u
#define FILE_SHARE_WRITE          0x00000002u
#define OPEN_EXISTING             3u
#define CREATE_ALWAYS             2u
#define FILE_ATTRIBUTE_NORMAL     0x00000080u

#define STD_OUTPUT_HANDLE         ((DWORD)-11)
#define SEM_FAILCRITICALERRORS    0x0001u
#define SEM_NOGPFAULTERRORBOX     0x0002u
#define SEM_NOOPENFILEERRORBOX    0x8000u

#define VER_PLATFORM_WIN32_NT     2u
#define VER_NT_WORKSTATION        1u
#define VER_NT_SERVER             3u

#define ERROR_SUCCESS             0u
#define ERROR_INVALID_FUNCTION    1u
#define ERROR_FILE_NOT_FOUND      2u
#define ERROR_PATH_NOT_FOUND      3u
#define ERROR_ACCESS_DENIED       5u
#define ERROR_INVALID_HANDLE      6u
#define ERROR_NOT_READY           21u
#define ERROR_CRC                 23u
#define ERROR_BAD_LENGTH          24u
#define ERROR_SHARING_VIOLATION   32u
#define ERROR_NOT_SUPPORTED       50u
#define ERROR_INVALID_PARAMETER   87u
#define ERROR_INSUFFICIENT_BUFFER 122u
#define ERROR_BUSY                170u
#define ERROR_IO_DEVICE           1117u

typedef struct {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    CHAR  szCSDVersion[128];
} OSVERSIONINFOA;

typedef struct {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    CHAR  szCSDVersion[128];
    WORD  wServicePackMajor;
    WORD  wServicePackMinor;
    WORD  wSuiteMask;
    BYTE  wProductType;
    BYTE  wReserved;
} OSVERSIONINFOEXA;

typedef struct {
    WORD  wProcessorArchitecture;
    WORD  wReserved;
    DWORD dwPageSize;
    LPVOID lpMinimumApplicationAddress;
    LPVOID lpMaximumApplicationAddress;
    DWORD dwActiveProcessorMask;
    DWORD dwNumberOfProcessors;
    DWORD dwProcessorType;
    DWORD dwAllocationGranularity;
    WORD  wProcessorLevel;
    WORD  wProcessorRevision;
} SYSTEM_INFO, *LPSYSTEM_INFO;

/* Shimmed Win32 entry points implemented in e2e_host_test.c. */
extern BOOL    gxp_win32_GetVersionExA(OSVERSIONINFOA *info);
extern void    gxp_win32_GetSystemInfo(SYSTEM_INFO *si);
extern HMODULE gxp_win32_GetModuleHandleA(LPCSTR name);
extern FARPROC gxp_win32_GetProcAddress(HMODULE mod, LPCSTR name);
extern HANDLE gxp_win32_CreateFileA(LPCSTR name, DWORD access, DWORD share,
                                    LPVOID sec, DWORD disp, DWORD flags, HANDLE tmpl);
extern BOOL   gxp_win32_DeviceIoControl(HANDLE h, DWORD code, LPVOID in_buf, DWORD in_len,
                                        LPVOID out_buf, DWORD out_len, LPDWORD bytes, LPVOID ovl);
extern BOOL   gxp_win32_CloseHandle(HANDLE h);
extern BOOL   gxp_win32_WriteFile(HANDLE h, const void *buf, DWORD len, LPDWORD written, LPVOID ovl);
extern BOOL   gxp_win32_FlushFileBuffers(HANDLE h);
extern HANDLE gxp_win32_GetStdHandle(DWORD id);
extern DWORD  gxp_win32_GetLastError(void);
extern void   gxp_win32_SetLastError(DWORD err);
extern DWORD  gxp_win32_GetTickCount(void);
extern void   gxp_win32_Sleep(DWORD ms);
extern UINT   gxp_win32_SetErrorMode(UINT mode);

#define GetVersionExA     gxp_win32_GetVersionExA
#define GetSystemInfo     gxp_win32_GetSystemInfo
#define GetModuleHandleA  gxp_win32_GetModuleHandleA
#define GetProcAddress    gxp_win32_GetProcAddress
#define CreateFileA       gxp_win32_CreateFileA
#define DeviceIoControl   gxp_win32_DeviceIoControl
#define CloseHandle       gxp_win32_CloseHandle
#define WriteFile         gxp_win32_WriteFile
#define FlushFileBuffers  gxp_win32_FlushFileBuffers
#define GetStdHandle      gxp_win32_GetStdHandle
#define GetLastError      gxp_win32_GetLastError
#define SetLastError      gxp_win32_SetLastError
#define GetTickCount      gxp_win32_GetTickCount
#define Sleep             gxp_win32_Sleep
#define SetErrorMode      gxp_win32_SetErrorMode

#endif /* GXP_PANEL_TEST_WINDOWS_H */
