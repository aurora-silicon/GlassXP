/*
 * Host E2E emulation header for gxpdisp.c (NT 5.0 / NT 5.1 Win32 Display + Registry + SCM ABI).
 * Allows compiling and exercising unmodified gxpdisp.c on the build host.
 */
#ifndef GXP_DISP_HOST_WIN32_H
#define GXP_DISP_HOST_WIN32_H

#include <stdint.h>
#include <stddef.h>

typedef uint8_t    BYTE, *LPBYTE;
typedef uint16_t   WORD;
typedef uint32_t   DWORD, *LPDWORD;
typedef uint32_t   UINT;
typedef int32_t    LONG;
typedef int        BOOL;
typedef char       CHAR;
typedef const char *LPCSTR;
typedef char      *LPSTR;
typedef void      *HANDLE;
typedef void      *HDC;
typedef void      *HWND;
typedef void      *HKEY;
typedef void      *SC_HANDLE;
typedef uintptr_t  UINT_PTR;
typedef intptr_t   LPARAM;
typedef uintptr_t  WPARAM;
typedef DWORD      COLORREF;

#define TRUE  1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

#define VER_PLATFORM_WIN32_NT 2u
#define STD_INPUT_HANDLE      ((DWORD)-10)
#define STD_OUTPUT_HANDLE     ((DWORD)-11)

#define GENERIC_WRITE         0x40000000u
#define CREATE_ALWAYS         2u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010u

#define ERROR_SUCCESS         0
#define ERROR_FILE_NOT_FOUND  2
#define ERROR_ACCESS_DENIED   5
#define ERROR_NO_MORE_ITEMS   259

#define HKEY_CURRENT_USER     ((HKEY)(uintptr_t)0x80000001u)
#define HKEY_LOCAL_MACHINE    ((HKEY)(uintptr_t)0x80000002u)

#define KEY_QUERY_VALUE       0x0001u
#define KEY_SET_VALUE         0x0002u
#define KEY_ENUMERATE_SUB_KEYS 0x0008u
#define KEY_READ              0x20019u
#define KEY_WRITE             0x20006u

#define REG_SZ                1u
#define REG_EXPAND_SZ         2u
#define REG_BINARY            3u
#define REG_DWORD             4u
#define REG_MULTI_SZ          7u

#define SC_MANAGER_CONNECT    0x0001u
#define SERVICE_QUERY_CONFIG  0x0001u
#define SERVICE_QUERY_STATUS  0x0004u
#define SERVICE_STOPPED       1u
#define SERVICE_RUNNING       4u

#define HORZRES               8
#define VERTRES               10
#define BITSPIXEL             12
#define PLANES                14
#define LOGPIXELSX            88
#define LOGPIXELSY            90

#define DM_BITSPERPEL         0x00040000u
#define DM_PELSWIDTH          0x00080000u
#define DM_PELSHEIGHT         0x00100000u
#define DM_DISPLAYFREQUENCY   0x00400000u

#define SPI_GETNONCLIENTMETRICS 41u
#define SPI_SETNONCLIENTMETRICS 42u
#define SPI_GETICONMETRICS      45u
#define SPI_SETICONMETRICS      46u
#define SPIF_UPDATEINIFILE      0x0001u
#define SPIF_SENDCHANGE         0x0002u

#define KEY_EVENT             0x0001u
#define VK_ESCAPE             0x1Bu

#define RGB(r,g,b) ((COLORREF)(((BYTE)(r)|((WORD)((BYTE)(g))<<8))|(((DWORD)(BYTE)(b))<<16)))

typedef struct _OSVERSIONINFOA {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    CHAR  szCSDVersion[128];
} OSVERSIONINFOA, *LPOSVERSIONINFOA;

typedef struct _DISPLAY_DEVICEA {
    DWORD cb;
    CHAR  DeviceName[32];
    CHAR  DeviceString[128];
    DWORD StateFlags;
    CHAR  DeviceID[128];
    CHAR  DeviceKey[128];
} DISPLAY_DEVICEA, *PDISPLAY_DEVICEA;

typedef struct _DEVMODEA {
    CHAR  dmDeviceName[32];
    WORD  dmSpecVersion;
    WORD  dmDriverVersion;
    WORD  dmSize;
    WORD  dmDriverExtra;
    DWORD dmFields;
    DWORD dmBitsPerPel;
    DWORD dmPelsWidth;
    DWORD dmPelsHeight;
    DWORD dmDisplayFlags;
    DWORD dmDisplayFrequency;
} DEVMODEA, *LPDEVMODEA;

typedef struct _POINT {
    LONG x;
    LONG y;
} POINT, *LPPOINT;

typedef struct _LOGFONTA {
    LONG lfHeight;
    LONG lfWidth;
    LONG lfEscapement;
    LONG lfOrientation;
    LONG lfWeight;
    BYTE lfItalic;
    BYTE lfUnderline;
    BYTE lfStrikeOut;
    BYTE lfCharSet;
    BYTE lfOutPrecision;
    BYTE lfClipPrecision;
    BYTE lfQuality;
    BYTE lfPitchAndFamily;
    CHAR lfFaceName[32];
} LOGFONTA;

