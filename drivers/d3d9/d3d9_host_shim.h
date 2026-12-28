/* Host E2E Win32 + Direct3D 9 ABI shim (used ONLY when G9D3D9_HOST_E2E is defined).
 * Allows compiling drivers/d3d9/d3d9.c natively with ASan + UBSan on macOS/Linux
 * against the real GlassXP gxp_gpu_client.c, gpu_kernel.c, and local core raster.h/render.h.
 */
#ifndef GLASSXP_D3D9_HOST_SHIM_H
#define GLASSXP_D3D9_HOST_SHIM_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef uint8_t  BYTE;
typedef uint16_t WORD;
typedef uint16_t WCHAR;
typedef uint32_t DWORD, UINT, ULONG, *LPDWORD;
typedef int32_t  INT, LONG, WINBOOL, BOOL, HRESULT;
typedef void     VOID, *LPVOID, *PVOID;
typedef const void *LPCVOID;
typedef const char *LPCSTR;
typedef uintptr_t UINT_PTR, ULONG_PTR;
typedef size_t   SIZE_T;

typedef void *HANDLE;
typedef void *HINSTANCE;
typedef void *HMODULE;
typedef void *HWND;
typedef void *HDC;
typedef void *HMONITOR;
typedef void (*FARPROC)(void);

typedef union _LARGE_INTEGER {
    struct {
        DWORD LowPart;
        LONG  HighPart;
    };
    int64_t QuadPart;
} LARGE_INTEGER;

typedef struct _GUID {
    DWORD Data1;
    WORD  Data2;
    WORD  Data3;
    BYTE  Data4[8];
} GUID;
typedef const GUID *REFIID;
typedef const GUID *REFGUID;

typedef struct _POINT {
    LONG x;
    LONG y;
} POINT;

typedef struct _RECT {
    LONG left;
    LONG top;
    LONG right;
    LONG bottom;
} RECT;

typedef struct _RGNDATA {
    DWORD rdSize;
} RGNDATA;

typedef struct _PALETTEENTRY {
    BYTE peRed, peGreen, peBlue, peFlags;
} PALETTEENTRY;

