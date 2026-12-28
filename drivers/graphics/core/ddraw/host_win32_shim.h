/*
 * host_win32_shim.h - Minimal host Win32 / DirectDraw 7 / Direct3D 7 + G9R1
 * simulation header for running the real ddraw.c under host ASan/UBSan E2E.
 *
 * Included ONLY when G9DD_HOST_E2E is defined (never part of DDRAW.DLL).
 */
#ifndef GLASS9X_DDRAW_HOST_WIN32_SHIM_H
#define GLASS9X_DDRAW_HOST_WIN32_SHIM_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* Basic Win32 scalar types (LP64-safe). */
typedef uint8_t  BYTE;
typedef uint16_t WORD;
typedef uint16_t WCHAR;
typedef uint32_t DWORD;
typedef uint32_t ULONG;
typedef uint32_t UINT;
typedef int32_t  LONG;
typedef int32_t  INT;
typedef int32_t  BOOL;
typedef int32_t  WINBOOL;
typedef int32_t  HRESULT;
typedef uintptr_t UINT_PTR;
typedef uintptr_t WPARAM;
typedef intptr_t  LPARAM;
typedef intptr_t  LRESULT;
typedef void     *LPVOID;
typedef char     *LPSTR;
typedef WCHAR    *LPWSTR;
typedef DWORD    *LPDWORD;
typedef LONG     *LPLONG;
typedef DWORD     D3DCOLOR;
typedef float     D3DVALUE;

typedef void *HANDLE;
typedef void *HINSTANCE;
typedef void *HMODULE;
typedef void *HWND;
typedef void *HDC;
typedef void *HBITMAP;
typedef void *HGDIOBJ;

#define WINAPI
#define CALLBACK
#define STDMETHODCALLTYPE
#define TRUE  1
#define FALSE 0
#define HGDI_ERROR ((HGDIOBJ)(intptr_t)-1)

#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
#define FAILED(hr)    ((HRESULT)(hr) < 0)

typedef struct _GUID {
    DWORD Data1;
    WORD  Data2;
    WORD  Data3;
    BYTE  Data4[8];
} GUID;
typedef const GUID *REFIID;
typedef const GUID *REFCLSID;
typedef const GUID *REFGUID;

typedef union _LARGE_INTEGER {
    struct {
        DWORD LowPart;
        LONG  HighPart;
    };
    int64_t QuadPart;
} LARGE_INTEGER;

typedef struct tagPOINT { LONG x, y; } POINT;
typedef struct tagSIZE  { LONG cx, cy; } SIZE, *LPSIZE;
typedef struct tagRECT  { LONG left, top, right, bottom; } RECT, *LPRECT;
typedef struct _RGNDATA { DWORD dummy; } RGNDATA, *LPRGNDATA;
typedef struct tagPALETTEENTRY { BYTE peRed, peGreen, peBlue, peFlags; } PALETTEENTRY, *LPPALETTEENTRY;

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

typedef struct tagBITMAPINFO {
    BITMAPINFOHEADER bmiHeader;
    DWORD bmiColors[1];
} BITMAPINFO;

typedef struct _devicemodeA {
    char  dmDeviceName[32];
    WORD  dmSpecVersion;
    WORD  dmDriverVersion;
    WORD  dmSize;
    WORD  dmDriverExtra;
    DWORD dmFields;
    LONG  dmPositionX;
    LONG  dmPositionY;
    DWORD dmDisplayOrientation;
    DWORD dmDisplayFixedOutput;
    WORD  dmColor;
    WORD  dmDuplex;
    WORD  dmYResolution;
    WORD  dmTTOption;
    WORD  dmCollate;
    char  dmFormName[32];
    WORD  dmLogPixels;
    DWORD dmBitsPerPel;
    DWORD dmPelsWidth;
    DWORD dmPelsHeight;
    DWORD dmDisplayFlags;
    DWORD dmDisplayFrequency;
} DEVMODEA;

typedef LRESULT (CALLBACK *WNDPROC)(HWND, UINT, WPARAM, LPARAM);

/* Win32 constants */
#define DLL_PROCESS_ATTACH 1u
#define DLL_PROCESS_DETACH 0u
#define GMEM_FIXED         0x0000u
#define GMEM_ZEROINIT      0x0040u
#define BI_RGB             0u
#define DIB_RGB_COLORS     0u
#define SRCCOPY            0x00CC0020u
#define BITSPIXEL          12
#define PLANES             14
#define SM_CXSCREEN        0
#define SM_CYSCREEN        1
#define GWL_WNDPROC        (-4)
#define GWL_STYLE          (-16)
#define GWL_EXSTYLE        (-20)
#define GW_OWNER           4u

#define WS_OVERLAPPED      0x00000000u
#define WS_POPUP           0x80000000u
#define WS_VISIBLE         0x10000000u
#define WS_MINIMIZE        0x20000000u
#define WS_CAPTION         0x00C00000u
#define WS_BORDER          0x00800000u
#define WS_DLGFRAME        0x00400000u
#define WS_SYSMENU         0x00080000u
#define WS_THICKFRAME      0x00040000u
#define WS_MINIMIZEBOX     0x00020000u
#define WS_MAXIMIZEBOX     0x00010000u

#define HWND_TOP           ((HWND)(intptr_t)0)
#define HWND_TOPMOST       ((HWND)(intptr_t)-1)
#define HWND_NOTOPMOST     ((HWND)(intptr_t)-2)

#define SWP_NOSIZE         0x0001u
#define SWP_NOMOVE         0x0002u
#define SWP_NOZORDER       0x0004u
#define SWP_NOACTIVATE     0x0010u
#define SWP_FRAMECHANGED   0x0020u
#define SWP_SHOWWINDOW     0x0040u

#define SW_HIDE            0
#define SW_SHOWNORMAL      1
#define SW_MINIMIZE        6
#define SW_RESTORE         9

#define WM_DESTROY         0x0002u
#define WM_SIZE            0x0005u
#define WM_ACTIVATE        0x0006u
#define WM_SHOWWINDOW      0x0018u
#define WM_ACTIVATEAPP     0x001Cu
#define WM_DISPLAYCHANGE   0x007Eu
#define WM_NCDESTROY       0x0082u

#define WA_INACTIVE        0u
#define WA_ACTIVE          1u
#define WA_CLICKACTIVE     2u
#define SIZE_RESTORED      0u
#define SIZE_MINIMIZED     1u
#define SIZE_MAXIMIZED     2u

#define DM_BITSPERPEL      0x00040000u
#define DM_PELSWIDTH       0x00080000u
#define DM_PELSHEIGHT      0x00100000u
#define DM_DISPLAYFREQUENCY 0x00400000u
#define CDS_TEST           0x00000002u
#define CDS_FULLSCREEN     0x00000004u
#define DISP_CHANGE_SUCCESSFUL 0
#define DISP_CHANGE_RESTART    1
#define DISP_CHANGE_FAILED     (-1)
#define DISP_CHANGE_BADMODE    (-2)
#define DISP_CHANGE_BADFLAGS   (-4)

/* Standard COM / DirectDraw / Direct3D HRESULTs */
#define S_OK                       ((HRESULT)0x00000000)
#define DD_OK                      S_OK
#define D3D_OK                     S_OK
#define E_NOTIMPL                  ((HRESULT)0x80004001)
#define E_NOINTERFACE              ((HRESULT)0x80004002)
#define E_POINTER                  ((HRESULT)0x80004003)
#define E_FAIL                     ((HRESULT)0x80004005)
#define E_OUTOFMEMORY              ((HRESULT)0x8007000E)
#define E_INVALIDARG               ((HRESULT)0x80070057)
#define CLASS_E_NOAGGREGATION      ((HRESULT)0x80040110)

#define MAKE_DDHRESULT(code) ((HRESULT)(0x88760000u | (unsigned)(code)))
#define DDERR_ALREADYINITIALIZED        MAKE_DDHRESULT(5)
#define DDERR_CANNOTATTACHSURFACE       MAKE_DDHRESULT(10)
#define DDERR_CANNOTDETACHSURFACE       MAKE_DDHRESULT(20)
#define DDERR_GENERIC                   E_FAIL
#define DDERR_INVALIDCAPS               MAKE_DDHRESULT(100)
#define DDERR_INVALIDMODE               MAKE_DDHRESULT(120)
#define DDERR_INVALIDOBJECT             MAKE_DDHRESULT(130)
#define DDERR_INVALIDPARAMS             E_INVALIDARG
#define DDERR_INVALIDPIXELFORMAT        MAKE_DDHRESULT(145)
#define DDERR_INVALIDRECT               MAKE_DDHRESULT(150)
#define DDERR_LOCKEDSURFACES            MAKE_DDHRESULT(160)
#define DDERR_NO3D                      MAKE_DDHRESULT(170)
#define DDERR_NOALPHAHW                 MAKE_DDHRESULT(180)
#define DDERR_NOCOLORCONVHW             MAKE_DDHRESULT(210)
#define DDERR_NOCOOPERATIVELEVELSET     MAKE_DDHRESULT(212)
#define DDERR_NOCOLORKEY                MAKE_DDHRESULT(215)
#define DDERR_NOCOLORKEYHW              MAKE_DDHRESULT(220)
#define DDERR_NOEXCLUSIVEMODE           MAKE_DDHRESULT(225)
#define DDERR_NOOVERLAYHW               MAKE_DDHRESULT(260)
#define DDERR_NORASTEROPHW              MAKE_DDHRESULT(280)
#define DDERR_NOSTRETCHHW               MAKE_DDHRESULT(310)
#define DDERR_NOTEXTUREHW               MAKE_DDHRESULT(330)
#define DDERR_NOVSYNCHW                 MAKE_DDHRESULT(335)
#define DDERR_NOZBUFFERHW               MAKE_DDHRESULT(340)
#define DDERR_OUTOFMEMORY               E_OUTOFMEMORY
#define DDERR_OUTOFVIDEOMEMORY          MAKE_DDHRESULT(380)
#define DDERR_SURFACEALREADYATTACHED    MAKE_DDHRESULT(410)
#define DDERR_SURFACEBUSY               MAKE_DDHRESULT(430)
#define DDERR_CANTLOCKSURFACE           MAKE_DDHRESULT(435)
#define DDERR_SURFACELOST               MAKE_DDHRESULT(450)
#define DDERR_SURFACENOTATTACHED        MAKE_DDHRESULT(460)
#define DDERR_TOOBIGHEIGHT              MAKE_DDHRESULT(470)
#define DDERR_TOOBIGWIDTH               MAKE_DDHRESULT(490)
#define DDERR_UNSUPPORTED               E_NOTIMPL
#define DDERR_VERTICALBLANKINPROGRESS   MAKE_DDHRESULT(537)
#define DDERR_DDSCAPSCOMPLEXREQUIRED    MAKE_DDHRESULT(542)
#define DDERR_INVALIDDIRECTDRAWGUID     MAKE_DDHRESULT(561)
#define DDERR_NODIRECTDRAWHW            MAKE_DDHRESULT(563)
#define DDERR_PRIMARYSURFACEALREADYEXISTS MAKE_DDHRESULT(564)
#define DDERR_NOEMULATION               MAKE_DDHRESULT(565)
#define DDERR_CLIPPERISUSINGHWND        MAKE_DDHRESULT(567)
#define DDERR_NOCLIPPERATTACHED         MAKE_DDHRESULT(568)
#define DDERR_NOHWND                    MAKE_DDHRESULT(569)
#define DDERR_HWNDALREADYSET            MAKE_DDHRESULT(571)
#define DDERR_NOPALETTEATTACHED         MAKE_DDHRESULT(572)
#define DDERR_BLTFASTCANTCLIP           MAKE_DDHRESULT(574)
#define DDERR_NOTAOVERLAYSURFACE        MAKE_DDHRESULT(580)
#define DDERR_EXCLUSIVEMODEALREADYSET   MAKE_DDHRESULT(581)
#define DDERR_NOTFLIPPABLE              MAKE_DDHRESULT(582)
#define DDERR_NOTLOCKED                 MAKE_DDHRESULT(584)
#define DDERR_CANTCREATEDC              MAKE_DDHRESULT(585)
#define DDERR_NODC                      MAKE_DDHRESULT(586)
#define DDERR_WRONGMODE                 MAKE_DDHRESULT(587)
#define DDERR_IMPLICITLYCREATED         MAKE_DDHRESULT(588)
#define DDERR_UNSUPPORTEDMODE           MAKE_DDHRESULT(590)
#define DDERR_NOMIPMAPHW                MAKE_DDHRESULT(591)
#define DDERR_NOFOCUSWINDOW             MAKE_DDHRESULT(602)
#define DDERR_DCALREADYCREATED          MAKE_DDHRESULT(620)
#define DDERR_NOTFOUND                  MAKE_DDHRESULT(255)
#define DDERR_DEVICEDOESNTOWNSURFACE    MAKE_DDHRESULT(699)

