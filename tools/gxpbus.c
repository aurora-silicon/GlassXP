/* Inventory vendor and device IDs plus OS/architecture evidence from the
 * guest's PCI registry keys.
 *
 * When compiled as x86 PE32, static imports use only ANSI entry points
 * provided by Windows 2000 (NT 5.0), while dynamically resolving
 * GetNativeSystemInfo and IsWow64Process from kernel32.dll so WOW64 execution
 * on Windows XP Professional x64 Edition SP2 (NT 5.2.3790 amd64) reports true
 * native architecture, WOW64 state, OS build, service pack, and product type.
 */
#define WINVER 0x0500
#define _WIN32_WINNT 0x0500
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#ifndef PROCESSOR_ARCHITECTURE_IA64
#define PROCESSOR_ARCHITECTURE_IA64 6
#endif
#ifndef PROCESSOR_ARCHITECTURE_AMD64
#define PROCESSOR_ARCHITECTURE_AMD64 9
#endif
#ifndef KEY_WOW64_64KEY
#define KEY_WOW64_64KEY 0x0100
#endif

#if defined(_M_AMD64) || defined(__x86_64__)
#define GXP_PROC_ARCH "amd64"
#define GXP_IS_AMD64_BUILD 1
#else
#define GXP_PROC_ARCH "x86"
#define GXP_IS_AMD64_BUILD 0
#endif

typedef VOID (WINAPI *GETNATIVESYSTEMINFO_FN)(LPSYSTEM_INFO);
typedef BOOL (WINAPI *ISWOW64PROCESS_FN)(HANDLE, PBOOL);

static void zero_mem(void *ptr, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    for (DWORD i = 0; i < len; ++i)
        p[i] = 0;
}

static void output(const char *text) {
    DWORD written;
    DWORD len = (DWORD)lstrlenA(text);
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, len, &written, NULL)
        || written != len)
        ExitProcess(2);
}

static void output_dec(DWORD val) {
    char buf[12];
    int n = 0;
    if (val == 0) {
        output("0");
        return;
    }
    while (val > 0 && n < 11) {
        buf[n++] = (char)('0' + (val % 10U));
        val /= 10U;
    }
    for (int i = 0; i < n / 2; ++i) {
        char tmp = buf[i];
        buf[i] = buf[n - 1 - i];
        buf[n - 1 - i] = tmp;
    }
    buf[n] = 0;
    output(buf);
}

static int hex4(const char *p) {
    for (int i = 0; i < 4; ++i) {
        char c = p[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')
              || (c >= 'a' && c <= 'f')))
            return 0;
    }
    return 1;
}

static const char *product_type_name(BYTE prod) {
    if (prod == VER_NT_WORKSTATION)
        return "WORKSTATION";
    if (prod == VER_NT_DOMAIN_CONTROLLER)
        return "DC";
    if (prod == VER_NT_SERVER)
        return "SERVER";
    return "OTHER";
}

static const char *arch_name(WORD arch) {
    if (arch == PROCESSOR_ARCHITECTURE_INTEL)
        return "x86";
    if (arch == PROCESSOR_ARCHITECTURE_AMD64)
        return "amd64";
    if (arch == PROCESSOR_ARCHITECTURE_IA64)
        return "ia64";
    return "other";
}