typedef struct _BITMAPINFOHEADER {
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

typedef struct _RGBQUAD {
    BYTE rgbBlue, rgbGreen, rgbRed, rgbReserved;
} RGBQUAD;

typedef struct _BITMAPINFO {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[1];
} BITMAPINFO;

#ifndef TRUE
#define TRUE  1
#define FALSE 0
#endif

#ifndef WINAPI
#define WINAPI
#endif
#ifndef STDMETHODCALLTYPE
#define STDMETHODCALLTYPE
#endif

#define S_OK                 ((HRESULT)0x00000000L)
#define E_NOTIMPL            ((HRESULT)0x80004001L)
#define E_NOINTERFACE        ((HRESULT)0x80004002L)
#define E_POINTER            ((HRESULT)0x80004003L)
#define E_OUTOFMEMORY        ((HRESULT)0x8007000EL)
#define E_INVALIDARG         ((HRESULT)0x80070057L)
#define SUCCEEDED(hr)        (((HRESULT)(hr)) >= 0)
#define FAILED(hr)           (((HRESULT)(hr)) < 0)

#define MAKE_HRESULT(sev, fac, code) \
    ((HRESULT)(((uint32_t)(sev) << 31) | ((uint32_t)(fac) << 16) | ((uint32_t)(code))))
#define _FACD3D 0x876u
#define MAKE_D3DHRESULT(code) MAKE_HRESULT(1u, _FACD3D, (code))

#define D3D_OK                            S_OK
#define D3DERR_WRONGTEXTUREFORMAT         MAKE_D3DHRESULT(2072u)
#define D3DERR_UNSUPPORTEDCOLOROPERATION  MAKE_D3DHRESULT(2073u)
#define D3DERR_UNSUPPORTEDCOLORARG        MAKE_D3DHRESULT(2074u)
#define D3DERR_UNSUPPORTEDALPHAOPERATION  MAKE_D3DHRESULT(2075u)
#define D3DERR_UNSUPPORTEDALPHAARG        MAKE_D3DHRESULT(2076u)
#define D3DERR_TOOMANYOPERATIONS          MAKE_D3DHRESULT(2077u)
#define D3DERR_CONFLICTINGTEXTUREFILTER   MAKE_D3DHRESULT(2078u)
#define D3DERR_UNSUPPORTEDFACTORVALUE     MAKE_D3DHRESULT(2079u)
#define D3DERR_CONFLICTINGRENDERSTATE     MAKE_D3DHRESULT(2081u)
#define D3DERR_UNSUPPORTEDTEXTUREFILTER   MAKE_D3DHRESULT(2082u)
#define D3DERR_DRIVERINTERNALERROR        MAKE_D3DHRESULT(2087u)
#define D3DERR_NOTFOUND                   MAKE_D3DHRESULT(2150u)
#define D3DERR_MOREDATA                   MAKE_D3DHRESULT(2151u)
#define D3DERR_DEVICELOST                 MAKE_D3DHRESULT(2152u)
#define D3DERR_DEVICENOTRESET             MAKE_D3DHRESULT(2153u)
#define D3DERR_NOTAVAILABLE               MAKE_D3DHRESULT(2154u)
#define D3DERR_OUTOFVIDEOMEMORY           MAKE_D3DHRESULT(380u)
#define D3DERR_INVALIDDEVICE              MAKE_D3DHRESULT(2155u)
#define D3DERR_INVALIDCALL                MAKE_D3DHRESULT(2156u)
#define D3DERR_DRIVERINVALIDCALL          MAKE_D3DHRESULT(2157u)

#define D3D_SDK_VERSION                   32u
#define D3DADAPTER_DEFAULT                0u
#define D3DENUM_WHQL_LEVEL                0x00000002u

#define D3DCREATE_FPU_PRESERVE                  0x00000002u
#define D3DCREATE_MULTITHREADED                 0x00000004u
#define D3DCREATE_PUREDEVICE                    0x00000010u
#define D3DCREATE_SOFTWARE_VERTEXPROCESSING     0x00000020u
#define D3DCREATE_HARDWARE_VERTEXPROCESSING     0x00000040u
#define D3DCREATE_MIXED_VERTEXPROCESSING        0x00000080u
#define D3DCREATE_DISABLE_DRIVER_MANAGEMENT     0x00000100u
#define D3DCREATE_ADAPTERGROUP_DEVICE           0x00000200u
#define D3DCREATE_DISABLE_DRIVER_MANAGEMENT_EX  0x00000400u
#define D3DCREATE_NOWINDOWCHANGES               0x00000800u
#define D3DCREATE_DISABLE_PSGP_THREADING        0x00002000u

#define D3DCLEAR_TARGET   0x00000001u
#define D3DCLEAR_ZBUFFER  0x00000002u
#define D3DCLEAR_STENCIL  0x00000004u

#define D3DLOCK_READONLY        0x0010u
#define D3DLOCK_NOSYSLOCK       0x0800u
#define D3DLOCK_NOOVERWRITE     0x1000u
#define D3DLOCK_DISCARD         0x2000u
#define D3DLOCK_DONOTWAIT       0x4000u
#define D3DLOCK_NO_DIRTY_UPDATE 0x8000u

#define D3DUSAGE_RENDERTARGET       0x00000001u
#define D3DUSAGE_DEPTHSTENCIL       0x00000002u
#define D3DUSAGE_WRITEONLY          0x00000008u
#define D3DUSAGE_SOFTWAREPROCESSING 0x00000010u
#define D3DUSAGE_DONOTCLIP          0x00000020u
#define D3DUSAGE_POINTS             0x00000040u
#define D3DUSAGE_RTPATCHES          0x00000080u
#define D3DUSAGE_NPATCHES           0x00000100u
#define D3DUSAGE_DYNAMIC            0x00000200u
#define D3DUSAGE_AUTOGENMIPMAP      0x00000400u
#define D3DUSAGE_DMAP               0x00004000u

#define D3DPRESENTFLAG_LOCKABLE_BACKBUFFER  0x00000001u
#define D3DPRESENTFLAG_DISCARD_DEPTHSTENCIL 0x00000002u
#define D3DPRESENTFLAG_DEVICECLIP           0x00000004u

#define D3DTSS_TCI_PASSTHRU                    0x00000u
#define D3DTSS_TCI_CAMERASPACENORMAL           0x10000u
#define D3DTSS_TCI_CAMERASPACEPOSITION         0x20000u
#define D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR 0x30000u

#define D3DFVF_RESERVED0         0x0001u
#define D3DFVF_POSITION_MASK     0x400Eu
#define D3DFVF_XYZ               0x0002u
#define D3DFVF_XYZRHW            0x0004u
#define D3DFVF_NORMAL            0x0010u
#define D3DFVF_PSIZE             0x0020u
#define D3DFVF_DIFFUSE           0x0040u
#define D3DFVF_SPECULAR          0x0080u
#define D3DFVF_TEXCOUNT_MASK     0x0F00u
#define D3DFVF_TEXCOUNT_SHIFT    8u
#define D3DFVF_TEX0              0x0000u
#define D3DFVF_TEX1              0x0100u
#define D3DFVF_LASTBETA_UBYTE4   0x1000u
#define D3DFVF_RESERVED2         0x6000u
#define D3DFVF_LASTBETA_D3DCOLOR 0x8000u

#define D3DTA_SELECTMASK     0x0000000Fu
#define D3DTA_DIFFUSE        0x00000000u
#define D3DTA_CURRENT        0x00000001u
#define D3DTA_TEXTURE        0x00000002u
#define D3DTA_TFACTOR        0x00000003u
#define D3DTA_SPECULAR       0x00000004u
#define D3DTA_TEMP           0x00000005u
#define D3DTA_CONSTANT       0x00000006u
#define D3DTA_COMPLEMENT     0x00000010u
#define D3DTA_ALPHAREPLICATE 0x00000020u

#define MAX_DEVICE_IDENTIFIER_STRING 512

#define D3DCAPS2_CANMANAGERESOURCE 0x10000000u
#define D3DCAPS3_COPY_TO_VIDMEM    0x00000100u
#define D3DCAPS3_COPY_TO_SYSTEMMEM 0x00000200u
#define D3DPRESENT_INTERVAL_DEFAULT   0x00000000u
#define D3DPRESENT_INTERVAL_ONE       0x00000001u
#define D3DPRESENT_INTERVAL_IMMEDIATE 0x80000000u

#define D3DDEVCAPS_TLVERTEXSYSTEMMEMORY 0x0000040u
#define D3DDEVCAPS_TEXTURESYSTEMMEMORY  0x0000100u
#define D3DDEVCAPS_TEXTUREVIDEOMEMORY   0x0000200u
#define D3DDEVCAPS_DRAWPRIMTLVERTEX     0x0000400u
#define D3DDEVCAPS_DRAWPRIMITIVES2      0x0002000u
#define D3DDEVCAPS_HWTRANSFORMANDLIGHT  0x0010000u
#define D3DDEVCAPS_HWRASTERIZATION      0x0080000u

#define D3DPMISCCAPS_MASKZ        0x00000002u
#define D3DPMISCCAPS_CULLNONE     0x00000010u
#define D3DPMISCCAPS_CULLCW       0x00000020u
#define D3DPMISCCAPS_CULLCCW      0x00000040u
#define D3DPMISCCAPS_CLIPTLVERTS  0x00000200u

#define D3DPRASTERCAPS_ZTEST        0x00000010u
#define D3DPRASTERCAPS_FOGVERTEX    0x00000080u
#define D3DPRASTERCAPS_MIPMAPLODBIAS 0x00002000u
#define D3DPRASTERCAPS_FOGRANGE     0x00010000u
#define D3DPRASTERCAPS_SCISSORTEST  0x01000000u
#define D3DPRASTERCAPS_DEPTHBIAS    0x04000000u

#define D3DPCMPCAPS_NEVER        0x01u
#define D3DPCMPCAPS_LESS         0x02u
#define D3DPCMPCAPS_EQUAL        0x04u
#define D3DPCMPCAPS_LESSEQUAL    0x08u
#define D3DPCMPCAPS_GREATER      0x10u
#define D3DPCMPCAPS_NOTEQUAL     0x20u
#define D3DPCMPCAPS_GREATEREQUAL 0x40u
#define D3DPCMPCAPS_ALWAYS       0x80u

#define D3DPBLENDCAPS_ZERO          0x00000001u
#define D3DPBLENDCAPS_ONE           0x00000002u
#define D3DPBLENDCAPS_SRCCOLOR      0x00000004u
#define D3DPBLENDCAPS_INVSRCCOLOR   0x00000008u
#define D3DPBLENDCAPS_SRCALPHA      0x00000010u
#define D3DPBLENDCAPS_INVSRCALPHA   0x00000020u
#define D3DPBLENDCAPS_DESTCOLOR     0x00000100u
#define D3DPBLENDCAPS_BOTHSRCALPHA  0x00000800u

#define D3DPSHADECAPS_COLORGOURAUDRGB   0x00008u
#define D3DPSHADECAPS_ALPHAGOURAUDBLEND 0x04000u
#define D3DPSHADECAPS_FOGGOURAUD        0x80000u

#define D3DPTEXTURECAPS_PERSPECTIVE              0x00000001u
#define D3DPTEXTURECAPS_ALPHA                    0x00000004u
#define D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE 0x00000040u
#define D3DPTEXTURECAPS_MIPMAP                   0x00004000u

#define D3DPTFILTERCAPS_MINFPOINT   0x00000100u
#define D3DPTFILTERCAPS_MINFLINEAR  0x00000200u
#define D3DPTFILTERCAPS_MIPFPOINT   0x00010000u
#define D3DPTFILTERCAPS_MAGFPOINT   0x01000000u
#define D3DPTFILTERCAPS_MAGFLINEAR  0x02000000u

#define D3DPTADDRESSCAPS_WRAP          0x01u
#define D3DPTADDRESSCAPS_CLAMP         0x04u
#define D3DPTADDRESSCAPS_INDEPENDENTUV 0x10u

#define D3DTEXOPCAPS_DISABLE    0x0000001u
#define D3DTEXOPCAPS_SELECTARG1 0x0000002u
#define D3DTEXOPCAPS_SELECTARG2 0x0000004u
#define D3DTEXOPCAPS_MODULATE   0x0000008u

#define D3DVTXPCAPS_TEXGEN             0x00000001u
#define D3DVTXPCAPS_MATERIALSOURCE7    0x00000002u
#define D3DVTXPCAPS_DIRECTIONALLIGHTS  0x00000008u
#define D3DVTXPCAPS_POSITIONALLIGHTS   0x00000010u

#define D3DVS_VERSION(maj, min) (0xFFFE0000u | ((maj) << 8) | (min))
#define D3DPS_VERSION(maj, min) (0xFFFF0000u | ((maj) << 8) | (min))
#define D3DPS_END()             0x0000FFFFu

#define D3DSIO_NOP              0u
#define D3DSIO_MOV              1u
#define D3DSIO_ADD              2u
#define D3DSIO_SUB              3u
#define D3DSIO_MAD              4u
#define D3DSIO_MUL              5u
#define D3DSIO_TEX              66u
#define D3DSIO_DEF              81u
#define D3DSIO_COMMENT          0xFFFEu
#define D3DSIO_END              0xFFFFu

#define D3DSP_WRITEMASK_0       0x00010000u
#define D3DSP_WRITEMASK_1       0x00020000u
#define D3DSP_WRITEMASK_2       0x00040000u
#define D3DSP_WRITEMASK_3       0x00080000u
#define D3DSP_WRITEMASK_ALL     0x000F0000u
#define D3DSP_SWIZZLE_SHIFT     16u
#define D3DSP_NOSWIZZLE \
    ((0u << (D3DSP_SWIZZLE_SHIFT + 0u)) | (1u << (D3DSP_SWIZZLE_SHIFT + 2u)) | \
     (2u << (D3DSP_SWIZZLE_SHIFT + 4u)) | (3u << (D3DSP_SWIZZLE_SHIFT + 6u)))
#define D3DSP_REGTYPE_SHIFT     28u
#define D3DSP_SRCMOD_SHIFT      24u
#define D3DSPSM_NEG             (1u << D3DSP_SRCMOD_SHIFT)
#define D3DSPR_TEMP             0u
#define D3DSPR_INPUT            1u
#define D3DSPR_CONST            2u
#define D3DSPR_TEXTURE          3u
#define D3DSPR_COLOROUT         8u

typedef DWORD D3DCOLOR;

typedef enum _D3DBACKBUFFER_TYPE {
    D3DBACKBUFFER_TYPE_MONO = 0,
    D3DBACKBUFFER_TYPE_LEFT = 1,
    D3DBACKBUFFER_TYPE_RIGHT = 2
} D3DBACKBUFFER_TYPE;

typedef enum _D3DBLEND {
    D3DBLEND_ZERO = 1, D3DBLEND_ONE = 2, D3DBLEND_SRCCOLOR = 3,
    D3DBLEND_INVSRCCOLOR = 4, D3DBLEND_SRCALPHA = 5, D3DBLEND_INVSRCALPHA = 6,
    D3DBLEND_DESTALPHA = 7, D3DBLEND_INVDESTALPHA = 8, D3DBLEND_DESTCOLOR = 9,
    D3DBLEND_INVDESTCOLOR = 10, D3DBLEND_SRCALPHASAT = 11, D3DBLEND_BOTHSRCALPHA = 12,
    D3DBLEND_BOTHINVSRCALPHA = 13, D3DBLEND_BLENDFACTOR = 14, D3DBLEND_INVBLENDFACTOR = 15
} D3DBLEND;

typedef enum _D3DBLENDOP {
    D3DBLENDOP_ADD = 1, D3DBLENDOP_SUBTRACT = 2, D3DBLENDOP_REVSUBTRACT = 3,
    D3DBLENDOP_MIN = 4, D3DBLENDOP_MAX = 5
} D3DBLENDOP;

typedef enum _D3DCMPFUNC {
    D3DCMP_NEVER = 1, D3DCMP_LESS = 2, D3DCMP_EQUAL = 3, D3DCMP_LESSEQUAL = 4,
    D3DCMP_GREATER = 5, D3DCMP_NOTEQUAL = 6, D3DCMP_GREATEREQUAL = 7, D3DCMP_ALWAYS = 8
} D3DCMPFUNC;

typedef enum _D3DCULL { D3DCULL_NONE = 1, D3DCULL_CW = 2, D3DCULL_CCW = 3 } D3DCULL;
typedef enum _D3DDEVTYPE { D3DDEVTYPE_HAL = 1, D3DDEVTYPE_REF = 2, D3DDEVTYPE_SW = 3, D3DDEVTYPE_NULLREF = 4 } D3DDEVTYPE;
typedef enum _D3DFILLMODE { D3DFILL_POINT = 1, D3DFILL_WIREFRAME = 2, D3DFILL_SOLID = 3 } D3DFILLMODE;
typedef enum _D3DFOGMODE { D3DFOG_NONE = 0, D3DFOG_EXP = 1, D3DFOG_EXP2 = 2, D3DFOG_LINEAR = 3 } D3DFOGMODE;

typedef enum _D3DFORMAT {
    D3DFMT_UNKNOWN = 0,
    D3DFMT_R8G8B8 = 20, D3DFMT_A8R8G8B8 = 21, D3DFMT_X8R8G8B8 = 22,
    D3DFMT_R5G6B5 = 23, D3DFMT_X1R5G5B5 = 24, D3DFMT_A1R5G5B5 = 25,
    D3DFMT_A4R4G4B4 = 26, D3DFMT_A8B8G8R8 = 32, D3DFMT_X8B8G8R8 = 33,
    D3DFMT_D16_LOCKABLE = 70, D3DFMT_D32 = 71, D3DFMT_D15S1 = 73,
    D3DFMT_D24S8 = 75, D3DFMT_D24X8 = 77, D3DFMT_D24X4S4 = 79, D3DFMT_D16 = 80,
    D3DFMT_D32F_LOCKABLE = 82,
    D3DFMT_VERTEXDATA = 100, D3DFMT_INDEX16 = 101, D3DFMT_INDEX32 = 102
} D3DFORMAT;

typedef enum _D3DLIGHTTYPE { D3DLIGHT_POINT = 1, D3DLIGHT_SPOT = 2, D3DLIGHT_DIRECTIONAL = 3 } D3DLIGHTTYPE;
typedef enum _D3DMATERIALCOLORSOURCE { D3DMCS_MATERIAL = 0, D3DMCS_COLOR1 = 1, D3DMCS_COLOR2 = 2 } D3DMATERIALCOLORSOURCE;
typedef enum _D3DMULTISAMPLE_TYPE { D3DMULTISAMPLE_NONE = 0, D3DMULTISAMPLE_NONMASKABLE = 1, D3DMULTISAMPLE_2_SAMPLES = 2 } D3DMULTISAMPLE_TYPE;
typedef enum _D3DPOOL { D3DPOOL_DEFAULT = 0, D3DPOOL_MANAGED = 1, D3DPOOL_SYSTEMMEM = 2, D3DPOOL_SCRATCH = 3 } D3DPOOL;
typedef enum _D3DPRIMITIVETYPE {
    D3DPT_POINTLIST = 1, D3DPT_LINELIST = 2, D3DPT_LINESTRIP = 3,
    D3DPT_TRIANGLELIST = 4, D3DPT_TRIANGLESTRIP = 5, D3DPT_TRIANGLEFAN = 6
} D3DPRIMITIVETYPE;

typedef enum _D3DRENDERSTATETYPE {
    D3DRS_ZENABLE = 7, D3DRS_FILLMODE = 8, D3DRS_SHADEMODE = 9,
    D3DRS_ZWRITEENABLE = 14, D3DRS_ALPHATESTENABLE = 15, D3DRS_LASTPIXEL = 16,
    D3DRS_SRCBLEND = 19, D3DRS_DESTBLEND = 20, D3DRS_CULLMODE = 22,
    D3DRS_ZFUNC = 23, D3DRS_ALPHAREF = 24, D3DRS_ALPHAFUNC = 25,
    D3DRS_DITHERENABLE = 26, D3DRS_ALPHABLENDENABLE = 27, D3DRS_FOGENABLE = 28,
    D3DRS_SPECULARENABLE = 29, D3DRS_FOGCOLOR = 34, D3DRS_FOGTABLEMODE = 35,
    D3DRS_FOGSTART = 36, D3DRS_FOGEND = 37, D3DRS_FOGDENSITY = 38,
    D3DRS_RANGEFOGENABLE = 48, D3DRS_STENCILENABLE = 52, D3DRS_TEXTUREFACTOR = 60,
    D3DRS_WRAP0 = 128, D3DRS_WRAP1 = 129, D3DRS_WRAP2 = 130, D3DRS_WRAP3 = 131,
    D3DRS_WRAP4 = 132, D3DRS_WRAP5 = 133, D3DRS_WRAP6 = 134, D3DRS_WRAP7 = 135,
    D3DRS_CLIPPING = 136, D3DRS_LIGHTING = 137, D3DRS_AMBIENT = 139,
    D3DRS_FOGVERTEXMODE = 140, D3DRS_COLORVERTEX = 141, D3DRS_LOCALVIEWER = 142,
    D3DRS_NORMALIZENORMALS = 143, D3DRS_DIFFUSEMATERIALSOURCE = 145,
    D3DRS_SPECULARMATERIALSOURCE = 146, D3DRS_AMBIENTMATERIALSOURCE = 147,
    D3DRS_EMISSIVEMATERIALSOURCE = 148, D3DRS_VERTEXBLEND = 151,
    D3DRS_CLIPPLANEENABLE = 152, D3DRS_POINTSPRITEENABLE = 156,
    D3DRS_POINTSCALEENABLE = 157, D3DRS_MULTISAMPLEANTIALIAS = 161,
    D3DRS_INDEXEDVERTEXBLENDENABLE = 167, D3DRS_COLORWRITEENABLE = 168,
    D3DRS_BLENDOP = 171, D3DRS_SCISSORTESTENABLE = 174,
    D3DRS_SLOPESCALEDEPTHBIAS = 175, D3DRS_ANTIALIASEDLINEENABLE = 176,
    D3DRS_ENABLEADAPTIVETESSELLATION = 184, D3DRS_TWOSIDEDSTENCILMODE = 185,
    D3DRS_SRGBWRITEENABLE = 194, D3DRS_DEPTHBIAS = 195,
    D3DRS_SEPARATEALPHABLENDENABLE = 206
} D3DRENDERSTATETYPE;

typedef enum _D3DRESOURCETYPE {
    D3DRTYPE_SURFACE = 1, D3DRTYPE_VOLUME = 2, D3DRTYPE_TEXTURE = 3,
    D3DRTYPE_VOLUMETEXTURE = 4, D3DRTYPE_CUBETEXTURE = 5,
    D3DRTYPE_VERTEXBUFFER = 6, D3DRTYPE_INDEXBUFFER = 7
} D3DRESOURCETYPE;

typedef enum _D3DSHADEMODE { D3DSHADE_FLAT = 1, D3DSHADE_GOURAUD = 2, D3DSHADE_PHONG = 3 } D3DSHADEMODE;
typedef enum _D3DSTATEBLOCKTYPE { D3DSBT_ALL = 1, D3DSBT_PIXELSTATE = 2, D3DSBT_VERTEXSTATE = 3 } D3DSTATEBLOCKTYPE;
typedef enum _D3DSWAPEFFECT { D3DSWAPEFFECT_DISCARD = 1, D3DSWAPEFFECT_FLIP = 2, D3DSWAPEFFECT_COPY = 3 } D3DSWAPEFFECT;
typedef enum _D3DTEXTUREADDRESS {
    D3DTADDRESS_WRAP = 1, D3DTADDRESS_MIRROR = 2, D3DTADDRESS_CLAMP = 3,
    D3DTADDRESS_BORDER = 4, D3DTADDRESS_MIRRORONCE = 5
} D3DTEXTUREADDRESS;
typedef enum _D3DTEXTUREFILTERTYPE {
    D3DTEXF_NONE = 0, D3DTEXF_POINT = 1, D3DTEXF_LINEAR = 2, D3DTEXF_ANISOTROPIC = 3
} D3DTEXTUREFILTERTYPE;
typedef enum _D3DTEXTUREOP {
    D3DTOP_DISABLE = 1, D3DTOP_SELECTARG1 = 2, D3DTOP_SELECTARG2 = 3,
    D3DTOP_MODULATE = 4, D3DTOP_ADD = 7, D3DTOP_LERP = 26
} D3DTEXTUREOP;
typedef enum _D3DTEXTURESTAGESTATETYPE {
    D3DTSS_COLOROP = 1, D3DTSS_COLORARG1 = 2, D3DTSS_COLORARG2 = 3,
    D3DTSS_ALPHAOP = 4, D3DTSS_ALPHAARG1 = 5, D3DTSS_ALPHAARG2 = 6,
    D3DTSS_TEXCOORDINDEX = 11, D3DTSS_TEXTURETRANSFORMFLAGS = 24,
    D3DTSS_RESULTARG = 28
} D3DTEXTURESTAGESTATETYPE;
typedef enum _D3DTEXTURETRANSFORMFLAGS {
    D3DTTFF_DISABLE = 0, D3DTTFF_COUNT1 = 1, D3DTTFF_COUNT2 = 2,
    D3DTTFF_COUNT3 = 3, D3DTTFF_COUNT4 = 4, D3DTTFF_PROJECTED = 256
} D3DTEXTURETRANSFORMFLAGS;
typedef enum _D3DTRANSFORMSTATETYPE {
    D3DTS_VIEW = 2, D3DTS_PROJECTION = 3,
    D3DTS_TEXTURE0 = 16, D3DTS_TEXTURE1 = 17, D3DTS_TEXTURE2 = 18, D3DTS_TEXTURE3 = 19,
    D3DTS_TEXTURE4 = 20, D3DTS_TEXTURE5 = 21, D3DTS_TEXTURE6 = 22, D3DTS_TEXTURE7 = 23
} D3DTRANSFORMSTATETYPE;
#define D3DTS_WORLDMATRIX(i) ((D3DTRANSFORMSTATETYPE)((i) + 256))
#define D3DTS_WORLD  D3DTS_WORLDMATRIX(0)
#define D3DTS_WORLD1 D3DTS_WORLDMATRIX(1)
#define D3DTS_WORLD2 D3DTS_WORLDMATRIX(2)
#define D3DTS_WORLD3 D3DTS_WORLDMATRIX(3)
typedef enum _D3DVERTEXBLENDFLAGS { D3DVBF_DISABLE = 0 } D3DVERTEXBLENDFLAGS;
typedef enum _D3DZBUFFERTYPE { D3DZB_FALSE = 0, D3DZB_TRUE = 1, D3DZB_USEW = 2 } D3DZBUFFERTYPE;
typedef enum _D3DSAMPLERSTATETYPE {
    D3DSAMP_ADDRESSU = 1, D3DSAMP_ADDRESSV = 2, D3DSAMP_ADDRESSW = 3,
    D3DSAMP_BORDERCOLOR = 4, D3DSAMP_MAGFILTER = 5, D3DSAMP_MINFILTER = 6,
    D3DSAMP_MIPFILTER = 7, D3DSAMP_MIPMAPLODBIAS = 8, D3DSAMP_MAXMIPLEVEL = 9,
    D3DSAMP_MAXANISOTROPY = 10, D3DSAMP_SRGBTEXTURE = 11
} D3DSAMPLERSTATETYPE;
typedef enum _D3DQUERYTYPE { D3DQUERYTYPE_EVENT = 8 } D3DQUERYTYPE;

typedef struct _D3DADAPTER_IDENTIFIER9 {
    char Driver[MAX_DEVICE_IDENTIFIER_STRING];
    char Description[MAX_DEVICE_IDENTIFIER_STRING];
    char DeviceName[32];
    LARGE_INTEGER DriverVersion;
    DWORD VendorId, DeviceId, SubSysId, Revision;
    GUID DeviceIdentifier;
    DWORD WHQLLevel;
} D3DADAPTER_IDENTIFIER9;

typedef struct _D3DCOLORVALUE { float r, g, b, a; } D3DCOLORVALUE;
typedef struct _D3DVECTOR { float x, y, z; } D3DVECTOR;
typedef struct _D3DCLIPSTATUS9 { DWORD ClipUnion, ClipIntersection; } D3DCLIPSTATUS9;
typedef struct _D3DDEVICE_CREATION_PARAMETERS {
    UINT AdapterOrdinal; D3DDEVTYPE DeviceType; HWND hFocusWindow; DWORD BehaviorFlags;
} D3DDEVICE_CREATION_PARAMETERS;
typedef struct _D3DDISPLAYMODE { UINT Width, Height, RefreshRate; D3DFORMAT Format; } D3DDISPLAYMODE;
typedef struct _D3DGAMMARAMP { WORD red[256], green[256], blue[256]; } D3DGAMMARAMP;
typedef struct _D3DINDEXBUFFER_DESC {
    D3DFORMAT Format; D3DRESOURCETYPE Type; DWORD Usage; D3DPOOL Pool; UINT Size;
} D3DINDEXBUFFER_DESC;
typedef struct _D3DLIGHT9 {
    D3DLIGHTTYPE Type;
    D3DCOLORVALUE Diffuse, Specular, Ambient;
    D3DVECTOR Position, Direction;
    float Range, Falloff, Attenuation0, Attenuation1, Attenuation2, Theta, Phi;
} D3DLIGHT9;
typedef struct _D3DLOCKED_RECT { INT Pitch; void *pBits; } D3DLOCKED_RECT;
typedef struct _D3DMATERIAL9 { D3DCOLORVALUE Diffuse, Ambient, Specular, Emissive; float Power; } D3DMATERIAL9;
typedef struct _D3DMATRIX {
    float _11, _12, _13, _14;
    float _21, _22, _23, _24;
    float _31, _32, _33, _34;
    float _41, _42, _43, _44;
} D3DMATRIX;
typedef struct _D3DPRESENT_PARAMETERS_ {
    UINT BackBufferWidth, BackBufferHeight;
    D3DFORMAT BackBufferFormat;
    UINT BackBufferCount;
    D3DMULTISAMPLE_TYPE MultiSampleType;
    DWORD MultiSampleQuality;
    D3DSWAPEFFECT SwapEffect;
    HWND hDeviceWindow;
    WINBOOL Windowed;
    WINBOOL EnableAutoDepthStencil;
    D3DFORMAT AutoDepthStencilFormat;
    DWORD Flags;
    UINT FullScreen_RefreshRateInHz;
    UINT PresentationInterval;
} D3DPRESENT_PARAMETERS;
typedef struct _D3DRASTER_STATUS { WINBOOL InVBlank; UINT ScanLine; } D3DRASTER_STATUS;
typedef struct _D3DRECT { LONG x1, y1, x2, y2; } D3DRECT;
typedef struct _D3DSURFACE_DESC {
    D3DFORMAT Format; D3DRESOURCETYPE Type; DWORD Usage; D3DPOOL Pool;
    D3DMULTISAMPLE_TYPE MultiSampleType; DWORD MultiSampleQuality;
    UINT Width, Height;
} D3DSURFACE_DESC;
typedef struct _D3DVERTEXBUFFER_DESC {
    D3DFORMAT Format; D3DRESOURCETYPE Type; DWORD Usage; D3DPOOL Pool; UINT Size; DWORD FVF;
} D3DVERTEXBUFFER_DESC;
typedef struct _D3DVIEWPORT9 { DWORD X, Y, Width, Height; float MinZ, MaxZ; } D3DVIEWPORT9;
typedef struct _D3DVERTEXELEMENT9 { WORD Stream, Offset; BYTE Type, Method, Usage, UsageIndex; } D3DVERTEXELEMENT9;
typedef struct _D3DRECTPATCH_INFO { UINT dummy; } D3DRECTPATCH_INFO;
typedef struct _D3DTRIPATCH_INFO { UINT dummy; } D3DTRIPATCH_INFO;

typedef struct _D3DVSHADERCAPS2_0 { DWORD Caps; INT DynamicFlowControlDepth, NumTemps, StaticFlowControlDepth; } D3DVSHADERCAPS2_0;
typedef struct _D3DPSHADERCAPS2_0 { DWORD Caps; INT DynamicFlowControlDepth, NumTemps, StaticFlowControlDepth, NumInstructionSlots; } D3DPSHADERCAPS2_0;
typedef struct _D3DCAPS9 {
    D3DDEVTYPE DeviceType; UINT AdapterOrdinal;
    DWORD Caps, Caps2, Caps3, PresentationIntervals, CursorCaps, DevCaps;
    DWORD PrimitiveMiscCaps, RasterCaps, ZCmpCaps, SrcBlendCaps, DestBlendCaps, AlphaCmpCaps;
    DWORD ShadeCaps, TextureCaps, TextureFilterCaps, CubeTextureFilterCaps, VolumeTextureFilterCaps;
    DWORD TextureAddressCaps, VolumeTextureAddressCaps, LineCaps;
    DWORD MaxTextureWidth, MaxTextureHeight, MaxVolumeExtent;
    DWORD MaxTextureRepeat, MaxTextureAspectRatio, MaxAnisotropy;
    float MaxVertexW, GuardBandLeft, GuardBandTop, GuardBandRight, GuardBandBottom, ExtentsAdjust;
    DWORD StencilCaps, FVFCaps, TextureOpCaps, MaxTextureBlendStages, MaxSimultaneousTextures;
    DWORD VertexProcessingCaps, MaxActiveLights, MaxUserClipPlanes, MaxVertexBlendMatrices, MaxVertexBlendMatrixIndex;
    float MaxPointSize;
    DWORD MaxPrimitiveCount, MaxVertexIndex, MaxStreams, MaxStreamStride;
    DWORD VertexShaderVersion, MaxVertexShaderConst, PixelShaderVersion;
    float PixelShader1xMaxValue;
    DWORD DevCaps2;
    float MaxNpatchTessellationLevel;
    DWORD Reserved5;
    UINT MasterAdapterOrdinal, AdapterOrdinalInGroup, NumberOfAdaptersInGroup;
    DWORD DeclTypes, NumSimultaneousRTs, StretchRectFilterCaps;
    D3DVSHADERCAPS2_0 VS20Caps; D3DPSHADERCAPS2_0 PS20Caps;
    DWORD VertexTextureFilterCaps, MaxVShaderInstructionsExecuted, MaxPShaderInstructionsExecuted;
    DWORD MaxVertexShader30InstructionSlots, MaxPixelShader30InstructionSlots;
} D3DCAPS9;

/* Forward declarations of COM interfaces */
typedef struct IDirect3D9 IDirect3D9;
typedef struct IDirect3DDevice9 IDirect3DDevice9;
typedef struct IDirect3DSwapChain9 IDirect3DSwapChain9;
typedef struct IDirect3DSurface9 IDirect3DSurface9;
typedef struct IDirect3DVertexBuffer9 IDirect3DVertexBuffer9;
typedef struct IDirect3DIndexBuffer9 IDirect3DIndexBuffer9;
typedef struct IDirect3DBaseTexture9 IDirect3DBaseTexture9;
typedef struct IDirect3DTexture9 IDirect3DTexture9;
typedef struct IDirect3DVolumeTexture9 IDirect3DVolumeTexture9;
typedef struct IDirect3DCubeTexture9 IDirect3DCubeTexture9;
typedef struct IDirect3DVertexDeclaration9 IDirect3DVertexDeclaration9;
typedef struct IDirect3DVertexShader9 IDirect3DVertexShader9;
typedef struct IDirect3DPixelShader9 IDirect3DPixelShader9;
typedef struct IDirect3DStateBlock9 IDirect3DStateBlock9;
typedef struct IDirect3DQuery9 IDirect3DQuery9;

typedef struct IDirect3D9Vtbl {
    HRESULT (*QueryInterface)(IDirect3D9*, REFIID, void**);
    ULONG (*AddRef)(IDirect3D9*);
    ULONG (*Release)(IDirect3D9*);
    HRESULT (*RegisterSoftwareDevice)(IDirect3D9*, void*);
    UINT (*GetAdapterCount)(IDirect3D9*);
    HRESULT (*GetAdapterIdentifier)(IDirect3D9*, UINT, DWORD, D3DADAPTER_IDENTIFIER9*);
    UINT (*GetAdapterModeCount)(IDirect3D9*, UINT, D3DFORMAT);
    HRESULT (*EnumAdapterModes)(IDirect3D9*, UINT, D3DFORMAT, UINT, D3DDISPLAYMODE*);
    HRESULT (*GetAdapterDisplayMode)(IDirect3D9*, UINT, D3DDISPLAYMODE*);
    HRESULT (*CheckDeviceType)(IDirect3D9*, UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, WINBOOL);
    HRESULT (*CheckDeviceFormat)(IDirect3D9*, UINT, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE, D3DFORMAT);
    HRESULT (*CheckDeviceMultiSampleType)(IDirect3D9*, UINT, D3DDEVTYPE, D3DFORMAT, WINBOOL, D3DMULTISAMPLE_TYPE, DWORD*);
    HRESULT (*CheckDepthStencilMatch)(IDirect3D9*, UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, D3DFORMAT);
    HRESULT (*CheckDeviceFormatConversion)(IDirect3D9*, UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT);
    HRESULT (*GetDeviceCaps)(IDirect3D9*, UINT, D3DDEVTYPE, D3DCAPS9*);
    HMONITOR (*GetAdapterMonitor)(IDirect3D9*, UINT);
    HRESULT (*CreateDevice)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
} IDirect3D9Vtbl;
struct IDirect3D9 { const IDirect3D9Vtbl *lpVtbl; };

typedef struct IDirect3DSwapChain9Vtbl {
    HRESULT (*QueryInterface)(IDirect3DSwapChain9*, REFIID, void**);
    ULONG (*AddRef)(IDirect3DSwapChain9*);
    ULONG (*Release)(IDirect3DSwapChain9*);
    HRESULT (*Present)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
    HRESULT (*GetFrontBufferData)(IDirect3DSwapChain9*, IDirect3DSurface9*);
    HRESULT (*GetBackBuffer)(IDirect3DSwapChain9*, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9**);
    HRESULT (*GetRasterStatus)(IDirect3DSwapChain9*, D3DRASTER_STATUS*);
    HRESULT (*GetDisplayMode)(IDirect3DSwapChain9*, D3DDISPLAYMODE*);
    HRESULT (*GetDevice)(IDirect3DSwapChain9*, IDirect3DDevice9**);
    HRESULT (*GetPresentParameters)(IDirect3DSwapChain9*, D3DPRESENT_PARAMETERS*);
} IDirect3DSwapChain9Vtbl;
struct IDirect3DSwapChain9 { const IDirect3DSwapChain9Vtbl *lpVtbl; };

typedef struct IDirect3DSurface9Vtbl {
    HRESULT (*QueryInterface)(IDirect3DSurface9*, REFIID, void**);
    ULONG (*AddRef)(IDirect3DSurface9*);
    ULONG (*Release)(IDirect3DSurface9*);
    HRESULT (*GetDevice)(IDirect3DSurface9*, IDirect3DDevice9**);
    HRESULT (*SetPrivateData)(IDirect3DSurface9*, REFGUID, const void*, DWORD, DWORD);
    HRESULT (*GetPrivateData)(IDirect3DSurface9*, REFGUID, void*, DWORD*);
    HRESULT (*FreePrivateData)(IDirect3DSurface9*, REFGUID);
    DWORD (*SetPriority)(IDirect3DSurface9*, DWORD);
    DWORD (*GetPriority)(IDirect3DSurface9*);
    void (*PreLoad)(IDirect3DSurface9*);
    D3DRESOURCETYPE (*GetType)(IDirect3DSurface9*);
    HRESULT (*GetContainer)(IDirect3DSurface9*, REFIID, void**);
    HRESULT (*GetDesc)(IDirect3DSurface9*, D3DSURFACE_DESC*);
    HRESULT (*LockRect)(IDirect3DSurface9*, D3DLOCKED_RECT*, const RECT*, DWORD);
    HRESULT (*UnlockRect)(IDirect3DSurface9*);
    HRESULT (*GetDC)(IDirect3DSurface9*, HDC*);
    HRESULT (*ReleaseDC)(IDirect3DSurface9*, HDC);
} IDirect3DSurface9Vtbl;
struct IDirect3DSurface9 { const IDirect3DSurface9Vtbl *lpVtbl; };

typedef struct IDirect3DVertexBuffer9Vtbl {
    HRESULT (*QueryInterface)(IDirect3DVertexBuffer9*, REFIID, void**);
    ULONG (*AddRef)(IDirect3DVertexBuffer9*);
    ULONG (*Release)(IDirect3DVertexBuffer9*);
    HRESULT (*GetDevice)(IDirect3DVertexBuffer9*, IDirect3DDevice9**);
    HRESULT (*SetPrivateData)(IDirect3DVertexBuffer9*, REFGUID, const void*, DWORD, DWORD);
    HRESULT (*GetPrivateData)(IDirect3DVertexBuffer9*, REFGUID, void*, DWORD*);
    HRESULT (*FreePrivateData)(IDirect3DVertexBuffer9*, REFGUID);
    DWORD (*SetPriority)(IDirect3DVertexBuffer9*, DWORD);
    DWORD (*GetPriority)(IDirect3DVertexBuffer9*);
    void (*PreLoad)(IDirect3DVertexBuffer9*);
    D3DRESOURCETYPE (*GetType)(IDirect3DVertexBuffer9*);
    HRESULT (*Lock)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD);
    HRESULT (*Unlock)(IDirect3DVertexBuffer9*);
    HRESULT (*GetDesc)(IDirect3DVertexBuffer9*, D3DVERTEXBUFFER_DESC*);
} IDirect3DVertexBuffer9Vtbl;
struct IDirect3DVertexBuffer9 { const IDirect3DVertexBuffer9Vtbl *lpVtbl; };