#define D3DERR_INITFAILED               MAKE_DDHRESULT(706)
#define D3DERR_INVALID_DEVICE           MAKE_DDHRESULT(705)
#define D3DERR_INVALIDCURRENTVIEWPORT   MAKE_DDHRESULT(735)
#define D3DERR_LIGHT_SET_FAILED         MAKE_DDHRESULT(750)
#define D3DERR_LIGHTHASVIEWPORT         MAKE_DDHRESULT(751)
#define D3DERR_LIGHTNOTINTHISVIEWPORT   MAKE_DDHRESULT(752)
#define D3DERR_SCENE_IN_SCENE           MAKE_DDHRESULT(760)
#define D3DERR_SCENE_NOT_IN_SCENE       MAKE_DDHRESULT(761)
#define D3DERR_NOVIEWPORTS              MAKE_DDHRESULT(772)
#define D3DERR_VIEWPORTDATANOTSET       MAKE_DDHRESULT(773)
#define D3DERR_VIEWPORTHASNODEVICE      MAKE_DDHRESULT(774)
#define D3DERR_INVALIDVERTEXFORMAT      MAKE_DDHRESULT(2048)
#define D3DERR_VERTEXBUFFEROPTIMIZED    MAKE_DDHRESULT(2060)
#define D3DERR_VERTEXBUFFERLOCKED       MAKE_DDHRESULT(2062)

#define D3DNEXT_NEXT 0x01u
#define D3DNEXT_HEAD 0x02u
#define D3DNEXT_TAIL 0x04u

#define D3DDP_WAIT               0x00000001u
#define D3DDP_OUTOFORDER         0x00000002u
#define D3DDP_DONOTCLIP          0x00000004u
#define D3DDP_DONOTUPDATEEXTENTS 0x00000008u
#define D3DDP_DONOTLIGHT         0x00000010u

#define D3DVBCAPS_DONOTCLIP    0x00000001u
#define D3DVBCAPS_SYSTEMMEMORY 0x00000800u
#define D3DVBCAPS_WRITEONLY    0x00010000u
#define D3DVBCAPS_OPTIMIZED    0x80000000u

#define D3DFVF_RESERVED0      0x0001u
#define D3DFVF_POSITION_MASK  0x000Eu
#define D3DFVF_XYZ            0x0002u
#define D3DFVF_XYZRHW         0x0004u
#define D3DFVF_NORMAL         0x0010u
#define D3DFVF_RESERVED1      0x0020u
#define D3DFVF_DIFFUSE        0x0040u
#define D3DFVF_SPECULAR       0x0080u
#define D3DFVF_TEXCOUNT_MASK  0x0F00u
#define D3DFVF_TEXCOUNT_SHIFT 8u
#define D3DFVF_TEX0           0x0000u
#define D3DFVF_TEX1           0x0100u
#define D3DFVF_TEX2           0x0200u
#define D3DFVF_RESERVED2      0xF000u

#define D3DCOLOR_MONO 1u
#define D3DCOLOR_RGB  2u

#define D3DTRANSFORMCAPS_CLIP   0x00000001u
#define D3DLIGHTINGMODEL_RGB    0x00000001u
#define D3DLIGHTINGMODEL_MONO   0x00000002u
#define D3DLIGHTCAPS_POINT       0x00000001u
#define D3DLIGHTCAPS_SPOT        0x00000002u
#define D3DLIGHTCAPS_DIRECTIONAL 0x00000004u

#define D3DDD_COLORMODEL            0x00000001u
#define D3DDD_DEVCAPS               0x00000002u
#define D3DDD_TRANSFORMCAPS         0x00000004u
#define D3DDD_LIGHTINGCAPS          0x00000008u
#define D3DDD_BCLIPPING             0x00000010u
#define D3DDD_LINECAPS              0x00000020u
#define D3DDD_TRICAPS               0x00000040u
#define D3DDD_DEVICERENDERBITDEPTH  0x00000080u
#define D3DDD_DEVICEZBUFFERBITDEPTH 0x00000100u
#define D3DDD_MAXBUFFERSIZE         0x00000200u
#define D3DDD_MAXVERTEXCOUNT        0x00000400u

#define D3DFDS_COLORMODEL         0x00000001u
#define D3DFDS_GUID               0x00000002u
#define D3DFDS_HARDWARE           0x00000004u
#define D3DFDS_TRIANGLES          0x00000008u
#define D3DFDS_LINES              0x00000010u
#define D3DFDS_MISCCAPS           0x00000020u
#define D3DFDS_RASTERCAPS         0x00000040u
#define D3DFDS_ZCMPCAPS           0x00000080u
#define D3DFDS_ALPHACMPCAPS       0x00000100u
#define D3DFDS_SRCBLENDCAPS       0x00000200u
#define D3DFDS_DSTBLENDCAPS       0x00000400u
#define D3DFDS_SHADECAPS          0x00000800u
#define D3DFDS_TEXTURECAPS        0x00001000u
#define D3DFDS_TEXTUREFILTERCAPS  0x00002000u
#define D3DFDS_TEXTUREBLENDCAPS   0x00004000u
#define D3DFDS_TEXTUREADDRESSCAPS 0x00008000u

#define D3DLIGHT_POINT       1u
#define D3DLIGHT_SPOT        2u
#define D3DLIGHT_DIRECTIONAL 3u
#define D3DLIGHT_ACTIVE      0x00000001u

#define D3DLIGHTSTATE_MATERIAL    1u
#define D3DLIGHTSTATE_AMBIENT     2u
#define D3DLIGHTSTATE_COLORMODEL  3u
#define D3DLIGHTSTATE_FOGMODE     4u
#define D3DLIGHTSTATE_FOGSTART    5u
#define D3DLIGHTSTATE_FOGEND      6u
#define D3DLIGHTSTATE_FOGDENSITY  7u
#define D3DLIGHTSTATE_COLORVERTEX 8u

#define D3DRENDERSTATE_TEXTUREHANDLE             1u
#define D3DRENDERSTATE_ZENABLE                   7u
#define D3DRENDERSTATE_LASTPIXEL                 16u
#define D3DRENDERSTATE_ZVISIBLE                  30u
#define D3DRENDERSTATE_SUBPIXELX                 32u
#define D3DRENDERSTATE_FOGSTART                  36u
#define D3DRENDERSTATE_FOGEND                    37u
#define D3DRENDERSTATE_FOGDENSITY                38u
#define D3DRENDERSTATE_STIPPLEENABLE             39u
#define D3DRENDERSTATE_FLUSHBATCH                50u
#define D3DRENDERSTATE_TRANSLUCENTSORTINDEPENDENT 51u
#define D3DRENDERSTATE_AMBIENT                   139u
#define D3DRENDERSTATE_FOGVERTEXMODE             140u
#define D3DRENDERSTATE_COLORVERTEX               141u

/* DirectDraw constants */
#define DDCREATE_HARDWAREONLY  1u
#define DDCREATE_EMULATIONONLY 2u
#define DDENUMRET_CANCEL       0
#define DDENUMRET_OK           1
#define D3DENUMRET_CANCEL      0
#define D3DENUMRET_OK          1
#define MAX_DDDEVICEID_STRING  512
#define DDGDI_GETHOSTIDENTIFIER 1u

#define DDENUM_ATTACHEDSECONDARYDEVICES 1u
#define DDENUM_DETACHEDSECONDARYDEVICES 2u
#define DDENUM_NONDISPLAYDEVICES        4u

#define DDEDM_REFRESHRATES      1u
#define DDEDM_STANDARDVGAMODES  2u

#define DDENUMSURFACES_ALL           0x01u
#define DDENUMSURFACES_MATCH         0x02u
#define DDENUMSURFACES_NOMATCH       0x04u
#define DDENUMSURFACES_CANBECREATED  0x08u
#define DDENUMSURFACES_DOESEXIST     0x10u

#define DDSCL_FULLSCREEN         0x0001u
#define DDSCL_ALLOWREBOOT        0x0002u
#define DDSCL_NOWINDOWCHANGES    0x0004u
#define DDSCL_NORMAL             0x0008u
#define DDSCL_EXCLUSIVE          0x0010u
#define DDSCL_ALLOWMODEX         0x0040u
#define DDSCL_SETFOCUSWINDOW     0x0080u
#define DDSCL_SETDEVICEWINDOW    0x0100u
#define DDSCL_CREATEDEVICEWINDOW 0x0200u
#define DDSCL_MULTITHREADED      0x0400u
#define DDSCL_FPUSETUP           0x0800u
#define DDSCL_FPUPRESERVE        0x1000u

#define DDSD_CAPS            0x00000001u
#define DDSD_HEIGHT          0x00000002u
#define DDSD_WIDTH           0x00000004u
#define DDSD_PITCH           0x00000008u
#define DDSD_BACKBUFFERCOUNT 0x00000020u
#define DDSD_LPSURFACE       0x00000800u
#define DDSD_PIXELFORMAT     0x00001000u
#define DDSD_MIPMAPCOUNT     0x00020000u
#define DDSD_REFRESHRATE     0x00040000u
#define DDSD_TEXTURESTAGE    0x00100000u

#define DDSCAPS_ALPHA            0x00000002u
#define DDSCAPS_BACKBUFFER       0x00000004u
#define DDSCAPS_COMPLEX          0x00000008u
#define DDSCAPS_FLIP             0x00000010u
#define DDSCAPS_FRONTBUFFER      0x00000020u
#define DDSCAPS_OFFSCREENPLAIN   0x00000040u
#define DDSCAPS_OVERLAY          0x00000080u
#define DDSCAPS_PALETTE          0x00000100u
#define DDSCAPS_PRIMARYSURFACE   0x00000200u
#define DDSCAPS_PRIMARYSURFACELEFT 0x00000400u
#define DDSCAPS_SYSTEMMEMORY     0x00000800u
#define DDSCAPS_TEXTURE          0x00001000u
#define DDSCAPS_3DDEVICE         0x00002000u
#define DDSCAPS_VIDEOMEMORY      0x00004000u
#define DDSCAPS_VISIBLE          0x00008000u
#define DDSCAPS_WRITEONLY        0x00010000u
#define DDSCAPS_ZBUFFER          0x00020000u
#define DDSCAPS_OWNDC            0x00040000u
#define DDSCAPS_LIVEVIDEO        0x00080000u
#define DDSCAPS_HWCODEC          0x00100000u
#define DDSCAPS_MODEX            0x00200000u
#define DDSCAPS_MIPMAP           0x00400000u
#define DDSCAPS_VIDEOPORT        0x08000000u
#define DDSCAPS_LOCALVIDMEM      0x10000000u
#define DDSCAPS_NONLOCALVIDMEM   0x20000000u

#define DDSCAPS2_HINTDYNAMIC       0x00000004u
#define DDSCAPS2_HINTSTATIC        0x00000008u
#define DDSCAPS2_TEXTUREMANAGE     0x00000010u
#define DDSCAPS2_CUBEMAP           0x00000200u
#define DDSCAPS2_MIPMAPSUBLEVEL    0x00010000u
#define DDSCAPS2_D3DTEXTUREMANAGE  0x00020000u
#define DDSCAPS2_VOLUME            0x00200000u

#define DDPF_ALPHAPIXELS 0x00000001u
#define DDPF_RGB         0x00000040u
#define DDPF_ZBUFFER     0x00000400u

#define DDBLT_ALPHADEST                 0x00000001u
#define DDBLT_ALPHADESTCONSTOVERRIDE    0x00000002u
#define DDBLT_ALPHADESTNEG              0x00000004u
#define DDBLT_ALPHADESTSURFACEOVERRIDE  0x00000008u
#define DDBLT_ALPHAEDGEBLEND            0x00000010u
#define DDBLT_ALPHASRC                  0x00000020u
#define DDBLT_ALPHASRCCONSTOVERRIDE     0x00000040u
#define DDBLT_ALPHASRCNEG               0x00000080u
#define DDBLT_ALPHASRCSURFACEOVERRIDE   0x00000100u
#define DDBLT_ASYNC                     0x00000200u
#define DDBLT_COLORFILL                 0x00000400u
#define DDBLT_DDFX                      0x00000800u
#define DDBLT_DDROPS                    0x00001000u
#define DDBLT_KEYDEST                   0x00002000u
#define DDBLT_KEYDESTOVERRIDE           0x00004000u
#define DDBLT_KEYSRC                    0x00008000u
#define DDBLT_KEYSRCOVERRIDE            0x00010000u
#define DDBLT_ROP                       0x00020000u
#define DDBLT_ROTATIONANGLE             0x00040000u
#define DDBLT_ZBUFFER                   0x00080000u
#define DDBLT_ZBUFFERDESTCONSTOVERRIDE  0x00100000u
#define DDBLT_ZBUFFERDESTOVERRIDE       0x00200000u
#define DDBLT_ZBUFFERSRCCONSTOVERRIDE   0x00400000u
#define DDBLT_ZBUFFERSRCOVERRIDE        0x00800000u
#define DDBLT_WAIT                      0x01000000u
#define DDBLT_DEPTHFILL                 0x02000000u
#define DDBLT_DONOTWAIT                 0x08000000u

