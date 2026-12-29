// SPDX-License-Identifier: MIT
// One-shot lab service for a disposable, offline NT 5 image. Run the same
// fixed Windows test on WinSta0 before Explorer's Startup folder is ready.
// No arguments, shell from PATH, input injection, external control or network.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static SERVICE_STATUS_HANDLE handle;
static SERVICE_STATUS state;
static char name[] = "GXPDesktop";

static void WINAPI control(DWORD request) {
    if (request == SERVICE_CONTROL_INTERROGATE)
        SetServiceStatus(handle, &state);
}

// Only fixed outcomes leave the lab guest. Never read a control, change
// desktop or interact with UI.
static int report(const char *key, unsigned code) {
    char path[64], line[64];
    DWORD written, bytes;
    HANDLE file;
    wsprintfA(path, "C:\\GXP\\%s.STA", key);
    bytes = wsprintfA(line, "GXPN5V1 %s=%u\r\n", key, code);
    file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (file == INVALID_HANDLE_VALUE) return 1;
    int ok = WriteFile(file, line, bytes, &written, NULL) && written == bytes &&
             FlushFileBuffers(file);
    CloseHandle(file);
    return !ok;
}

// Winlogon can display system startup failures before Explorer starts.
// Only look at top-level dialog captions. Never inspect their contents.
static BOOL CALLBACK startup_dialog(HWND window, LPARAM arg) {
    static const char *const titles[] = {
        "Service Control Manager", "System Settings Change", "System Properties",
        "Windows - System Error", "User Environment", "Logon Message",
        "Windows Product Activation", "Log On to Windows", "Windows Security",
        "Welcome to Windows", "Windows Logon", "Windows 2000 Setup",
        "Found New Hardware Wizard", "Files Needed", "Insert Disk",
        "Hardware Installation", "Digital Signature Not Found",
        "lsass.exe - System Error", "winlogon.exe - Application Error",
        "Logon Warning", "Windows - Delayed Write Failed", "System Shutdown",
        "Windows - Virtual Memory Minimum Too Low", "Windows 2000",
        "Windows XP", "Windows File Protection", "Windows - Registry Recovery",
        "System Error", "Windows Product Registration", "Windows Message"
    };
    char caption[128], cls[16];
    unsigned *code = (unsigned *)arg;
    if (!IsWindowVisible(window) || !GetClassNameA(window, cls, sizeof cls) ||
        lstrcmpA(cls, "#32770")) return TRUE;
    if (*code == 91) *code = 92;
    if (!GetWindowTextA(window, caption, sizeof caption)) {
        if (*code == 92) *code = 93;
        return TRUE;
    }
    if (!lstrcmpiA(caption, "Please wait...") ||
        !lstrcmpiA(caption, "Please Wait") ||
        !lstrcmpiA(caption, "Windows is starting up...")) {
        if (*code == 92 || *code == 93) *code = 94;
        return TRUE;
    }
    static const char *const suffixes[] = {
        " - Application Error", " - System Error", " - Entry Point Not Found",
        " - DLL Initialization Failed", " - No Disk"
    };
    for (unsigned i = 0; i < sizeof suffixes / sizeof *suffixes; ++i) {
        int offset = lstrlenA(caption) - lstrlenA(suffixes[i]);
        if (offset >= 0 && !lstrcmpiA(caption + offset, suffixes[i])) {
            *code = 95 + i;
            return FALSE;
        }
    }
    for (unsigned i = 0; i < sizeof titles / sizeof *titles; ++i) {
        if (!lstrcmpiA(caption, titles[i])) {
            *code = 60 + i;
            return FALSE;
        }
    }
    // NT appends edition, device and component names to several prompts.
    // Distinguish categories without passing a variable title to the host.
    static const char *const categories[] = {
        "hardware", "install", "device", "driver", "network", "service",
        "registry", "disk", "system", "error", "logon", "log on", "security",
        "wait", "setting", "setup", "profile", "windows", "warning", "message"
    };
    int n = lstrlenA(caption);
    CharLowerBuffA(caption, (DWORD)n);
    for (unsigned i = 0; i < sizeof categories / sizeof *categories; i++) {
        int size = lstrlenA(categories[i]);
        for (int j = 0; j + size <= n; ++j) {
            int k = 0;
            while (k < size && caption[j+k] == categories[i][k]) ++k;
            if (k == size) {
                *code = 20 + i;
                return FALSE;
            }
        }
    }
    return TRUE;
}

static unsigned observe(void) {
    static const char *const known[] = {
        "Found New Hardware Wizard", "Found New Hardware", "Insert Disk",
        "System Settings Change", "Display Settings", "Windows Product Activation",
        "Windows File Protection", "Welcome to Windows", "New Hardware Found",
        "System Properties", "Hardware Installation", "Files Needed",
        "Digital Signature Not Found", "Windows - Virtual Memory Minimum Too Low",
        "Windows - System Error", "Windows 2000", "Windows XP", "User Environment"
    };
    char desktop[32];
    DWORD bytes;
    HDESK active = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_ENUMERATE);
    if (!active) return 90;
    int ready = GetUserObjectInformationA(active, UOI_NAME, desktop, sizeof desktop, &bytes);
    unsigned code = 91;
    if (ready && !lstrcmpiA(desktop, "Winlogon"))
        EnumDesktopWindows(active, startup_dialog, (LPARAM)&code);
    CloseDesktop(active);
    if (!ready || lstrcmpiA(desktop, "Default")) return code;
    int shell = GetShellWindow() && IsWindowVisible(FindWindowA("Shell_TrayWnd", NULL));
    unsigned dialog = 0;
    for (unsigned i = 0; i < sizeof known / sizeof *known; i++) {
        if (IsWindowVisible(FindWindowA(NULL, known[i]))) {
            dialog = 2 + i;
            break;
        }
    }
    for (HWND w = NULL; !dialog && (w = FindWindowExA(NULL, w, "#32770", NULL));)
        if (IsWindowVisible(w)) dialog = 1;
    return (shell ? 0 : 40) + dialog;
}

