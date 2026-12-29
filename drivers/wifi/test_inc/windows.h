/*
 * Host-emulation-only minimal Win32 header used exclusively by e2e_host_test.c
 * when compiling bridge.c with -DGXP_WIFI_HOST_TEST -I./test_inc.
 * Production x86 builds compile against MinGW-w64's real <windows.h>.
 */
#ifndef GLASSXP_WIFI_TEST_WINDOWS_H
#define GLASSXP_WIFI_TEST_WINDOWS_H

#include <stdint.h>
#include <stddef.h>

typedef void        VOID;
typedef void       *PVOID;
typedef void       *LPVOID;
typedef const void *LPCVOID;
typedef void       *HANDLE;
typedef char        CHAR;
typedef const char *LPCSTR;
typedef uint8_t     BYTE;
typedef uint8_t     UCHAR;
typedef uint16_t    WORD;
typedef uint16_t    USHORT;
typedef uint32_t    DWORD;
typedef uint32_t   *LPDWORD;
typedef uint32_t    ULONG;
typedef uint32_t   *PULONG;
typedef int         BOOL;

#define TRUE  1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

#define GENERIC_READ            0x80000000u
#define GENERIC_WRITE           0x40000000u
#define FILE_SHARE_READ         0x00000001u
#define FILE_SHARE_WRITE        0x00000002u
#define OPEN_EXISTING           3u

#define ERROR_SUCCESS           0u
#define ERROR_INVALID_FUNCTION  1u
#define ERROR_FILE_NOT_FOUND    2u
#define ERROR_PATH_NOT_FOUND    3u
#define ERROR_ACCESS_DENIED     5u
#define ERROR_INVALID_HANDLE    6u
#define ERROR_NOT_READY         21u
#define ERROR_SHARING_VIOLATION 32u
#define ERROR_NOT_SUPPORTED     50u
#define ERROR_DEV_NOT_EXIST     55u
#define ERROR_INVALID_PARAMETER 87u
#define ERROR_INSUFFICIENT_BUFFER 122u
#define ERROR_BUSY              170u
#define ERROR_IO_DEVICE         1117u

HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, LPVOID sa,
                   DWORD disp, DWORD flags, HANDLE tmpl);
BOOL DeviceIoControl(HANDLE h, DWORD code, LPVOID in_buf, DWORD in_len,
                     LPVOID out_buf, DWORD out_len, LPDWORD returned, LPVOID ov);
BOOL CloseHandle(HANDLE h);
DWORD GetLastError(void);
DWORD GetTickCount(void);
int lstrlenA(LPCSTR s);

#endif /* GLASSXP_WIFI_TEST_WINDOWS_H */