#define DDBLTFAST_NOCOLORKEY   0x00u
#define DDBLTFAST_SRCCOLORKEY  0x01u
#define DDBLTFAST_DESTCOLORKEY 0x02u
#define DDBLTFAST_WAIT         0x10u
#define DDBLTFAST_DONOTWAIT    0x20u

#define DDLOCK_WAIT            0x0001u
#define DDLOCK_EVENT           0x0002u
#define DDLOCK_READONLY        0x0010u
#define DDLOCK_WRITEONLY       0x0020u
#define DDLOCK_NOSYSLOCK       0x0800u
#define DDLOCK_NOOVERWRITE     0x1000u
#define DDLOCK_DISCARDCONTENTS 0x2000u
#define DDLOCK_DONOTWAIT       0x00004000u
#define DDLOCK_NODIRTYUPDATE   0x00010000u

#define DDFLIP_WAIT            0x00000001u
#define DDFLIP_EVEN            0x00000002u
#define DDFLIP_ODD             0x00000004u
#define DDFLIP_NOVSYNC         0x00000008u
#define DDFLIP_STEREO          0x00000010u
#define DDFLIP_DONOTWAIT       0x00000020u
#define DDFLIP_INTERVAL2       0x02000000u
#define DDFLIP_INTERVAL3       0x03000000u
#define DDFLIP_INTERVAL4       0x04000000u

#define DDGBS_CANBLT           1u
#define DDGBS_ISBLTDONE        2u
#define DDGFS_CANFLIP          1u
#define DDGFS_ISFLIPDONE       2u
#define DDWAITVB_BLOCKBEGIN      1u
#define DDWAITVB_BLOCKBEGINEVENT 2u
#define DDWAITVB_BLOCKEND        4u

#define DDCAPS_3D              0x00000001u
#define DDCAPS_BLT             0x00000040u
#define DDCAPS_BLTSTRETCH      0x00000200u
#define DDCAPS_BLTCOLORFILL    0x04000000u
#define DDCAPS_CANBLTSYSMEM    0x00080000u
#define DDCAPS_CANCLIP         0x00100000u
#define DDCAPS_COLORKEY        0x00400000u
#define DDCAPS_ALPHA           0x00000008u
#define DDCAPS_OVERLAY         0x00000800u
#define DDCAPS2_CANRENDERWINDOWED  0x00080000u
#define DDCAPS2_NOPAGELOCKREQUIRED 0x00100000u
#define DDCAPS2_FLIPNOVSYNC        0x00040000u
#define DDCAPS2_WIDESURFACES       0x00001000u
#define DDCAPS2_NO2DDURING3DSCENE  0x00000002u
#define DDPCAPS_8BIT           0x00000004u

#define DDBD_16 0x00000400u
#define DDBD_32 0x00000100u

/* Direct3D 7 constants */
#define D3DDEVCAPS_FLOATTLVERTEX         0x00000001u
#define D3DDEVCAPS_TLVERTEXSYSTEMMEMORY  0x00000040u
#define D3DDEVCAPS_TEXTURESYSTEMMEMORY   0x00000100u
#define D3DDEVCAPS_TEXTUREVIDEOMEMORY    0x00000200u
#define D3DDEVCAPS_DRAWPRIMTLVERTEX      0x00000400u
#define D3DDEVCAPS_CANRENDERAFTERFLIP    0x00000800u
#define D3DDEVCAPS_DRAWPRIMITIVES2       0x00002000u
#define D3DDEVCAPS_HWRASTERIZATION       0x00080000u

#define D3DPMISCCAPS_MASKZ     0x00000002u
#define D3DPMISCCAPS_CULLNONE  0x00000010u
#define D3DPMISCCAPS_CULLCW    0x00000020u
#define D3DPMISCCAPS_CULLCCW   0x00000040u
#define D3DPRASTERCAPS_ZTEST     0x00000010u
#define D3DPRASTERCAPS_FOGVERTEX 0x00000080u

#define D3DPCMPCAPS_NEVER        0x01u
#define D3DPCMPCAPS_LESS         0x02u
#define D3DPCMPCAPS_EQUAL        0x04u
#define D3DPCMPCAPS_LESSEQUAL    0x08u
#define D3DPCMPCAPS_GREATER      0x10u
#define D3DPCMPCAPS_NOTEQUAL     0x20u
#define D3DPCMPCAPS_GREATEREQUAL 0x40u
#define D3DPCMPCAPS_ALWAYS       0x80u

#define D3DPBLENDCAPS_ZERO        0x0001u
#define D3DPBLENDCAPS_ONE         0x0002u
#define D3DPBLENDCAPS_SRCCOLOR    0x0004u
#define D3DPBLENDCAPS_INVSRCCOLOR 0x0008u
#define D3DPBLENDCAPS_SRCALPHA    0x0010u
#define D3DPBLENDCAPS_INVSRCALPHA 0x0020u

#define D3DPSHADECAPS_COLORFLATRGB       0x0008u
#define D3DPSHADECAPS_COLORGOURAUDRGB    0x0040u
#define D3DPSHADECAPS_ALPHAFLATBLEND     0x1000u
#define D3DPSHADECAPS_ALPHAGOURAUDBLEND  0x4000u

#define D3DPTEXTURECAPS_PERSPECTIVE             0x01u
#define D3DPTEXTURECAPS_ALPHA                   0x04u
#define D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE 0x40u

#define D3DPTFILTERCAPS_NEAREST     0x0001u
#define D3DPTFILTERCAPS_LINEAR      0x0002u
#define D3DPTFILTERCAPS_MINFPOINT   0x0100u
#define D3DPTFILTERCAPS_MINFLINEAR  0x0200u
#define D3DPTFILTERCAPS_MAGFPOINT   0x01000000u
#define D3DPTFILTERCAPS_MAGFLINEAR  0x02000000u

#define D3DPTBLENDCAPS_DECAL         0x01u
#define D3DPTBLENDCAPS_MODULATE      0x02u
#define D3DPTBLENDCAPS_COPY          0x40u
#define D3DPTBLENDCAPS_MODULATEALPHA 0x08u

#define D3DPTADDRESSCAPS_WRAP          0x01u
#define D3DPTADDRESSCAPS_CLAMP         0x04u
#define D3DPTADDRESSCAPS_INDEPENDENTUV 0x10u

#define D3DTEXOPCAPS_DISABLE    0x01u
#define D3DTEXOPCAPS_SELECTARG1 0x02u
#define D3DTEXOPCAPS_SELECTARG2 0x04u
#define D3DTEXOPCAPS_MODULATE   0x08u

#define D3DCLEAR_TARGET  1u
#define D3DCLEAR_ZBUFFER 2u
#define D3DPT_TRIANGLELIST 4u
#define D3DFVF_TLVERTEX  0x01C4u

/* DirectDraw & Direct3D structures */
typedef struct _DDPIXELFORMAT {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwFourCC;
    union { DWORD dwRGBBitCount; DWORD dwZBufferBitDepth; };
    union { DWORD dwRBitMask;    DWORD dwStencilBitDepth; };
    union { DWORD dwGBitMask;    DWORD dwZBitMask; };
    union { DWORD dwBBitMask;    DWORD dwStencilBitMask; };
    DWORD dwRGBAlphaBitMask;
} DDPIXELFORMAT, *LPDDPIXELFORMAT;

typedef struct _DDCOLORKEY { DWORD dwColorSpaceLowValue, dwColorSpaceHighValue; } DDCOLORKEY, *LPDDCOLORKEY;
typedef struct _DDSCAPS  { DWORD dwCaps; } DDSCAPS, *LPDDSCAPS;
typedef struct _DDSCAPS2 { DWORD dwCaps, dwCaps2, dwCaps3, dwCaps4; } DDSCAPS2, *LPDDSCAPS2;

typedef struct _DDBLTFX {
    DWORD dwSize;
    DWORD dwDDFX;
    DWORD dwROP;
    DWORD dwDDROP;
    DWORD dwRotationAngle;
    DWORD dwZBufferOpCode;
    DWORD dwZBufferLow;
    DWORD dwZBufferHigh;
    DWORD dwZBufferBaseDest;
    DWORD dwZDestConstBitDepth;
    DWORD dwZDestConst;
    DWORD dwZSrcConstBitDepth;
    DWORD dwZSrcConst;
    DWORD dwAlphaEdgeBlendBitDepth;
    DWORD dwAlphaEdgeBlend;
    DWORD dwReserved;
    DWORD dwAlphaDestConstBitDepth;
    DWORD dwAlphaDestConst;
    DWORD dwAlphaSrcConstBitDepth;
    DWORD dwAlphaSrcConst;
    DWORD dwFillColor;
    DDCOLORKEY ddckDestColorkey;
    DDCOLORKEY ddckSrcColorkey;
} DDBLTFX, *LPDDBLTFX;

typedef struct _DDOVERLAYFX { DWORD dwSize; } DDOVERLAYFX, *LPDDOVERLAYFX;
typedef struct _DDBLTBATCH  { LPRECT lprDest; void *lpDDSSrc; LPRECT lprSrc; DWORD dwFlags; LPDDBLTFX lpDDBltFx; } DDBLTBATCH, *LPDDBLTBATCH;

/* Keep DDSURFACEDESC an exact prefix of DDSURFACEDESC2 even on 64-bit host. */
typedef struct _DDSURFACEDESC {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwHeight;
    DWORD dwWidth;
    LONG  lPitch;
    DWORD dwBackBufferCount;
    union { DWORD dwMipMapCount; DWORD dwRefreshRate; };
    DWORD dwAlphaBitDepth;
    DWORD dwReserved;
    LPVOID lpSurface;
    DDCOLORKEY ddckCKDestOverlay;
    DDCOLORKEY ddckCKDestBlt;
    DDCOLORKEY ddckCKSrcOverlay;
    DDCOLORKEY ddckCKSrcBlt;
    DDPIXELFORMAT ddpfPixelFormat;
    DDSCAPS ddsCaps;
} DDSURFACEDESC, *LPDDSURFACEDESC;

typedef struct _DDSURFACEDESC2 {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwHeight;
    DWORD dwWidth;
    LONG  lPitch;
    DWORD dwBackBufferCount;
    union { DWORD dwMipMapCount; DWORD dwRefreshRate; };
    DWORD dwAlphaBitDepth;
    DWORD dwReserved;
    LPVOID lpSurface;
    DDCOLORKEY ddckCKDestOverlay;
    DDCOLORKEY ddckCKDestBlt;
    DDCOLORKEY ddckCKSrcOverlay;
    DDCOLORKEY ddckCKSrcBlt;
    DDPIXELFORMAT ddpfPixelFormat;
    DDSCAPS2 ddsCaps;
    DWORD dwTextureStage;
} DDSURFACEDESC2, *LPDDSURFACEDESC2;

typedef struct _DDCAPS_DX7 {
    DWORD dwSize;
    DWORD dwCaps;
    DWORD dwCaps2;
    DWORD dwCKeyCaps;
    DWORD dwFXCaps;
    DWORD dwFXAlphaCaps;
    DWORD dwPalCaps;
    DWORD dwSVCaps;
    DWORD dwAlphaBltConstBitDepths;
    DWORD dwAlphaBltPixelBitDepths;
    DWORD dwAlphaBltSurfaceBitDepths;
    DWORD dwAlphaOverlayConstBitDepths;
    DWORD dwAlphaOverlayPixelBitDepths;
    DWORD dwAlphaOverlaySurfaceBitDepths;
    DWORD dwZBufferBitDepths;
    DWORD dwVidMemTotal;
    DWORD dwVidMemFree;
    DWORD dwMaxVisibleOverlays;
    DWORD dwCurrVisibleOverlays;
    DWORD dwNumFourCCCodes;
    DWORD dwAlignBoundarySrc;
    DWORD dwAlignSizeSrc;
    DWORD dwAlignBoundaryDest;
    DWORD dwAlignSizeDest;
    DWORD dwAlignStrideAlign;
    DWORD dwRops[8];
    DDSCAPS ddsOldCaps;
    DWORD dwMinOverlayStretch;
    DWORD dwMaxOverlayStretch;
    DWORD dwMinLiveVideoStretch;
    DWORD dwMaxLiveVideoStretch;
    DWORD dwMinHwCodecStretch;
    DWORD dwMaxHwCodecStretch;
    DWORD dwReserved1, dwReserved2, dwReserved3;
    DWORD dwSVBCaps;
    DWORD dwSVBCKeyCaps;
    DWORD dwSVBFXCaps;
    DWORD dwSVBRops[8];
    DWORD dwVSBCaps;
    DWORD dwVSBCKeyCaps;
    DWORD dwVSBFXCaps;
    DWORD dwVSBRops[8];
    DWORD dwSSBCaps;
    DWORD dwSSBCKeyCaps;
    DWORD dwSSBFXCaps;
    DWORD dwSSBRops[8];
    DWORD dwMaxVideoPorts;
    DWORD dwCurrVideoPorts;
    DWORD dwSVBCaps2;
    DWORD dwNLVBCaps;
    DWORD dwNLVBCaps2;
    DWORD dwNLVBCKeyCaps;
    DWORD dwNLVBFXCaps;
    DWORD dwNLVBRops[8];
    DDSCAPS2 ddsCaps;
} DDCAPS_DX7, DDCAPS, *LPDDCAPS;
typedef DDCAPS_DX7 DDCAPS_DX5;
typedef DDCAPS_DX7 DDCAPS_DX3;

