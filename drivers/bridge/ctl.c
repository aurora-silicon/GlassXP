/* Demand-load only, from disposable NT5 lab guests (Win2000 Pro SP4 x86,
 * WinXP Pro SP3 x86, and WinXP Pro x64 SP2 AMD64 via x86 WOW64 or native x64).
 * No registry persistence for the normal probe. Never take over a pre-existing
 * service or file. */
#define _WIN32_WINNT 0x0500
#define WINVER 0x0500
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include "../../include/gxp.h"
#include "../../include/gxp_boards.h"
#include "../../include/gxp_os.h"

#define SERVICE "GlassXP"
#define IMAGE "System32\\drivers\\GXP.SYS"
#define TITLE "GlassXP NT5 firmware bridge"
#define PE_MACHINE_I386  0x014Cu
#define PE_MACHINE_AMD64 0x8664u
#define PE_MAGIC_PE32    0x010Bu
#define PE_MAGIC_PE32P   0x020Bu

static char src[MAX_PATH], dst[MAX_PATH];
static int g_is_wow64;

static void line(const char *msg) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD n;
    /* Even a closed pipe must not interrupt service cleanup. */
    WriteFile(out,msg,(DWORD)lstrlenA(msg),&n,NULL);
    WriteFile(out,"\r\n",2,&n,NULL);
}

/* All formats below are constants and only receive 32-bit numeric values. */
static void numbers(const char *format, ...) {
    char buf[160];
    va_list ap;
    va_start(ap,format);
    wvsprintfA(buf,format,ap);
    va_end(ap);
    line(buf);
}

static WORD rd16(const BYTE *p) {
    return (WORD)((WORD)p[0] | ((WORD)p[1] << 8));
}

static DWORD rd32(const BYTE *p) {
    return (DWORD)p[0] | ((DWORD)p[1] << 8) | ((DWORD)p[2] << 16) | ((DWORD)p[3] << 24);
}

/* Returns: 1 if file exists and matches target architecture,
 *         -1 if file exists with mismatched/invalid PE header,
 *          0 if file does not exist or cannot be opened. */
static int check_driver_arch(const char *path, int want_x64) {
    static BYTE hdr[4096];
    DWORD got = 0;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BOOL ok = ReadFile(h, hdr, sizeof hdr, &got, NULL);
    CloseHandle(h);
    if (!ok || got < 0x40u || hdr[0] != 'M' || hdr[1] != 'Z') return -1;
    DWORD pe_off = rd32(hdr + 0x3Cu);
    if (pe_off < 0x40u || pe_off + 26u > got) return -1;
    if (hdr[pe_off] != 'P' || hdr[pe_off + 1] != 'E' || hdr[pe_off + 2] != 0 || hdr[pe_off + 3] != 0)
        return -1;
    WORD machine = rd16(hdr + pe_off + 4u);
    WORD magic = rd16(hdr + pe_off + 24u);
    WORD exp_machine = want_x64 ? PE_MACHINE_AMD64 : PE_MACHINE_I386;
    WORD exp_magic = want_x64 ? PE_MAGIC_PE32P : PE_MAGIC_PE32;
    return (machine == exp_machine && magic == exp_magic) ? 1 : -1;
}

static int try_candidate(const char *dir, DWORD dir_len, const char *rel, int want_x64, int *saw_mismatch) {
    DWORD rel_len = (DWORD)lstrlenA(rel);
    if (dir_len + rel_len + 1u > MAX_PATH) return 0;
    for (DWORD i = 0; i < dir_len; ++i) src[i] = dir[i];
    for (DWORD i = 0; i <= rel_len; ++i) src[dir_len + i] = rel[i];
    int rc = check_driver_arch(src, want_x64);
    if (rc > 0) return 1;
    if (rc < 0) *saw_mismatch = 1;
    return 0;
}

