/*
 * GlassXP Shared x86 NT 5 Network Data Path Inspector & Targeted DHCP Tool
 * (GXPNET.EXE)
 *
 * Targets x86 Windows 2000 SP4 (NT 5.0, build 2195) and Windows XP SP3
 * (NT 5.1, build 2600) under AuroraCsm.
 *
 * Design & safety invariants:
 * - Freestanding, zero-CRT i386 PE32 console executable (subsystem 4.0).
 * - Static imports strictly limited to Windows 2000-safe ANSI exports from
 *   KERNEL32.dll and ADVAPI32.dll; cfgmgr32.dll and iphlpapi.dll (Win2000
 *   minimum APIs only) are resolved dynamically via LoadLibraryA/GetProcAddress.
 * - Zero Ring-3 port I/O instructions and zero registry writes (KEY_READ only).
 * - Zero private identifiers printed in stdout or saved reports: never outputs
 *   MAC addresses, raw IPv4 addresses, gateway/DHCP/DNS IPs, hostnames, DNS
 *   suffixes, adapter GUIDs, PnP instance IDs, arbitrary vendor strings, or
 *   local user paths.
 * - Default mode is strictly read-only. Opt-in /renew and /release-renew apply
 *   only to a uniquely matched, live, started, TCP/IP-bound, DHCP-enabled
 *   AuroraCsm Ethernet adapter matched by exact NetCfgInstanceId GUID + index.
 * - Wi-Fi association/control/tray is out of scope (separate component).
 */

#ifndef GXPNET_HOST_E2E
#ifndef WINVER
#define WINVER 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <iphlpapi.h>
#include "../../include/gxp_os.h"
#endif

#define GXPNET_EXIT_READY    0u
#define GXPNET_EXIT_NOTREADY 1u
#define GXPNET_EXIT_ERROR    2u

#define GXPNET_MAX_PATH      240u
#define GXPNET_REPORT_CAP    12288u
#define GXPNET_MAX_DEVS      16u
#define GXPNET_MAX_HEAP_BUF  (1024u * 1024u)

/* CfgMgr32 constants (Windows 2000+) */
#define GXP_CR_SUCCESS              0x00000000u
#define GXP_CR_NO_SUCH_DEVNODE      0x0000000Du
#define GXP_CM_LOCATE_NORMAL        0x00000000u
#define GXP_DN_STARTED              0x00000008u
#define GXP_DN_HAS_PROBLEM          0x00000400u

/* Registry ConfigFlags fallback bits */
#define GXP_CFGFLAG_DISABLED        0x00000001u
#define GXP_CFGFLAG_FAILEDINSTALL   0x00000040u

/* NT5 Net class GUID */
#define GXP_NET_CLASS_GUID          "{4D36E972-E325-11CE-BFC1-08002BE10318}"

/* Adapter families */
#define ADAPTER_NONE                0
#define ADAPTER_PCNET               1
#define ADAPTER_E1000               2
#define ADAPTER_OTHER_ETH           3

/* Target selector */
#define TARGET_AUTO                 0
#define TARGET_PCNET                1
#define TARGET_E1000                2

/* PCI subsystem/rev match flags */
#define SUBSYS_NONE                 0
#define SUBSYS_EXACT_PCNET          1
#define SUBSYS_EXACT_E1000          2
#define SUBSYS_GENERIC              3

#define REV_NONE                    0
#define REV_EXACT_02                1
#define REV_EXACT_03                2
#define REV_OTHER                   3

/* PnP state */
#define PNP_ABSENT                  0
#define PNP_LIVE_STARTED            1
#define PNP_LIVE_PROBLEM            2
#define PNP_LIVE_STOPPED            3
#define PNP_STALE_ONLY              4

/* Driver match */
#define DRV_UNBOUND                 0
#define DRV_INBOX_PCNET_PCNTPCI5    1
#define DRV_INBOX_PCNET_PCNTN5M     2
#define DRV_ALT_PCNET               3
#define DRV_OOB_INTEL_E1000         4
#define DRV_GXPNET                  5
#define DRV_OTHER                   6

/* INF match */
#define INF_NONE                    0
#define INF_NETAMD2                 1
#define INF_NETAMD                  2
#define INF_NETE1000                3
#define INF_GXPNET                  4
#define INF_OTHER                   5

/* TCP/IP binding state */
#define BIND_UNKNOWN                0
#define BIND_UNBOUND                1
#define BIND_BOUND                  2

/* Service Start types */
#define SVC_UNKNOWN                 0
#define SVC_BOOT                    1
#define SVC_SYSTEM                  2
#define SVC_AUTO                    3
#define SVC_MANUAL                  4
#define SVC_DISABLED                5

/* MAC classification */
#define MAC_UNAVAILABLE             0
#define MAC_VALID_UNICAST_GLOBAL    1
#define MAC_VALID_UNICAST_LOCAL     2
#define MAC_INVALID                 3

/* IPv4 scope classification */
#define IP_SCOPE_NONE               0
#define IP_SCOPE_APIPA              1
#define IP_SCOPE_RFC1918_10         2
#define IP_SCOPE_RFC1918_172        3
#define IP_SCOPE_RFC1918_192        4
#define IP_SCOPE_CGNAT_100          5
#define IP_SCOPE_LOOPBACK           6
#define IP_SCOPE_PUBLIC             7

/* DHCP lease state */
#define LEASE_UNKNOWN               0
#define LEASE_STATIC                1
#define LEASE_ACTIVE                2
#define LEASE_ACTIVE_NO_EXPIRY      3
#define LEASE_APIPA_FALLBACK        4
#define LEASE_UNLEASED              5
#define LEASE_EXPIRED               6

/* Link state */
#define LINK_UNKNOWN                0
#define LINK_DOWN                   1
#define LINK_CONNECTING             2
#define LINK_UP                     3

/* Renewal mode */
#define RENEW_MODE_NONE             0
#define RENEW_MODE_RENEW            1
#define RENEW_MODE_RELEASE_RENEW    2

/* Renewal outcome */
#define RENEW_NOT_REQUESTED         0
#define RENEW_OK                    1
#define RENEW_REFUSED_OS            2
#define RENEW_REFUSED_SAFE_MODE     3
#define RENEW_REFUSED_API           4
#define RENEW_REFUSED_NO_TARGET     5
#define RENEW_REFUSED_AMBIGUOUS     6
#define RENEW_REFUSED_UNBOUND       7
#define RENEW_REFUSED_NOT_MATCHED   8
#define RENEW_REFUSED_STATIC        9
#define RENEW_REFUSED_DHCP_DISABLED 10
#define RENEW_REFUSED_LINK_DOWN     11
#define RENEW_FAILED_RELEASE        12
#define RENEW_FAILED_RENEW          13
#define RENEW_REFUSED_STORAGE_GUARD 14

/* Initialized writable global guarantees valid non-zero PE32 BaseOfData. */
static char g_pe_data_marker[] = "GXPNET";

#ifndef GXPNET_HOST_E2E

typedef DWORD (WINAPI *CmLocateDevNodeAFn)(DWORD *, char *, DWORD);
typedef DWORD (WINAPI *CmGetDevNodeStatusFn)(DWORD *, DWORD *, DWORD, DWORD);

typedef ULONG (WINAPI *GetAdaptersInfoFn)(PIP_ADAPTER_INFO, PULONG);
typedef DWORD (WINAPI *GetIfEntryFn)(PMIB_IFROW);
typedef DWORD (WINAPI *GetInterfaceInfoFn)(PIP_INTERFACE_INFO, PULONG);
typedef DWORD (WINAPI *GetPerAdapterInfoFn)(ULONG, PIP_PER_ADAPTER_INFO, PULONG);
typedef DWORD (WINAPI *IpReleaseAddressFn)(PIP_ADAPTER_INDEX_MAP);
typedef DWORD (WINAPI *IpRenewAddressFn)(PIP_ADAPTER_INDEX_MAP);

typedef struct {
    HMODULE              h_cfgmgr;
    CmLocateDevNodeAFn   p_locate;
    CmGetDevNodeStatusFn p_status;

    HMODULE              h_iphlp;
    GetAdaptersInfoFn    p_get_adapters_info;
    GetIfEntryFn         p_get_if_entry;
    GetInterfaceInfoFn   p_get_interface_info;
    GetPerAdapterInfoFn  p_get_per_adapter_info;
    IpReleaseAddressFn   p_ip_release;
    IpRenewAddressFn     p_ip_renew;
} DynApis;

static DynApis g_api;
#endif

typedef struct {
    char  *data;
    DWORD  len;
    DWORD  cap;
    int    overflow;
} StrBuf;

typedef struct {
    int   target_sel;
    int   renew_mode;
    int   force_link;
    int   quiet;
    int   show_help;
    int   bad_args;
    int   has_out_path;
    char  out_path[GXPNET_MAX_PATH];
} AppConfig;

typedef struct {
    int   used;
    int   kind;
    int   subsys_match;
    int   rev_match;
    int   is_live;
    int   pnp_state;
    DWORD dn_status;
    DWORD dn_problem;
    DWORD cfg_flags;
    int   driver_match;
    int   inf_match;
    int   has_guid;
    char  guid[64]; /* Internal binding key ONLY; never printed. */
    int   tcpip_bind;
    int   reg_dhcp_known;
    int   reg_dhcp_enabled;
} NicCandidate;

typedef struct {
    /* OS & environment */
    DWORD       os_platform;
    DWORD       os_major;
    DWORD       os_minor;
    DWORD       os_build;
    const char *os_edition;
    int         is_nt5;
    int         is_win2k;
    int         is_winxp;
    int         is_xp64;
    int         is_wow64;
    DWORD       safe_boot_mode; /* 0=normal, 1=minimal, 2=network */

    int         cfgmgr_available;
    int         iphlp_available;

    /* Inbox stack file presence (read-only) */
    int         file_netamd_inf;
    int         file_pcntn5m_sys;
    int         file_netamd2_inf;
    int         file_pcntpci5_sys;
    int         file_driver_cab;
    int         file_nete1000_inf;
    int         file_tcpip_sys;
    int         file_ndis_sys;
    int         file_dhcpcsvc_dll;

    /* Core services */
    int         tcpip_svc_start;
    int         dhcp_svc_start;

    /* PCI discovery summary */
    DWORD       live_pcnet_count;
    DWORD       live_e1000_count;
    DWORD       live_other_eth_count;
    DWORD       stale_nic_count;
    DWORD       apple_pci_count;
    DWORD       total_ip_adapters;

    /* Selected target adapter */
    int         has_target;
    int         ambiguous_target;
    NicCandidate target;

    /* Live IP Helper / NDIS state for matched target */
    int         if_matched;
    DWORD       if_index;
    DWORD       if_type;
    int         mac_class;
    DWORD       admin_status;
    DWORD       oper_status;
    int         link_state;
    DWORD       link_speed_mbps;
    DWORD       mtu;
    DWORD       rx_pkts;
    DWORD       tx_pkts;
    DWORD       rx_err;
    DWORD       tx_err;

    int         dhcp_enabled;
    int         ipv4_scope;
    DWORD       ipv4_prefix_len;
    int         ipv4_configured;
    int         gateway_present;
    int         gateway_scope;
    int         dhcp_server_present;
    int         dhcp_lease_state;
    DWORD       dhcp_lease_dur_sec;
    int         dns_present;
    DWORD       dns_count;
    int         autoconfig_enabled;
    int         autoconfig_active;

    /* Opt-in targeted renewal state */
    int         renew_outcome;
    DWORD       renew_release_err;
    DWORD       renew_win32_err;
    int         renew_before_scope;
    int         renew_before_lease;
    int         renew_after_scope;
    int         renew_after_lease;

    /* Final classification */
    const char *net_tier;
    const char *reason;
    int         ready;
    DWORD       exit_code;
} NetSnapshot;

/* Static BSS storage keeps every stack frame small (zero _chkstk calls). */
static AppConfig    g_cfg;
static NetSnapshot  g_snap;
static NicCandidate g_devs[GXPNET_MAX_DEVS];
static DWORD        g_dev_count;
static char         g_report_buf[GXPNET_REPORT_CAP];

/* Registry scratch buffers (static BSS, never exposed verbatim). */
static char         g_dev_key[256];
static char         g_inst_key[256];
static char         g_full_inst[520];
static char         g_reg_path[520];
static char         g_val_cls[64];
static char         g_val_guid[64];
static char         g_val_svc[64];
static char         g_val_drv[128];
static char         g_val_inf[128];
static char         g_val_ndi_svc[64];
static char         g_val_svc_img[256];
static char         g_val_hwid[512];
static char         g_val_comp[512];
static char         g_multi_buf[4096];
static char         g_win_dir[260];
static char         g_sys_dir[260];
static char         g_file_path[320];
static MIB_IFROW    g_if_row;
static IP_ADAPTER_INDEX_MAP g_matched_map;

/* ------------------------------------------------------------------------- */
/* Minimal freestanding memory, string, and buffer helpers                   */
/* ------------------------------------------------------------------------- */

static void
ZeroBytes(void *ptr, DWORD count)
{
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    DWORD i;
    for (i = 0u; i < count; i++) {
        p[i] = 0u;
    }
}

static void
CopyBytes(void *dst, const void *src, DWORD count)
{
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const volatile unsigned char *s = (const volatile unsigned char *)src;
    DWORD i;
    for (i = 0u; i < count; i++) {
        d[i] = s[i];
    }
}

