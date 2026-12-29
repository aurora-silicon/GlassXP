/*
 * Shared freestanding NT 5.0 / 5.1 / 5.2 (Windows XP Pro x64 SP2) user-mode
 * OS & WOW64 architecture validation and filesystem redirection helpers.
 *
 * Include <windows.h> before this header.
 *
 * Design invariants:
 * - Zero CRT calls; zero static post-Win2000 imports.
 * - Uses only Windows 2000 SP4 baseline KERNEL32 exports statically
 *   (GetVersionExA, GetSystemInfo, GetModuleHandleA, GetProcAddress) and
 *   resolves XP/XP64-only APIs (GetNativeSystemInfo, IsWow64Process,
 *   Wow64DisableWow64FsRedirection, Wow64RevertWow64FsRedirection) at runtime.
 * - Explicitly distinguishes Windows XP Professional x64 Edition (NT 5.2.3790,
 *   VER_NT_WORKSTATION, PROCESSOR_ARCHITECTURE_AMD64) from Windows Server 2003
 *   (VER_NT_SERVER / VER_NT_DOMAIN_CONTROLLER) and XP 64-Bit IA64.
 */
#ifndef GLASSXP_GXP_OS_H
#define GLASSXP_GXP_OS_H

#ifndef VER_PLATFORM_WIN32_NT
#define VER_PLATFORM_WIN32_NT 2u
#endif
#ifndef VER_NT_WORKSTATION
#define VER_NT_WORKSTATION 1u
#endif
#ifndef VER_NT_DOMAIN_CONTROLLER
#define VER_NT_DOMAIN_CONTROLLER 2u
#endif
#ifndef VER_NT_SERVER
#define VER_NT_SERVER 3u
#endif

#ifndef PROCESSOR_ARCHITECTURE_INTEL
#define PROCESSOR_ARCHITECTURE_INTEL 0u
#endif
#ifndef PROCESSOR_ARCHITECTURE_IA64
#define PROCESSOR_ARCHITECTURE_IA64 6u
#endif
#ifndef PROCESSOR_ARCHITECTURE_AMD64
#define PROCESSOR_ARCHITECTURE_AMD64 9u
#endif
#ifndef PROCESSOR_ARCHITECTURE_UNKNOWN
#define PROCESSOR_ARCHITECTURE_UNKNOWN 0xFFFFu
#endif

#define GXP_OS_KIND_UNSUPPORTED    0
#define GXP_OS_KIND_WIN2K_X86      1
#define GXP_OS_KIND_WINXP_X86      2
#define GXP_OS_KIND_WINXP_X64      3

typedef struct {
    DWORD platform;
    DWORD major;
    DWORD minor;
    DWORD build;
    WORD  sp_major;
    WORD  sp_minor;
    WORD  native_arch;
    BYTE  product_type;
    BYTE  has_ex;
    BYTE  is_wow64;
    BYTE  is_xp64_workstation;
    BYTE  is_server2003;
    int   kind;
} GXP_OS_INFO;

typedef struct {
    PVOID old_value;
    int   active;
} GXP_WOW64_FS_REDIR;

typedef VOID (WINAPI *GXP_FN_GET_NATIVE_SYSTEM_INFO)(LPSYSTEM_INFO);
typedef BOOL (WINAPI *GXP_FN_IS_WOW64_PROCESS)(HANDLE, PBOOL);
typedef BOOL (WINAPI *GXP_FN_WOW64_DISABLE_FS)(PVOID *);
typedef BOOL (WINAPI *GXP_FN_WOW64_REVERT_FS)(PVOID);

static inline void
gxp_os_zero(void *dst, unsigned int len)
{
    volatile unsigned char *p = (volatile unsigned char *)dst;
    while (len > 0u) {
        *p++ = 0u;
        --len;
    }
}