static int paths(int want_x64) {
    static char exe_dir[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe_dir, sizeof exe_dir);
    if (!n || n >= MAX_PATH) return 0;
    char *end = NULL;
    for (char *at = exe_dir; *at; at = CharNextA(at))
        if (*at == '\\') end = at;
    if (!end) return 0;
    DWORD dir_len = (DWORD)(end - exe_dir);
    int saw_mismatch = 0;

    /* Prefer GXP.SYS beside GXPCTL.EXE; on XP x64 also check X64\ and AMD64\
     * subdirs if a multi-arch staging folder holds an x86 GXP.SYS at top level. */
    if (!try_candidate(exe_dir, dir_len, "\\GXP.SYS", want_x64, &saw_mismatch) &&
        !(want_x64 &&
          (try_candidate(exe_dir, dir_len, "\\X64\\GXP.SYS", want_x64, &saw_mismatch) ||
           try_candidate(exe_dir, dir_len, "\\AMD64\\GXP.SYS", want_x64, &saw_mismatch)))) {
        line(saw_mismatch ? "driver=arch-mismatch" : "driver=missing");
        return 0;
    }

    n = GetSystemDirectoryA(dst, MAX_PATH);
    if (!n || n + sizeof "\\drivers\\GXP.SYS" > MAX_PATH) return 0;
    lstrcatA(dst, "\\drivers\\GXP.SYS");
    return 1;
}