typedef struct IDirect3DIndexBuffer9Vtbl {
    HRESULT (*QueryInterface)(IDirect3DIndexBuffer9*, REFIID, void**);
    ULONG (*AddRef)(IDirect3DIndexBuffer9*);
    ULONG (*Release)(IDirect3DIndexBuffer9*);
    HRESULT (*GetDevice)(IDirect3DIndexBuffer9*, IDirect3DDevice9**);
    HRESULT (*SetPrivateData)(IDirect3DIndexBuffer9*, REFGUID, const void*, DWORD, DWORD);
    HRESULT (*GetPrivateData)(IDirect3DIndexBuffer9*, REFGUID, void*, DWORD*);
    HRESULT (*FreePrivateData)(IDirect3DIndexBuffer9*, REFGUID);
    DWORD (*SetPriority)(IDirect3DIndexBuffer9*, DWORD);
    DWORD (*GetPriority)(IDirect3DIndexBuffer9*);
    void (*PreLoad)(IDirect3DIndexBuffer9*);
    D3DRESOURCETYPE (*GetType)(IDirect3DIndexBuffer9*);
    HRESULT (*Lock)(IDirect3DIndexBuffer9*, UINT, UINT, void**, DWORD);
    HRESULT (*Unlock)(IDirect3DIndexBuffer9*);
    HRESULT (*GetDesc)(IDirect3DIndexBuffer9*, D3DINDEXBUFFER_DESC*);
} IDirect3DIndexBuffer9Vtbl;
struct IDirect3DIndexBuffer9 { const IDirect3DIndexBuffer9Vtbl *lpVtbl; };