static char
AsciiLower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static DWORD
StrLenA(const char *s)
{
    DWORD n = 0u;
    if (!s) {
        return 0u;
    }
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static int
StrEqIgnoreCaseA(const char *a, const char *b)
{
    DWORD i = 0u;
    if (!a || !b) {
        return 0;
    }
    while (a[i] != '\0' && b[i] != '\0') {
        if (AsciiLower(a[i]) != AsciiLower(b[i])) {
            return 0;
        }
        i++;
    }
    return a[i] == '\0' && b[i] == '\0';
}

static int
StrStartsWithIgnoreCaseA(const char *s, const char *prefix)
{
    DWORD i = 0u;
    if (!s || !prefix) {
        return 0;
    }
    while (prefix[i] != '\0') {
        if (s[i] == '\0' || AsciiLower(s[i]) != AsciiLower(prefix[i])) {
            return 0;
        }
        i++;
    }
    return 1;
}

static int
StrContainsIgnoreCaseA(const char *haystack, const char *needle)
{
    DWORD i;
    DWORD nlen;
    if (!haystack || !needle) {
        return 0;
    }
    nlen = StrLenA(needle);
    if (nlen == 0u) {
        return 1;
    }
    for (i = 0u; haystack[i] != '\0'; i++) {
        DWORD j = 0u;
        while (j < nlen && haystack[i + j] != '\0' &&
               AsciiLower(haystack[i + j]) == AsciiLower(needle[j])) {
            j++;
        }
        if (j == nlen) {
            return 1;
        }
    }
    return 0;
}

static int
MultiSzContainsIgnoreCaseA(const char *buf, DWORD len, const char *needle)
{
    DWORD pos = 0u;
    while (pos < len) {
        if (buf[pos] == '\0') {
            pos++;
            continue;
        }
        if (StrContainsIgnoreCaseA(buf + pos, needle)) {
            return 1;
        }
        while (pos < len && buf[pos] != '\0') {
            pos++;
        }
        pos++;
    }
    return 0;
}

static int
WideEndsWithAsciiIgnoreCase(const WCHAR *wstr, DWORD wcap, const char *suffix)
{
    DWORD wlen = 0u;
    DWORD slen = StrLenA(suffix);
    DWORD i;
    if (!wstr || !suffix || slen == 0u) {
        return 0;
    }
    while (wlen < wcap && wstr[wlen] != 0u) {
        wlen++;
    }
    if (wlen < slen) {
        return 0;
    }
    for (i = 0u; i < slen; i++) {
        WCHAR wc = wstr[wlen - slen + i];
        if (wc > 0x7Fu) {
            return 0;
        }
        if (AsciiLower((char)wc) != AsciiLower(suffix[i])) {
            return 0;
        }
    }
    return 1;
}

static int
CopyStrSafe(char *dst, DWORD cap, const char *src)
{
    DWORD i = 0u;
    if (!dst || cap == 0u) {
        return 0;
    }
    if (!src) {
        dst[0] = '\0';
        return 1;
    }
    while (src[i] != '\0') {
        if (i + 1u >= cap) {
            dst[i] = '\0';
            return 0;
        }
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
    return 1;
}

static int
AppendStrSafe(char *dst, DWORD cap, const char *src)
{
    DWORD cur = StrLenA(dst);
    if (cur >= cap) {
        return 0;
    }
    return CopyStrSafe(dst + cur, cap - cur, src);
}

static const char *
BaseNameA(const char *path)
{
    const char *last = path;
    DWORD i = 0u;
    if (!path) {
        return "";
    }
    while (path[i] != '\0') {
        if (path[i] == '\\' || path[i] == '/') {
            last = path + i + 1u;
        }
        i++;
    }
    return last;
}

static void
BufInit(StrBuf *b, char *storage, DWORD cap)
{
    b->data = storage;
    b->len = 0u;
    b->cap = cap;
    b->overflow = 0;
    if (cap > 0u) {
        b->data[0] = '\0';
    }
}

static void
BufPutChar(StrBuf *b, char c)
{
    if (b->len + 1u >= b->cap) {
        b->overflow = 1;
        return;
    }
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void
BufPutStr(StrBuf *b, const char *s)
{
    DWORD i = 0u;
    if (!s) {
        return;
    }
    while (s[i] != '\0') {
        BufPutChar(b, s[i]);
        i++;
    }
}

static void
BufPutU32(StrBuf *b, DWORD v)
{
    char tmp[12];
    DWORD n = 0u;
    if (v == 0u) {
        BufPutChar(b, '0');
        return;
    }
    while (v > 0u && n < (DWORD)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) {
        BufPutChar(b, tmp[--n]);
    }
}

static void
BufPutKVStr(StrBuf *b, const char *k, const char *v)
{
    BufPutStr(b, k);
    BufPutChar(b, '=');
    BufPutStr(b, v);
    BufPutStr(b, "\r\n");
}

static void
BufPutKVU32(StrBuf *b, const char *k, DWORD v)
{
    BufPutStr(b, k);
    BufPutChar(b, '=');
    BufPutU32(b, v);
    BufPutStr(b, "\r\n");
}

static void
BufPutKVBool(StrBuf *b, const char *k, int v)
{
    BufPutKVStr(b, k, v ? "YES" : "NO");
}

/* ------------------------------------------------------------------------- */
/* Platform & dynamic API wrappers (Win2000 SP4 floor / host E2E shims)      */
/* ------------------------------------------------------------------------- */

static int
WriteStdoutAll(const char *data, DWORD len)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_write_stdout(data, len);
#else
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written_total = 0u;
    if (hOut == NULL || hOut == INVALID_HANDLE_VALUE) {
        return 0;
    }
    while (written_total < len) {
        DWORD chunk = 0u;
        if (!WriteFile(hOut, data + written_total, len - written_total, &chunk, NULL) ||
            chunk == 0u) {
            return 0;
        }
        written_total += chunk;
    }
    return 1;
#endif
}

static int
WriteReportFile(const char *path, const char *data, DWORD len)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_write_file(path, data, len);
#else
    HANDLE hFile;
    DWORD written_total = 0u;
    hFile = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        return 0;
    }
    while (written_total < len) {
        DWORD chunk = 0u;
        if (!WriteFile(hFile, data + written_total, len - written_total, &chunk, NULL) ||
            chunk == 0u) {
            CloseHandle(hFile);
            return 0;
        }
        written_total += chunk;
    }
    if (!FlushFileBuffers(hFile)) {
        CloseHandle(hFile);
        return 0;
    }
    return CloseHandle(hFile) ? 1 : 0;
#endif
}

static int
FileExistsA(const char *path)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_file_exists(path);
#else
    DWORD attr = GetFileAttributesA(path);
    return (attr != 0xFFFFFFFFu) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0u);
#endif
}

static void *
AllocMem(DWORD bytes)
{
    if (bytes == 0u || bytes > GXPNET_MAX_HEAP_BUF) {
        return (void *)0;
    }
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_alloc(bytes);
#else
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
#endif
}

static void
FreeMem(void *p)
{
    if (!p) {
        return;
    }
#ifdef GXPNET_HOST_E2E
    gxp_e2e_free(p);
#else
    HeapFree(GetProcessHeap(), 0u, p);
#endif
}

#ifndef GXPNET_HOST_E2E
static void
LoadProc(HMODULE mod, const char *name, void *dst_fn_ptr)
{
    FARPROC fp = GetProcAddress(mod, name);
    CopyBytes(dst_fn_ptr, &fp, (DWORD)sizeof(fp));
}
#endif

static void
InitDynApis(NetSnapshot *s)
{
#ifdef GXPNET_HOST_E2E
    s->cfgmgr_available = gxp_e2e_cfgmgr_available();
    s->iphlp_available = gxp_e2e_iphlp_available();
#else
    ZeroBytes(&g_api, (DWORD)sizeof(g_api));
    g_api.h_cfgmgr = LoadLibraryA("cfgmgr32.dll");
    if (g_api.h_cfgmgr != NULL) {
        LoadProc(g_api.h_cfgmgr, "CM_Locate_DevNodeA", &g_api.p_locate);
        LoadProc(g_api.h_cfgmgr, "CM_Get_DevNode_Status", &g_api.p_status);
        if (g_api.p_locate && g_api.p_status) {
            s->cfgmgr_available = 1;
        }
    }
    g_api.h_iphlp = LoadLibraryA("iphlpapi.dll");
    if (g_api.h_iphlp != NULL) {
        LoadProc(g_api.h_iphlp, "GetAdaptersInfo", &g_api.p_get_adapters_info);
        LoadProc(g_api.h_iphlp, "GetIfEntry", &g_api.p_get_if_entry);
        LoadProc(g_api.h_iphlp, "GetInterfaceInfo", &g_api.p_get_interface_info);
        LoadProc(g_api.h_iphlp, "GetPerAdapterInfo", &g_api.p_get_per_adapter_info);
        LoadProc(g_api.h_iphlp, "IpReleaseAddress", &g_api.p_ip_release);
        LoadProc(g_api.h_iphlp, "IpRenewAddress", &g_api.p_ip_renew);
        if (g_api.p_get_adapters_info && g_api.p_get_if_entry) {
            s->iphlp_available = 1;
        }
    }
#endif
}

static void
CloseDynApis(void)
{
#ifndef GXPNET_HOST_E2E
    if (g_api.h_iphlp != NULL) {
        FreeLibrary(g_api.h_iphlp);
        g_api.h_iphlp = NULL;
    }
    if (g_api.h_cfgmgr != NULL) {
        FreeLibrary(g_api.h_cfgmgr);
        g_api.h_cfgmgr = NULL;
    }
#endif
}

static DWORD
QueryLiveDevNode(char *inst_id, DWORD *out_status, DWORD *out_problem)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_query_devnode(inst_id, out_status, out_problem);
#else
    DWORD devinst = 0u;
    DWORD cr;
    if (!g_api.p_locate || !g_api.p_status) {
        return 0xFFFFFFFFu;
    }
    cr = g_api.p_locate(&devinst, inst_id, GXP_CM_LOCATE_NORMAL);
    if (cr != GXP_CR_SUCCESS) {
        return cr;
    }
    return g_api.p_status(out_status, out_problem, devinst, 0u);
#endif
}

static ULONG
CallGetAdaptersInfo(PIP_ADAPTER_INFO buf, PULONG sz)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_get_adapters_info(buf, sz);
#else
    if (!g_api.p_get_adapters_info) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    return g_api.p_get_adapters_info(buf, sz);
#endif
}

static DWORD
CallGetIfEntry(PMIB_IFROW row)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_get_if_entry(row);
#else
    if (!g_api.p_get_if_entry) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    return g_api.p_get_if_entry(row);
#endif
}

static DWORD
CallGetInterfaceInfo(PIP_INTERFACE_INFO buf, PULONG sz)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_get_interface_info(buf, sz);
#else
    if (!g_api.p_get_interface_info) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    return g_api.p_get_interface_info(buf, sz);
#endif
}

static DWORD
CallGetPerAdapterInfo(ULONG idx, PIP_PER_ADAPTER_INFO buf, PULONG sz)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_get_per_adapter_info(idx, buf, sz);
#else
    if (!g_api.p_get_per_adapter_info) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    return g_api.p_get_per_adapter_info(idx, buf, sz);
#endif
}

static int
CanCallRenewApis(int need_release)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_can_renew(need_release);
#else
    if (!g_api.p_get_interface_info || !g_api.p_ip_renew) {
        return 0;
    }
    if (need_release && !g_api.p_ip_release) {
        return 0;
    }
    return 1;
#endif
}

static DWORD
CallIpReleaseAddress(PIP_ADAPTER_INDEX_MAP map)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_ip_release(map);
#else
    if (!g_api.p_ip_release) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    return g_api.p_ip_release(map);
#endif
}

static DWORD
CallIpRenewAddress(PIP_ADAPTER_INDEX_MAP map)
{
#ifdef GXPNET_HOST_E2E
    return gxp_e2e_ip_renew(map);
#else
    if (!g_api.p_ip_renew) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    return g_api.p_ip_renew(map);
#endif
}

/* ------------------------------------------------------------------------- */
/* Read-only Registry helpers (guaranteed NUL termination, KEY_READ only)    */
/* ------------------------------------------------------------------------- */

static int
RegReadSz(HKEY hKey, const char *name, char *dst, DWORD cap)
{
    DWORD type = 0u;
    DWORD sz;
    LONG rc;
    if (!dst || cap == 0u) {
        return 0;
    }
    dst[0] = '\0';
    sz = cap - 1u;
    rc = RegQueryValueExA(hKey, name, NULL, &type, (LPBYTE)dst, &sz);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        dst[0] = '\0';
        return 0;
    }
    if (sz >= cap) {
        sz = cap - 1u;
    }
    dst[sz] = '\0';
    return 1;
}

static int
RegReadMultiSz(HKEY hKey, const char *name, char *dst, DWORD cap, DWORD *out_len)
{
    DWORD type = 0u;
    DWORD sz;
    LONG rc;
    if (!dst || cap < 2u || !out_len) {
        return 0;
    }
    *out_len = 0u;
    dst[0] = '\0';
    dst[1] = '\0';
    sz = cap - 2u;
    rc = RegQueryValueExA(hKey, name, NULL, &type, (LPBYTE)dst, &sz);
    if (rc != ERROR_SUCCESS ||
        (type != REG_MULTI_SZ && type != REG_SZ && type != REG_EXPAND_SZ)) {
        return 0;
    }
    if (sz > cap - 2u) {
        sz = cap - 2u;
    }
    dst[sz] = '\0';
    dst[sz + 1u] = '\0';
    *out_len = sz;
    return 1;
}

static int
RegReadDword(HKEY hKey, const char *name, DWORD *out_val)
{
    DWORD type = 0u;
    DWORD val = 0u;
    DWORD sz = (DWORD)sizeof(val);
    LONG rc;
    if (!out_val) {
        return 0;
    }
    rc = RegQueryValueExA(hKey, name, NULL, &type, (LPBYTE)&val, &sz);
    if (rc != ERROR_SUCCESS || type != REG_DWORD || sz != 4u) {
        return 0;
    }
    *out_val = val;
    return 1;
}