static inline void
gxp_os_query(GXP_OS_INFO *out)
{
    OSVERSIONINFOEXA ex;
    SYSTEM_INFO si;

    gxp_os_zero(out, (unsigned int)sizeof(*out));
    out->native_arch = (WORD)PROCESSOR_ARCHITECTURE_UNKNOWN;

    gxp_os_zero(&ex, (unsigned int)sizeof(ex));
    ex.dwOSVersionInfoSize = (DWORD)sizeof(ex);
    if (GetVersionExA((OSVERSIONINFOA *)&ex)) {
        out->has_ex = 1u;
        out->platform = ex.dwPlatformId;
        out->major = ex.dwMajorVersion;
        out->minor = ex.dwMinorVersion;
        out->build = ex.dwBuildNumber & 0xFFFFu;
        out->sp_major = ex.wServicePackMajor;
        out->sp_minor = ex.wServicePackMinor;
        out->product_type = ex.wProductType;
    } else {
        OSVERSIONINFOA vi;
        gxp_os_zero(&vi, (unsigned int)sizeof(vi));
        vi.dwOSVersionInfoSize = (DWORD)sizeof(vi);
        if (GetVersionExA(&vi)) {
            out->platform = vi.dwPlatformId;
            out->major = vi.dwMajorVersion;
            out->minor = vi.dwMinorVersion;
            out->build = vi.dwBuildNumber & 0xFFFFu;
        }
    }

    gxp_os_zero(&si, (unsigned int)sizeof(si));

#if defined(_WIN64) || defined(__x86_64__) || defined(_M_AMD64)
    GetSystemInfo(&si);
    out->native_arch = si.wProcessorArchitecture;
    out->is_wow64 = 0u;
#else
    {
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        GXP_FN_GET_NATIVE_SYSTEM_INFO pNative = NULL;
        GXP_FN_IS_WOW64_PROCESS pIsWow64 = NULL;
        BOOL wow64 = FALSE;
        if (k32 != NULL) {
            pNative = (GXP_FN_GET_NATIVE_SYSTEM_INFO)(void (*)(void))
                GetProcAddress(k32, "GetNativeSystemInfo");
            pIsWow64 = (GXP_FN_IS_WOW64_PROCESS)(void (*)(void))
                GetProcAddress(k32, "IsWow64Process");
        }
        if (pNative != NULL) {
            pNative(&si);
        } else {
            GetSystemInfo(&si);
        }
        out->native_arch = si.wProcessorArchitecture;
        if (pIsWow64 != NULL &&
            pIsWow64((HANDLE)(INT_PTR)-1, &wow64) &&
            wow64) {
            out->is_wow64 = 1u;
        }
    }
#endif

    if (out->platform == VER_PLATFORM_WIN32_NT && out->major == 5u) {
        if (out->minor == 0u) {
            if ((!out->has_ex || out->product_type == VER_NT_WORKSTATION) &&
                out->native_arch == (WORD)PROCESSOR_ARCHITECTURE_INTEL &&
                !out->is_wow64) {
                out->kind = GXP_OS_KIND_WIN2K_X86;
            }
        } else if (out->minor == 1u) {
            if ((!out->has_ex || out->product_type == VER_NT_WORKSTATION) &&
                out->native_arch == (WORD)PROCESSOR_ARCHITECTURE_INTEL &&
                !out->is_wow64) {
                out->kind = GXP_OS_KIND_WINXP_X86;
            }
        } else if (out->minor == 2u) {
            if (out->has_ex && out->product_type == VER_NT_WORKSTATION &&
                out->native_arch == (WORD)PROCESSOR_ARCHITECTURE_AMD64
#if !defined(_WIN64) && !defined(__x86_64__) && !defined(_M_AMD64)
                && out->is_wow64
#endif
                ) {
                out->is_xp64_workstation = 1u;
                out->kind = GXP_OS_KIND_WINXP_X64;
            } else if (out->has_ex &&
                       (out->product_type == VER_NT_SERVER ||
                        out->product_type == VER_NT_DOMAIN_CONTROLLER)) {
                out->is_server2003 = 1u;
            }
        }
    }
}

/* Strict SP/build gate: Win2000 Pro SP4 x86, WinXP Pro SP3 x86, or WinXP Pro x64 SP2 AMD64. */
static inline int
gxp_os_is_supported_exact(const GXP_OS_INFO *os)
{
    if (!os || !os->has_ex || os->product_type != VER_NT_WORKSTATION) {
        return 0;
    }
    if (os->kind == GXP_OS_KIND_WIN2K_X86) {
        return os->build == 2195u && os->sp_major == 4u;
    }
    if (os->kind == GXP_OS_KIND_WINXP_X86) {
        return os->build == 2600u && os->sp_major == 3u;
    }
    if (os->kind == GXP_OS_KIND_WINXP_X64) {
        return os->build == 3790u && os->sp_major == 2u;
    }
    return 0;
}

/* Relaxed SP gate for diagnostics: admits Win2K x86, WinXP x86, and WinXP x64 Workstation AMD64;
 * explicitly rejects Windows Server 2003, IA64, and non-NT5 platforms. */
static inline int
gxp_os_is_supported_client(const GXP_OS_INFO *os)
{
    if (!os) {
        return 0;
    }
    if (os->kind == GXP_OS_KIND_WIN2K_X86 || os->kind == GXP_OS_KIND_WINXP_X86) {
        return 1;
    }
    if (os->kind == GXP_OS_KIND_WINXP_X64) {
        return os->build == 3790u;
    }
    return 0;
}

static inline int
gxp_wow64_fs_disable(GXP_WOW64_FS_REDIR *st, int is_wow64)
{
    st->old_value = NULL;
    st->active = 0;
    if (!is_wow64) {
        return 1;
    }
#if defined(_WIN64) || defined(__x86_64__) || defined(_M_AMD64)
    return 1;
#else
    {
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        GXP_FN_WOW64_DISABLE_FS pDisable = NULL;
        if (k32 == NULL) {
            return 0;
        }
        pDisable = (GXP_FN_WOW64_DISABLE_FS)(void (*)(void))
            GetProcAddress(k32, "Wow64DisableWow64FsRedirection");
        if (pDisable == NULL) {
            return 0;
        }
        if (!pDisable(&st->old_value)) {
            return 0;
        }
        st->active = 1;
        return 1;
    }
#endif
}

static inline void
gxp_wow64_fs_revert(GXP_WOW64_FS_REDIR *st)
{
    if (!st || !st->active) {
        return;
    }
#if !defined(_WIN64) && !defined(__x86_64__) && !defined(_M_AMD64)
    {
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        if (k32 != NULL) {
            GXP_FN_WOW64_REVERT_FS pRevert =
                (GXP_FN_WOW64_REVERT_FS)(void (*)(void))
                GetProcAddress(k32, "Wow64RevertWow64FsRedirection");
            if (pRevert != NULL) {
                (void)pRevert(st->old_value);
            }
        }
    }
#endif
    st->old_value = NULL;
    st->active = 0;
}

#endif /* GLASSXP_GXP_OS_H */
