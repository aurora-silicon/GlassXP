/* Minimal LP64-safe Win32/COM ABI shim for host ASan+UBSan E2E compilation
 * against read-only MinGW Direct3D 7/8 headers. Used only by `make e2e`.
 */
#ifndef GXP_D3D8_HOST_WINDOWS_H
#define GXP_D3D8_HOST_WINDOWS_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef __MSABI_LONG
#define __MSABI_LONG(x) (x)
#endif
#ifndef DUMMYUNIONNAME
#define DUMMYUNIONNAME
#define DUMMYUNIONNAME1
#define DUMMYUNIONNAME2
#define DUMMYUNIONNAME3
#define DUMMYUNIONNAME4
#define DUMMYUNIONNAME5
#define DUMMYUNIONNAME6
#define DUMMYUNIONNAME7
#define DUMMYUNIONNAME8
#define DUMMYUNIONNAME9
#define DUMMYSTRUCTNAME
#define DUMMYSTRUCTNAME1
#define DUMMYSTRUCTNAME2
#define DUMMYSTRUCTNAME3
#define DUMMYSTRUCTNAME4
#define DUMMYSTRUCTNAME5
#endif
#ifndef WINAPI
#define WINAPI
#endif
#ifndef CALLBACK
#define CALLBACK
#endif
#ifndef STDMETHODCALLTYPE
#define STDMETHODCALLTYPE
#endif
#ifndef FAR
#define FAR
#endif
#ifndef NEAR
#define NEAR
#endif
#ifndef PASCAL
#define PASCAL
#endif
#ifndef DECLSPEC_NOVTABLE
#define DECLSPEC_NOVTABLE
#endif
#ifndef CONST
#define CONST const
#endif
#ifndef CINTERFACE
#define CINTERFACE
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef MAX_PATH
#define MAX_PATH 260
#endif

typedef uint8_t   BYTE, *LPBYTE, *PBYTE, UCHAR, *PUCHAR;
typedef uint16_t  WORD, *LPWORD, *PWORD, USHORT;
typedef uint32_t  DWORD, *LPDWORD, *PDWORD, ULONG, *PULONG, UINT, *LPUINT, *PUINT;
typedef int32_t   LONG, *LPLONG, *PLONG, INT, *LPINT, BOOL, WINBOOL, *LPBOOL;
typedef int32_t   HRESULT;
typedef uint64_t  ULONGLONG;
typedef int64_t   LONGLONG;
typedef uintptr_t ULONG_PTR, UINT_PTR, DWORD_PTR;
typedef intptr_t  LONG_PTR, INT_PTR;
typedef size_t    SIZE_T;
typedef void      VOID, *LPVOID, *PVOID;
typedef const void *LPCVOID;
typedef char      CHAR, *LPSTR, *PSTR;
typedef const char *LPCSTR, *PCSTR;
typedef uint16_t  WCHAR, *LPWSTR;
typedef const uint16_t *LPCWSTR;
typedef void     *HANDLE, *HINSTANCE, *HMODULE, *HWND, *HDC, *HMONITOR, *HPALETTE, *HBITMAP, *HGDIOBJ;
typedef HRESULT  (*FARPROC)(void);
typedef DWORD     COLORREF;

