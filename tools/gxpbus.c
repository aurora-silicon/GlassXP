/* Inventory vendor and device IDs from the guest's PCI registry keys.
 * Use only ANSI entry points provided by both Windows Me and Windows 2000.
 */
#define WINVER 0x0500
#define _WIN32_WINNT 0x0500
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static void output(const char *text) {
    DWORD written;
    DWORD len = (DWORD)lstrlenA(text);
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, len, &written, NULL)
        || written != len)
        ExitProcess(2);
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

void entry(void) {
    OSVERSIONINFOA version;
    HKEY pci;
    const char *path;
    DWORD index = 0, count = 0;
    version.dwOSVersionInfoSize = sizeof(version);
    if (!GetVersionExA(&version))
        ExitProcess(1);
    if (version.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS) {
        output("Win9x PCI registry\r\n");
        path = "Enum\\PCI";
    } else if (version.dwPlatformId == VER_PLATFORM_WIN32_NT) {
        output("NT PCI registry\r\n");
        path = "SYSTEM\\CurrentControlSet\\Enum\\PCI";
    } else {
        ExitProcess(1);
    }
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS, &pci)
        != ERROR_SUCCESS) {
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