typedef struct IDirect3DTexture9Vtbl {
    HRESULT (*QueryInterface)(IDirect3DTexture9*, REFIID, void**);
    ULONG (*AddRef)(IDirect3DTexture9*);
    ULONG (*Release)(IDirect3DTexture9*);
    HRESULT (*GetDevice)(IDirect3DTexture9*, IDirect3DDevice9**);
    HRESULT (*SetPrivateData)(IDirect3DTexture9*, REFGUID, const void*, DWORD, DWORD);
    HRESULT (*GetPrivateData)(IDirect3DTexture9*, REFGUID, void*, DWORD*);
    HRESULT (*FreePrivateData)(IDirect3DTexture9*, REFGUID);
    DWORD (*SetPriority)(IDirect3DTexture9*, DWORD);
    DWORD (*GetPriority)(IDirect3DTexture9*);
    void (*PreLoad)(IDirect3DTexture9*);
    D3DRESOURCETYPE (*GetType)(IDirect3DTexture9*);
    DWORD (*SetLOD)(IDirect3DTexture9*, DWORD);
    DWORD (*GetLOD)(IDirect3DTexture9*);
    DWORD (*GetLevelCount)(IDirect3DTexture9*);
    HRESULT (*SetAutoGenFilterType)(IDirect3DTexture9*, D3DTEXTUREFILTERTYPE);
    D3DTEXTUREFILTERTYPE (*GetAutoGenFilterType)(IDirect3DTexture9*);
    void (*GenerateMipSubLevels)(IDirect3DTexture9*);
    HRESULT (*GetLevelDesc)(IDirect3DTexture9*, UINT, D3DSURFACE_DESC*);
    HRESULT (*GetSurfaceLevel)(IDirect3DTexture9*, UINT, IDirect3DSurface9**);
    HRESULT (*LockRect)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
    HRESULT (*UnlockRect)(IDirect3DTexture9*, UINT);
    HRESULT (*AddDirtyRect)(IDirect3DTexture9*, const RECT*);
} IDirect3DTexture9Vtbl;
struct IDirect3DTexture9 { const IDirect3DTexture9Vtbl *lpVtbl; };
struct IDirect3DBaseTexture9 { const IDirect3DTexture9Vtbl *lpVtbl; };