void entry(void) {
    OSVERSIONINFOEXA ver_ex;
    OSVERSIONINFOA ver_basic;
    DWORD major = 0, minor = 0, build = 0, platform = 0;
    int have_ex = 0;
    HMODULE k32;
    SYSTEM_INFO si;
    int have_native_si = 0;
    int wow64_state = -1;
    const char *native_arch = "unknown";
    REGSAM access = KEY_ENUMERATE_SUB_KEYS;
    HKEY pci;
    const char *path;
    DWORD index = 0, count = 0;

    zero_mem(&ver_ex, sizeof(ver_ex));
    ver_ex.dwOSVersionInfoSize = sizeof(ver_ex);
    if (GetVersionExA((OSVERSIONINFOA *)&ver_ex)) {
        have_ex = 1;
        major = ver_ex.dwMajorVersion;
        minor = ver_ex.dwMinorVersion;
        build = ver_ex.dwBuildNumber;
        platform = ver_ex.dwPlatformId;
    } else {
        zero_mem(&ver_basic, sizeof(ver_basic));
        ver_basic.dwOSVersionInfoSize = sizeof(ver_basic);
        if (!GetVersionExA(&ver_basic))
            ExitProcess(1);
        major = ver_basic.dwMajorVersion;
        minor = ver_basic.dwMinorVersion;
        build = ver_basic.dwBuildNumber;
        platform = ver_basic.dwPlatformId;
    }
    if (platform != VER_PLATFORM_WIN32_NT)
        ExitProcess(1);

    k32 = GetModuleHandleA("kernel32.dll");
#if GXP_IS_AMD64_BUILD
    wow64_state = 0;
#else
    if (k32) {
        FARPROC raw_wow64 = GetProcAddress(k32, "IsWow64Process");
        if (raw_wow64) {
            ISWOW64PROCESS_FN is_wow64_fn =
                (ISWOW64PROCESS_FN)(void (*)(void))raw_wow64;
            BOOL flag = FALSE;
            if (is_wow64_fn(GetCurrentProcess(), &flag))
                wow64_state = flag ? 1 : 0;
            else
                wow64_state = -1;
        } else if (major == 5 && (minor == 0 || minor == 1)) {
            /* Windows 2000 (NT 5.0) and XP x86 RTM/SP1 predate IsWow64Process. */
            wow64_state = 0;
        } else {
            /* NT 5.2+ and later must export IsWow64Process; fail closed if absent. */
            wow64_state = -1;
        }
    }
#endif

    zero_mem(&si, sizeof(si));
    if (k32) {
        FARPROC raw_nsi = GetProcAddress(k32, "GetNativeSystemInfo");
        if (raw_nsi) {
            GETNATIVESYSTEMINFO_FN get_native_si =
                (GETNATIVESYSTEMINFO_FN)(void (*)(void))raw_nsi;
            get_native_si(&si);
            have_native_si = 1;
        }
    }
    if (!have_native_si && (GXP_IS_AMD64_BUILD || (major == 5 && minor == 0))) {
        /* Windows 2000 predates GetNativeSystemInfo; native amd64 needs no WOW64 bypass.
         * On NT 5.1+ in a 32-bit process, do not fall back to WOW64-emulated GetSystemInfo.
         */
        GetSystemInfo(&si);
        have_native_si = 1;
    }
    if (have_native_si)
        native_arch = arch_name(si.wProcessorArchitecture);

    output("NT PCI registry\r\n");
    output("OS major=");
    output_dec(major);
    output(" minor=");
    output_dec(minor);
    output(" build=");
    output_dec(build);
    if (have_ex) {
        output(" sp=");
        output_dec((DWORD)ver_ex.wServicePackMajor);
        output(".");
        output_dec((DWORD)ver_ex.wServicePackMinor);
        output(" prod=");
        output(product_type_name(ver_ex.wProductType));
    } else {
        output(" sp=unknown prod=unknown");
    }
    output("\r\n");

    output("ARCH native=");
    output(native_arch);
    output(" proc=");
    output(GXP_PROC_ARCH);
    output(" wow64=");
    if (wow64_state == 0)
        output("0");
    else if (wow64_state == 1)
        output("1");
    else
        output("unknown");
    output("\r\n");

    path = "SYSTEM\\CurrentControlSet\\Enum\\PCI";
    if (wow64_state == 1)
        access |= KEY_WOW64_64KEY;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, access, &pci) != ERROR_SUCCESS) {
        output("Cannot open the PCI enumeration key\r\n");
        ExitProcess(1);
    }
    for (;;) {
        char key[256], id[] = "0000:0000\r\n";
        DWORD len = sizeof(key);
        LONG status = RegEnumKeyExA(pci, index++, key, &len, NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS) {
            RegCloseKey(pci);
            output("Enumeration incomplete\r\n");
            ExitProcess(1);
        }
        if (len < 17 || !hex4(key + 4) || !hex4(key + 13))
            continue;
        if (key[3] != '_' || key[8] != '&' || key[12] != '_')
            continue;
        key[3] = key[12] = 0;
        if (lstrcmpiA(key, "VEN") || lstrcmpiA(key + 9, "DEV"))
            continue;
        for (int i = 0; i < 4; ++i) {
            id[i] = key[i + 4];
            id[i + 5] = key[i + 13];
        }
        output(id);
        ++count;
    }
    RegCloseKey(pci);
    output(count ? "Enumeration complete\r\n" : "No PCI IDs found\r\n");
    ExitProcess(count ? 0 : 1);
}