#ifdef GXP_OBSERVER
// This build cannot launch a command as SYSTEM.
static int run(void) {
    static const DWORD delays[] = {10000, 20000, 30000, 60000};
    char key[] = "session1";
    if (report("observer", 0)) return 1;
    for (unsigned i = 0; i < sizeof delays / sizeof *delays; i++) {
        Sleep(delays[i]);
        unsigned code = observe();
        key[7] = (char)('1' + i);
        if (report(key, code)) return 1;
        if (!code) break;
    }
    return 0;
}
#else
static int run(void) {
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process;
    DWORD code = 1;
    char command[] = "cmd.exe /D /Q /C C:\\GXP\\SMOKE.CMD j516c trace";
    char root[MAX_PATH];
    DWORD length = GetWindowsDirectoryA(root, sizeof root);
    if (!length || length >= sizeof root || lstrcmpiA(root, "C:\\WINNT") ||
        !SetCurrentDirectoryA("C:\\GXP") ||
        !SetEnvironmentVariableA("TEMP", "C:\\GXP") ||
        !SetEnvironmentVariableA("TMP", "C:\\GXP") ||
        !SetEnvironmentVariableA("PATH", "C:\\WINNT\\system32;C:\\WINNT")) return 1;
    startup.cb = sizeof startup;
    startup.lpDesktop = "WinSta0\\Default";
    if (!CreateProcessA("C:\\WINNT\\system32\\cmd.exe", command, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, "C:\\GXP", &startup, &process)) return 1;
    CloseHandle(process.hThread);
    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process.hProcess, &code)) code = 1;
    CloseHandle(process.hProcess);
    report("session1", observe());
    return code != 0;
}

#endif

static void WINAPI main_service(DWORD argc, LPSTR *argv) {
    (void)argc;
    (void)argv;
    handle = RegisterServiceCtrlHandlerA(name, control);
    if (!handle) return;
    state.dwServiceType = SERVICE_WIN32_OWN_PROCESS | SERVICE_INTERACTIVE_PROCESS;
    state.dwCurrentState = SERVICE_RUNNING;
    if (!SetServiceStatus(handle, &state)) return;
    // The service exit describes launcher health only. Require every stage.
    if (run()) state.dwWin32ExitCode = ERROR_GEN_FAILURE;
    state.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(handle, &state);
}

void entry(void) {
    const char *cmd = GetCommandLineA();
    int len = lstrlenA(cmd);
#ifdef GXP_OBSERVER
    if (len >= 7 && !lstrcmpiA(cmd + len - 7, " /shell")) {
        unsigned state_code = observe();
        ExitProcess(report("shell", state_code) ? 99 : state_code);
    }
#ifdef _WIN64
    // The native Startup script passes only a known phase and a child
    // exit code. Flush errors too, before starting the next workload.
    static const char *const checks[] = {
        "start", "d3dframe", "d8frame", "d9frame", "bench", "game", "stop", "end"
    };
    const char *arg = cmd + len;
    while (arg > cmd && arg[-1] != ' ') --arg;
    for (unsigned i = 0; i < sizeof checks / sizeof *checks; ++i) {
        char prefix[32];
        int n = wsprintfA(prefix, "/rc:%s=", checks[i]);
        int j = 0;
        while (j < n && arg[j] == prefix[j]) ++j;
        if (j != n) continue;
        const char *digits = arg + n;
        unsigned rc = 0;
        if (!*digits) ExitProcess(99);
        while (*digits) {
            if (*digits < '0' || *digits > '9' || rc > 9u) {
                rc = 99;  // Includes exception codes outside the marker range.
                break;
            }
            rc = rc * 10 + *digits++ - '0';
        }
        ExitProcess(report(checks[i], rc) ? 99 : 0);
    }
#endif
#endif
    // CMD redirection can stay in the cache across the following draw.
    // Flush these boundaries before allowing the next API to run.
    static const char *const phases[] = { "d3dframe", "d8frame", "d9frame", "bench", "game", "touchready" };
    for (unsigned i = 0; i < sizeof phases / sizeof *phases; ++i) {
        char suffix[24];
        int n = wsprintfA(suffix, " /done:%s", phases[i]);
        if (len > n && !lstrcmpiA(cmd + len - n, suffix))
            ExitProcess(report(phases[i], 0) ? 99 : 0);
    }
    SERVICE_TABLE_ENTRYA entries[] = {{name, main_service}, {NULL, NULL}};
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    ExitProcess(StartServiceCtrlDispatcherA(entries) ? 0 : 1);
}