typedef struct IDirect3DPixelShader9Vtbl {
    HRESULT (*QueryInterface)(IDirect3DPixelShader9*, REFIID, void**);
    ULONG (*AddRef)(IDirect3DPixelShader9*);
    ULONG (*Release)(IDirect3DPixelShader9*);
    HRESULT (*GetDevice)(IDirect3DPixelShader9*, IDirect3DDevice9**);
    HRESULT (*GetFunction)(IDirect3DPixelShader9*, void*, UINT*);
} IDirect3DPixelShader9Vtbl;
struct IDirect3DPixelShader9 { const IDirect3DPixelShader9Vtbl *lpVtbl; };

typedef struct IDirect3DDevice9Vtbl {
    HRESULT (*QueryInterface)(IDirect3DDevice9*, REFIID, void**);
    ULONG (*AddRef)(IDirect3DDevice9*);
    ULONG (*Release)(IDirect3DDevice9*);
    HRESULT (*TestCooperativeLevel)(IDirect3DDevice9*);
    UINT (*GetAvailableTextureMem)(IDirect3DDevice9*);
    HRESULT (*EvictManagedResources)(IDirect3DDevice9*);
    HRESULT (*GetDirect3D)(IDirect3DDevice9*, IDirect3D9**);
    HRESULT (*GetDeviceCaps)(IDirect3DDevice9*, D3DCAPS9*);
    HRESULT (*GetDisplayMode)(IDirect3DDevice9*, UINT, D3DDISPLAYMODE*);
    HRESULT (*GetCreationParameters)(IDirect3DDevice9*, D3DDEVICE_CREATION_PARAMETERS*);
    HRESULT (*SetCursorProperties)(IDirect3DDevice9*, UINT, UINT, IDirect3DSurface9*);
    void (*SetCursorPosition)(IDirect3DDevice9*, int, int, DWORD);
    WINBOOL (*ShowCursor)(IDirect3DDevice9*, WINBOOL);
    HRESULT (*CreateAdditionalSwapChain)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*, IDirect3DSwapChain9**);
    HRESULT (*GetSwapChain)(IDirect3DDevice9*, UINT, IDirect3DSwapChain9**);
    UINT (*GetNumberOfSwapChains)(IDirect3DDevice9*);
    HRESULT (*Reset)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
    HRESULT (*Present)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
    HRESULT (*GetBackBuffer)(IDirect3DDevice9*, UINT, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9**);
    HRESULT (*GetRasterStatus)(IDirect3DDevice9*, UINT, D3DRASTER_STATUS*);
    HRESULT (*SetDialogBoxMode)(IDirect3DDevice9*, WINBOOL);
    void (*SetGammaRamp)(IDirect3DDevice9*, UINT, DWORD, const D3DGAMMARAMP*);
    void (*GetGammaRamp)(IDirect3DDevice9*, UINT, D3DGAMMARAMP*);
    HRESULT (*CreateTexture)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
    HRESULT (*CreateVolumeTexture)(IDirect3DDevice9*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DVolumeTexture9**, HANDLE*);
    HRESULT (*CreateCubeTexture)(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*);
    HRESULT (*CreateVertexBuffer)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
    HRESULT (*CreateIndexBuffer)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
    HRESULT (*CreateRenderTarget)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, WINBOOL, IDirect3DSurface9**, HANDLE*);
    HRESULT (*CreateDepthStencilSurface)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, WINBOOL, IDirect3DSurface9**, HANDLE*);
    HRESULT (*UpdateSurface)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const POINT*);
    HRESULT (*UpdateTexture)(IDirect3DDevice9*, IDirect3DBaseTexture9*, IDirect3DBaseTexture9*);
    HRESULT (*GetRenderTargetData)(IDirect3DDevice9*, IDirect3DSurface9*, IDirect3DSurface9*);
    HRESULT (*GetFrontBufferData)(IDirect3DDevice9*, UINT, IDirect3DSurface9*);
    HRESULT (*StretchRect)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);
    HRESULT (*ColorFill)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, D3DCOLOR);
    HRESULT (*CreateOffscreenPlainSurface)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DPOOL, IDirect3DSurface9**, HANDLE*);
    HRESULT (*SetRenderTarget)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
    HRESULT (*GetRenderTarget)(IDirect3DDevice9*, DWORD, IDirect3DSurface9**);
    HRESULT (*SetDepthStencilSurface)(IDirect3DDevice9*, IDirect3DSurface9*);
    HRESULT (*GetDepthStencilSurface)(IDirect3DDevice9*, IDirect3DSurface9**);
    HRESULT (*BeginScene)(IDirect3DDevice9*);
    HRESULT (*EndScene)(IDirect3DDevice9*);
    HRESULT (*Clear)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
    HRESULT (*SetTransform)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);
    HRESULT (*GetTransform)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, D3DMATRIX*);
    HRESULT (*MultiplyTransform)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);
    HRESULT (*SetViewport)(IDirect3DDevice9*, const D3DVIEWPORT9*);
    HRESULT (*GetViewport)(IDirect3DDevice9*, D3DVIEWPORT9*);
    HRESULT (*SetMaterial)(IDirect3DDevice9*, const D3DMATERIAL9*);
    HRESULT (*GetMaterial)(IDirect3DDevice9*, D3DMATERIAL9*);
    HRESULT (*SetLight)(IDirect3DDevice9*, DWORD, const D3DLIGHT9*);
    HRESULT (*GetLight)(IDirect3DDevice9*, DWORD, D3DLIGHT9*);
    HRESULT (*LightEnable)(IDirect3DDevice9*, DWORD, WINBOOL);
    HRESULT (*GetLightEnable)(IDirect3DDevice9*, DWORD, WINBOOL*);
    HRESULT (*SetClipPlane)(IDirect3DDevice9*, DWORD, const float*);
    HRESULT (*GetClipPlane)(IDirect3DDevice9*, DWORD, float*);
    HRESULT (*SetRenderState)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
    HRESULT (*GetRenderState)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD*);
    HRESULT (*CreateStateBlock)(IDirect3DDevice9*, D3DSTATEBLOCKTYPE, IDirect3DStateBlock9**);
    HRESULT (*BeginStateBlock)(IDirect3DDevice9*);
    HRESULT (*EndStateBlock)(IDirect3DDevice9*, IDirect3DStateBlock9**);
    HRESULT (*SetClipStatus)(IDirect3DDevice9*, const D3DCLIPSTATUS9*);
    HRESULT (*GetClipStatus)(IDirect3DDevice9*, D3DCLIPSTATUS9*);
    HRESULT (*GetTexture)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9**);
    HRESULT (*SetTexture)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
    HRESULT (*GetTextureStageState)(IDirect3DDevice9*, DWORD, D3DTEXTURESTAGESTATETYPE, DWORD*);
    HRESULT (*SetTextureStageState)(IDirect3DDevice9*, DWORD, D3DTEXTURESTAGESTATETYPE, DWORD);
    HRESULT (*GetSamplerState)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD*);
    HRESULT (*SetSamplerState)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
    HRESULT (*ValidateDevice)(IDirect3DDevice9*, DWORD*);
    HRESULT (*SetPaletteEntries)(IDirect3DDevice9*, UINT, const PALETTEENTRY*);
    HRESULT (*GetPaletteEntries)(IDirect3DDevice9*, UINT, PALETTEENTRY*);
    HRESULT (*SetCurrentTexturePalette)(IDirect3DDevice9*, UINT);
    HRESULT (*GetCurrentTexturePalette)(IDirect3DDevice9*, UINT*);
    HRESULT (*SetScissorRect)(IDirect3DDevice9*, const RECT*);
    HRESULT (*GetScissorRect)(IDirect3DDevice9*, RECT*);
    HRESULT (*SetSoftwareVertexProcessing)(IDirect3DDevice9*, WINBOOL);
    WINBOOL (*GetSoftwareVertexProcessing)(IDirect3DDevice9*);
    HRESULT (*SetNPatchMode)(IDirect3DDevice9*, float);
    float (*GetNPatchMode)(IDirect3DDevice9*);
    HRESULT (*DrawPrimitive)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
    HRESULT (*DrawIndexedPrimitive)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
    HRESULT (*DrawPrimitiveUP)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
    HRESULT (*DrawIndexedPrimitiveUP)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
    HRESULT (*ProcessVertices)(IDirect3DDevice9*, UINT, UINT, UINT, IDirect3DVertexBuffer9*, IDirect3DVertexDeclaration9*, DWORD);
    HRESULT (*CreateVertexDeclaration)(IDirect3DDevice9*, const D3DVERTEXELEMENT9*, IDirect3DVertexDeclaration9**);
    HRESULT (*SetVertexDeclaration)(IDirect3DDevice9*, IDirect3DVertexDeclaration9*);
    HRESULT (*GetVertexDeclaration)(IDirect3DDevice9*, IDirect3DVertexDeclaration9**);
    HRESULT (*SetFVF)(IDirect3DDevice9*, DWORD);
    HRESULT (*GetFVF)(IDirect3DDevice9*, DWORD*);
    HRESULT (*CreateVertexShader)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
    HRESULT (*SetVertexShader)(IDirect3DDevice9*, IDirect3DVertexShader9*);
    HRESULT (*GetVertexShader)(IDirect3DDevice9*, IDirect3DVertexShader9**);
    HRESULT (*SetVertexShaderConstantF)(IDirect3DDevice9*, UINT, const float*, UINT);
    HRESULT (*GetVertexShaderConstantF)(IDirect3DDevice9*, UINT, float*, UINT);
    HRESULT (*SetVertexShaderConstantI)(IDirect3DDevice9*, UINT, const int*, UINT);
    HRESULT (*GetVertexShaderConstantI)(IDirect3DDevice9*, UINT, int*, UINT);
    HRESULT (*SetVertexShaderConstantB)(IDirect3DDevice9*, UINT, const WINBOOL*, UINT);
    HRESULT (*GetVertexShaderConstantB)(IDirect3DDevice9*, UINT, WINBOOL*, UINT);
    HRESULT (*SetStreamSource)(IDirect3DDevice9*, UINT, IDirect3DVertexBuffer9*, UINT, UINT);
    HRESULT (*GetStreamSource)(IDirect3DDevice9*, UINT, IDirect3DVertexBuffer9**, UINT*, UINT*);
    HRESULT (*SetStreamSourceFreq)(IDirect3DDevice9*, UINT, UINT);
    HRESULT (*GetStreamSourceFreq)(IDirect3DDevice9*, UINT, UINT*);
    HRESULT (*SetIndices)(IDirect3DDevice9*, IDirect3DIndexBuffer9*);
    HRESULT (*GetIndices)(IDirect3DDevice9*, IDirect3DIndexBuffer9**);
    HRESULT (*CreatePixelShader)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
    HRESULT (*SetPixelShader)(IDirect3DDevice9*, IDirect3DPixelShader9*);
    HRESULT (*GetPixelShader)(IDirect3DDevice9*, IDirect3DPixelShader9**);
    HRESULT (*SetPixelShaderConstantF)(IDirect3DDevice9*, UINT, const float*, UINT);
    HRESULT (*GetPixelShaderConstantF)(IDirect3DDevice9*, UINT, float*, UINT);
    HRESULT (*SetPixelShaderConstantI)(IDirect3DDevice9*, UINT, const int*, UINT);
    HRESULT (*GetPixelShaderConstantI)(IDirect3DDevice9*, UINT, int*, UINT);
    HRESULT (*SetPixelShaderConstantB)(IDirect3DDevice9*, UINT, const WINBOOL*, UINT);
    HRESULT (*GetPixelShaderConstantB)(IDirect3DDevice9*, UINT, WINBOOL*, UINT);
    HRESULT (*DrawRectPatch)(IDirect3DDevice9*, UINT, const float*, const D3DRECTPATCH_INFO*);
    HRESULT (*DrawTriPatch)(IDirect3DDevice9*, UINT, const float*, const D3DTRIPATCH_INFO*);
    HRESULT (*DeletePatch)(IDirect3DDevice9*, UINT);
    HRESULT (*CreateQuery)(IDirect3DDevice9*, D3DQUERYTYPE, IDirect3DQuery9**);
} IDirect3DDevice9Vtbl;
struct IDirect3DDevice9 { const IDirect3DDevice9Vtbl *lpVtbl; };