typedef struct tagDDDEVICEIDENTIFIER {
    char szDriver[MAX_DDDEVICEID_STRING];
    char szDescription[MAX_DDDEVICEID_STRING];
    LARGE_INTEGER liDriverVersion;
    DWORD dwVendorId, dwDeviceId, dwSubSysId, dwRevision;
    GUID guidDeviceIdentifier;
} DDDEVICEIDENTIFIER, *LPDDDEVICEIDENTIFIER;

typedef struct tagDDDEVICEIDENTIFIER2 {
    char szDriver[MAX_DDDEVICEID_STRING];
    char szDescription[MAX_DDDEVICEID_STRING];
    LARGE_INTEGER liDriverVersion;
    DWORD dwVendorId, dwDeviceId, dwSubSysId, dwRevision;
    GUID guidDeviceIdentifier;
    DWORD dwWHQLLevel;
} DDDEVICEIDENTIFIER2, *LPDDDEVICEIDENTIFIER2;

typedef DWORD D3DCOLORMODEL, D3DMATERIALHANDLE, D3DTEXTUREHANDLE, D3DLIGHTTYPE, D3DLIGHTSTATETYPE;

typedef struct _D3DCOLORVALUE {
    D3DVALUE r, g, b, a;
} D3DCOLORVALUE;

typedef struct _D3DTRANSFORMCAPS {
    DWORD dwSize;
    DWORD dwCaps;
} D3DTRANSFORMCAPS;

typedef struct _D3DLIGHTINGCAPS {
    DWORD dwSize;
    DWORD dwCaps;
    DWORD dwLightingModel;
    DWORD dwNumLights;
} D3DLIGHTINGCAPS;

typedef struct _D3DPRIMCAPS {
    DWORD dwSize, dwMiscCaps, dwRasterCaps, dwZCmpCaps, dwSrcBlendCaps, dwDestBlendCaps;
    DWORD dwAlphaCmpCaps, dwShadeCaps, dwTextureCaps, dwTextureFilterCaps, dwTextureBlendCaps;
    DWORD dwTextureAddressCaps, dwStippleWidth, dwStippleHeight;
} D3DPRIMCAPS;

typedef struct _D3DDeviceDesc {
    DWORD dwSize;
    DWORD dwFlags;
    D3DCOLORMODEL dcmColorModel;
    DWORD dwDevCaps;
    D3DTRANSFORMCAPS dtcTransformCaps;
    WINBOOL bClipping;
    D3DLIGHTINGCAPS dlcLightingCaps;
    D3DPRIMCAPS dpcLineCaps, dpcTriCaps;
    DWORD dwDeviceRenderBitDepth, dwDeviceZBufferBitDepth;
    DWORD dwMaxBufferSize, dwMaxVertexCount;
    DWORD dwMinTextureWidth, dwMinTextureHeight, dwMaxTextureWidth, dwMaxTextureHeight;
    DWORD dwMinStippleWidth, dwMaxStippleWidth, dwMinStippleHeight, dwMaxStippleHeight;
    DWORD dwMaxTextureRepeat, dwMaxTextureAspectRatio, dwMaxAnisotropy;
    D3DVALUE dvGuardBandLeft, dvGuardBandTop, dvGuardBandRight, dvGuardBandBottom;
    D3DVALUE dvExtentsAdjust;
    DWORD dwStencilCaps, dwFVFCaps, dwTextureOpCaps;
    WORD wMaxTextureBlendStages, wMaxSimultaneousTextures;
} D3DDEVICEDESC;

typedef struct _D3DFINDDEVICESEARCH {
    DWORD dwSize;
    DWORD dwFlags;
    WINBOOL bHardware;
    D3DCOLORMODEL dcmColorModel;
    GUID guid;
    DWORD dwCaps;
    D3DPRIMCAPS dpcPrimCaps;
} D3DFINDDEVICESEARCH;

typedef struct _D3DFINDDEVICERESULT {
    DWORD dwSize;
    GUID guid;
    D3DDEVICEDESC ddHwDesc;
    D3DDEVICEDESC ddSwDesc;
} D3DFINDDEVICERESULT;

typedef struct _D3DDeviceDesc7 {
    DWORD dwDevCaps;
    D3DPRIMCAPS dpcLineCaps, dpcTriCaps;
    DWORD dwDeviceRenderBitDepth, dwDeviceZBufferBitDepth;
    DWORD dwMinTextureWidth, dwMinTextureHeight, dwMaxTextureWidth, dwMaxTextureHeight;
    DWORD dwMaxTextureRepeat, dwMaxTextureAspectRatio, dwMaxAnisotropy;
    D3DVALUE dvGuardBandLeft, dvGuardBandTop, dvGuardBandRight, dvGuardBandBottom;
    D3DVALUE dvExtentsAdjust;
    DWORD dwStencilCaps, dwFVFCaps, dwTextureOpCaps;
    WORD wMaxTextureBlendStages, wMaxSimultaneousTextures;
    DWORD dwMaxActiveLights;
    D3DVALUE dvMaxVertexW;
    GUID deviceGUID;
    WORD wMaxUserClipPlanes, wMaxVertexBlendMatrices;
    DWORD dwVertexProcessingCaps;
    DWORD dwReserved1, dwReserved2, dwReserved3, dwReserved4;
} D3DDEVICEDESC7;

typedef struct _D3DRECT { LONG x1, y1, x2, y2; } D3DRECT;
typedef struct _D3DMATRIX { float m[4][4]; } D3DMATRIX;
typedef struct _D3DVECTOR { float x, y, z; } D3DVECTOR;
typedef struct _D3DVIEWPORT {
    DWORD dwSize, dwX, dwY, dwWidth, dwHeight;
    D3DVALUE dvScaleX, dvScaleY, dvMaxX, dvMaxY, dvMinZ, dvMaxZ;
} D3DVIEWPORT;
typedef struct _D3DVIEWPORT2 {
    DWORD dwSize, dwX, dwY, dwWidth, dwHeight;
    D3DVALUE dvClipX, dvClipY, dvClipWidth, dvClipHeight, dvMinZ, dvMaxZ;
} D3DVIEWPORT2;
typedef struct _D3DVIEWPORT7 { DWORD dwX, dwY, dwWidth, dwHeight; float dvMinZ, dvMaxZ; } D3DVIEWPORT7;
typedef struct _D3DMATERIAL {
    DWORD dwSize;
    D3DCOLORVALUE dcvDiffuse, dcvAmbient, dcvSpecular, dcvEmissive;
    D3DVALUE dvPower;
    D3DTEXTUREHANDLE hTexture;
    DWORD dwRampSize;
} D3DMATERIAL;
typedef struct _D3DMATERIAL7 {
    D3DCOLORVALUE dcvDiffuse, dcvAmbient, dcvSpecular, dcvEmissive;
    D3DVALUE dvPower;
} D3DMATERIAL7;
typedef struct _D3DLIGHT {
    DWORD dwSize;
    D3DLIGHTTYPE dltType;
    D3DCOLORVALUE dcvColor;
    D3DVECTOR dvPosition, dvDirection;
    D3DVALUE dvRange, dvFalloff, dvAttenuation0, dvAttenuation1, dvAttenuation2, dvTheta, dvPhi;
} D3DLIGHT;
typedef struct _D3DLIGHT2 {
    DWORD dwSize;
    D3DLIGHTTYPE dltType;
    D3DCOLORVALUE dcvColor;
    D3DVECTOR dvPosition, dvDirection;
    D3DVALUE dvRange, dvFalloff, dvAttenuation0, dvAttenuation1, dvAttenuation2, dvTheta, dvPhi;
    DWORD dwFlags;
} D3DLIGHT2;
typedef struct _D3DLIGHT7 {
    D3DLIGHTTYPE dltType;
    D3DCOLORVALUE dcvDiffuse, dcvSpecular, dcvAmbient;
    D3DVECTOR dvPosition, dvDirection;
    D3DVALUE dvRange, dvFalloff, dvAttenuation0, dvAttenuation1, dvAttenuation2, dvTheta, dvPhi;
} D3DLIGHT7;
typedef struct _D3DSTATS { DWORD dwSize, dwTrianglesDrawn, dwLinesDrawn, dwPointsDrawn, dwSpansDrawn, dwVerticesProcessed; } D3DSTATS;
typedef struct _D3DTRANSFORMDATA { DWORD dwSize; } D3DTRANSFORMDATA;
typedef struct _D3DLIGHTDATA { DWORD dwSize; } D3DLIGHTDATA;
typedef struct _D3DCLIPSTATUS { DWORD dummy[6]; } D3DCLIPSTATUS;
typedef struct _D3DVERTEXBUFFERDESC { DWORD dwSize, dwCaps, dwFVF, dwNumVertices; } D3DVERTEXBUFFERDESC;
typedef struct _D3DDRAWPRIMITIVESTRIDEDDATA { DWORD dummy; } D3DDRAWPRIMITIVESTRIDEDDATA;
typedef struct _D3DTLVERTEX { float sx, sy, sz, rhw; D3DCOLOR color, specular; float tu, tv; } D3DTLVERTEX;
typedef DWORD D3DTRANSFORMSTATETYPE, D3DRENDERSTATETYPE, D3DPRIMITIVETYPE, D3DTEXTURESTAGESTATETYPE, D3DSTATEBLOCKTYPE;

/* Forward declarations of COM interfaces */
typedef struct IUnknown IUnknown;
typedef struct IDirectDraw IDirectDraw, *LPDIRECTDRAW;
typedef struct IDirectDraw2 IDirectDraw2, *LPDIRECTDRAW2;
typedef struct IDirectDraw4 IDirectDraw4, *LPDIRECTDRAW4;
typedef struct IDirectDraw7 IDirectDraw7, *LPDIRECTDRAW7;
typedef struct IDirectDrawSurface IDirectDrawSurface, *LPDIRECTDRAWSURFACE;
typedef struct IDirectDrawSurface2 IDirectDrawSurface2, *LPDIRECTDRAWSURFACE2;
typedef struct IDirectDrawSurface3 IDirectDrawSurface3, *LPDIRECTDRAWSURFACE3;
typedef struct IDirectDrawSurface4 IDirectDrawSurface4, *LPDIRECTDRAWSURFACE4;
typedef struct IDirectDrawSurface7 IDirectDrawSurface7, *LPDIRECTDRAWSURFACE7;
typedef struct IDirectDrawClipper IDirectDrawClipper, *LPDIRECTDRAWCLIPPER;
typedef struct IDirectDrawPalette IDirectDrawPalette, *LPDIRECTDRAWPALETTE;
typedef struct IDirect3D IDirect3D;
typedef struct IDirect3D3 IDirect3D3;
typedef struct IDirect3DDevice2 IDirect3DDevice2;
typedef struct IDirect3DDevice3 IDirect3DDevice3;
typedef struct IDirect3DViewport3 IDirect3DViewport3;
typedef struct IDirect3DMaterial3 IDirect3DMaterial3;
typedef struct IDirect3DLight IDirect3DLight;
typedef struct IDirect3DTexture2 IDirect3DTexture2;
typedef struct IDirect3DVertexBuffer IDirect3DVertexBuffer;
typedef struct IDirect3D7 IDirect3D7;
typedef struct IDirect3DDevice7 IDirect3DDevice7;
typedef struct IDirect3DVertexBuffer7 IDirect3DVertexBuffer7;

typedef BOOL (CALLBACK *LPDDENUMCALLBACKA)(GUID *, LPSTR, LPSTR, LPVOID);
typedef BOOL (CALLBACK *LPDDENUMCALLBACKW)(GUID *, LPWSTR, LPWSTR, LPVOID);
typedef BOOL (CALLBACK *LPDDENUMCALLBACKEXA)(GUID *, LPSTR, LPSTR, LPVOID, HANDLE);
typedef BOOL (CALLBACK *LPDDENUMCALLBACKEXW)(GUID *, LPWSTR, LPWSTR, LPVOID, HANDLE);
typedef HRESULT (CALLBACK *LPDDENUMMODESCALLBACK)(LPDDSURFACEDESC, LPVOID);
typedef HRESULT (CALLBACK *LPDDENUMMODESCALLBACK2)(LPDDSURFACEDESC2, LPVOID);
typedef HRESULT (CALLBACK *LPDDENUMSURFACESCALLBACK)(LPDIRECTDRAWSURFACE, LPDDSURFACEDESC, LPVOID);
typedef HRESULT (CALLBACK *LPDDENUMSURFACESCALLBACK2)(LPDIRECTDRAWSURFACE4, LPDDSURFACEDESC2, LPVOID);
typedef HRESULT (CALLBACK *LPDDENUMSURFACESCALLBACK7)(LPDIRECTDRAWSURFACE7, LPDDSURFACEDESC2, LPVOID);
typedef HRESULT (CALLBACK *LPD3DENUMDEVICESCALLBACK)(GUID *, LPSTR, LPSTR, D3DDEVICEDESC *, D3DDEVICEDESC *, void *);
typedef HRESULT (CALLBACK *LPD3DENUMDEVICESCALLBACK7)(LPSTR, LPSTR, D3DDEVICEDESC7 *, LPVOID);
typedef HRESULT (CALLBACK *LPD3DENUMPIXELFORMATSCALLBACK)(LPDDPIXELFORMAT, LPVOID);