static int
RegReadServiceStart(const char *svc_name)
{
    HKEY hKey = NULL;
    DWORD start_val = 0u;
    int res = SVC_UNKNOWN;

    if (!CopyStrSafe(g_reg_path, (DWORD)sizeof(g_reg_path),
                     "SYSTEM\\CurrentControlSet\\Services\\") ||
        !AppendStrSafe(g_reg_path, (DWORD)sizeof(g_reg_path), svc_name)) {
        return SVC_UNKNOWN;
    }
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, g_reg_path, 0u, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return SVC_UNKNOWN;
    }
    if (RegReadDword(hKey, "Start", &start_val)) {
        switch (start_val) {
        case 0u: res = SVC_BOOT; break;
        case 1u: res = SVC_SYSTEM; break;
        case 2u: res = SVC_AUTO; break;
        case 3u: res = SVC_MANUAL; break;
        case 4u: res = SVC_DISABLED; break;
        default: res = SVC_UNKNOWN; break;
        }
    }
    RegCloseKey(hKey);
    return res;
}

static int
CheckTcpipBoundForGuid(const char *guid)
{
    HKEY hKey = NULL;
    DWORD mlen = 0u;
    int bound = BIND_UNKNOWN;

    if (!guid || guid[0] == '\0') {
        return BIND_UNKNOWN;
    }
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Linkage",
                      0u, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return BIND_UNKNOWN;
    }
    bound = BIND_UNBOUND;
    if (RegReadMultiSz(hKey, "Bind", g_multi_buf, (DWORD)sizeof(g_multi_buf), &mlen) &&
        MultiSzContainsIgnoreCaseA(g_multi_buf, mlen, guid)) {
        bound = BIND_BOUND;
    } else if (RegReadMultiSz(hKey, "Export", g_multi_buf, (DWORD)sizeof(g_multi_buf), &mlen) &&
               MultiSzContainsIgnoreCaseA(g_multi_buf, mlen, guid)) {
        bound = BIND_BOUND;
    } else if (RegReadMultiSz(hKey, "Route", g_multi_buf, (DWORD)sizeof(g_multi_buf), &mlen) &&
               MultiSzContainsIgnoreCaseA(g_multi_buf, mlen, guid)) {
        bound = BIND_BOUND;
    }
    RegCloseKey(hKey);
    return bound;
}

/* ------------------------------------------------------------------------- */
/* IPv4 & MAC classification (strictly privacy-preserving)                   */
/* ------------------------------------------------------------------------- */

static int
ParseIpv4A(const char *s, DWORD *out_ip)
{
    DWORD ip = 0u;
    DWORD part = 0u;
    DWORD octet = 0u;
    DWORD digits = 0u;
    DWORD i = 0u;

    if (!s || !out_ip || s[0] == '\0') {
        return 0;
    }
    for (;;) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            octet = octet * 10u + (DWORD)(c - '0');
            if (octet > 255u) {
                return 0;
            }
            digits++;
        } else if (c == '.' || c == '\0') {
            if (digits == 0u || part >= 4u) {
                return 0;
            }
            ip = (ip << 8) | octet;
            part++;
            octet = 0u;
            digits = 0u;
            if (c == '\0') {
                break;
            }
        } else {
            return 0;
        }
        i++;
    }
    if (part != 4u) {
        return 0;
    }
    *out_ip = ip;
    return 1;
}

static int
ClassifyIpv4Scope(DWORD ip)
{
    DWORD o1 = (ip >> 24) & 0xFFu;
    DWORD o2 = (ip >> 16) & 0xFFu;

    if (ip == 0u || ip == 0xFFFFFFFFu) {
        return IP_SCOPE_NONE;
    }
    if (o1 == 127u) {
        return IP_SCOPE_LOOPBACK;
    }
    if (o1 == 169u && o2 == 254u) {
        return IP_SCOPE_APIPA;
    }
    if (o1 == 10u) {
        return IP_SCOPE_RFC1918_10;
    }
    if (o1 == 172u && o2 >= 16u && o2 <= 31u) {
        return IP_SCOPE_RFC1918_172;
    }
    if (o1 == 192u && o2 == 168u) {
        return IP_SCOPE_RFC1918_192;
    }
    if (o1 == 100u && o2 >= 64u && o2 <= 127u) {
        return IP_SCOPE_CGNAT_100;
    }
    return IP_SCOPE_PUBLIC;
}

static DWORD
MaskToPrefixLen(DWORD mask)
{
    DWORD bits = 0u;
    DWORD seen_zero = 0u;
    DWORD i;
    for (i = 0u; i < 32u; i++) {
        if ((mask & (0x80000000u >> i)) != 0u) {
            if (seen_zero) {
                return 0u; /* Non-contiguous mask */
            }
            bits++;
        } else {
            seen_zero = 1u;
        }
    }
    return bits;
}

static int
ClassifyMac(const BYTE *addr, DWORD len)
{
    DWORD i;
    int all_zero = 1;
    int all_ff = 1;

    if (!addr || len != 6u) {
        return MAC_UNAVAILABLE;
    }
    for (i = 0u; i < 6u; i++) {
        if (addr[i] != 0x00u) {
            all_zero = 0;
        }
        if (addr[i] != 0xFFu) {
            all_ff = 0;
        }
    }
    if (all_zero || all_ff || (addr[0] & 0x01u) != 0u) {
        return MAC_INVALID;
    }
    if ((addr[0] & 0x02u) != 0u) {
        return MAC_VALID_UNICAST_LOCAL;
    }
    return MAC_VALID_UNICAST_GLOBAL;
}

/* ------------------------------------------------------------------------- */
/* Allow-listed token formatters (never emit raw registry/API strings)       */
/* ------------------------------------------------------------------------- */

static const char *
AdapterKindStr(int k)
{
    switch (k) {
    case ADAPTER_PCNET:     return "AURORA_PCNET_1022_2000";
    case ADAPTER_E1000:     return "AURORA_E1000_8086_100E";
    case ADAPTER_OTHER_ETH: return "OTHER_ETHERNET";
    default:                return "NONE";
    }
}

static const char *
AdapterPciIdStr(int k)
{
    switch (k) {
    case ADAPTER_PCNET:     return "1022:2000";
    case ADAPTER_E1000:     return "8086:100E";
    case ADAPTER_OTHER_ETH: return "OTHER";
    default:                return "NONE";
    }
}

static const char *
SubsysMatchStr(int m)
{
    switch (m) {
    case SUBSYS_EXACT_PCNET: return "EXACT_PCNET_20001022";
    case SUBSYS_EXACT_E1000: return "EXACT_E1000_001E8086";
    case SUBSYS_GENERIC:     return "GENERIC_MATCH";
    default:                 return "NONE";
    }
}

static const char *
RevMatchStr(int r)
{
    switch (r) {
    case REV_EXACT_02: return "EXACT_REV_02";
    case REV_EXACT_03: return "EXACT_REV_03";
    case REV_OTHER:    return "OTHER";
    default:           return "NONE";
    }
}

static const char *
PnpStateStr(int st)
{
    switch (st) {
    case PNP_LIVE_STARTED: return "LIVE_STARTED";
    case PNP_LIVE_PROBLEM: return "LIVE_PROBLEM";
    case PNP_LIVE_STOPPED: return "LIVE_STOPPED";
    case PNP_STALE_ONLY:   return "STALE_REGISTRY_ONLY";
    default:               return "ABSENT";
    }
}

static const char *
DriverMatchStr(int d)
{
    switch (d) {
    case DRV_INBOX_PCNET_PCNTPCI5: return "INBOX_PCNET_PCNTPCI5";
    case DRV_INBOX_PCNET_PCNTN5M:  return "INBOX_PCNET_PCNTN5M";
    case DRV_ALT_PCNET:            return "ALT_PCNET_DRIVER";
    case DRV_OOB_INTEL_E1000:      return "OOB_INTEL_E1000";
    case DRV_GXPNET:               return "GLASSXP_GXPNET";
    case DRV_OTHER:                return "OTHER_DRIVER";
    default:                       return "UNBOUND";
    }
}

static const char *
InfMatchStr(int inf)
{
    switch (inf) {
    case INF_NETAMD2:  return "netamd2.inf";
    case INF_NETAMD:   return "netamd.inf";
    case INF_NETE1000: return "nete1000.inf";
    case INF_GXPNET:   return "gxpnet.inf";
    case INF_OTHER:    return "other";
    default:           return "none";
    }
}

static const char *
BindStateStr(int b)
{
    switch (b) {
    case BIND_BOUND:   return "BOUND";
    case BIND_UNBOUND: return "UNBOUND";
    default:           return "UNKNOWN";
    }
}

static const char *
SvcStartStr(int s)
{
    switch (s) {
    case SVC_BOOT:     return "BOOT";
    case SVC_SYSTEM:   return "SYSTEM";
    case SVC_AUTO:     return "AUTO";
    case SVC_MANUAL:   return "MANUAL";
    case SVC_DISABLED: return "DISABLED";
    default:           return "UNKNOWN";
    }
}

static const char *
MacClassStr(int c)
{
    switch (c) {
    case MAC_VALID_UNICAST_GLOBAL: return "VALID_UNICAST_GLOBAL";
    case MAC_VALID_UNICAST_LOCAL:  return "VALID_UNICAST_LOCAL";
    case MAC_INVALID:              return "INVALID";
    default:                       return "UNAVAILABLE";
    }
}

static const char *
AdminStatusStr(DWORD st)
{
    if (st == MIB_IF_ADMIN_STATUS_UP)      return "UP";
    if (st == MIB_IF_ADMIN_STATUS_DOWN)    return "DOWN";
    if (st == MIB_IF_ADMIN_STATUS_TESTING) return "TESTING";
    return "UNKNOWN";
}

static const char *
OperStatusStr(DWORD st)
{
    switch (st) {
    case MIB_IF_OPER_STATUS_NON_OPERATIONAL: return "NON_OPERATIONAL";
    case MIB_IF_OPER_STATUS_UNREACHABLE:     return "UNREACHABLE";
    case MIB_IF_OPER_STATUS_DISCONNECTED:    return "DISCONNECTED";
    case MIB_IF_OPER_STATUS_CONNECTING:      return "CONNECTING";
    case MIB_IF_OPER_STATUS_CONNECTED:       return "CONNECTED";
    case MIB_IF_OPER_STATUS_OPERATIONAL:     return "OPERATIONAL";
    default:                                 return "UNKNOWN";
    }
}

static const char *
LinkStateStr(int st)
{
    switch (st) {
    case LINK_UP:         return "UP";
    case LINK_CONNECTING: return "CONNECTING";
    case LINK_DOWN:       return "DOWN";
    default:              return "UNKNOWN";
    }
}

static const char *
IpScopeStr(int sc)
{
    switch (sc) {
    case IP_SCOPE_APIPA:       return "APIPA_LINK_LOCAL";
    case IP_SCOPE_RFC1918_10:  return "RFC1918_10";
    case IP_SCOPE_RFC1918_172: return "RFC1918_172_16";
    case IP_SCOPE_RFC1918_192: return "RFC1918_192_168";
    case IP_SCOPE_CGNAT_100:   return "CGNAT_100_64";
    case IP_SCOPE_LOOPBACK:    return "LOOPBACK";
    case IP_SCOPE_PUBLIC:      return "PUBLIC_ROUTABLE";
    default:                   return "NONE";
    }
}

static const char *
LeaseStateStr(int st)
{
    switch (st) {
    case LEASE_STATIC:           return "STATIC";
    case LEASE_ACTIVE:           return "ACTIVE";
    case LEASE_ACTIVE_NO_EXPIRY: return "ACTIVE_NO_EXPIRY";
    case LEASE_APIPA_FALLBACK:   return "APIPA_FALLBACK";
    case LEASE_UNLEASED:         return "UNLEASED";
    case LEASE_EXPIRED:          return "EXPIRED";
    default:                     return "UNKNOWN";
    }
}

static const char *
RenewOutcomeStr(int o)
{
    switch (o) {
    case RENEW_NOT_REQUESTED:         return "NOT_REQUESTED";
    case RENEW_OK:                    return "OK";
    case RENEW_REFUSED_OS:            return "REFUSED_UNSUPPORTED_OS";
    case RENEW_REFUSED_SAFE_MODE:     return "REFUSED_SAFE_MODE";
    case RENEW_REFUSED_API:           return "REFUSED_API_UNAVAILABLE";
    case RENEW_REFUSED_NO_TARGET:     return "REFUSED_NO_TARGET_ADAPTER";
    case RENEW_REFUSED_AMBIGUOUS:     return "REFUSED_AMBIGUOUS_ADAPTER";
    case RENEW_REFUSED_UNBOUND:       return "REFUSED_TCPIP_UNBOUND";
    case RENEW_REFUSED_NOT_MATCHED:   return "REFUSED_INTERFACE_NOT_MATCHED";
    case RENEW_REFUSED_STATIC:        return "REFUSED_STATIC_IP";
    case RENEW_REFUSED_DHCP_DISABLED: return "REFUSED_DHCP_SERVICE_DISABLED";
    case RENEW_REFUSED_LINK_DOWN:     return "REFUSED_LINK_DOWN";
    case RENEW_FAILED_RELEASE:        return "FAILED_RELEASE";
    case RENEW_FAILED_RENEW:          return "FAILED_RENEW";
    case RENEW_REFUSED_STORAGE_GUARD: return "REFUSED_STORAGE_GUARD";
    default:                          return "UNKNOWN";
    }
}

static const char *
SafeBootStr(DWORD mode)
{
    if (mode == 1u) return "SAFE_MINIMAL";
    if (mode == 2u) return "SAFE_NETWORK";
    return "NORMAL";
}

/* ------------------------------------------------------------------------- */
/* Command-line parsing (zero CRT, handles quoted NT paths)                  */
/* ------------------------------------------------------------------------- */