#define IDirect3D9_Release(p) (p)->lpVtbl->Release(p)
#define IDirect3D9_GetAdapterIdentifier(p,a,b,c) (p)->lpVtbl->GetAdapterIdentifier(p,a,b,c)
#define IDirect3D9_GetAdapterDisplayMode(p,a,b) (p)->lpVtbl->GetAdapterDisplayMode(p,a,b)
#define IDirect3D9_CheckDeviceFormat(p,a,b,c,d,e,f) (p)->lpVtbl->CheckDeviceFormat(p,a,b,c,d,e,f)
#define IDirect3D9_CheckDepthStencilMatch(p,a,b,c,d,e) (p)->lpVtbl->CheckDepthStencilMatch(p,a,b,c,d,e)
#define IDirect3D9_GetDeviceCaps(p,a,b,c) (p)->lpVtbl->GetDeviceCaps(p,a,b,c)
#define IDirect3D9_CreateDevice(p,a,b,c,d,e,f) (p)->lpVtbl->CreateDevice(p,a,b,c,d,e,f)

#define IDirect3DDevice9_AddRef(p) (p)->lpVtbl->AddRef(p)
#define IDirect3DDevice9_Release(p) (p)->lpVtbl->Release(p)
#define IDirect3DDevice9_GetDeviceCaps(p,a) (p)->lpVtbl->GetDeviceCaps(p,a)
#define IDirect3DDevice9_CreateTexture(p,a,b,c,d,e,f,g,h) (p)->lpVtbl->CreateTexture(p,a,b,c,d,e,f,g,h)
#define IDirect3DDevice9_CreateVertexBuffer(p,a,b,c,d,e,f) (p)->lpVtbl->CreateVertexBuffer(p,a,b,c,d,e,f)
#define IDirect3DDevice9_CreateIndexBuffer(p,a,b,c,d,e,f) (p)->lpVtbl->CreateIndexBuffer(p,a,b,c,d,e,f)
#define IDirect3DDevice9_UpdateTexture(p,a,b) (p)->lpVtbl->UpdateTexture(p,a,b)
#define IDirect3DDevice9_GetRenderTargetData(p,a,b) (p)->lpVtbl->GetRenderTargetData(p,a,b)
#define IDirect3DDevice9_CreateOffscreenPlainSurface(p,a,b,c,d,e,f) (p)->lpVtbl->CreateOffscreenPlainSurface(p,a,b,c,d,e,f)
#define IDirect3DDevice9_GetRenderTarget(p,a,b) (p)->lpVtbl->GetRenderTarget(p,a,b)
#define IDirect3DDevice9_GetBackBuffer(p,a,b,c,d) (p)->lpVtbl->GetBackBuffer(p,a,b,c,d)
#define IDirect3DDevice9_BeginScene(p) (p)->lpVtbl->BeginScene(p)
#define IDirect3DDevice9_EndScene(p) (p)->lpVtbl->EndScene(p)
#define IDirect3DDevice9_Clear(p,a,b,c,d,e,f) (p)->lpVtbl->Clear(p,a,b,c,d,e,f)
#define IDirect3DDevice9_SetTransform(p,a,b) (p)->lpVtbl->SetTransform(p,a,b)
#define IDirect3DDevice9_SetViewport(p,a) (p)->lpVtbl->SetViewport(p,a)
#define IDirect3DDevice9_SetScissorRect(p,a) (p)->lpVtbl->SetScissorRect(p,a)
#define IDirect3DDevice9_SetMaterial(p,a) (p)->lpVtbl->SetMaterial(p,a)
#define IDirect3DDevice9_SetLight(p,a,b) (p)->lpVtbl->SetLight(p,a,b)
#define IDirect3DDevice9_LightEnable(p,a,b) (p)->lpVtbl->LightEnable(p,a,b)
#define IDirect3DDevice9_SetRenderState(p,a,b) (p)->lpVtbl->SetRenderState(p,a,b)
#define IDirect3DDevice9_SetTexture(p,a,b) (p)->lpVtbl->SetTexture(p,a,b)
#define IDirect3DDevice9_SetTextureStageState(p,a,b,c) (p)->lpVtbl->SetTextureStageState(p,a,b,c)
#define IDirect3DDevice9_SetSamplerState(p,a,b,c) (p)->lpVtbl->SetSamplerState(p,a,b,c)
#define IDirect3DDevice9_ValidateDevice(p,a) (p)->lpVtbl->ValidateDevice(p,a)
#define IDirect3DDevice9_SetVertexShader(p,a) (p)->lpVtbl->SetVertexShader(p,a)
#define IDirect3DDevice9_CreatePixelShader(p,a,b) (p)->lpVtbl->CreatePixelShader(p,a,b)
#define IDirect3DDevice9_SetPixelShader(p,a) (p)->lpVtbl->SetPixelShader(p,a)
#define IDirect3DDevice9_GetPixelShader(p,a) (p)->lpVtbl->GetPixelShader(p,a)
#define IDirect3DDevice9_SetPixelShaderConstantF(p,a,b,c) (p)->lpVtbl->SetPixelShaderConstantF(p,a,b,c)
#define IDirect3DDevice9_GetPixelShaderConstantF(p,a,b,c) (p)->lpVtbl->GetPixelShaderConstantF(p,a,b,c)
#define IDirect3DDevice9_SetFVF(p,a) (p)->lpVtbl->SetFVF(p,a)
#define IDirect3DDevice9_SetStreamSource(p,a,b,c,d) (p)->lpVtbl->SetStreamSource(p,a,b,c,d)
#define IDirect3DDevice9_SetIndices(p,a) (p)->lpVtbl->SetIndices(p,a)
#define IDirect3DDevice9_DrawPrimitive(p,a,b,c) (p)->lpVtbl->DrawPrimitive(p,a,b,c)
#define IDirect3DDevice9_DrawIndexedPrimitive(p,a,b,c,d,e,f) (p)->lpVtbl->DrawIndexedPrimitive(p,a,b,c,d,e,f)
#define IDirect3DDevice9_DrawPrimitiveUP(p,a,b,c,d) (p)->lpVtbl->DrawPrimitiveUP(p,a,b,c,d)
#define IDirect3DDevice9_DrawIndexedPrimitiveUP(p,a,b,c,d,e,f,g,h) (p)->lpVtbl->DrawIndexedPrimitiveUP(p,a,b,c,d,e,f,g,h)
#define IDirect3DDevice9_Present(p,a,b,c,d) (p)->lpVtbl->Present(p,a,b,c,d)
#define IDirect3DDevice9_Reset(p,a) (p)->lpVtbl->Reset(p,a)