typedef union _LARGE_INTEGER {
    struct {
        DWORD LowPart;
        LONG  HighPart;
    };
    LONGLONG QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;

typedef struct _GUID {
    DWORD Data1;
    WORD  Data2;
    WORD  Data3;
    BYTE  Data4[8];
} GUID, IID, CLSID, *LPGUID;

typedef const GUID *REFGUID;
typedef const IID  *REFIID;
typedef const CLSID *REFCLSID;

#ifndef DEFINE_GUID
#define DEFINE_GUID(name,l,w1,w2,b1,b2,b3,b4,b5,b6,b7,b8) \
    static const GUID name __attribute__((unused)) = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#endif

typedef struct tagRECT {
    LONG left, top, right, bottom;
} RECT, *LPRECT, *PRECT;
typedef const RECT *LPCRECT;

typedef struct tagPOINT {
    LONG x, y;
} POINT, *LPPOINT, *PPOINT;

typedef struct tagSIZE {
    LONG cx, cy;
} SIZE, *LPSIZE, *PSIZE;

typedef struct tagPALETTEENTRY {
    BYTE peRed, peGreen, peBlue, peFlags;
} PALETTEENTRY, *LPPALETTEENTRY;

typedef struct _RGNDATAHEADER {
    DWORD dwSize, iType, nCount, nRgnSize;
    RECT rcBound;
} RGNDATAHEADER;

typedef struct _RGNDATA {
    RGNDATAHEADER rdh;
    char Buffer[1];
} RGNDATA, *LPRGNDATA;

typedef struct tagBITMAPINFOHEADER {
    DWORD biSize;
    LONG  biWidth;
    LONG  biHeight;
    WORD  biPlanes;
    WORD  biBitCount;
    DWORD biCompression;
    DWORD biSizeImage;
    LONG  biXPelsPerMeter;
    LONG  biYPelsPerMeter;
    DWORD biClrUsed;
    DWORD biClrImportant;
} BITMAPINFOHEADER;

typedef struct tagRGBQUAD {
    BYTE rgbBlue, rgbGreen, rgbRed, rgbReserved;
} RGBQUAD;

typedef struct tagBITMAPINFO {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[1];
} BITMAPINFO;

typedef struct _CRITICAL_SECTION {
    int dummy;
} CRITICAL_SECTION;

#define S_OK            ((HRESULT)0x00000000)
#define S_FALSE         ((HRESULT)0x00000001)
#define E_NOTIMPL       ((HRESULT)0x80004001)
#define E_NOINTERFACE   ((HRESULT)0x80004002)
#define E_POINTER       ((HRESULT)0x80004003)
#define E_FAIL          ((HRESULT)0x80004005)
#define E_OUTOFMEMORY   ((HRESULT)0x8007000E)
#define E_INVALIDARG    ((HRESULT)0x80070057)
#define SUCCEEDED(hr)   (((HRESULT)(hr)) >= 0)
#define FAILED(hr)      (((HRESULT)(hr)) < 0)
#define MAKE_HRESULT(sev,fac,code) \
    ((HRESULT)(((DWORD)(sev)<<31) | ((DWORD)(fac)<<16) | ((DWORD)(code))))
#define SEVERITY_ERROR  1u
#define FACILITY_ITF    4u

#define GMEM_FIXED          0x0000u
#define GMEM_ZEROINIT       0x0040u
#define DLL_PROCESS_ATTACH  1u
#define DLL_PROCESS_DETACH  0u
#define R2_COPYPEN          13u
#define SM_CXSCREEN         0
#define SM_CYSCREEN         1
#define BI_RGB              0u
#define DIB_RGB_COLORS      0u
#define OBJ_DC              3u
#define OBJ_MEMDC           10u
#define TECHNOLOGY          2
#define DT_RASDISPLAY       1
#define BITSPIXEL           12
#define PLANES              14
#define ERROR               0
#define NULLREGION          1
#define SIMPLEREGION        2
#define COMPLEXREGION       3
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_READ        0x80000000u
#define GENERIC_WRITE       0x40000000u
#define FILE_SHARE_READ     0x00000001u
#define FILE_SHARE_WRITE    0x00000002u
#define OPEN_EXISTING       3u
#define CREATE_ALWAYS       2u
#define FILE_ATTRIBUTE_NORMAL 0x80u

/* COM CINTERFACE macros */
#define PURE
#define THIS_ INTERFACE *This,
#define THIS  INTERFACE *This
#define STDMETHOD(method)         HRESULT (STDMETHODCALLTYPE *method)
#define STDMETHOD_(type,method)   type (STDMETHODCALLTYPE *method)
#define DECLARE_INTERFACE(iface) \
    typedef struct iface iface; \
    struct iface { struct iface##Vtbl *lpVtbl; }; \
    typedef struct iface##Vtbl iface##Vtbl; \
    struct iface##Vtbl
#define DECLARE_INTERFACE_(iface,baseiface) DECLARE_INTERFACE(iface)
#define DECLARE_INTERFACE_IID_(iface,baseiface,iid) DECLARE_INTERFACE(iface)

typedef struct IUnknown IUnknown;
struct IUnknownVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IUnknown *This, REFIID riid, void **ppv);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IUnknown *This);
    ULONG   (STDMETHODCALLTYPE *Release)(IUnknown *This);
};
struct IUnknown { struct IUnknownVtbl *lpVtbl; };

/* Host-provided Win32 runtime shims (implemented in host_e2e.c). */
LPVOID GlobalAlloc(UINT flags, SIZE_T bytes);
LPVOID GlobalFree(LPVOID ptr);
BOOL   DisableThreadLibraryCalls(HMODULE h);
BOOL   IsWindow(HWND hwnd);
BOOL   GetClientRect(HWND hwnd, LPRECT rc);
HDC    GetDC(HWND hwnd);
int    ReleaseDC(HWND hwnd, HDC hdc);
int    GetSystemMetrics(int idx);
DWORD  GetLastError(void);
HMODULE GetModuleHandleA(LPCSTR name);
FARPROC GetProcAddress(HMODULE hm, LPCSTR name);
HANDLE CreateFileA(LPCSTR name, DWORD access, DWORD share, void *sa,
                   DWORD disp, DWORD flags, HANDLE tmpl);
BOOL   WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *written, void *ovl);
BOOL   CloseHandle(HANDLE h);
DWORD  GetCurrentThreadId(void);
BOOL   DeviceIoControl(HANDLE h, DWORD code, LPVOID in_buf, DWORD in_len,
                       LPVOID out_buf, DWORD out_len, DWORD *bytes_ret, void *ovl);
DWORD  GetObjectType(HDC hdc);
int    GetClipBox(HDC hdc, RECT *rc);
BOOL   RectVisible(HDC hdc, const RECT *rc);
int    GetDeviceCaps(HDC hdc, int idx);
int    SetDIBitsToDevice(HDC hdc, int x, int y, DWORD w, DWORD h,
                         int sx, int sy, UINT start, UINT lines,
                         const void *bits, const BITMAPINFO *bmi, UINT usage);
void   InitializeCriticalSection(CRITICAL_SECTION *cs);
void   DeleteCriticalSection(CRITICAL_SECTION *cs);
void   EnterCriticalSection(CRITICAL_SECTION *cs);
void   LeaveCriticalSection(CRITICAL_SECTION *cs);

#endif /* GXP_D3D8_HOST_WINDOWS_H */