static const char *
SkipSpaces(const char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static const char *
NextToken(const char *p, char *out, DWORD cap, int *truncated)
{
    DWORD len = 0u;
    int in_quotes = 0;

    *truncated = 0;
    p = SkipSpaces(p);
    if (*p == '\0') {
        if (cap > 0u) {
            out[0] = '\0';
        }
        return p;
    }

    while (*p != '\0') {
        if (*p == '"') {
            in_quotes = !in_quotes;
            p++;
            continue;
        }
        if (!in_quotes && (*p == ' ' || *p == '\t')) {
            break;
        }
        if (len + 1u < cap) {
            out[len++] = *p;
        } else {
            *truncated = 1;
        }
        p++;
    }
    if (cap > 0u) {
        out[len] = '\0';
    }
    return p;
}

static void
ParseCommandLine(AppConfig *cfg, const char *cmdline)
{
    const char *p = cmdline;
    char tok[GXPNET_MAX_PATH + 32u];
    int truncated = 0;

    ZeroBytes(cfg, (DWORD)sizeof(*cfg));
    cfg->target_sel = TARGET_AUTO;
    cfg->renew_mode = RENEW_MODE_NONE;

    if (!p) {
        return;
    }

    /* Skip executable name (argv[0]). */
    p = NextToken(p, tok, (DWORD)sizeof(tok), &truncated);

    while (*(p = SkipSpaces(p)) != '\0') {
        const char *arg;
        p = NextToken(p, tok, (DWORD)sizeof(tok), &truncated);
        if (truncated) {
            cfg->bad_args = 1;
            return;
        }
        if (tok[0] != '/' && tok[0] != '-') {
            cfg->bad_args = 1;
            return;
        }
        arg = tok + 1;
        if (arg[0] == '-') {
            arg++; /* Allow --flag GNU style as well. */
        }

        if (StrEqIgnoreCaseA(arg, "?") || StrEqIgnoreCaseA(arg, "h") ||
            StrEqIgnoreCaseA(arg, "help")) {
            cfg->show_help = 1;
            return;
        }
        if (StrEqIgnoreCaseA(arg, "probe")) {
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "renew")) {
            if (cfg->renew_mode == RENEW_MODE_RELEASE_RENEW) {
                cfg->bad_args = 1;
                return;
            }
            cfg->renew_mode = RENEW_MODE_RENEW;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "release-renew")) {
            if (cfg->renew_mode == RENEW_MODE_RENEW) {
                cfg->bad_args = 1;
                return;
            }
            cfg->renew_mode = RENEW_MODE_RELEASE_RENEW;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "force-link")) {
            cfg->force_link = 1;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "quiet")) {
            cfg->quiet = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "target:") ||
            StrStartsWithIgnoreCaseA(arg, "target=")) {
            const char *val = arg + 7;
            if (StrEqIgnoreCaseA(val, "auto")) {
                cfg->target_sel = TARGET_AUTO;
            } else if (StrEqIgnoreCaseA(val, "pcnet")) {
                cfg->target_sel = TARGET_PCNET;
            } else if (StrEqIgnoreCaseA(val, "e1000")) {
                cfg->target_sel = TARGET_E1000;
            } else {
                cfg->bad_args = 1;
                return;
            }
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "out:") ||
            StrStartsWithIgnoreCaseA(arg, "out=")) {
            const char *val = arg + 4;
            if (val[0] == '\0' || !CopyStrSafe(cfg->out_path, GXPNET_MAX_PATH, val)) {
                cfg->bad_args = 1;
                return;
            }
            cfg->has_out_path = 1;
            continue;
        }
        cfg->bad_args = 1;
        return;
    }

    if (cfg->force_link && cfg->renew_mode == RENEW_MODE_NONE) {
        cfg->bad_args = 1;
    }
}

/* ------------------------------------------------------------------------- */
/* OS, Safe Mode, and inbox file detection                                   */
/* ------------------------------------------------------------------------- */

static void
DetectOsAndEnv(NetSnapshot *s)
{
    OSVERSIONINFOA osvi;
    HKEY hSafe = NULL;
    DWORD opt = 0u;

    ZeroBytes(&osvi, (DWORD)sizeof(osvi));
    osvi.dwOSVersionInfoSize = (DWORD)sizeof(osvi);
#ifndef GXPNET_HOST_E2E
    {
        GXP_OS_INFO os;
        gxp_os_query(&os);
        s->os_platform = os.platform;
        s->os_major = os.major;
        s->os_minor = os.minor;
        s->os_build = os.build;
        s->is_wow64 = (int)os.is_wow64;
        (void)GetVersionExA(&osvi);
        if (os.kind == GXP_OS_KIND_WIN2K_X86) {
            s->is_nt5 = 1;
            s->is_win2k = 1;
            s->os_edition = (os.sp_major >= 4u) ? "WIN2000_SP4" : "WIN2000_OTHER";
        } else if (os.kind == GXP_OS_KIND_WINXP_X86) {
            s->is_nt5 = 1;
            s->is_winxp = 1;
            s->os_edition = (os.sp_major >= 3u) ? "WINXP_SP3" : "WINXP_OTHER";
        } else if (os.kind == GXP_OS_KIND_WINXP_X64 && os.build == 3790u) {
            s->is_nt5 = 1;
            s->is_xp64 = 1;
            s->os_edition = (os.sp_major >= 2u) ? "WINXP_X64_SP2" : "WINXP_X64_OTHER";
        } else if (os.is_server2003) {
            s->os_edition = "SERVER2003_UNSUPPORTED";
        } else if (s->os_platform == VER_PLATFORM_WIN32_WINDOWS) {
            s->os_edition = "WIN9X_UNSUPPORTED";
        } else {
            s->os_edition = "OTHER_UNSUPPORTED";
        }
    }
#else
    if (GetVersionExA(&osvi)) {
        s->os_platform = osvi.dwPlatformId;
        s->os_major = osvi.dwMajorVersion;
        s->os_minor = osvi.dwMinorVersion;
        s->os_build = osvi.dwBuildNumber & 0xFFFFu;
    }

    if (s->os_platform == VER_PLATFORM_WIN32_NT && s->os_major == 5u) {
        if (s->os_minor == 0u) {
            s->is_nt5 = 1;
            s->is_win2k = 1;
            if (StrStartsWithIgnoreCaseA(osvi.szCSDVersion, "Service Pack 4")) {
                s->os_edition = "WIN2000_SP4";
            } else {
                s->os_edition = "WIN2000_OTHER";
            }
        } else if (s->os_minor == 1u) {
            s->is_nt5 = 1;
            s->is_winxp = 1;
            if (StrStartsWithIgnoreCaseA(osvi.szCSDVersion, "Service Pack 3")) {
                s->os_edition = "WINXP_SP3";
            } else {
                s->os_edition = "WINXP_OTHER";
            }
        } else if (s->os_minor == 2u) {
            s->os_edition = "WIN_NT52";
        } else {
            s->os_edition = "WIN_NT5_OTHER";
        }
    } else if (s->os_platform == VER_PLATFORM_WIN32_WINDOWS) {
        s->os_edition = "WIN9X_UNSUPPORTED";
    } else {
        s->os_edition = "OTHER_UNSUPPORTED";
    }
#endif

    /* Check NT SafeBoot OptionValue without importing USER32.dll. */
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "SYSTEM\\CurrentControlSet\\Control\\SafeBoot\\Option",
                      0u, KEY_READ, &hSafe) == ERROR_SUCCESS) {
        if (RegReadDword(hSafe, "OptionValue", &opt)) {
            s->safe_boot_mode = opt;
        }
        RegCloseKey(hSafe);
    }

    /* Check inbox file presence on disk (paths are never emitted). */
    g_win_dir[0] = '\0';
    g_sys_dir[0] = '\0';
    if (GetWindowsDirectoryA(g_win_dir, (UINT)sizeof(g_win_dir)) > 0u) {
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_win_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\inf\\netamd.inf")) {
            s->file_netamd_inf = FileExistsA(g_file_path);
        }
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_win_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\inf\\netamd2.inf")) {
            s->file_netamd2_inf = FileExistsA(g_file_path);
        }
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_win_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\Driver Cache\\i386\\driver.cab")) {
            s->file_driver_cab = FileExistsA(g_file_path);
        }
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_win_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\inf\\nete1000.inf")) {
            s->file_nete1000_inf = FileExistsA(g_file_path);
        }
    }
    if (GetSystemDirectoryA(g_sys_dir, (UINT)sizeof(g_sys_dir)) > 0u) {
#ifndef GXPNET_HOST_E2E
        GXP_WOW64_FS_REDIR redir;
        (void)gxp_wow64_fs_disable(&redir, s->is_wow64);
#endif
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_sys_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\drivers\\pcntn5m.sys")) {
            s->file_pcntn5m_sys = FileExistsA(g_file_path);
        }
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_sys_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\drivers\\pcntpci5.sys")) {
            s->file_pcntpci5_sys = FileExistsA(g_file_path);
        }
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_sys_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\drivers\\tcpip.sys")) {
            s->file_tcpip_sys = FileExistsA(g_file_path);
        }
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_sys_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\drivers\\ndis.sys")) {
            s->file_ndis_sys = FileExistsA(g_file_path);
        }
        if (CopyStrSafe(g_file_path, (DWORD)sizeof(g_file_path), g_sys_dir) &&
            AppendStrSafe(g_file_path, (DWORD)sizeof(g_file_path), "\\dhcpcsvc.dll")) {
            s->file_dhcpcsvc_dll = FileExistsA(g_file_path);
        }
#ifndef GXPNET_HOST_E2E
        gxp_wow64_fs_revert(&redir);
#endif
    }

    s->tcpip_svc_start = RegReadServiceStart("Tcpip");
    s->dhcp_svc_start = RegReadServiceStart("Dhcp");
}

/* ------------------------------------------------------------------------- */
/* PCI NIC & class/binding discovery (read-only NT5 registry + CfgMgr32)     */
/* ------------------------------------------------------------------------- */

static int
ClassifyInfName(const char *raw)
{
    const char *base = BaseNameA(raw);
    if (!base || base[0] == '\0') {
        return INF_NONE;
    }
    if (StrEqIgnoreCaseA(base, "netamd2.inf")) {
        return INF_NETAMD2;
    }
    if (StrEqIgnoreCaseA(base, "netamd.inf")) {
        return INF_NETAMD;
    }
    if (StrEqIgnoreCaseA(base, "nete1000.inf")) {
        return INF_NETE1000;
    }
    if (StrEqIgnoreCaseA(base, "gxpnet.inf")) {
        return INF_GXPNET;
    }
    return INF_OTHER;
}

static int
ClassifyDriverMatch(const char *svc, const char *ndi_svc,
                    const char *svc_img, int inf_match)
{
    int is_pcnet_svc = StrEqIgnoreCaseA(svc, "PCnet") ||
                       StrEqIgnoreCaseA(svc, "PCNet5") ||
                       StrEqIgnoreCaseA(ndi_svc, "PCNet5") ||
                       StrEqIgnoreCaseA(ndi_svc, "PCnet");

    if (StrContainsIgnoreCaseA(svc_img, "gxpnet.sys") ||
        StrEqIgnoreCaseA(svc, "gxpnet") ||
        StrEqIgnoreCaseA(ndi_svc, "gxpnet") ||
        inf_match == INF_GXPNET) {
        return DRV_GXPNET;
    }
    if (StrContainsIgnoreCaseA(svc_img, "pcntn5m.sys") ||
        StrEqIgnoreCaseA(svc, "pcntn5m") ||
        (is_pcnet_svc && inf_match == INF_NETAMD)) {
        return DRV_INBOX_PCNET_PCNTN5M;
    }
    if (StrContainsIgnoreCaseA(svc_img, "pcntpci5.sys") ||
        StrEqIgnoreCaseA(svc, "pcntpci5") ||
        (is_pcnet_svc && inf_match == INF_NETAMD2)) {
        return DRV_INBOX_PCNET_PCNTPCI5;
    }
    if (is_pcnet_svc || StrContainsIgnoreCaseA(svc, "pcnt") ||
        inf_match == INF_NETAMD || inf_match == INF_NETAMD2) {
        return DRV_ALT_PCNET;
    }
    if (StrEqIgnoreCaseA(svc, "E1000") || StrEqIgnoreCaseA(svc, "E1000325") ||
        StrEqIgnoreCaseA(svc, "E1KExpress") || StrContainsIgnoreCaseA(svc, "e1000") ||
        inf_match == INF_NETE1000) {
        return DRV_OOB_INTEL_E1000;
    }
    if (svc[0] != '\0' || ndi_svc[0] != '\0') {
        return DRV_OTHER;
    }
    return DRV_UNBOUND;
}