#define IDirect3DSurface9_Release(p) (p)->lpVtbl->Release(p)
#define IDirect3DSurface9_GetDesc(p,a) (p)->lpVtbl->GetDesc(p,a)
#define IDirect3DSurface9_LockRect(p,a,b,c) (p)->lpVtbl->LockRect(p,a,b,c)
#define IDirect3DSurface9_UnlockRect(p) (p)->lpVtbl->UnlockRect(p)

#define IDirect3DTexture9_Release(p) (p)->lpVtbl->Release(p)
#define IDirect3DTexture9_LockRect(p,a,b,c,d) (p)->lpVtbl->LockRect(p,a,b,c,d)
#define IDirect3DTexture9_UnlockRect(p,a) (p)->lpVtbl->UnlockRect(p,a)
#define IDirect3DTexture9_GetSurfaceLevel(p,a,b) (p)->lpVtbl->GetSurfaceLevel(p,a,b)

#define IDirect3DVertexBuffer9_Release(p) (p)->lpVtbl->Release(p)
#define IDirect3DVertexBuffer9_Lock(p,a,b,c,d) (p)->lpVtbl->Lock(p,a,b,c,d)
#define IDirect3DVertexBuffer9_Unlock(p) (p)->lpVtbl->Unlock(p)

#define IDirect3DIndexBuffer9_Release(p) (p)->lpVtbl->Release(p)
#define IDirect3DIndexBuffer9_Lock(p,a,b,c,d) (p)->lpVtbl->Lock(p,a,b,c,d)
#define IDirect3DIndexBuffer9_Unlock(p) (p)->lpVtbl->Unlock(p)