static int matching(void) {
    static BYTE a[4096], b[4096];
    DWORD x, y;
    int same = 0;
    GXP_WOW64_FS_REDIR redir;
    HANDLE first = CreateFileA(src, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE second = INVALID_HANDLE_VALUE;
    if (first != INVALID_HANDLE_VALUE) {
        if (gxp_wow64_fs_disable(&redir, g_is_wow64)) {
            second = CreateFileA(dst, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            gxp_wow64_fs_revert(&redir);
        }
    }
    if (first != INVALID_HANDLE_VALUE && second != INVALID_HANDLE_VALUE) {
        while (ReadFile(first, a, sizeof a, &x, NULL) && ReadFile(second, b, sizeof b, &y, NULL)) {
            if (x != y) break;
            DWORD i = 0;
            while (i < x && a[i] == b[i]) ++i;
            if (i != x) break;
            if (!x) { same = 1; break; }
        }
    }
    if (first != INVALID_HANDLE_VALUE) CloseHandle(first);
    if (second != INVALID_HANDLE_VALUE) CloseHandle(second);
    return same;
}

static int delete_dst(void) {
    GXP_WOW64_FS_REDIR redir;
    if (!gxp_wow64_fs_disable(&redir, g_is_wow64)) return 0;
    BOOL ok = DeleteFileA(dst);
    gxp_wow64_fs_revert(&redir);
    return ok != 0;
}

static int inspect(void) {
    GXP_INFO info;
    DWORD n = 0;
    HANDLE h = CreateFileA(GXP_PATH, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        numbers("bridge=unavailable error=%lu", GetLastError());
        return 1;
    }
    int ok = DeviceIoControl(h,GXP_IOCTL_INFO,NULL,0,&info,sizeof info,&n,NULL) &&
             n == sizeof info && info.size == n && info.version == GXP_VERSION &&
             GxpBridgeBoard(info.chip, info.board) && !(info.capabilities & ~15u);
    CloseHandle(h);
    if (!ok) { line("bridge=invalid"); return 1; }
    numbers("bridge=ready abi=%lu chip=%04lx board=%02lx offered=%02lx",
           info.version, info.chip, info.board, info.capabilities);
    return 0;
}

static int remove_service(SC_HANDLE svc, int running) {
    SERVICE_STATUS status;
    if (running && !ControlService(svc,SERVICE_CONTROL_STOP,&status) &&
        GetLastError() != ERROR_SERVICE_NOT_ACTIVE) return 0;
    for (int i = 0; i < 50; ++i) {
        if (!QueryServiceStatus(svc,&status)) return 0;
        if (status.dwCurrentState == SERVICE_STOPPED)
            return DeleteService(svc) != 0;
        Sleep(100);
    }
    return 0;
}

static int manage(SC_HANDLE scm, int start, int probe) {
    SC_HANDLE svc;
    int result = 1;
    if (start) {
        GXP_WOW64_FS_REDIR redir;
        BOOL copied, attrs_ok;
        DWORD copy_err = 0;
        /* Keep WOW64 FS redirection disabled only for direct System32\drivers file I/O. */
        if (!gxp_wow64_fs_disable(&redir, g_is_wow64)) {
            line("wow64=redir-failed");
            return 1;
        }
        copied = CopyFileA(src, dst, TRUE);
        if (!copied) copy_err = GetLastError();
        gxp_wow64_fs_revert(&redir);
        if (!copied) {
            numbers("copy=refused error=%lu", copy_err);
            return 1;
        }
        /* A read-only CD transfers its read-only attribute to the copy. */
        if (!gxp_wow64_fs_disable(&redir, g_is_wow64)) {
            line("wow64=redir-failed");
            return 1;
        }
        attrs_ok = SetFileAttributesA(dst, FILE_ATTRIBUTE_NORMAL);
        gxp_wow64_fs_revert(&redir);
        if (!attrs_ok) {
            line("copy=attributes-failed");
            if (!delete_dst()) line("cleanup=file-retained");
            return 1;
        }
        svc = CreateServiceA(scm,SERVICE,TITLE,SERVICE_START|SERVICE_STOP|SERVICE_QUERY_STATUS|DELETE,
              SERVICE_KERNEL_DRIVER,SERVICE_DEMAND_START,SERVICE_ERROR_NORMAL,IMAGE,
              NULL,NULL,NULL,NULL,NULL);
        if (!svc) {
            DWORD error = GetLastError();
            numbers("create=refused error=%lu",error);
            if (!delete_dst()) line("cleanup=file-retained");
            return 1;
        }
        int running = StartServiceA(svc,0,NULL) != 0;
        if (running) result = inspect();
        else {
            DWORD error = GetLastError();
            numbers("start=refused error=%lu",error);
            /* Only the explicit missing-device refusal is useful evidence
             * on a generic PC. Cleanup failure still takes precedence. */
            if (probe && (error == ERROR_BAD_UNIT || error == ERROR_NO_SUCH_DEVICE))
                result = 3;
        }
        if (running && !probe && !result) { CloseServiceHandle(svc); return 0; }
        if (!remove_service(svc,running)) goto retained;
    } else {
        static union { QUERY_SERVICE_CONFIGA cfg; BYTE buf[4096]; } q;
        DWORD n;
        svc = OpenServiceA(scm,SERVICE,SERVICE_STOP|SERVICE_QUERY_STATUS|SERVICE_QUERY_CONFIG|DELETE);
        if (!svc) { line("service=absent-or-inaccessible"); return 1; }
        if (!QueryServiceConfigA(svc,&q.cfg,sizeof q,&n) ||
            q.cfg.dwServiceType != SERVICE_KERNEL_DRIVER || q.cfg.dwStartType != SERVICE_DEMAND_START ||
            lstrcmpiA(q.cfg.lpBinaryPathName,IMAGE) || lstrcmpA(q.cfg.lpDisplayName,TITLE) ||
            !matching() || !remove_service(svc,1)) goto retained;
        result = 0;
    }
    CloseServiceHandle(svc);
    if (!delete_dst()) { line("cleanup=file-retained"); return 1; }
    line("cleanup=complete");
    return result;
retained:
    CloseServiceHandle(svc);
    line("cleanup=refused check the service and close all clients");
    return 1;
}

static int run(int argc, WCHAR **argv) {
    GXP_OS_INFO os;
    gxp_os_query(&os);
    if (!gxp_os_is_supported_exact(&os)) {
        line("unsupported OS");
        return 1;
    }
    numbers("NT=5.%lu.%lu SP%u", os.minor, os.build, (unsigned)os.sp_major);
    if (argc == 2 && !lstrcmpiW(argv[1],L"status")) return inspect();
    if (argc != 2 || (lstrcmpiW(argv[1],L"probe") && lstrcmpiW(argv[1],L"start") && lstrcmpiW(argv[1],L"stop"))) {
        line("GXPCTL status | probe | start | stop");
        return 2;
    }
    g_is_wow64 = (int)os.is_wow64;
    if (!paths(os.kind == GXP_OS_KIND_WINXP_X64)) return 1;
    int start = lstrcmpiW(argv[1],L"stop") != 0;
    SC_HANDLE scm = OpenSCManagerA(NULL,NULL,SC_MANAGER_CONNECT|(start ? SC_MANAGER_CREATE_SERVICE : 0));
    if (!scm) { line("scm=unavailable"); return 1; }
    int rc = manage(scm,start,!lstrcmpiW(argv[1],L"probe"));
    CloseServiceHandle(scm);
    return rc;
}

void entry(void) {
    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(),&argc);
    if (!argv) ExitProcess(2);
    int result = run(argc,argv);
    LocalFree(argv);
    ExitProcess((UINT)result);
}