static void
InspectClassAndTcpipKeys(NicCandidate *cand, const char *drv_rel, const char *svc)
{
    HKEY hCls = NULL;
    HKEY hNdi = NULL;
    HKEY hSvc = NULL;
    HKEY hIf = NULL;
    DWORD dhcp_dw = 0u;

    g_val_inf[0] = '\0';
    g_val_ndi_svc[0] = '\0';
    g_val_svc_img[0] = '\0';

    if (drv_rel && drv_rel[0] != '\0') {
        if (CopyStrSafe(g_reg_path, (DWORD)sizeof(g_reg_path),
                        "SYSTEM\\CurrentControlSet\\Control\\Class\\") &&
            AppendStrSafe(g_reg_path, (DWORD)sizeof(g_reg_path), drv_rel) &&
            RegOpenKeyExA(HKEY_LOCAL_MACHINE, g_reg_path, 0u, KEY_READ, &hCls) == ERROR_SUCCESS) {
            if (RegReadSz(hCls, "NetCfgInstanceId", cand->guid, (DWORD)sizeof(cand->guid)) &&
                cand->guid[0] == '{') {
                cand->has_guid = 1;
            }
            (void)RegReadSz(hCls, "InfPath", g_val_inf, (DWORD)sizeof(g_val_inf));
            if (RegOpenKeyExA(hCls, "Ndi", 0u, KEY_READ, &hNdi) == ERROR_SUCCESS) {
                (void)RegReadSz(hNdi, "Service", g_val_ndi_svc, (DWORD)sizeof(g_val_ndi_svc));
                RegCloseKey(hNdi);
            }
            RegCloseKey(hCls);
        }
    }

    if (svc && svc[0] != '\0') {
        if (CopyStrSafe(g_reg_path, (DWORD)sizeof(g_reg_path),
                        "SYSTEM\\CurrentControlSet\\Services\\") &&
            AppendStrSafe(g_reg_path, (DWORD)sizeof(g_reg_path), svc) &&
            RegOpenKeyExA(HKEY_LOCAL_MACHINE, g_reg_path, 0u, KEY_READ, &hSvc) == ERROR_SUCCESS) {
            (void)RegReadSz(hSvc, "ImagePath", g_val_svc_img, (DWORD)sizeof(g_val_svc_img));
            RegCloseKey(hSvc);
        }
    }

    cand->inf_match = ClassifyInfName(g_val_inf);
    cand->driver_match = ClassifyDriverMatch(svc, g_val_ndi_svc, g_val_svc_img, cand->inf_match);

    if (cand->has_guid) {
        cand->tcpip_bind = CheckTcpipBoundForGuid(cand->guid);
        if (CopyStrSafe(g_reg_path, (DWORD)sizeof(g_reg_path),
                        "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\") &&
            AppendStrSafe(g_reg_path, (DWORD)sizeof(g_reg_path), cand->guid) &&
            RegOpenKeyExA(HKEY_LOCAL_MACHINE, g_reg_path, 0u, KEY_READ, &hIf) == ERROR_SUCCESS) {
            if (RegReadDword(hIf, "EnableDHCP", &dhcp_dw)) {
                cand->reg_dhcp_known = 1;
                cand->reg_dhcp_enabled = (dhcp_dw != 0u) ? 1 : 0;
            }
            RegCloseKey(hIf);
        }
    } else {
        cand->tcpip_bind = BIND_UNBOUND;
    }
}

static void
DiscoverPciNics(NetSnapshot *s)
{
    HKEY hPci = NULL;
    DWORD dev_idx = 0u;

    g_dev_count = 0u;
    ZeroBytes(g_devs, (DWORD)sizeof(g_devs));

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "SYSTEM\\CurrentControlSet\\Enum\\PCI",
                      0u, KEY_READ, &hPci) != ERROR_SUCCESS) {
        return;
    }

    for (;;) {
        DWORD dev_len = (DWORD)sizeof(g_dev_key);
        LONG rc = RegEnumKeyExA(hPci, dev_idx++, g_dev_key, &dev_len,
                                NULL, NULL, NULL, NULL);
        HKEY hDev = NULL;
        DWORD inst_idx = 0u;
        int base_kind = ADAPTER_NONE;
        int is_apple_pci = 0;

        if (rc == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (rc != ERROR_SUCCESS) {
            break;
        }
        if (dev_len >= (DWORD)sizeof(g_dev_key)) {
            continue;
        }
        g_dev_key[dev_len] = '\0';

        if (StrStartsWithIgnoreCaseA(g_dev_key, "VEN_106B&")) {
            is_apple_pci = 1;
        } else if (StrStartsWithIgnoreCaseA(g_dev_key, "VEN_1022&DEV_2000")) {
            base_kind = ADAPTER_PCNET;
        } else if (StrStartsWithIgnoreCaseA(g_dev_key, "VEN_8086&DEV_100E")) {
            base_kind = ADAPTER_E1000;
        }

        if (RegOpenKeyExA(hPci, g_dev_key, 0u, KEY_READ, &hDev) != ERROR_SUCCESS) {
            continue;
        }

        for (;;) {
            DWORD inst_len = (DWORD)sizeof(g_inst_key);
            LONG irc = RegEnumKeyExA(hDev, inst_idx++, g_inst_key, &inst_len,
                                     NULL, NULL, NULL, NULL);
            HKEY hInst = NULL;
            int kind = base_kind;
            DWORD hwid_len = 0u;
            DWORD comp_len = 0u;
            DWORD dn_st = 0u;
            DWORD dn_pr = 0u;
            DWORD cr = 0xFFFFFFFFu;
            NicCandidate cand;

            if (irc == ERROR_NO_MORE_ITEMS) {
                break;
            }
            if (irc != ERROR_SUCCESS) {
                break;
            }
            if (inst_len >= (DWORD)sizeof(g_inst_key)) {
                continue;
            }
            g_inst_key[inst_len] = '\0';

            if (!CopyStrSafe(g_full_inst, (DWORD)sizeof(g_full_inst), "PCI\\") ||
                !AppendStrSafe(g_full_inst, (DWORD)sizeof(g_full_inst), g_dev_key) ||
                !AppendStrSafe(g_full_inst, (DWORD)sizeof(g_full_inst), "\\") ||
                !AppendStrSafe(g_full_inst, (DWORD)sizeof(g_full_inst), g_inst_key)) {
                continue;
            }

            if (is_apple_pci) {
                if (s->cfgmgr_available) {
                    cr = QueryLiveDevNode(g_full_inst, &dn_st, &dn_pr);
                    if (cr == GXP_CR_SUCCESS) {
                        s->apple_pci_count++;
                    }
                } else {
                    s->apple_pci_count++;
                }
                continue;
            }

            if (RegOpenKeyExA(hDev, g_inst_key, 0u, KEY_READ, &hInst) != ERROR_SUCCESS) {
                continue;
            }

            g_val_cls[0] = '\0';
            g_val_guid[0] = '\0';
            g_val_svc[0] = '\0';
            g_val_drv[0] = '\0';

            (void)RegReadSz(hInst, "Class", g_val_cls, (DWORD)sizeof(g_val_cls));
            (void)RegReadSz(hInst, "ClassGUID", g_val_guid, (DWORD)sizeof(g_val_guid));
            (void)RegReadMultiSz(hInst, "HardwareID", g_val_hwid,
                                 (DWORD)sizeof(g_val_hwid), &hwid_len);
            (void)RegReadMultiSz(hInst, "CompatibleIDs", g_val_comp,
                                 (DWORD)sizeof(g_val_comp), &comp_len);

            if (kind == ADAPTER_NONE) {
                if (StrEqIgnoreCaseA(g_val_cls, "Net") ||
                    StrEqIgnoreCaseA(g_val_guid, GXP_NET_CLASS_GUID) ||
                    MultiSzContainsIgnoreCaseA(g_val_comp, comp_len, "PCI\\CC_0200")) {
                    kind = ADAPTER_OTHER_ETH;
                }
            }

            if (kind == ADAPTER_NONE) {
                RegCloseKey(hInst);
                continue;
            }

            ZeroBytes(&cand, (DWORD)sizeof(cand));
            cand.used = 1;
            cand.kind = kind;

            if (kind == ADAPTER_PCNET) {
                if (StrContainsIgnoreCaseA(g_dev_key, "SUBSYS_20001022") ||
                    MultiSzContainsIgnoreCaseA(g_val_hwid, hwid_len, "SUBSYS_20001022")) {
                    cand.subsys_match = SUBSYS_EXACT_PCNET;
                } else {
                    cand.subsys_match = SUBSYS_GENERIC;
                }
                if (StrContainsIgnoreCaseA(g_dev_key, "REV_02") ||
                    MultiSzContainsIgnoreCaseA(g_val_hwid, hwid_len, "REV_02")) {
                    cand.rev_match = REV_EXACT_02;
                } else {
                    cand.rev_match = REV_OTHER;
                }
            } else if (kind == ADAPTER_E1000) {
                if (StrContainsIgnoreCaseA(g_dev_key, "SUBSYS_001E8086") ||
                    MultiSzContainsIgnoreCaseA(g_val_hwid, hwid_len, "SUBSYS_001E8086")) {
                    cand.subsys_match = SUBSYS_EXACT_E1000;
                } else {
                    cand.subsys_match = SUBSYS_GENERIC;
                }
                if (StrContainsIgnoreCaseA(g_dev_key, "REV_03") ||
                    MultiSzContainsIgnoreCaseA(g_val_hwid, hwid_len, "REV_03")) {
                    cand.rev_match = REV_EXACT_03;
                } else {
                    cand.rev_match = REV_OTHER;
                }
            }

            (void)RegReadSz(hInst, "Service", g_val_svc, (DWORD)sizeof(g_val_svc));
            (void)RegReadSz(hInst, "Driver", g_val_drv, (DWORD)sizeof(g_val_drv));
            (void)RegReadDword(hInst, "ConfigFlags", &cand.cfg_flags);
            RegCloseKey(hInst);

            if (s->cfgmgr_available) {
                cr = QueryLiveDevNode(g_full_inst, &dn_st, &dn_pr);
                if (cr == GXP_CR_SUCCESS) {
                    cand.is_live = 1;
                    cand.dn_status = dn_st;
                    cand.dn_problem = dn_pr;
                    if ((dn_st & GXP_DN_HAS_PROBLEM) != 0u || dn_pr != 0u) {
                        cand.pnp_state = PNP_LIVE_PROBLEM;
                    } else if ((dn_st & GXP_DN_STARTED) != 0u) {
                        cand.pnp_state = PNP_LIVE_STARTED;
                    } else {
                        cand.pnp_state = PNP_LIVE_STOPPED;
                    }
                } else if (cr == GXP_CR_NO_SUCH_DEVNODE) {
                    cand.is_live = 0;
                    cand.pnp_state = PNP_STALE_ONLY;
                } else {
                    cand.is_live = 0;
                    cand.pnp_state = PNP_STALE_ONLY;
                }
            } else {
                /* Fallback if cfgmgr32.dll is unavailable: infer from ConfigFlags. */
                cand.is_live = 1;
                if ((cand.cfg_flags & GXP_CFGFLAG_FAILEDINSTALL) != 0u) {
                    cand.pnp_state = PNP_LIVE_PROBLEM;
                    cand.dn_problem = 28u;
                } else if ((cand.cfg_flags & GXP_CFGFLAG_DISABLED) != 0u) {
                    cand.pnp_state = PNP_LIVE_PROBLEM;
                    cand.dn_problem = 22u;
                } else if (g_val_svc[0] != '\0') {
                    cand.pnp_state = PNP_LIVE_STARTED;
                } else {
                    cand.pnp_state = PNP_LIVE_PROBLEM;
                    cand.dn_problem = 28u;
                }
            }

            InspectClassAndTcpipKeys(&cand, g_val_drv, g_val_svc);

            if (cand.is_live) {
                if (kind == ADAPTER_PCNET) {
                    s->live_pcnet_count++;
                } else if (kind == ADAPTER_E1000) {
                    s->live_e1000_count++;
                } else {
                    s->live_other_eth_count++;
                }
            } else {
                s->stale_nic_count++;
            }

            if (g_dev_count < GXPNET_MAX_DEVS) {
                CopyBytes(&g_devs[g_dev_count], &cand, (DWORD)sizeof(cand));
                g_dev_count++;
            }
        }
        RegCloseKey(hDev);
    }

    RegCloseKey(hPci);
}

static int
CandidateScore(const NicCandidate *c, int target_sel)
{
    int score = 0;

    if (!c->used || !c->is_live) {
        return -1;
    }
    if (target_sel == TARGET_PCNET && c->kind != ADAPTER_PCNET) {
        return -1;
    }
    if (target_sel == TARGET_E1000 && c->kind != ADAPTER_E1000) {
        return -1;
    }

    if (c->kind == ADAPTER_PCNET) {
        score += 300;
    } else if (c->kind == ADAPTER_E1000) {
        score += 200;
    } else {
        score += 50;
    }

    if (c->pnp_state == PNP_LIVE_STARTED) {
        score += 100;
    } else if (c->pnp_state == PNP_LIVE_PROBLEM) {
        score += 20;
    }
    if (c->tcpip_bind == BIND_BOUND) {
        score += 40;
    }
    return score;
}

static void
SelectTargetAdapter(NetSnapshot *s, const AppConfig *cfg)
{
    DWORD i;
    int best_score = -1;
    DWORD best_idx = 0u;
    DWORD same_kind_live = 0u;

    s->has_target = 0;
    s->ambiguous_target = 0;
    ZeroBytes(&s->target, (DWORD)sizeof(s->target));

    for (i = 0u; i < g_dev_count; i++) {
        int sc = CandidateScore(&g_devs[i], cfg->target_sel);
        if (sc > best_score) {
            best_score = sc;
            best_idx = i;
        }
    }

    if (best_score < 0) {
        return;
    }

    s->has_target = 1;
    CopyBytes(&s->target, &g_devs[best_idx], (DWORD)sizeof(s->target));

    /* Flag ambiguity if multiple live AuroraCsm candidates match the target scope. */
    for (i = 0u; i < g_dev_count; i++) {
        if (!g_devs[i].used || !g_devs[i].is_live) {
            continue;
        }
        if (cfg->target_sel == TARGET_PCNET && g_devs[i].kind == ADAPTER_PCNET) {
            same_kind_live++;
        } else if (cfg->target_sel == TARGET_E1000 && g_devs[i].kind == ADAPTER_E1000) {
            same_kind_live++;
        } else if (cfg->target_sel == TARGET_AUTO &&
                   (g_devs[i].kind == ADAPTER_PCNET || g_devs[i].kind == ADAPTER_E1000)) {
            if (g_devs[i].kind == s->target.kind &&
                g_devs[i].pnp_state == s->target.pnp_state) {
                same_kind_live++;
            }
        }
    }
    if (same_kind_live > 1u) {
        s->ambiguous_target = 1;
    }
}