#define IDirect3DPixelShader9_QueryInterface(p,a,b) (p)->lpVtbl->QueryInterface(p,a,b)
#define IDirect3DPixelShader9_AddRef(p) (p)->lpVtbl->AddRef(p)
#define IDirect3DPixelShader9_Release(p) (p)->lpVtbl->Release(p)
#define IDirect3DPixelShader9_GetDevice(p,a) (p)->lpVtbl->GetDevice(p,a)
#define IDirect3DPixelShader9_GetFunction(p,a,b) (p)->lpVtbl->GetFunction(p,a,b)

#define SM_CXSCREEN          0
#define SM_CYSCREEN          1
#define HEAP_ZERO_MEMORY     0x00000008u
#define BI_RGB               0u
#define DIB_RGB_COLORS       0u
#define SRCCOPY              0x00CC0020u
#define MONITOR_DEFAULTTOPRIMARY 1u

HANDLE GetProcessHeap(void);
void *HeapAlloc(HANDLE h, DWORD flags, SIZE_T bytes);
BOOL HeapFree(HANDLE h, DWORD flags, void *ptr);
HMODULE GetModuleHandleA(LPCSTR name);
FARPROC GetProcAddress(HMODULE m, LPCSTR name);
int GetSystemMetrics(int idx);
BOOL IsWindow(HWND w);
BOOL GetClientRect(HWND w, RECT *rc);
HDC GetDC(HWND w);
int ReleaseDC(HWND w, HDC hdc);
int StretchDIBits(HDC hdc, int dx, int dy, int dw, int dh,
                  int sx, int sy, int sw, int sh,
                  const void *bits, const BITMAPINFO *bmi, UINT usage, DWORD rop);

IDirect3D9 *WINAPI Direct3DCreate9(UINT sdk_version);

#endif /* GLASSXP_D3D9_HOST_SHIM_H */