typedef struct _NONCLIENTMETRICSA {
    UINT     cbSize;
    int      iBorderWidth;
    int      iScrollWidth;
    int      iScrollHeight;
    int      iCaptionWidth;
    int      iCaptionHeight;
    LOGFONTA lfCaptionFont;
    int      iSmCaptionWidth;
    int      iSmCaptionHeight;
    LOGFONTA lfSmCaptionFont;
    int      iMenuWidth;
    int      iMenuHeight;
    LOGFONTA lfMenuFont;
    LOGFONTA lfStatusFont;
    LOGFONTA lfMessageFont;
} NONCLIENTMETRICSA;

typedef struct _ICONMETRICSA {
    UINT     cbSize;
    int      iHorzSpacing;
    int      iVertSpacing;
    int      iTitleWrap;
    LOGFONTA lfFont;
} ICONMETRICSA;

typedef struct _KEY_EVENT_RECORD {
    BOOL bKeyDown;
    WORD wRepeatCount;
    WORD wVirtualKeyCode;
    WORD wVirtualScanCode;
    union {
        CHAR AsciiChar;
    } uChar;
    DWORD dwControlKeyState;
} KEY_EVENT_RECORD;

typedef struct _INPUT_RECORD {
    WORD EventType;
    union {
        KEY_EVENT_RECORD KeyEvent;
    } Event;
} INPUT_RECORD;

typedef struct _SERVICE_STATUS {
    DWORD dwServiceType;
    DWORD dwCurrentState;
} SERVICE_STATUS, *LPSERVICE_STATUS;

typedef struct _QUERY_SERVICE_CONFIGA {
    DWORD dwServiceType;
    DWORD dwStartType;
} QUERY_SERVICE_CONFIGA, *LPQUERY_SERVICE_CONFIGA;

LPSTR  GetCommandLineA(void);
HANDLE GetStdHandle(DWORD);
BOOL   WriteFile(HANDLE, const void *, DWORD, LPDWORD, void *);
HANDLE CreateFileA(LPCSTR, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
BOOL   CloseHandle(HANDLE);
DWORD  GetFileAttributesA(LPCSTR);
UINT   GetSystemDirectoryA(LPSTR, UINT);
BOOL   GetVersionExA(LPOSVERSIONINFOA);
int    GetSystemMetrics(int);
HDC    GetDC(HWND);
int    ReleaseDC(HWND, HDC);
int    GetDeviceCaps(HDC, int);
COLORREF GetPixel(HDC, int, int);
COLORREF SetPixel(HDC, int, int, COLORREF);
BOOL   GetCursorPos(LPPOINT);
BOOL   SetCursorPos(int, int);
BOOL   EnumDisplayDevicesA(LPCSTR, DWORD, PDISPLAY_DEVICEA, DWORD);
BOOL   EnumDisplaySettingsA(LPCSTR, DWORD, LPDEVMODEA);
LONG   ChangeDisplaySettingsExA(LPCSTR, LPDEVMODEA, HWND, DWORD, void *);
BOOL   SystemParametersInfoA(UINT, UINT, void *, UINT);
LONG   SendMessageTimeoutA(HWND, UINT, WPARAM, LPARAM, UINT, UINT, LPDWORD);
BOOL   GetConsoleMode(HANDLE, LPDWORD);
BOOL   FlushConsoleInputBuffer(HANDLE);
BOOL   PeekConsoleInputA(HANDLE, INPUT_RECORD *, DWORD, LPDWORD);
BOOL   ReadConsoleInputA(HANDLE, INPUT_RECORD *, DWORD, LPDWORD);
DWORD  GetTickCount(void);
void   Sleep(DWORD);

LONG   RegOpenKeyExA(HKEY, LPCSTR, DWORD, DWORD, HKEY *);
LONG   RegCreateKeyExA(HKEY, LPCSTR, DWORD, LPSTR, DWORD, DWORD, void *, HKEY *, LPDWORD);
LONG   RegQueryValueExA(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
LONG   RegSetValueExA(HKEY, LPCSTR, DWORD, DWORD, const BYTE *, DWORD);
LONG   RegDeleteValueA(HKEY, LPCSTR);
LONG   RegEnumKeyExA(HKEY, DWORD, LPSTR, LPDWORD, LPDWORD, LPSTR, LPDWORD, void *);
LONG   RegFlushKey(HKEY);
LONG   RegCloseKey(HKEY);

SC_HANDLE OpenSCManagerA(LPCSTR, LPCSTR, DWORD);
SC_HANDLE OpenServiceA(SC_HANDLE, LPCSTR, DWORD);
BOOL      QueryServiceStatus(SC_HANDLE, LPSERVICE_STATUS);
BOOL      QueryServiceConfigA(SC_HANDLE, LPQUERY_SERVICE_CONFIGA, DWORD, LPDWORD);
BOOL      CloseServiceHandle(SC_HANDLE);

#endif /* GXP_DISP_HOST_WIN32_H */