/* ------------------------------------------------------------------------- */
/* Live IP Helper / NDIS query for the matched adapter                       */
/* ------------------------------------------------------------------------- */

static void
ResetIpState(NetSnapshot *s)
{
    s->if_matched = 0;
    s->if_index = 0u;
    s->if_type = 0u;
    s->mac_class = MAC_UNAVAILABLE;
    s->admin_status = 0u;
    s->oper_status = 0u;
    s->link_state = LINK_UNKNOWN;
    s->link_speed_mbps = 0u;
    s->mtu = 0u;
    s->rx_pkts = 0u;
    s->tx_pkts = 0u;
    s->rx_err = 0u;
    s->tx_err = 0u;
    s->dhcp_enabled = 0;
    s->ipv4_scope = IP_SCOPE_NONE;
    s->ipv4_prefix_len = 0u;
    s->ipv4_configured = 0;
    s->gateway_present = 0;
    s->gateway_scope = IP_SCOPE_NONE;
    s->dhcp_server_present = 0;
    s->dhcp_lease_state = LEASE_UNKNOWN;
    s->dhcp_lease_dur_sec = 0u;
    s->dns_present = 0;
    s->dns_count = 0u;
    s->autoconfig_enabled = 0;
    s->autoconfig_active = 0;
}

static void
QueryTargetIpState(NetSnapshot *s)
{
    ULONG sz = 0u;
    ULONG rc;
    PIP_ADAPTER_INFO buf = (PIP_ADAPTER_INFO)0;
    PIP_ADAPTER_INFO cur;
    DWORD tries;

    ResetIpState(s);
    s->total_ip_adapters = 0u;

    if (!s->iphlp_available) {
        return;
    }

    for (tries = 0u; tries < 3u; tries++) {
        if (sz == 0u) {
            sz = 4096u;
        }
        if (sz > GXPNET_MAX_HEAP_BUF) {
            return;
        }
        buf = (PIP_ADAPTER_INFO)AllocMem(sz);
        if (!buf) {
            return;
        }
        rc = CallGetAdaptersInfo(buf, &sz);
        if (rc == ERROR_SUCCESS) {
            break;
        }
        FreeMem(buf);
        buf = (PIP_ADAPTER_INFO)0;
        if (rc != ERROR_BUFFER_OVERFLOW) {
            return;
        }
    }

    if (!buf) {
        return;
    }

    for (cur = buf; cur != (PIP_ADAPTER_INFO)0; cur = cur->Next) {
        s->total_ip_adapters++;
        if (!s->has_target || !s->target.has_guid || s->if_matched) {
            continue;
        }
        if (!StrEqIgnoreCaseA(cur->AdapterName, s->target.guid)) {
            continue;
        }

        s->if_matched = 1;
        s->if_index = cur->Index;
        s->if_type = cur->Type;
        s->dhcp_enabled = (cur->DhcpEnabled != 0u) ? 1 : 0;
        s->mac_class = ClassifyMac(cur->Address, cur->AddressLength);

        /* Inspect IPv4 list without retaining or emitting raw addresses. */
        {
            const IP_ADDR_STRING *as = &cur->IpAddressList;
            DWORD best_ip = 0u;
            DWORD best_mask = 0u;
            int best_scope = IP_SCOPE_NONE;

            while (as != (const IP_ADDR_STRING *)0) {
                DWORD ip = 0u;
                DWORD mask = 0u;
                if (ParseIpv4A(as->IpAddress.String, &ip) && ip != 0u) {
                    int sc = ClassifyIpv4Scope(ip);
                    (void)ParseIpv4A(as->IpMask.String, &mask);
                    if (best_scope == IP_SCOPE_NONE ||
                        (best_scope == IP_SCOPE_APIPA && sc != IP_SCOPE_APIPA)) {
                        best_ip = ip;
                        best_mask = mask;
                        best_scope = sc;
                    }
                }
                as = as->Next;
            }
            if (best_ip != 0u) {
                s->ipv4_scope = best_scope;
                s->ipv4_prefix_len = MaskToPrefixLen(best_mask);
                s->ipv4_configured = (best_scope != IP_SCOPE_NONE &&
                                      best_scope != IP_SCOPE_APIPA &&
                                      best_scope != IP_SCOPE_LOOPBACK) ? 1 : 0;
            }
        }

        /* Inspect default gateway presence and scope only. */
        {
            const IP_ADDR_STRING *gw = &cur->GatewayList;
            while (gw != (const IP_ADDR_STRING *)0) {
                DWORD ip = 0u;
                if (ParseIpv4A(gw->IpAddress.String, &ip) &&
                    ip != 0u && ip != 0xFFFFFFFFu) {
                    s->gateway_present = 1;
                    s->gateway_scope = ClassifyIpv4Scope(ip);
                    break;
                }
                gw = gw->Next;
            }
        }

        /* Inspect DHCP server presence and relative lease duration. */
        {
            DWORD srv_ip = 0u;
            if (ParseIpv4A(cur->DhcpServer.IpAddress.String, &srv_ip) &&
                srv_ip != 0u && srv_ip != 0xFFFFFFFFu) {
                s->dhcp_server_present = 1;
            }
        }

        if (!s->dhcp_enabled) {
            s->dhcp_lease_state = LEASE_STATIC;
        } else {
            if (cur->LeaseObtained > 0 && cur->LeaseExpires > cur->LeaseObtained) {
                s->dhcp_lease_dur_sec = (DWORD)(cur->LeaseExpires - cur->LeaseObtained);
            }
            if (s->ipv4_scope == IP_SCOPE_APIPA) {
                s->dhcp_lease_state = LEASE_APIPA_FALLBACK;
            } else if (s->ipv4_scope == IP_SCOPE_NONE) {
                s->dhcp_lease_state = LEASE_UNLEASED;
            } else if (s->dhcp_server_present && s->dhcp_lease_dur_sec > 0u) {
                s->dhcp_lease_state = LEASE_ACTIVE;
            } else if (s->ipv4_configured) {
                s->dhcp_lease_state = LEASE_ACTIVE_NO_EXPIRY;
            } else {
                s->dhcp_lease_state = LEASE_UNKNOWN;
            }
        }
    }

    FreeMem(buf);

    if (!s->if_matched) {
        return;
    }

    /* Query MIB_IFROW for link status, speed, MTU, and packet counters. */
    {
        ZeroBytes(&g_if_row, (DWORD)sizeof(g_if_row));
        g_if_row.dwIndex = s->if_index;
        if (CallGetIfEntry(&g_if_row) == NO_ERROR) {
            s->admin_status = g_if_row.dwAdminStatus;
            s->oper_status = g_if_row.dwOperStatus;
            s->mtu = g_if_row.dwMtu;
            s->link_speed_mbps = g_if_row.dwSpeed / 1000000u;
            s->rx_pkts = g_if_row.dwInUcastPkts + g_if_row.dwInNUcastPkts;
            s->tx_pkts = g_if_row.dwOutUcastPkts + g_if_row.dwOutNUcastPkts;
            s->rx_err = g_if_row.dwInErrors + g_if_row.dwInDiscards;
            s->tx_err = g_if_row.dwOutErrors + g_if_row.dwOutDiscards;

            if (g_if_row.dwOperStatus == MIB_IF_OPER_STATUS_OPERATIONAL ||
                g_if_row.dwOperStatus == MIB_IF_OPER_STATUS_CONNECTED) {
                s->link_state = LINK_UP;
            } else if (g_if_row.dwOperStatus == MIB_IF_OPER_STATUS_CONNECTING) {
                s->link_state = LINK_CONNECTING;
            } else if (g_if_row.dwOperStatus == MIB_IF_OPER_STATUS_DISCONNECTED ||
                       g_if_row.dwOperStatus == MIB_IF_OPER_STATUS_UNREACHABLE ||
                       g_if_row.dwOperStatus == MIB_IF_OPER_STATUS_NON_OPERATIONAL) {
                s->link_state = LINK_DOWN;
            }
        }
    }

    /* Query per-adapter DNS server count and autoconfig flags (Win2000+). */
    {
        ULONG psz = 0u;
        DWORD prc;
        PIP_PER_ADAPTER_INFO pinfo = (PIP_PER_ADAPTER_INFO)0;
        for (tries = 0u; tries < 3u; tries++) {
            if (psz == 0u) {
                psz = 1024u;
            }
            if (psz > GXPNET_MAX_HEAP_BUF) {
                break;
            }
            pinfo = (PIP_PER_ADAPTER_INFO)AllocMem(psz);
            if (!pinfo) {
                break;
            }
            prc = CallGetPerAdapterInfo(s->if_index, pinfo, &psz);
            if (prc == ERROR_SUCCESS) {
                const IP_ADDR_STRING *dns = &pinfo->DnsServerList;
                s->autoconfig_enabled = (pinfo->AutoconfigEnabled != 0u) ? 1 : 0;
                s->autoconfig_active = (pinfo->AutoconfigActive != 0u) ? 1 : 0;
                while (dns != (const IP_ADDR_STRING *)0) {
                    DWORD dip = 0u;
                    if (ParseIpv4A(dns->IpAddress.String, &dip) &&
                        dip != 0u && dip != 0xFFFFFFFFu) {
                        s->dns_count++;
                    }
                    dns = dns->Next;
                }
                s->dns_present = (s->dns_count > 0u) ? 1 : 0;
                FreeMem(pinfo);
                break;
            }
            FreeMem(pinfo);
            if (prc != ERROR_BUFFER_OVERFLOW) {
                break;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Opt-in targeted DHCP renewal (fail-closed, exact GUID + index match)      */
/* ------------------------------------------------------------------------- */

static void
RunTargetedRenewal(NetSnapshot *s, const AppConfig *cfg)
{
    ULONG isz = 0u;
    DWORD irc;
    DWORD tries;
    PIP_INTERFACE_INFO itbl = (PIP_INTERFACE_INFO)0;
    DWORD matches = 0u;
    LONG i;
    int need_release = (cfg->renew_mode == RENEW_MODE_RELEASE_RENEW) ? 1 : 0;

    s->renew_outcome = RENEW_NOT_REQUESTED;
    s->renew_before_scope = s->ipv4_scope;
    s->renew_before_lease = s->dhcp_lease_state;
    s->renew_after_scope = s->ipv4_scope;
    s->renew_after_lease = s->dhcp_lease_state;

    if (cfg->renew_mode == RENEW_MODE_NONE) {
        return;
    }

    if (!s->is_nt5) {
        s->renew_outcome = RENEW_REFUSED_OS;
        return;
    }
    if (s->apple_pci_count > 0u) {
        s->renew_outcome = RENEW_REFUSED_STORAGE_GUARD;
        return;
    }
    if (s->safe_boot_mode == 1u) {
        s->renew_outcome = RENEW_REFUSED_SAFE_MODE;
        return;
    }
    if (!s->iphlp_available || !CanCallRenewApis(need_release)) {
        s->renew_outcome = RENEW_REFUSED_API;
        return;
    }
    if (!s->has_target ||
        (s->target.kind != ADAPTER_PCNET && s->target.kind != ADAPTER_E1000) ||
        s->target.pnp_state != PNP_LIVE_STARTED ||
        !s->target.has_guid) {
        s->renew_outcome = RENEW_REFUSED_NO_TARGET;
        return;
    }
    if (s->ambiguous_target) {
        s->renew_outcome = RENEW_REFUSED_AMBIGUOUS;
        return;
    }
    if (s->target.tcpip_bind != BIND_BOUND) {
        s->renew_outcome = RENEW_REFUSED_UNBOUND;
        return;
    }
    if (!s->if_matched || s->if_type != MIB_IF_TYPE_ETHERNET) {
        s->renew_outcome = RENEW_REFUSED_NOT_MATCHED;
        return;
    }
    if (!s->dhcp_enabled) {
        s->renew_outcome = RENEW_REFUSED_STATIC;
        return;
    }
    if (s->dhcp_svc_start == SVC_DISABLED) {
        s->renew_outcome = RENEW_REFUSED_DHCP_DISABLED;
        return;
    }
    if (s->link_state != LINK_UP && !cfg->force_link) {
        s->renew_outcome = RENEW_REFUSED_LINK_DOWN;
        return;
    }

    for (tries = 0u; tries < 3u; tries++) {
        if (isz == 0u) {
            isz = 2048u;
        }
        if (isz > GXPNET_MAX_HEAP_BUF) {
            s->renew_outcome = RENEW_REFUSED_API;
            return;
        }
        itbl = (PIP_INTERFACE_INFO)AllocMem(isz);
        if (!itbl) {
            s->renew_outcome = RENEW_REFUSED_API;
            return;
        }
        irc = CallGetInterfaceInfo(itbl, &isz);
        if (irc == NO_ERROR) {
            break;
        }
        FreeMem(itbl);
        itbl = (PIP_INTERFACE_INFO)0;
        if (irc != ERROR_INSUFFICIENT_BUFFER) {
            s->renew_outcome = RENEW_REFUSED_NOT_MATCHED;
            return;
        }
    }

    if (!itbl) {
        s->renew_outcome = RENEW_REFUSED_NOT_MATCHED;
        return;
    }

    ZeroBytes(&g_matched_map, (DWORD)sizeof(g_matched_map));
    for (i = 0; i < itbl->NumAdapters; i++) {
        if (itbl->Adapter[i].Index == s->if_index &&
            WideEndsWithAsciiIgnoreCase(itbl->Adapter[i].Name,
                                        MAX_ADAPTER_NAME, s->target.guid)) {
            CopyBytes(&g_matched_map, &itbl->Adapter[i], (DWORD)sizeof(g_matched_map));
            matches++;
        }
    }
    FreeMem(itbl);

    if (matches == 0u) {
        s->renew_outcome = RENEW_REFUSED_NOT_MATCHED;
        return;
    }
    if (matches > 1u) {
        s->renew_outcome = RENEW_REFUSED_AMBIGUOUS;
        return;
    }

    if (need_release) {
        s->renew_release_err = CallIpReleaseAddress(&g_matched_map);
        if (s->renew_release_err != NO_ERROR) {
            s->renew_outcome = RENEW_FAILED_RELEASE;
            QueryTargetIpState(s);
            s->renew_after_scope = s->ipv4_scope;
            s->renew_after_lease = s->dhcp_lease_state;
            return;
        }
    }

    s->renew_win32_err = CallIpRenewAddress(&g_matched_map);
    QueryTargetIpState(s);
    s->renew_after_scope = s->ipv4_scope;
    s->renew_after_lease = s->dhcp_lease_state;

    if (s->renew_win32_err != NO_ERROR) {
        s->renew_outcome = RENEW_FAILED_RENEW;
        return;
    }
    s->renew_outcome = RENEW_OK;
}

/* ------------------------------------------------------------------------- */
/* Tier classification & exit code evaluation                                */
/* ------------------------------------------------------------------------- */

static void
EvaluateVerdict(NetSnapshot *s, const AppConfig *cfg)
{
    s->ready = 0;
    s->exit_code = GXPNET_EXIT_NOTREADY;

    if (!s->is_nt5) {
        s->net_tier = "TIER_UNSUPPORTED_OS";
        s->reason = "REQUIRES_WINDOWS_NT5_2000_OR_XP";
        s->exit_code = GXPNET_EXIT_ERROR;
        return;
    }

    if (s->apple_pci_count > 0u) {
        s->net_tier = "TIER_STORAGE_GUARD_FAIL";
        s->reason = "APPLE_PCI_DEVICE_EXPOSED";
        s->exit_code = GXPNET_EXIT_ERROR;
        return;
    }

    if (s->safe_boot_mode == 1u) {
        s->net_tier = "TIER_SAFE_MODE_NO_NET";
        s->reason = "SAFE_MODE_WITHOUT_NETWORKING";
        s->exit_code = GXPNET_EXIT_NOTREADY;
        return;
    }

    if (!s->has_target) {
        s->net_tier = "TIER_NO_NIC_FOUND";
        s->reason = (s->stale_nic_count > 0u) ? "ONLY_STALE_PCI_ENTRIES"
                                              : "NO_LIVE_ETHERNET_PCI_NIC";
        s->exit_code = GXPNET_EXIT_NOTREADY;
        return;
    }

    if (s->target.pnp_state == PNP_LIVE_PROBLEM) {
        if (s->target.dn_problem == 28u) {
            if (s->target.kind == ADAPTER_PCNET) {
                int w2k_inbox_ok = s->file_netamd_inf &&
                                   (s->file_pcntn5m_sys || s->file_driver_cab);
                int xp_inbox_ok = s->file_netamd2_inf &&
                                  (s->file_pcntpci5_sys || s->file_driver_cab);
                int inbox_ok = s->is_win2k ? w2k_inbox_ok
                                           : (s->is_winxp ? xp_inbox_ok
                                                          : (w2k_inbox_ok || xp_inbox_ok));
                if (inbox_ok) {
                    s->net_tier = "TIER_PCNET_UNBOUND_INBOX_AVAILABLE";
                    s->reason = s->is_win2k ? "PCNET_NEEDS_INBOX_NETAMD_INSTALL"
                                            : "PCNET_NEEDS_INBOX_NETAMD2_INSTALL";
                } else {
                    s->net_tier = "TIER_PCNET_INBOX_FILES_MISSING";
                    s->reason = "PCNET_UNBOUND_INBOX_FILES_NOT_FOUND";
                }
            } else if (s->target.kind == ADAPTER_E1000) {
                s->net_tier = "TIER_E1000_NO_INBOX_DRIVER";
                s->reason = "INTEL_82540EM_NOT_INBOX_ON_NT5";
            } else {
                s->net_tier = "TIER_PCI_PROBLEM";
                s->reason = "OTHER_ETH_DRIVER_MISSING";
            }
        } else {
            s->net_tier = "TIER_PCI_PROBLEM";
            if (s->target.dn_problem == 10u) {
                s->reason = "PNP_FAILED_START_CODE_10";
            } else if (s->target.dn_problem == 12u) {
                s->reason = "PNP_RESOURCE_CONFLICT_CODE_12";
            } else if (s->target.dn_problem == 14u) {
                s->reason = "PNP_NEED_RESTART_CODE_14";
            } else if (s->target.dn_problem == 22u) {
                s->reason = "PNP_DEVICE_DISABLED_CODE_22";
            } else {
                s->reason = "PNP_DEVICE_PROBLEM";
            }
        }
        return;
    }

    if (s->target.pnp_state != PNP_LIVE_STARTED) {
        s->net_tier = "TIER_PCI_PROBLEM";
        s->reason = "ADAPTER_NOT_STARTED";
        return;
    }

    if (s->tcpip_svc_start == SVC_DISABLED) {
        s->net_tier = "TIER_DRIVER_STARTED_TCPIP_UNBOUND";
        s->reason = "TCPIP_SERVICE_DISABLED";
        return;
    }

    if (s->target.tcpip_bind != BIND_BOUND || !s->if_matched) {
        s->net_tier = "TIER_DRIVER_STARTED_TCPIP_UNBOUND";
        s->reason = (s->target.tcpip_bind != BIND_BOUND) ? "TCPIP_NOT_BOUND_TO_ADAPTER"
                                                         : "ADAPTER_MISSING_FROM_IPHLPAPI";
        return;
    }

    if (s->link_state != LINK_UP) {
        s->net_tier = "TIER_DRIVER_BOUND_LINK_DOWN";
        s->reason = (s->link_state == LINK_CONNECTING) ? "LINK_CONNECTING"
                                                       : "LINK_CARRIER_DOWN";
        return;
    }

    if (!s->ipv4_configured) {
        s->net_tier = "TIER_LINK_UP_NO_IP";
        if (s->ipv4_scope == IP_SCOPE_APIPA) {
            s->reason = "DHCP_APIPA_FALLBACK";
        } else if (s->dhcp_enabled && s->dhcp_svc_start == SVC_DISABLED) {
            s->reason = "DHCP_SERVICE_DISABLED";
        } else {
            s->reason = "NO_VALID_IPV4_ADDRESS";
        }
        return;
    }

    if (s->dhcp_enabled) {
        s->net_tier = "TIER_READY_IP_DHCP";
        s->reason = s->gateway_present ? "DATA_PATH_READY_DHCP"
                                       : "DATA_PATH_READY_DHCP_NO_GATEWAY";
    } else {
        s->net_tier = "TIER_READY_IP_STATIC";
        s->reason = s->gateway_present ? "DATA_PATH_READY_STATIC"
                                       : "DATA_PATH_READY_STATIC_NO_GATEWAY";
    }

    if (cfg->renew_mode != RENEW_MODE_NONE && s->renew_outcome != RENEW_OK) {
        s->ready = 0;
        s->exit_code = GXPNET_EXIT_NOTREADY;
        return;
    }

    s->ready = 1;
    s->exit_code = GXPNET_EXIT_READY;
}

/* ------------------------------------------------------------------------- */
/* Sanitized report & setup guidance formatter                               */
/* ------------------------------------------------------------------------- */

static void
FormatGuidance(StrBuf *b, const NetSnapshot *s, const AppConfig *cfg)
{
    const char *nc_ui = s->is_win2k ? "Network and Dial-up Connections"
                                    : "Network Connections";

    if (cfg->quiet) {
        return;
    }

    BufPutStr(b, "\r\n--- SETUP GUIDANCE ---\r\n");

    if (!s->is_nt5) {
        BufPutStr(b, "GUIDANCE=Run GXPNET.EXE on x86 Windows 2000 SP4 or Windows XP SP3.\r\n");
        return;
    }
    if (s->apple_pci_count > 0u) {
        BufPutStr(b, "GUIDANCE=STOP: Apple PCI device (VEN_106B) exposed to guest. Keep internal Mac storage/devices disabled in AuroraCsm.\r\n");
        return;
    }
    if (s->safe_boot_mode == 1u) {
        BufPutStr(b, "GUIDANCE=Boot normally (or Safe Mode with Networking) to inspect NDIS/TCP-IP bindings and DHCP.\r\n");
        return;
    }

    if (StrEqIgnoreCaseA(s->net_tier, "TIER_NO_NIC_FOUND")) {
        BufPutStr(b, "GUIDANCE=No live Ethernet PCI NIC found. Enable AuroraCsm NIC (DisableNic=0) with opt-in PCnet (UsePcnet=1, PCI 1022:2000) for inbox Win2000/XP support.\r\n");
        BufPutStr(b, "GUIDANCE=Confirm PCI slot 00:03.0 with GXPBUS.EXE and Device Manager.\r\n");
        return;
    }

    if (StrEqIgnoreCaseA(s->net_tier, "TIER_E1000_NO_INBOX_DRIVER")) {
        BufPutStr(b, "GUIDANCE=Intel 82540EM (8086:100E, SUBSYS 001E8086) has NO inbox driver in stock Windows 2000 SP4 or Windows XP SP3.\r\n");
        if (s->is_win2k) {
            BufPutStr(b, "GUIDANCE=Recommended: Enable AuroraCsm opt-in AMD PCnet-PCI (AURORA_CSM_ENABLE_PCNET, UsePcnet=1) so 00:03.0 exposes PCI 1022:2000 matching Win2000 inbox netamd.inf / pcntn5m.sys.\r\n");
        } else {
            BufPutStr(b, "GUIDANCE=Recommended: Enable AuroraCsm opt-in AMD PCnet-PCI (AURORA_CSM_ENABLE_PCNET, UsePcnet=1) so 00:03.0 exposes PCI 1022:2000 matching XP inbox netamd2.inf / pcntpci5.sys.\r\n");
        }
        BufPutStr(b, "GUIDANCE=Alternative: Supply Intel PRO/1000 NDIS 5.x driver (e1000325.sys) on local disposable media and run Update Driver in Device Manager.\r\n");
        return;
    }

    if (StrEqIgnoreCaseA(s->net_tier, "TIER_PCNET_UNBOUND_INBOX_AVAILABLE")) {
        if (s->is_win2k) {
            BufPutStr(b, "GUIDANCE=AMD PCnet-PCI (1022:2000) detected and Win2000 inbox netamd.inf + pcntn5m.sys/driver.cab are present.\r\n");
            BufPutStr(b, "GUIDANCE=Open Device Manager -> Ethernet Controller -> Update Driver (PnP auto-search; ExcludeFromSelect hides manual list) to install inbox AMD PCNET Family PCI Ethernet Adapter (netamd.inf / pcntn5m.sys).\r\n");
        } else {
            BufPutStr(b, "GUIDANCE=AMD PCnet-PCI (1022:2000) detected and XP inbox netamd2.inf + pcntpci5.sys/driver.cab are present.\r\n");
            BufPutStr(b, "GUIDANCE=Open Device Manager -> Ethernet Controller -> Update Driver (PnP auto-search; ExcludeFromSelect hides manual list) to install inbox AMD PCNET Family PCI Ethernet Adapter (netamd2.inf / pcntpci5.sys).\r\n");
        }
        return;
    }

    if (StrEqIgnoreCaseA(s->net_tier, "TIER_PCNET_INBOX_FILES_MISSING")) {
        if (s->is_win2k) {
            BufPutStr(b, "GUIDANCE=AMD PCnet-PCI (1022:2000) detected but Win2000 netamd.inf or pcntn5m.sys/driver.cab is missing from Windows directories.\r\n");
            BufPutStr(b, "GUIDANCE=Point Found New Hardware / Update Driver to your local Windows 2000 SP4 I386 source (NETAMD.IN_ + DRIVER.CAB).\r\n");
        } else {
            BufPutStr(b, "GUIDANCE=AMD PCnet-PCI (1022:2000) detected but XP netamd2.inf or pcntpci5.sys/driver.cab is missing from Windows directories.\r\n");
            BufPutStr(b, "GUIDANCE=Point Found New Hardware / Update Driver to your local Windows XP SP3 I386 source (NETAMD2.IN_ + DRIVER.CAB).\r\n");
        }
        return;
    }

    if (StrEqIgnoreCaseA(s->net_tier, "TIER_PCI_PROBLEM")) {
        if (s->target.dn_problem == 12u) {
            BufPutStr(b, "GUIDANCE=PnP Code 12 resource conflict on NIC. Check shared IRQ 11 and BAR0/BAR1 allocation against UHCI (00:01.2) and xHCI (00:05.0).\r\n");
        } else if (s->target.dn_problem == 10u) {
            BufPutStr(b, "GUIDANCE=PnP Code 10 start failure on NIC. Verify AuroraCsm PCnet 32-bit DWIO/SWSTYLE, ChipID, and guest RAM <= 3 GiB (32-bit DMA bounds).\r\n");
        } else if (s->target.dn_problem == 14u) {
            BufPutStr(b, "GUIDANCE=PnP Code 14 restart required. Reboot the guest to finish NIC driver activation.\r\n");
        } else if (s->target.dn_problem == 22u) {
            BufPutStr(b, "GUIDANCE=Adapter is disabled (Code 22). Enable it in Device Manager or ");
            BufPutStr(b, nc_ui);
            BufPutStr(b, ".\r\n");
        } else {
            BufPutStr(b, "GUIDANCE=Inspect Device Manager Properties for the Ethernet adapter and verify driver installation and resources.\r\n");
        }
        return;
    }

    if (StrEqIgnoreCaseA(s->net_tier, "TIER_DRIVER_STARTED_TCPIP_UNBOUND")) {
        BufPutStr(b, "GUIDANCE=NIC driver is started, but Internet Protocol (TCP/IP) is not bound or Tcpip service is disabled.\r\n");
        BufPutStr(b, "GUIDANCE=Open ");
        BufPutStr(b, nc_ui);
        BufPutStr(b, " -> Local Area Connection -> Properties -> bind Internet Protocol (TCP/IP), and ensure Tcpip & Dhcp services are enabled.\r\n");
        return;
    }

    if (StrEqIgnoreCaseA(s->net_tier, "TIER_DRIVER_BOUND_LINK_DOWN")) {
        BufPutStr(b, "GUIDANCE=NIC driver and TCP/IP are bound, but L2 link carrier is DOWN.\r\n");
        BufPutStr(b, "GUIDANCE=Check host UEFI SNP link or associate Wi-Fi using the separate GlassXP Wi-Fi utility, then run GXPNET.EXE /renew.\r\n");
        return;
    }

    if (StrEqIgnoreCaseA(s->net_tier, "TIER_LINK_UP_NO_IP")) {
        if (s->dhcp_svc_start == SVC_DISABLED) {
            BufPutStr(b, "GUIDANCE=DHCP Client service (Dhcp) is DISABLED. Set Startup Type to Automatic in Services and start it.\r\n");
        } else if (s->dhcp_enabled) {
            BufPutStr(b, "GUIDANCE=Link is UP but no DHCP lease is active (APIPA or unleased). Verify upstream/Wi-Fi association, then run GXPNET.EXE /renew or /release-renew.\r\n");
        } else {
            BufPutStr(b, "GUIDANCE=Adapter is set to static IP without a valid IPv4 address. Configure TCP/IP in ");
            BufPutStr(b, nc_ui);
            BufPutStr(b, ".\r\n");
        }
        return;
    }

    /* Ready states */
    BufPutStr(b, "GUIDANCE=Ethernet NIC data path is READY (privacy-sanitized summary; no MAC/IP/GUID printed).\r\n");
    if (s->dhcp_enabled) {
        BufPutStr(b, "GUIDANCE=After switching networks via the separate Wi-Fi utility, run GXPNET.EXE /renew for targeted DHCP renewal.\r\n");
    }
    if (cfg->renew_mode != RENEW_MODE_NONE && s->renew_outcome != RENEW_OK) {
        BufPutStr(b, "GUIDANCE=Targeted renewal was refused or failed; inspect RENEW_STATUS and verify DHCP/link state.\r\n");
    }
}

static void
FormatReport(StrBuf *b, const NetSnapshot *s, const AppConfig *cfg)
{
    BufInit(b, g_report_buf, GXPNET_REPORT_CAP);

    BufPutKVStr(b, "TOOL", g_pe_data_marker);
    BufPutKVStr(b, "ABI", "NT5_X86_ANSI_NOCRT");
    BufPutKVStr(b, "OS_EDITION", s->os_edition ? s->os_edition : "UNKNOWN");
    BufPutKVU32(b, "OS_MAJOR", s->os_major);
    BufPutKVU32(b, "OS_MINOR", s->os_minor);
    BufPutKVU32(b, "OS_BUILD", s->os_build);
    BufPutKVStr(b, "BOOT_MODE", SafeBootStr(s->safe_boot_mode));
    BufPutKVBool(b, "CFGMGR32_API", s->cfgmgr_available);
    BufPutKVBool(b, "IPHLPAPI_API", s->iphlp_available);

    BufPutKVStr(b, "MAC_STORAGE_GUARD",
                (s->apple_pci_count == 0u) ? "OK_NO_APPLE_PCI"
                                           : "FAIL_APPLE_PCI_EXPOSED");
    BufPutKVU32(b, "APPLE_PCI_COUNT", s->apple_pci_count);

    BufPutKVBool(b, "INBOX_NETAMD_INF", s->file_netamd_inf);
    BufPutKVBool(b, "INBOX_PCNTN5M_SYS", s->file_pcntn5m_sys);
    BufPutKVBool(b, "INBOX_NETAMD2_INF", s->file_netamd2_inf);
    BufPutKVBool(b, "INBOX_PCNTPCI5_SYS", s->file_pcntpci5_sys);
    BufPutKVBool(b, "INBOX_DRIVER_CAB", s->file_driver_cab);
    BufPutKVBool(b, "INBOX_NETE1000_INF", s->file_nete1000_inf);
    BufPutKVBool(b, "STACK_TCPIP_SYS", s->file_tcpip_sys);
    BufPutKVBool(b, "STACK_NDIS_SYS", s->file_ndis_sys);
    BufPutKVBool(b, "STACK_DHCPCSVC_DLL", s->file_dhcpcsvc_dll);
    BufPutKVStr(b, "TCPIP_SERVICE_START", SvcStartStr(s->tcpip_svc_start));
    BufPutKVStr(b, "DHCP_SERVICE_START", SvcStartStr(s->dhcp_svc_start));

    BufPutKVU32(b, "LIVE_PCNET_COUNT", s->live_pcnet_count);
    BufPutKVU32(b, "LIVE_E1000_COUNT", s->live_e1000_count);
    BufPutKVU32(b, "LIVE_OTHER_ETH_COUNT", s->live_other_eth_count);
    BufPutKVU32(b, "STALE_NIC_COUNT", s->stale_nic_count);
    BufPutKVU32(b, "IPHLPAPI_ADAPTER_COUNT", s->total_ip_adapters);

    BufPutKVStr(b, "ADAPTER_KIND", AdapterKindStr(s->has_target ? s->target.kind : ADAPTER_NONE));
    BufPutKVStr(b, "PCI_ID", AdapterPciIdStr(s->has_target ? s->target.kind : ADAPTER_NONE));
    BufPutKVStr(b, "PCI_SUBSYS_MATCH",
                SubsysMatchStr(s->has_target ? s->target.subsys_match : SUBSYS_NONE));
    BufPutKVStr(b, "PCI_REV_MATCH",
                RevMatchStr(s->has_target ? s->target.rev_match : REV_NONE));
    BufPutKVBool(b, "TARGET_AMBIGUOUS", s->ambiguous_target);
    BufPutKVStr(b, "PNP_STATE",
                PnpStateStr(s->has_target ? s->target.pnp_state : PNP_ABSENT));
    BufPutKVU32(b, "PNP_PROBLEM", s->has_target ? s->target.dn_problem : 0u);
    BufPutKVStr(b, "DRIVER_MATCH",
                DriverMatchStr(s->has_target ? s->target.driver_match : DRV_UNBOUND));
    BufPutKVStr(b, "INF_MATCH",
                InfMatchStr(s->has_target ? s->target.inf_match : INF_NONE));
    BufPutKVBool(b, "NETCFG_GUID_PRESENT", s->has_target ? s->target.has_guid : 0);
    BufPutKVStr(b, "TCPIP_BIND_STATE",
                BindStateStr(s->has_target ? s->target.tcpip_bind : BIND_UNKNOWN));

    BufPutKVBool(b, "IF_MATCHED", s->if_matched);
    BufPutKVStr(b, "MAC_STATE", MacClassStr(s->mac_class));
    BufPutKVStr(b, "ADMIN_STATUS", AdminStatusStr(s->admin_status));
    BufPutKVStr(b, "OPER_STATUS", OperStatusStr(s->oper_status));
    BufPutKVStr(b, "LINK_STATE", LinkStateStr(s->link_state));
    BufPutKVU32(b, "LINK_SPEED_MBPS", s->link_speed_mbps);
    BufPutKVU32(b, "MTU", s->mtu);
    BufPutKVU32(b, "RX_PKTS", s->rx_pkts);
    BufPutKVU32(b, "TX_PKTS", s->tx_pkts);
    BufPutKVU32(b, "RX_ERR", s->rx_err);
    BufPutKVU32(b, "TX_ERR", s->tx_err);

    BufPutKVBool(b, "DHCP_ENABLED",
                 s->if_matched ? s->dhcp_enabled
                               : (s->has_target && s->target.reg_dhcp_known
                                      ? s->target.reg_dhcp_enabled
                                      : 0));
    BufPutKVStr(b, "IPV4_SCOPE", IpScopeStr(s->ipv4_scope));
    BufPutKVU32(b, "IPV4_PREFIX_LEN", s->ipv4_prefix_len);
    BufPutKVBool(b, "IPV4_CONFIGURED", s->ipv4_configured);
    BufPutKVBool(b, "GATEWAY_PRESENT", s->gateway_present);
    BufPutKVStr(b, "GATEWAY_SCOPE", IpScopeStr(s->gateway_scope));
    BufPutKVBool(b, "DNS_PRESENT", s->dns_present);
    BufPutKVU32(b, "DNS_COUNT", s->dns_count);
    BufPutKVBool(b, "DHCP_SERVER_PRESENT", s->dhcp_server_present);
    BufPutKVStr(b, "DHCP_LEASE_STATE", LeaseStateStr(s->dhcp_lease_state));
    BufPutKVU32(b, "DHCP_LEASE_DURATION_SEC", s->dhcp_lease_dur_sec);
    BufPutKVBool(b, "AUTOCONFIG_ENABLED", s->autoconfig_enabled);
    BufPutKVBool(b, "AUTOCONFIG_ACTIVE", s->autoconfig_active);

    BufPutKVStr(b, "RENEW_STATUS", RenewOutcomeStr(s->renew_outcome));
    if (cfg->renew_mode != RENEW_MODE_NONE) {
        BufPutKVStr(b, "RENEW_BEFORE_IPV4_SCOPE", IpScopeStr(s->renew_before_scope));
        BufPutKVStr(b, "RENEW_BEFORE_LEASE_STATE", LeaseStateStr(s->renew_before_lease));
        BufPutKVStr(b, "RENEW_AFTER_IPV4_SCOPE", IpScopeStr(s->renew_after_scope));
        BufPutKVStr(b, "RENEW_AFTER_LEASE_STATE", LeaseStateStr(s->renew_after_lease));
        BufPutKVU32(b, "RENEW_RELEASE_WIN32_ERR", s->renew_release_err);
        BufPutKVU32(b, "RENEW_WIN32_ERR", s->renew_win32_err);
    }

    BufPutKVStr(b, "NET_TIER", s->net_tier ? s->net_tier : "UNKNOWN");
    BufPutKVStr(b, "REASON", s->reason ? s->reason : "UNKNOWN");
    BufPutKVStr(b, "RESULT", s->ready ? "READY" : "NOT_READY");

    FormatGuidance(b, s, cfg);
}

static void
PrintUsage(void)
{
    static const char usage[] =
        "GlassXP NT5 Network Data Path Inspector (GXPNET.EXE)\r\n"
        "Usage: GXPNET.EXE [/probe] [/target:auto|pcnet|e1000] [/out:<file>]\r\n"
        "                  [/renew | /release-renew] [/force-link] [/quiet] [/?]\r\n"
        "\r\n"
        "  /probe          Read-only discovery, bindings, link/IP/DHCP & guidance (default)\r\n"
        "  /target:<kind>  Prefer auto (PCnet then e1000), pcnet (1022:2000), or e1000 (8086:100E)\r\n"
        "  /renew          Opt-in targeted DHCP renewal for matched AuroraCsm NIC only\r\n"
        "  /release-renew  Opt-in targeted DHCP release + renewal for matched AuroraCsm NIC\r\n"
        "  /force-link     Allow /renew even if MediaSense reports link down\r\n"
        "  /out:<file>     Write sanitized report to <file> (path never echoed inside report)\r\n"
        "  /quiet          Emit KEY=VALUE lines only (omit guidance block)\r\n"
        "\r\n"
        "Exit codes: 0=READY, 1=NOT_READY/REFUSED, 2=ERROR/UNSUPPORTED/GUARD_FAIL\r\n";
    (void)WriteStdoutAll(usage, (DWORD)(sizeof(usage) - 1u));
}

static DWORD
RunGxpNet(const char *cmdline)
{
    StrBuf sb;

    ZeroBytes(&g_snap, (DWORD)sizeof(g_snap));
    ParseCommandLine(&g_cfg, cmdline);

    if (g_cfg.show_help) {
        PrintUsage();
        return GXPNET_EXIT_READY;
    }
    if (g_cfg.bad_args) {
        static const char bad[] = "ERROR=INVALID_ARGUMENTS\r\n";
        (void)WriteStdoutAll(bad, (DWORD)(sizeof(bad) - 1u));
        PrintUsage();
        return GXPNET_EXIT_ERROR;
    }

    InitDynApis(&g_snap);
    DetectOsAndEnv(&g_snap);

    if (g_snap.is_nt5) {
        DiscoverPciNics(&g_snap);
        SelectTargetAdapter(&g_snap, &g_cfg);
        QueryTargetIpState(&g_snap);
        RunTargetedRenewal(&g_snap, &g_cfg);
    } else if (g_cfg.renew_mode != RENEW_MODE_NONE) {
        g_snap.renew_outcome = RENEW_REFUSED_OS;
    }

    EvaluateVerdict(&g_snap, &g_cfg);
    FormatReport(&sb, &g_snap, &g_cfg);

    CloseDynApis();

    if (sb.overflow || !WriteStdoutAll(sb.data, sb.len)) {
        return GXPNET_EXIT_ERROR;
    }
    if (g_cfg.has_out_path) {
        if (!WriteReportFile(g_cfg.out_path, sb.data, sb.len)) {
            static const char werr[] = "ERROR=OUTPUT_FILE_WRITE_FAILED\r\n";
            (void)WriteStdoutAll(werr, (DWORD)(sizeof(werr) - 1u));
            return GXPNET_EXIT_ERROR;
        }
    }
    return g_snap.exit_code;
}

#ifndef GXPNET_HOST_E2E
void
entry(void)
{
    DWORD code;
    (void)g_pe_data_marker[0];
    code = RunGxpNet(GetCommandLineA());
    ExitProcess(code);
}
#endif