typedef struct IUnknownVtbl {
    HRESULT (*QueryInterface)(IUnknown *, REFIID, void **);
    ULONG (*AddRef)(IUnknown *);
    ULONG (*Release)(IUnknown *);
} IUnknownVtbl;
struct IUnknown { IUnknownVtbl *lpVtbl; };

typedef struct IDirectDrawClipperVtbl {
    HRESULT (*QueryInterface)(IDirectDrawClipper *, REFIID, void **);
    ULONG (*AddRef)(IDirectDrawClipper *);
    ULONG (*Release)(IDirectDrawClipper *);
    HRESULT (*GetClipList)(IDirectDrawClipper *, LPRECT, LPRGNDATA, LPDWORD);
    HRESULT (*GetHWnd)(IDirectDrawClipper *, HWND *);
    HRESULT (*Initialize)(IDirectDrawClipper *, LPDIRECTDRAW, DWORD);
    HRESULT (*IsClipListChanged)(IDirectDrawClipper *, WINBOOL *);
    HRESULT (*SetClipList)(IDirectDrawClipper *, LPRGNDATA, DWORD);
    HRESULT (*SetHWnd)(IDirectDrawClipper *, DWORD, HWND);
} IDirectDrawClipperVtbl;
struct IDirectDrawClipper { IDirectDrawClipperVtbl *lpVtbl; };

#define IDirectDrawClipper_Release(p) (p)->lpVtbl->Release(p)
#define IDirectDrawClipper_SetHWnd(p,f,h) (p)->lpVtbl->SetHWnd(p,f,h)
#define IDirectDrawClipper_GetHWnd(p,h) (p)->lpVtbl->GetHWnd(p,h)

#define G9HOST_DEFINE_SURF_VTBL(NAME, IFACE, DESC, CAPS, CB, UNLOCK_T, VER) \
typedef struct NAME##Vtbl { \
    HRESULT (*QueryInterface)(IFACE *, REFIID, void **); \
    ULONG (*AddRef)(IFACE *); \
    ULONG (*Release)(IFACE *); \
    HRESULT (*AddAttachedSurface)(IFACE *, IFACE *); \
    HRESULT (*AddOverlayDirtyRect)(IFACE *, LPRECT); \
    HRESULT (*Blt)(IFACE *, LPRECT, IFACE *, LPRECT, DWORD, LPDDBLTFX); \
    HRESULT (*BltBatch)(IFACE *, LPDDBLTBATCH, DWORD, DWORD); \
    HRESULT (*BltFast)(IFACE *, DWORD, DWORD, IFACE *, LPRECT, DWORD); \
    HRESULT (*DeleteAttachedSurface)(IFACE *, DWORD, IFACE *); \
    HRESULT (*EnumAttachedSurfaces)(IFACE *, LPVOID, CB); \
    HRESULT (*EnumOverlayZOrders)(IFACE *, DWORD, LPVOID, CB); \
    HRESULT (*Flip)(IFACE *, IFACE *, DWORD); \
    HRESULT (*GetAttachedSurface)(IFACE *, CAPS *, IFACE **); \
    HRESULT (*GetBltStatus)(IFACE *, DWORD); \
    HRESULT (*GetCaps)(IFACE *, CAPS *); \
    HRESULT (*GetClipper)(IFACE *, LPDIRECTDRAWCLIPPER *); \
    HRESULT (*GetColorKey)(IFACE *, DWORD, LPDDCOLORKEY); \
    HRESULT (*GetDC)(IFACE *, HDC *); \
    HRESULT (*GetFlipStatus)(IFACE *, DWORD); \
    HRESULT (*GetOverlayPosition)(IFACE *, LPLONG, LPLONG); \
    HRESULT (*GetPalette)(IFACE *, LPDIRECTDRAWPALETTE *); \
    HRESULT (*GetPixelFormat)(IFACE *, LPDDPIXELFORMAT); \
    HRESULT (*GetSurfaceDesc)(IFACE *, DESC *); \
    HRESULT (*Initialize)(IFACE *, LPDIRECTDRAW, DESC *); \
    HRESULT (*IsLost)(IFACE *); \
    HRESULT (*Lock)(IFACE *, LPRECT, DESC *, DWORD, HANDLE); \
    HRESULT (*ReleaseDC)(IFACE *, HDC); \
    HRESULT (*Restore)(IFACE *); \
    HRESULT (*SetClipper)(IFACE *, LPDIRECTDRAWCLIPPER); \
    HRESULT (*SetColorKey)(IFACE *, DWORD, LPDDCOLORKEY); \
    HRESULT (*SetOverlayPosition)(IFACE *, LONG, LONG); \
    HRESULT (*SetPalette)(IFACE *, LPDIRECTDRAWPALETTE); \
    HRESULT (*Unlock)(IFACE *, UNLOCK_T); \
    HRESULT (*UpdateOverlay)(IFACE *, LPRECT, IFACE *, LPRECT, DWORD, LPDDOVERLAYFX); \
    HRESULT (*UpdateOverlayDisplay)(IFACE *, DWORD); \
    HRESULT (*UpdateOverlayZOrder)(IFACE *, DWORD, IFACE *); \
    VER \
} NAME##Vtbl; \
struct IFACE { NAME##Vtbl *lpVtbl; }

G9HOST_DEFINE_SURF_VTBL(IDirectDrawSurface, IDirectDrawSurface, DDSURFACEDESC, DDSCAPS, LPDDENUMSURFACESCALLBACK, LPVOID, );
G9HOST_DEFINE_SURF_VTBL(IDirectDrawSurface2, IDirectDrawSurface2, DDSURFACEDESC, DDSCAPS, LPDDENUMSURFACESCALLBACK, LPVOID,
    HRESULT (*GetDDInterface)(IDirectDrawSurface2 *, LPVOID *);
    HRESULT (*PageLock)(IDirectDrawSurface2 *, DWORD);
    HRESULT (*PageUnlock)(IDirectDrawSurface2 *, DWORD););
G9HOST_DEFINE_SURF_VTBL(IDirectDrawSurface3, IDirectDrawSurface3, DDSURFACEDESC, DDSCAPS, LPDDENUMSURFACESCALLBACK, LPVOID,
    HRESULT (*GetDDInterface)(IDirectDrawSurface3 *, LPVOID *);
    HRESULT (*PageLock)(IDirectDrawSurface3 *, DWORD);
    HRESULT (*PageUnlock)(IDirectDrawSurface3 *, DWORD);
    HRESULT (*SetSurfaceDesc)(IDirectDrawSurface3 *, LPDDSURFACEDESC, DWORD););
G9HOST_DEFINE_SURF_VTBL(IDirectDrawSurface4, IDirectDrawSurface4, DDSURFACEDESC2, DDSCAPS2, LPDDENUMSURFACESCALLBACK2, LPRECT,
    HRESULT (*GetDDInterface)(IDirectDrawSurface4 *, LPVOID *);
    HRESULT (*PageLock)(IDirectDrawSurface4 *, DWORD);
    HRESULT (*PageUnlock)(IDirectDrawSurface4 *, DWORD);
    HRESULT (*SetSurfaceDesc)(IDirectDrawSurface4 *, LPDDSURFACEDESC2, DWORD);
    HRESULT (*SetPrivateData)(IDirectDrawSurface4 *, REFGUID, LPVOID, DWORD, DWORD);
    HRESULT (*GetPrivateData)(IDirectDrawSurface4 *, REFGUID, LPVOID, LPDWORD);
    HRESULT (*FreePrivateData)(IDirectDrawSurface4 *, REFGUID);
    HRESULT (*GetUniquenessValue)(IDirectDrawSurface4 *, LPDWORD);
    HRESULT (*ChangeUniquenessValue)(IDirectDrawSurface4 *););
G9HOST_DEFINE_SURF_VTBL(IDirectDrawSurface7, IDirectDrawSurface7, DDSURFACEDESC2, DDSCAPS2, LPDDENUMSURFACESCALLBACK7, LPRECT,
    HRESULT (*GetDDInterface)(IDirectDrawSurface7 *, LPVOID *);
    HRESULT (*PageLock)(IDirectDrawSurface7 *, DWORD);
    HRESULT (*PageUnlock)(IDirectDrawSurface7 *, DWORD);
    HRESULT (*SetSurfaceDesc)(IDirectDrawSurface7 *, LPDDSURFACEDESC2, DWORD);
    HRESULT (*SetPrivateData)(IDirectDrawSurface7 *, REFGUID, LPVOID, DWORD, DWORD);
    HRESULT (*GetPrivateData)(IDirectDrawSurface7 *, REFGUID, LPVOID, LPDWORD);
    HRESULT (*FreePrivateData)(IDirectDrawSurface7 *, REFGUID);
    HRESULT (*GetUniquenessValue)(IDirectDrawSurface7 *, LPDWORD);
    HRESULT (*ChangeUniquenessValue)(IDirectDrawSurface7 *);
    HRESULT (*SetPriority)(IDirectDrawSurface7 *, DWORD);
    HRESULT (*GetPriority)(IDirectDrawSurface7 *, LPDWORD);
    HRESULT (*SetLOD)(IDirectDrawSurface7 *, DWORD);
    HRESULT (*GetLOD)(IDirectDrawSurface7 *, LPDWORD););

typedef struct IDirectDrawVtbl {
    HRESULT (*QueryInterface)(IDirectDraw *, REFIID, void **);
    ULONG (*AddRef)(IDirectDraw *);
    ULONG (*Release)(IDirectDraw *);
    HRESULT (*Compact)(IDirectDraw *);
    HRESULT (*CreateClipper)(IDirectDraw *, DWORD, LPDIRECTDRAWCLIPPER *, IUnknown *);
    HRESULT (*CreatePalette)(IDirectDraw *, DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE *, IUnknown *);
    HRESULT (*CreateSurface)(IDirectDraw *, LPDDSURFACEDESC, LPDIRECTDRAWSURFACE *, IUnknown *);
    HRESULT (*DuplicateSurface)(IDirectDraw *, LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE *);
    HRESULT (*EnumDisplayModes)(IDirectDraw *, DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK);
    HRESULT (*EnumSurfaces)(IDirectDraw *, DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK);
    HRESULT (*FlipToGDISurface)(IDirectDraw *);
    HRESULT (*GetCaps)(IDirectDraw *, LPDDCAPS, LPDDCAPS);
    HRESULT (*GetDisplayMode)(IDirectDraw *, LPDDSURFACEDESC);
    HRESULT (*GetFourCCCodes)(IDirectDraw *, LPDWORD, LPDWORD);
    HRESULT (*GetGDISurface)(IDirectDraw *, LPDIRECTDRAWSURFACE *);
    HRESULT (*GetMonitorFrequency)(IDirectDraw *, LPDWORD);
    HRESULT (*GetScanLine)(IDirectDraw *, LPDWORD);
    HRESULT (*GetVerticalBlankStatus)(IDirectDraw *, WINBOOL *);
    HRESULT (*Initialize)(IDirectDraw *, GUID *);
    HRESULT (*RestoreDisplayMode)(IDirectDraw *);
    HRESULT (*SetCooperativeLevel)(IDirectDraw *, HWND, DWORD);
    HRESULT (*SetDisplayMode)(IDirectDraw *, DWORD, DWORD, DWORD);
    HRESULT (*WaitForVerticalBlank)(IDirectDraw *, DWORD, HANDLE);
} IDirectDrawVtbl;
struct IDirectDraw { IDirectDrawVtbl *lpVtbl; };

typedef struct IDirectDraw2Vtbl {
    HRESULT (*QueryInterface)(IDirectDraw2 *, REFIID, void **);
    ULONG (*AddRef)(IDirectDraw2 *);
    ULONG (*Release)(IDirectDraw2 *);
    HRESULT (*Compact)(IDirectDraw2 *);
    HRESULT (*CreateClipper)(IDirectDraw2 *, DWORD, LPDIRECTDRAWCLIPPER *, IUnknown *);
    HRESULT (*CreatePalette)(IDirectDraw2 *, DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE *, IUnknown *);
    HRESULT (*CreateSurface)(IDirectDraw2 *, LPDDSURFACEDESC, LPDIRECTDRAWSURFACE *, IUnknown *);
    HRESULT (*DuplicateSurface)(IDirectDraw2 *, LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE *);
    HRESULT (*EnumDisplayModes)(IDirectDraw2 *, DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK);
    HRESULT (*EnumSurfaces)(IDirectDraw2 *, DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK);
    HRESULT (*FlipToGDISurface)(IDirectDraw2 *);
    HRESULT (*GetCaps)(IDirectDraw2 *, LPDDCAPS, LPDDCAPS);
    HRESULT (*GetDisplayMode)(IDirectDraw2 *, LPDDSURFACEDESC);
    HRESULT (*GetFourCCCodes)(IDirectDraw2 *, LPDWORD, LPDWORD);
    HRESULT (*GetGDISurface)(IDirectDraw2 *, LPDIRECTDRAWSURFACE *);
    HRESULT (*GetMonitorFrequency)(IDirectDraw2 *, LPDWORD);
    HRESULT (*GetScanLine)(IDirectDraw2 *, LPDWORD);
    HRESULT (*GetVerticalBlankStatus)(IDirectDraw2 *, WINBOOL *);
    HRESULT (*Initialize)(IDirectDraw2 *, GUID *);
    HRESULT (*RestoreDisplayMode)(IDirectDraw2 *);
    HRESULT (*SetCooperativeLevel)(IDirectDraw2 *, HWND, DWORD);
    HRESULT (*SetDisplayMode)(IDirectDraw2 *, DWORD, DWORD, DWORD, DWORD, DWORD);
    HRESULT (*WaitForVerticalBlank)(IDirectDraw2 *, DWORD, HANDLE);
    HRESULT (*GetAvailableVidMem)(IDirectDraw2 *, LPDDSCAPS, LPDWORD, LPDWORD);
} IDirectDraw2Vtbl;
struct IDirectDraw2 { IDirectDraw2Vtbl *lpVtbl; };

typedef struct IDirectDraw4Vtbl {
    HRESULT (*QueryInterface)(IDirectDraw4 *, REFIID, void **);
    ULONG (*AddRef)(IDirectDraw4 *);
    ULONG (*Release)(IDirectDraw4 *);
    HRESULT (*Compact)(IDirectDraw4 *);
    HRESULT (*CreateClipper)(IDirectDraw4 *, DWORD, LPDIRECTDRAWCLIPPER *, IUnknown *);
    HRESULT (*CreatePalette)(IDirectDraw4 *, DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE *, IUnknown *);
    HRESULT (*CreateSurface)(IDirectDraw4 *, LPDDSURFACEDESC2, LPDIRECTDRAWSURFACE4 *, IUnknown *);
    HRESULT (*DuplicateSurface)(IDirectDraw4 *, LPDIRECTDRAWSURFACE4, LPDIRECTDRAWSURFACE4 *);
    HRESULT (*EnumDisplayModes)(IDirectDraw4 *, DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMMODESCALLBACK2);
    HRESULT (*EnumSurfaces)(IDirectDraw4 *, DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMSURFACESCALLBACK2);
    HRESULT (*FlipToGDISurface)(IDirectDraw4 *);
    HRESULT (*GetCaps)(IDirectDraw4 *, LPDDCAPS, LPDDCAPS);
    HRESULT (*GetDisplayMode)(IDirectDraw4 *, LPDDSURFACEDESC2);
    HRESULT (*GetFourCCCodes)(IDirectDraw4 *, LPDWORD, LPDWORD);
    HRESULT (*GetGDISurface)(IDirectDraw4 *, LPDIRECTDRAWSURFACE4 *);
    HRESULT (*GetMonitorFrequency)(IDirectDraw4 *, LPDWORD);
    HRESULT (*GetScanLine)(IDirectDraw4 *, LPDWORD);
    HRESULT (*GetVerticalBlankStatus)(IDirectDraw4 *, WINBOOL *);
    HRESULT (*Initialize)(IDirectDraw4 *, GUID *);
    HRESULT (*RestoreDisplayMode)(IDirectDraw4 *);
    HRESULT (*SetCooperativeLevel)(IDirectDraw4 *, HWND, DWORD);
    HRESULT (*SetDisplayMode)(IDirectDraw4 *, DWORD, DWORD, DWORD, DWORD, DWORD);
    HRESULT (*WaitForVerticalBlank)(IDirectDraw4 *, DWORD, HANDLE);
    HRESULT (*GetAvailableVidMem)(IDirectDraw4 *, LPDDSCAPS2, LPDWORD, LPDWORD);
    HRESULT (*GetSurfaceFromDC)(IDirectDraw4 *, HDC, LPDIRECTDRAWSURFACE4 *);
    HRESULT (*RestoreAllSurfaces)(IDirectDraw4 *);
    HRESULT (*TestCooperativeLevel)(IDirectDraw4 *);
    HRESULT (*GetDeviceIdentifier)(IDirectDraw4 *, LPDDDEVICEIDENTIFIER, DWORD);
} IDirectDraw4Vtbl;
struct IDirectDraw4 { IDirectDraw4Vtbl *lpVtbl; };

typedef struct IDirectDraw7Vtbl {
    HRESULT (*QueryInterface)(IDirectDraw7 *, REFIID, void **);
    ULONG (*AddRef)(IDirectDraw7 *);
    ULONG (*Release)(IDirectDraw7 *);
    HRESULT (*Compact)(IDirectDraw7 *);
    HRESULT (*CreateClipper)(IDirectDraw7 *, DWORD, LPDIRECTDRAWCLIPPER *, IUnknown *);
    HRESULT (*CreatePalette)(IDirectDraw7 *, DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE *, IUnknown *);
    HRESULT (*CreateSurface)(IDirectDraw7 *, LPDDSURFACEDESC2, LPDIRECTDRAWSURFACE7 *, IUnknown *);
    HRESULT (*DuplicateSurface)(IDirectDraw7 *, LPDIRECTDRAWSURFACE7, LPDIRECTDRAWSURFACE7 *);
    HRESULT (*EnumDisplayModes)(IDirectDraw7 *, DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMMODESCALLBACK2);
    HRESULT (*EnumSurfaces)(IDirectDraw7 *, DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMSURFACESCALLBACK7);
    HRESULT (*FlipToGDISurface)(IDirectDraw7 *);
    HRESULT (*GetCaps)(IDirectDraw7 *, LPDDCAPS, LPDDCAPS);
    HRESULT (*GetDisplayMode)(IDirectDraw7 *, LPDDSURFACEDESC2);
    HRESULT (*GetFourCCCodes)(IDirectDraw7 *, LPDWORD, LPDWORD);
    HRESULT (*GetGDISurface)(IDirectDraw7 *, LPDIRECTDRAWSURFACE7 *);
    HRESULT (*GetMonitorFrequency)(IDirectDraw7 *, LPDWORD);
    HRESULT (*GetScanLine)(IDirectDraw7 *, LPDWORD);
    HRESULT (*GetVerticalBlankStatus)(IDirectDraw7 *, WINBOOL *);
    HRESULT (*Initialize)(IDirectDraw7 *, GUID *);
    HRESULT (*RestoreDisplayMode)(IDirectDraw7 *);
    HRESULT (*SetCooperativeLevel)(IDirectDraw7 *, HWND, DWORD);
    HRESULT (*SetDisplayMode)(IDirectDraw7 *, DWORD, DWORD, DWORD, DWORD, DWORD);
    HRESULT (*WaitForVerticalBlank)(IDirectDraw7 *, DWORD, HANDLE);
    HRESULT (*GetAvailableVidMem)(IDirectDraw7 *, LPDDSCAPS2, LPDWORD, LPDWORD);
    HRESULT (*GetSurfaceFromDC)(IDirectDraw7 *, HDC, LPDIRECTDRAWSURFACE7 *);
    HRESULT (*RestoreAllSurfaces)(IDirectDraw7 *);
    HRESULT (*TestCooperativeLevel)(IDirectDraw7 *);
    HRESULT (*GetDeviceIdentifier)(IDirectDraw7 *, LPDDDEVICEIDENTIFIER2, DWORD);
    HRESULT (*StartModeTest)(IDirectDraw7 *, LPSIZE, DWORD, DWORD);
    HRESULT (*EvaluateMode)(IDirectDraw7 *, DWORD, DWORD *);
} IDirectDraw7Vtbl;
struct IDirectDraw7 { IDirectDraw7Vtbl *lpVtbl; };

typedef struct IDirect3DLightVtbl {
    HRESULT (*QueryInterface)(IDirect3DLight *, REFIID, void **);
    ULONG (*AddRef)(IDirect3DLight *);
    ULONG (*Release)(IDirect3DLight *);
    HRESULT (*Initialize)(IDirect3DLight *, IDirect3D *);
    HRESULT (*SetLight)(IDirect3DLight *, D3DLIGHT *);
    HRESULT (*GetLight)(IDirect3DLight *, D3DLIGHT *);
} IDirect3DLightVtbl;
struct IDirect3DLight { IDirect3DLightVtbl *lpVtbl; };

typedef struct IDirect3DMaterial3Vtbl {
    HRESULT (*QueryInterface)(IDirect3DMaterial3 *, REFIID, void **);
    ULONG (*AddRef)(IDirect3DMaterial3 *);
    ULONG (*Release)(IDirect3DMaterial3 *);
    HRESULT (*SetMaterial)(IDirect3DMaterial3 *, D3DMATERIAL *);
    HRESULT (*GetMaterial)(IDirect3DMaterial3 *, D3DMATERIAL *);
    HRESULT (*GetHandle)(IDirect3DMaterial3 *, IDirect3DDevice3 *, D3DMATERIALHANDLE *);
} IDirect3DMaterial3Vtbl;
struct IDirect3DMaterial3 { IDirect3DMaterial3Vtbl *lpVtbl; };

typedef struct IDirect3DViewport3Vtbl {
    HRESULT (*QueryInterface)(IDirect3DViewport3 *, REFIID, void **);
    ULONG (*AddRef)(IDirect3DViewport3 *);
    ULONG (*Release)(IDirect3DViewport3 *);
    HRESULT (*Initialize)(IDirect3DViewport3 *, IDirect3D *);
    HRESULT (*GetViewport)(IDirect3DViewport3 *, D3DVIEWPORT *);
    HRESULT (*SetViewport)(IDirect3DViewport3 *, D3DVIEWPORT *);
    HRESULT (*TransformVertices)(IDirect3DViewport3 *, DWORD, D3DTRANSFORMDATA *, DWORD, DWORD *);
    HRESULT (*LightElements)(IDirect3DViewport3 *, DWORD, D3DLIGHTDATA *);
    HRESULT (*SetBackground)(IDirect3DViewport3 *, D3DMATERIALHANDLE);
    HRESULT (*GetBackground)(IDirect3DViewport3 *, D3DMATERIALHANDLE *, WINBOOL *);
    HRESULT (*SetBackgroundDepth)(IDirect3DViewport3 *, IDirectDrawSurface *);
    HRESULT (*GetBackgroundDepth)(IDirect3DViewport3 *, IDirectDrawSurface **, WINBOOL *);
    HRESULT (*Clear)(IDirect3DViewport3 *, DWORD, D3DRECT *, DWORD);
    HRESULT (*AddLight)(IDirect3DViewport3 *, IDirect3DLight *);
    HRESULT (*DeleteLight)(IDirect3DViewport3 *, IDirect3DLight *);
    HRESULT (*NextLight)(IDirect3DViewport3 *, IDirect3DLight *, IDirect3DLight **, DWORD);
    HRESULT (*GetViewport2)(IDirect3DViewport3 *, D3DVIEWPORT2 *);
    HRESULT (*SetViewport2)(IDirect3DViewport3 *, D3DVIEWPORT2 *);
    HRESULT (*SetBackgroundDepth2)(IDirect3DViewport3 *, IDirectDrawSurface4 *);
    HRESULT (*GetBackgroundDepth2)(IDirect3DViewport3 *, IDirectDrawSurface4 **, WINBOOL *);
    HRESULT (*Clear2)(IDirect3DViewport3 *, DWORD, D3DRECT *, DWORD, DWORD, D3DVALUE, DWORD);
} IDirect3DViewport3Vtbl;
struct IDirect3DViewport3 { IDirect3DViewport3Vtbl *lpVtbl; };

typedef struct IDirect3DTexture2Vtbl {
    HRESULT (*QueryInterface)(IDirect3DTexture2 *, REFIID, void **);
    ULONG (*AddRef)(IDirect3DTexture2 *);
    ULONG (*Release)(IDirect3DTexture2 *);
    HRESULT (*GetHandle)(IDirect3DTexture2 *, IDirect3DDevice2 *, D3DTEXTUREHANDLE *);
    HRESULT (*PaletteChanged)(IDirect3DTexture2 *, DWORD, DWORD);
    HRESULT (*Load)(IDirect3DTexture2 *, IDirect3DTexture2 *);
} IDirect3DTexture2Vtbl;
struct IDirect3DTexture2 { IDirect3DTexture2Vtbl *lpVtbl; };

typedef struct IDirect3DVertexBufferVtbl {
    HRESULT (*QueryInterface)(IDirect3DVertexBuffer *, REFIID, void **);
    ULONG (*AddRef)(IDirect3DVertexBuffer *);
    ULONG (*Release)(IDirect3DVertexBuffer *);
    HRESULT (*Lock)(IDirect3DVertexBuffer *, DWORD, void **, DWORD *);
    HRESULT (*Unlock)(IDirect3DVertexBuffer *);
    HRESULT (*ProcessVertices)(IDirect3DVertexBuffer *, DWORD, DWORD, DWORD, IDirect3DVertexBuffer *, DWORD, IDirect3DDevice3 *, DWORD);
    HRESULT (*GetVertexBufferDesc)(IDirect3DVertexBuffer *, D3DVERTEXBUFFERDESC *);
    HRESULT (*Optimize)(IDirect3DVertexBuffer *, IDirect3DDevice3 *, DWORD);
} IDirect3DVertexBufferVtbl;
struct IDirect3DVertexBuffer { IDirect3DVertexBufferVtbl *lpVtbl; };

typedef struct IDirect3D3Vtbl {
    HRESULT (*QueryInterface)(IDirect3D3 *, REFIID, void **);
    ULONG (*AddRef)(IDirect3D3 *);
    ULONG (*Release)(IDirect3D3 *);
    HRESULT (*EnumDevices)(IDirect3D3 *, LPD3DENUMDEVICESCALLBACK, void *);
    HRESULT (*CreateLight)(IDirect3D3 *, IDirect3DLight **, IUnknown *);
    HRESULT (*CreateMaterial)(IDirect3D3 *, IDirect3DMaterial3 **, IUnknown *);
    HRESULT (*CreateViewport)(IDirect3D3 *, IDirect3DViewport3 **, IUnknown *);
    HRESULT (*FindDevice)(IDirect3D3 *, D3DFINDDEVICESEARCH *, D3DFINDDEVICERESULT *);
    HRESULT (*CreateDevice)(IDirect3D3 *, REFCLSID, IDirectDrawSurface4 *, IDirect3DDevice3 **, IUnknown *);
    HRESULT (*CreateVertexBuffer)(IDirect3D3 *, D3DVERTEXBUFFERDESC *, IDirect3DVertexBuffer **, DWORD, IUnknown *);
    HRESULT (*EnumZBufferFormats)(IDirect3D3 *, REFCLSID, LPD3DENUMPIXELFORMATSCALLBACK, void *);
    HRESULT (*EvictManagedTextures)(IDirect3D3 *);
} IDirect3D3Vtbl;
struct IDirect3D3 { IDirect3D3Vtbl *lpVtbl; };

typedef struct IDirect3DDevice3Vtbl {
    HRESULT (*QueryInterface)(IDirect3DDevice3 *, REFIID, void **);
    ULONG (*AddRef)(IDirect3DDevice3 *);
    ULONG (*Release)(IDirect3DDevice3 *);
    HRESULT (*GetCaps)(IDirect3DDevice3 *, D3DDEVICEDESC *, D3DDEVICEDESC *);
    HRESULT (*GetStats)(IDirect3DDevice3 *, D3DSTATS *);
    HRESULT (*AddViewport)(IDirect3DDevice3 *, IDirect3DViewport3 *);
    HRESULT (*DeleteViewport)(IDirect3DDevice3 *, IDirect3DViewport3 *);
    HRESULT (*NextViewport)(IDirect3DDevice3 *, IDirect3DViewport3 *, IDirect3DViewport3 **, DWORD);
    HRESULT (*EnumTextureFormats)(IDirect3DDevice3 *, LPD3DENUMPIXELFORMATSCALLBACK, void *);
    HRESULT (*BeginScene)(IDirect3DDevice3 *);
    HRESULT (*EndScene)(IDirect3DDevice3 *);
    HRESULT (*GetDirect3D)(IDirect3DDevice3 *, IDirect3D3 **);
    HRESULT (*SetCurrentViewport)(IDirect3DDevice3 *, IDirect3DViewport3 *);
    HRESULT (*GetCurrentViewport)(IDirect3DDevice3 *, IDirect3DViewport3 **);
    HRESULT (*SetRenderTarget)(IDirect3DDevice3 *, IDirectDrawSurface4 *, DWORD);
    HRESULT (*GetRenderTarget)(IDirect3DDevice3 *, IDirectDrawSurface4 **);
    HRESULT (*Begin)(IDirect3DDevice3 *, D3DPRIMITIVETYPE, DWORD, DWORD);
    HRESULT (*BeginIndexed)(IDirect3DDevice3 *, D3DPRIMITIVETYPE, DWORD, void *, DWORD, DWORD);
    HRESULT (*Vertex)(IDirect3DDevice3 *, void *);
    HRESULT (*Index)(IDirect3DDevice3 *, WORD);
    HRESULT (*End)(IDirect3DDevice3 *, DWORD);
    HRESULT (*GetRenderState)(IDirect3DDevice3 *, D3DRENDERSTATETYPE, LPDWORD);
    HRESULT (*SetRenderState)(IDirect3DDevice3 *, D3DRENDERSTATETYPE, DWORD);
    HRESULT (*GetLightState)(IDirect3DDevice3 *, D3DLIGHTSTATETYPE, LPDWORD);
    HRESULT (*SetLightState)(IDirect3DDevice3 *, D3DLIGHTSTATETYPE, DWORD);
    HRESULT (*SetTransform)(IDirect3DDevice3 *, D3DTRANSFORMSTATETYPE, D3DMATRIX *);
    HRESULT (*GetTransform)(IDirect3DDevice3 *, D3DTRANSFORMSTATETYPE, D3DMATRIX *);
    HRESULT (*MultiplyTransform)(IDirect3DDevice3 *, D3DTRANSFORMSTATETYPE, D3DMATRIX *);
    HRESULT (*DrawPrimitive)(IDirect3DDevice3 *, D3DPRIMITIVETYPE, DWORD, void *, DWORD, DWORD);
    HRESULT (*DrawIndexedPrimitive)(IDirect3DDevice3 *, D3DPRIMITIVETYPE, DWORD, void *, DWORD, WORD *, DWORD, DWORD);
    HRESULT (*SetClipStatus)(IDirect3DDevice3 *, D3DCLIPSTATUS *);
    HRESULT (*GetClipStatus)(IDirect3DDevice3 *, D3DCLIPSTATUS *);
    HRESULT (*DrawPrimitiveStrided)(IDirect3DDevice3 *, D3DPRIMITIVETYPE, DWORD, D3DDRAWPRIMITIVESTRIDEDDATA *, DWORD, DWORD);
    HRESULT (*DrawIndexedPrimitiveStrided)(IDirect3DDevice3 *, D3DPRIMITIVETYPE, DWORD, D3DDRAWPRIMITIVESTRIDEDDATA *, DWORD, WORD *, DWORD, DWORD);
    HRESULT (*DrawPrimitiveVB)(IDirect3DDevice3 *, D3DPRIMITIVETYPE, IDirect3DVertexBuffer *, DWORD, DWORD, DWORD);
    HRESULT (*DrawIndexedPrimitiveVB)(IDirect3DDevice3 *, D3DPRIMITIVETYPE, IDirect3DVertexBuffer *, WORD *, DWORD, DWORD);
    HRESULT (*ComputeSphereVisibility)(IDirect3DDevice3 *, D3DVECTOR *, D3DVALUE *, DWORD, DWORD, DWORD *);
    HRESULT (*GetTexture)(IDirect3DDevice3 *, DWORD, IDirect3DTexture2 **);
    HRESULT (*SetTexture)(IDirect3DDevice3 *, DWORD, IDirect3DTexture2 *);
    HRESULT (*GetTextureStageState)(IDirect3DDevice3 *, DWORD, D3DTEXTURESTAGESTATETYPE, LPDWORD);
    HRESULT (*SetTextureStageState)(IDirect3DDevice3 *, DWORD, D3DTEXTURESTAGESTATETYPE, DWORD);
    HRESULT (*ValidateDevice)(IDirect3DDevice3 *, LPDWORD);
} IDirect3DDevice3Vtbl;
struct IDirect3DDevice3 { IDirect3DDevice3Vtbl *lpVtbl; };

typedef struct IDirect3D7Vtbl {
    HRESULT (*QueryInterface)(IDirect3D7 *, REFIID, void **);
    ULONG (*AddRef)(IDirect3D7 *);
    ULONG (*Release)(IDirect3D7 *);
    HRESULT (*EnumDevices)(IDirect3D7 *, LPD3DENUMDEVICESCALLBACK7, void *);
    HRESULT (*CreateDevice)(IDirect3D7 *, REFCLSID, IDirectDrawSurface7 *, IDirect3DDevice7 **);
    HRESULT (*CreateVertexBuffer)(IDirect3D7 *, D3DVERTEXBUFFERDESC *, struct IDirect3DVertexBuffer7 **, DWORD);
    HRESULT (*EnumZBufferFormats)(IDirect3D7 *, REFCLSID, LPD3DENUMPIXELFORMATSCALLBACK, void *);
    HRESULT (*EvictManagedTextures)(IDirect3D7 *);
} IDirect3D7Vtbl;
struct IDirect3D7 { IDirect3D7Vtbl *lpVtbl; };

typedef struct IDirect3DDevice7Vtbl {
    HRESULT (*QueryInterface)(IDirect3DDevice7 *, REFIID, void **);
    ULONG (*AddRef)(IDirect3DDevice7 *);
    ULONG (*Release)(IDirect3DDevice7 *);
    HRESULT (*GetCaps)(IDirect3DDevice7 *, D3DDEVICEDESC7 *);
    HRESULT (*EnumTextureFormats)(IDirect3DDevice7 *, LPD3DENUMPIXELFORMATSCALLBACK, void *);
    HRESULT (*BeginScene)(IDirect3DDevice7 *);
    HRESULT (*EndScene)(IDirect3DDevice7 *);
    HRESULT (*GetDirect3D)(IDirect3DDevice7 *, IDirect3D7 **);
    HRESULT (*SetRenderTarget)(IDirect3DDevice7 *, IDirectDrawSurface7 *, DWORD);
    HRESULT (*GetRenderTarget)(IDirect3DDevice7 *, IDirectDrawSurface7 **);
    HRESULT (*Clear)(IDirect3DDevice7 *, DWORD, D3DRECT *, DWORD, D3DCOLOR, D3DVALUE, DWORD);
    HRESULT (*SetTransform)(IDirect3DDevice7 *, D3DTRANSFORMSTATETYPE, D3DMATRIX *);
    HRESULT (*GetTransform)(IDirect3DDevice7 *, D3DTRANSFORMSTATETYPE, D3DMATRIX *);
    HRESULT (*SetViewport)(IDirect3DDevice7 *, D3DVIEWPORT7 *);
    HRESULT (*MultiplyTransform)(IDirect3DDevice7 *, D3DTRANSFORMSTATETYPE, D3DMATRIX *);
    HRESULT (*GetViewport)(IDirect3DDevice7 *, D3DVIEWPORT7 *);
    HRESULT (*SetMaterial)(IDirect3DDevice7 *, D3DMATERIAL7 *);
    HRESULT (*GetMaterial)(IDirect3DDevice7 *, D3DMATERIAL7 *);
    HRESULT (*SetLight)(IDirect3DDevice7 *, DWORD, D3DLIGHT7 *);
    HRESULT (*GetLight)(IDirect3DDevice7 *, DWORD, D3DLIGHT7 *);
    HRESULT (*SetRenderState)(IDirect3DDevice7 *, D3DRENDERSTATETYPE, DWORD);
    HRESULT (*GetRenderState)(IDirect3DDevice7 *, D3DRENDERSTATETYPE, LPDWORD);
    HRESULT (*BeginStateBlock)(IDirect3DDevice7 *);
    HRESULT (*EndStateBlock)(IDirect3DDevice7 *, LPDWORD);
    HRESULT (*PreLoad)(IDirect3DDevice7 *, IDirectDrawSurface7 *);
    HRESULT (*DrawPrimitive)(IDirect3DDevice7 *, D3DPRIMITIVETYPE, DWORD, void *, DWORD, DWORD);
    HRESULT (*DrawIndexedPrimitive)(IDirect3DDevice7 *, D3DPRIMITIVETYPE, DWORD, void *, DWORD, WORD *, DWORD, DWORD);
    HRESULT (*SetClipStatus)(IDirect3DDevice7 *, D3DCLIPSTATUS *);
    HRESULT (*GetClipStatus)(IDirect3DDevice7 *, D3DCLIPSTATUS *);
    HRESULT (*DrawPrimitiveStrided)(IDirect3DDevice7 *, D3DPRIMITIVETYPE, DWORD, D3DDRAWPRIMITIVESTRIDEDDATA *, DWORD, DWORD);
    HRESULT (*DrawIndexedPrimitiveStrided)(IDirect3DDevice7 *, D3DPRIMITIVETYPE, DWORD, D3DDRAWPRIMITIVESTRIDEDDATA *, DWORD, WORD *, DWORD, DWORD);
    HRESULT (*DrawPrimitiveVB)(IDirect3DDevice7 *, D3DPRIMITIVETYPE, struct IDirect3DVertexBuffer7 *, DWORD, DWORD, DWORD);
    HRESULT (*DrawIndexedPrimitiveVB)(IDirect3DDevice7 *, D3DPRIMITIVETYPE, struct IDirect3DVertexBuffer7 *, DWORD, DWORD, WORD *, DWORD, DWORD);
    HRESULT (*ComputeSphereVisibility)(IDirect3DDevice7 *, D3DVECTOR *, D3DVALUE *, DWORD, DWORD, DWORD *);
    HRESULT (*GetTexture)(IDirect3DDevice7 *, DWORD, IDirectDrawSurface7 **);
    HRESULT (*SetTexture)(IDirect3DDevice7 *, DWORD, IDirectDrawSurface7 *);
    HRESULT (*GetTextureStageState)(IDirect3DDevice7 *, DWORD, D3DTEXTURESTAGESTATETYPE, LPDWORD);
    HRESULT (*SetTextureStageState)(IDirect3DDevice7 *, DWORD, D3DTEXTURESTAGESTATETYPE, DWORD);
    HRESULT (*ValidateDevice)(IDirect3DDevice7 *, LPDWORD);
    HRESULT (*ApplyStateBlock)(IDirect3DDevice7 *, DWORD);
    HRESULT (*CaptureStateBlock)(IDirect3DDevice7 *, DWORD);
    HRESULT (*DeleteStateBlock)(IDirect3DDevice7 *, DWORD);
    HRESULT (*CreateStateBlock)(IDirect3DDevice7 *, D3DSTATEBLOCKTYPE, LPDWORD);
    HRESULT (*Load)(IDirect3DDevice7 *, IDirectDrawSurface7 *, POINT *, IDirectDrawSurface7 *, RECT *, DWORD);
    HRESULT (*LightEnable)(IDirect3DDevice7 *, DWORD, WINBOOL);
    HRESULT (*GetLightEnable)(IDirect3DDevice7 *, DWORD, WINBOOL *);
    HRESULT (*SetClipPlane)(IDirect3DDevice7 *, DWORD, D3DVALUE *);
    HRESULT (*GetClipPlane)(IDirect3DDevice7 *, DWORD, D3DVALUE *);
    HRESULT (*GetInfo)(IDirect3DDevice7 *, DWORD, void *, DWORD);
} IDirect3DDevice7Vtbl;
struct IDirect3DDevice7 { IDirect3DDevice7Vtbl *lpVtbl; };

/* COBJMACROS used by ddraw.c */
#define IDirectDraw7_QueryInterface(p,a,b) (p)->lpVtbl->QueryInterface(p,a,b)
#define IDirectDraw7_AddRef(p)             (p)->lpVtbl->AddRef(p)
#define IDirectDraw7_Release(p)            (p)->lpVtbl->Release(p)
#define IDirectDrawSurface7_AddRef(p)      (p)->lpVtbl->AddRef(p)
#define IDirectDrawSurface7_Release(p)     (p)->lpVtbl->Release(p)
#define IDirectDrawSurface7_GetSurfaceDesc(p,a) (p)->lpVtbl->GetSurfaceDesc(p,a)
#define IDirectDrawSurface7_Lock(p,a,b,c,d)     (p)->lpVtbl->Lock(p,a,b,c,d)
#define IDirectDrawSurface7_Unlock(p,a)         (p)->lpVtbl->Unlock(p,a)

#define IDirect3DDevice7_Release(p)                      (p)->lpVtbl->Release(p)
#define IDirect3DDevice7_GetCaps(p,a)                    (p)->lpVtbl->GetCaps(p,a)
#define IDirect3DDevice7_EnumTextureFormats(p,a,b)       (p)->lpVtbl->EnumTextureFormats(p,a,b)
#define IDirect3DDevice7_BeginScene(p)                   (p)->lpVtbl->BeginScene(p)
#define IDirect3DDevice7_EndScene(p)                     (p)->lpVtbl->EndScene(p)
#define IDirect3DDevice7_Clear(p,a,b,c,d,e,f)            (p)->lpVtbl->Clear(p,a,b,c,d,e,f)
#define IDirect3DDevice7_SetTransform(p,a,b)             (p)->lpVtbl->SetTransform(p,a,b)
#define IDirect3DDevice7_GetTransform(p,a,b)             (p)->lpVtbl->GetTransform(p,a,b)
#define IDirect3DDevice7_SetViewport(p,a)                (p)->lpVtbl->SetViewport(p,a)
#define IDirect3DDevice7_MultiplyTransform(p,a,b)        (p)->lpVtbl->MultiplyTransform(p,a,b)
#define IDirect3DDevice7_GetViewport(p,a)                (p)->lpVtbl->GetViewport(p,a)
#define IDirect3DDevice7_SetMaterial(p,a)                (p)->lpVtbl->SetMaterial(p,a)
#define IDirect3DDevice7_GetMaterial(p,a)                (p)->lpVtbl->GetMaterial(p,a)
#define IDirect3DDevice7_SetLight(p,a,b)                 (p)->lpVtbl->SetLight(p,a,b)
#define IDirect3DDevice7_GetLight(p,a,b)                 (p)->lpVtbl->GetLight(p,a,b)
#define IDirect3DDevice7_SetRenderState(p,a,b)           (p)->lpVtbl->SetRenderState(p,a,b)
#define IDirect3DDevice7_GetRenderState(p,a,b)           (p)->lpVtbl->GetRenderState(p,a,b)
#define IDirect3DDevice7_BeginStateBlock(p)              (p)->lpVtbl->BeginStateBlock(p)
#define IDirect3DDevice7_EndStateBlock(p,a)              (p)->lpVtbl->EndStateBlock(p,a)
#define IDirect3DDevice7_PreLoad(p,a)                    (p)->lpVtbl->PreLoad(p,a)
#define IDirect3DDevice7_DrawPrimitive(p,a,b,c,d,e)      (p)->lpVtbl->DrawPrimitive(p,a,b,c,d,e)
#define IDirect3DDevice7_DrawIndexedPrimitive(p,a,b,c,d,e,f,g) (p)->lpVtbl->DrawIndexedPrimitive(p,a,b,c,d,e,f,g)
#define IDirect3DDevice7_SetClipStatus(p,a)              (p)->lpVtbl->SetClipStatus(p,a)
#define IDirect3DDevice7_GetClipStatus(p,a)              (p)->lpVtbl->GetClipStatus(p,a)
#define IDirect3DDevice7_DrawPrimitiveStrided(p,a,b,c,d,e) (p)->lpVtbl->DrawPrimitiveStrided(p,a,b,c,d,e)
#define IDirect3DDevice7_DrawIndexedPrimitiveStrided(p,a,b,c,d,e,f,g) (p)->lpVtbl->DrawIndexedPrimitiveStrided(p,a,b,c,d,e,f,g)
#define IDirect3DDevice7_DrawPrimitiveVB(p,a,b,c,d,e)    (p)->lpVtbl->DrawPrimitiveVB(p,a,b,c,d,e)
#define IDirect3DDevice7_DrawIndexedPrimitiveVB(p,a,b,c,d,e,f,g) (p)->lpVtbl->DrawIndexedPrimitiveVB(p,a,b,c,d,e,f,g)
#define IDirect3DDevice7_ComputeSphereVisibility(p,a,b,c,d,e) (p)->lpVtbl->ComputeSphereVisibility(p,a,b,c,d,e)
#define IDirect3DDevice7_GetTexture(p,a,b)               (p)->lpVtbl->GetTexture(p,a,b)
#define IDirect3DDevice7_SetTexture(p,a,b)               (p)->lpVtbl->SetTexture(p,a,b)
#define IDirect3DDevice7_GetTextureStageState(p,a,b,c)   (p)->lpVtbl->GetTextureStageState(p,a,b,c)
#define IDirect3DDevice7_SetTextureStageState(p,a,b,c)   (p)->lpVtbl->SetTextureStageState(p,a,b,c)
#define IDirect3DDevice7_ValidateDevice(p,a)             (p)->lpVtbl->ValidateDevice(p,a)
#define IDirect3DDevice7_ApplyStateBlock(p,a)            (p)->lpVtbl->ApplyStateBlock(p,a)
#define IDirect3DDevice7_CaptureStateBlock(p,a)          (p)->lpVtbl->CaptureStateBlock(p,a)
#define IDirect3DDevice7_DeleteStateBlock(p,a)           (p)->lpVtbl->DeleteStateBlock(p,a)
#define IDirect3DDevice7_CreateStateBlock(p,a,b)         (p)->lpVtbl->CreateStateBlock(p,a,b)
#define IDirect3DDevice7_Load(p,a,b,c,d,e)               (p)->lpVtbl->Load(p,a,b,c,d,e)
#define IDirect3DDevice7_LightEnable(p,a,b)              (p)->lpVtbl->LightEnable(p,a,b)
#define IDirect3DDevice7_GetLightEnable(p,a,b)           (p)->lpVtbl->GetLightEnable(p,a,b)
#define IDirect3DDevice7_SetClipPlane(p,a,b)             (p)->lpVtbl->SetClipPlane(p,a,b)
#define IDirect3DDevice7_GetClipPlane(p,a,b)             (p)->lpVtbl->GetClipPlane(p,a,b)
#define IDirect3DDevice7_GetInfo(p,a,b,c)                (p)->lpVtbl->GetInfo(p,a,b,c)

/* Mirror ../d3d/g9xd3d.h declarations so ddraw.c's compile-time checks match. */
#define GLASS9X_D3D7_H
#define G9D3D_LIGHTS       8u
#define G9D3D_MAX_WIDTH    640u
#define G9D3D_MAX_HEIGHT   480u
#define G9D3D_MAX_VERTICES 65535u
#define G9D3D_MAX_TEX_DIM  256u
#define G9D3D_IID_IDIRECT3DDEVICE7_INIT \
    { 0xf5049e79u, 0x4861u, 0x11d2u, { 0xa4u, 0x07u, 0x00u, 0xa0u, 0xc9u, 0x06u, 0x29u, 0xa8u } }
HRESULT WINAPI G9D3DCreateDevice7(DWORD width, DWORD height, IDirect3DDevice7 **ppDevice);
HRESULT WINAPI G9D3DPresent(IDirect3DDevice7 *pDevice, HDC hdc, INT x, INT y);
HRESULT WINAPI G9D3DReadPixel(IDirect3DDevice7 *pDevice, DWORD x, DWORD y, D3DCOLOR *pColor);

/* Simulated Win32 APIs provided by host_e2e.c */
LPVOID  GlobalAlloc(UINT flags, DWORD bytes);
LPVOID  GlobalFree(LPVOID ptr);
HMODULE LoadLibraryA(const char *name);
BOOL    FreeLibrary(HMODULE mod);
void   *GetProcAddress(HMODULE mod, const char *name);
BOOL    DisableThreadLibraryCalls(HINSTANCE hinst);
DWORD   GetTickCount(void);
DWORD   GetCurrentProcessId(void);
DWORD   GetCurrentThreadId(void);

BOOL    IsWindow(HWND hwnd);
BOOL    IsWindowVisible(HWND hwnd);
BOOL    IsIconic(HWND hwnd);
BOOL    GetClientRect(HWND hwnd, LPRECT rc);
BOOL    GetWindowRect(HWND hwnd, LPRECT rc);
BOOL    ClientToScreen(HWND hwnd, POINT *pt);
HDC     GetDC(HWND hwnd);
int     ReleaseDC(HWND hwnd, HDC hdc);
int     GetSystemMetrics(int idx);
int     GetDeviceCaps(HDC hdc, int idx);
LONG    GetWindowLongA(HWND hwnd, int idx);
LONG    SetWindowLongA(HWND hwnd, int idx, LONG val);
BOOL    SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags);
BOOL    ShowWindow(HWND hwnd, int cmd);
BOOL    SetForegroundWindow(HWND hwnd);
HWND    GetForegroundWindow(void);
HWND    GetWindow(HWND hwnd, UINT cmd);
DWORD   GetWindowThreadProcessId(HWND hwnd, LPDWORD pid);
BOOL    InvalidateRect(HWND hwnd, const RECT *rc, BOOL erase);
HWND    CreateWindowExA(DWORD ex, const char *cls, const char *title, DWORD style,
                        int x, int y, int w, int h, HWND parent, void *menu,
                        HINSTANCE inst, void *param);
BOOL    DestroyWindow(HWND hwnd);
LRESULT CallWindowProcA(WNDPROC proc, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
LONG    ChangeDisplaySettingsA(DEVMODEA *dm, DWORD flags);

HDC     CreateCompatibleDC(HDC hdc);
HBITMAP CreateDIBSection(HDC hdc, const BITMAPINFO *bmi, UINT usage, void **bits, HANDLE sec, DWORD off);
HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
BOOL    DeleteDC(HDC hdc);
BOOL    DeleteObject(HGDIOBJ obj);
int     SetDIBitsToDevice(HDC hdc, int xd, int yd, DWORD w, DWORD h, int xs, int ys,
                          UINT start, UINT lines, const void *bits, const BITMAPINFO *bmi, UINT usage);
BOOL    GdiFlush(void);

WNDPROC g9host_set_wndproc(HWND hwnd, WNDPROC proc);
WNDPROC g9host_get_wndproc(HWND hwnd);

#endif /* GLASS9X_DDRAW_HOST_WIN32_SHIM_H */
