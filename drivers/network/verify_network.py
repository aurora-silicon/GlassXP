#!/usr/bin/env python3
"""Repeatable isolated E2E verifier for GlassXP NT5 Network (GXPNET.EXE).

Audits the cross-built PE32 binary (headers, Windows 2000 SP4 ANSI export
allow-list, i386-only ISA, zero Ring-3 port I/O, reproducible SHA-256) and
executes 14 end-to-end Windows 2000 SP4 & Windows XP SP3 scenarios directly
against gxpnet.c via a host Win32/registry/CfgMgr32/IPHelper simulation
harness, emitting a verifiable sanitized JSON report.
"""

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

DIR = Path(__file__).resolve().parent
SRC = DIR / "gxpnet.c"
REPO_ROOT = DIR.parent.parent

# Strict allow-list of ANSI exports present on Windows 2000 SP4 & Windows XP SP3.
WIN2000_EXPORTS = {
    "ADVAPI32.dll": {
        "RegCloseKey",
        "RegEnumKeyExA",
        "RegOpenKeyExA",
        "RegQueryValueExA",
    },
    "KERNEL32.dll": {
        "CloseHandle",
        "CreateFileA",
        "ExitProcess",
        "FlushFileBuffers",
        "FreeLibrary",
        "GetCommandLineA",
        "GetFileAttributesA",
        "GetModuleHandleA",
        "GetProcAddress",
        "GetProcessHeap",
        "GetStdHandle",
        "GetSystemDirectoryA",
        "GetSystemInfo",
        "GetVersionExA",
        "GetWindowsDirectoryA",
        "HeapAlloc",
        "HeapFree",
        "LoadLibraryA",
        "WriteFile",
    },
}

E2E_HARNESS_C = r'''
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Minimal Win32 / NT5 IPHelper / Registry ABI shim for host E2E of gxpnet.c */
typedef uint8_t   BYTE;
typedef uint16_t  WORD;
typedef uint16_t  WCHAR;
typedef uint32_t  DWORD;
typedef uint32_t  ULONG;
typedef uint32_t *PULONG;
typedef int32_t   LONG;
typedef uint32_t  UINT;
typedef int       BOOL;
typedef int       WINBOOL;
typedef void     *HANDLE;
typedef void     *HKEY;
typedef BYTE     *LPBYTE;
typedef int32_t   __time32_t;

#define TRUE 1
#define FALSE 0
#define NO_ERROR 0u
#define ERROR_SUCCESS 0L
#define ERROR_FILE_NOT_FOUND 2L
#define ERROR_BUFFER_OVERFLOW 111u
#define ERROR_INSUFFICIENT_BUFFER 122u
#define ERROR_NO_MORE_ITEMS 259L
#define ERROR_CALL_NOT_IMPLEMENTED 120u
#define KEY_READ 0x20019u
#define REG_SZ 1u
#define REG_EXPAND_SZ 2u
#define REG_DWORD 4u
#define REG_MULTI_SZ 7u
#define VER_PLATFORM_WIN32_WINDOWS 1u
#define VER_PLATFORM_WIN32_NT 2u

#define HKEY_LOCAL_MACHINE ((HKEY)(uintptr_t)0x80000002u)

#define MAX_ADAPTER_DESCRIPTION_LENGTH 128
#define MAX_ADAPTER_NAME_LENGTH        256
#define MAX_ADAPTER_ADDRESS_LENGTH     8
#define MAX_ADAPTER_NAME               128
#define MAX_INTERFACE_NAME_LEN         256
#define MAXLEN_IFDESCR                 256
#define MAXLEN_PHYSADDR                8

#define MIB_IF_TYPE_OTHER              1u
#define MIB_IF_TYPE_ETHERNET           6u
#define MIB_IF_TYPE_LOOPBACK           24u

#define MIB_IF_ADMIN_STATUS_UP         1u
#define MIB_IF_ADMIN_STATUS_DOWN       2u
#define MIB_IF_ADMIN_STATUS_TESTING    3u

#define MIB_IF_OPER_STATUS_NON_OPERATIONAL 0u
#define MIB_IF_OPER_STATUS_UNREACHABLE     1u
#define MIB_IF_OPER_STATUS_DISCONNECTED    2u
#define MIB_IF_OPER_STATUS_CONNECTING      3u
#define MIB_IF_OPER_STATUS_CONNECTED       4u
#define MIB_IF_OPER_STATUS_OPERATIONAL     5u

typedef struct {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    char  szCSDVersion[128];
} OSVERSIONINFOA;

typedef struct {
    char String[16];
} IP_ADDRESS_STRING, IP_MASK_STRING;

typedef struct _IP_ADDR_STRING {
    struct _IP_ADDR_STRING *Next;
    IP_ADDRESS_STRING IpAddress;
    IP_MASK_STRING IpMask;
    DWORD Context;
} IP_ADDR_STRING, *PIP_ADDR_STRING;

typedef struct _IP_ADAPTER_INFO {
    struct _IP_ADAPTER_INFO *Next;
    DWORD ComboIndex;
    char AdapterName[MAX_ADAPTER_NAME_LENGTH + 4];
    char Description[MAX_ADAPTER_DESCRIPTION_LENGTH + 4];
    UINT AddressLength;
    BYTE Address[MAX_ADAPTER_ADDRESS_LENGTH];
    DWORD Index;
    UINT Type;
    UINT DhcpEnabled;
    PIP_ADDR_STRING CurrentIpAddress;
    IP_ADDR_STRING IpAddressList;
    IP_ADDR_STRING GatewayList;
    IP_ADDR_STRING DhcpServer;
    WINBOOL HaveWins;
    IP_ADDR_STRING PrimaryWinsServer;
    IP_ADDR_STRING SecondaryWinsServer;
    __time32_t LeaseObtained;
    __time32_t LeaseExpires;
} IP_ADAPTER_INFO, *PIP_ADAPTER_INFO;

typedef struct _MIB_IFROW {
    WCHAR wszName[MAX_INTERFACE_NAME_LEN];
    DWORD dwIndex;
    DWORD dwType;
    DWORD dwMtu;
    DWORD dwSpeed;
    DWORD dwPhysAddrLen;
    BYTE  bPhysAddr[MAXLEN_PHYSADDR];
    DWORD dwAdminStatus;
    DWORD dwOperStatus;
    DWORD dwLastChange;
    DWORD dwInOctets;
    DWORD dwInUcastPkts;
    DWORD dwInNUcastPkts;
    DWORD dwInDiscards;
    DWORD dwInErrors;
    DWORD dwInUnknownProtos;
    DWORD dwOutOctets;
    DWORD dwOutUcastPkts;
    DWORD dwOutNUcastPkts;
    DWORD dwOutDiscards;
    DWORD dwOutErrors;
    DWORD dwOutQLen;
    DWORD dwDescrLen;
    BYTE  bDescr[MAXLEN_IFDESCR];
} MIB_IFROW, *PMIB_IFROW;

typedef struct _IP_ADAPTER_INDEX_MAP {
    ULONG Index;
    WCHAR Name[MAX_ADAPTER_NAME];
} IP_ADAPTER_INDEX_MAP, *PIP_ADAPTER_INDEX_MAP;

typedef struct _IP_INTERFACE_INFO {
    LONG NumAdapters;
    IP_ADAPTER_INDEX_MAP Adapter[1];
} IP_INTERFACE_INFO, *PIP_INTERFACE_INFO;

typedef struct _IP_PER_ADAPTER_INFO {
    UINT AutoconfigEnabled;
    UINT AutoconfigActive;
    PIP_ADDR_STRING CurrentDnsServer;
    IP_ADDR_STRING DnsServerList;
} IP_PER_ADAPTER_INFO, *PIP_PER_ADAPTER_INFO;

/* ---------------- Simulated NT5 Guest Environment ---------------- */

typedef struct { HKEY root; char path[320]; } SimKey;
typedef struct {
    HKEY  root;
    char  path[320];
    char  name[64];
    DWORD type;
    BYTE  data[1024];
    DWORD len;
} SimVal;
typedef struct {
    char  inst_id[320];
    DWORD status;
    DWORD problem;
} SimDevNode;
typedef struct {
    int   used;
    DWORD index;
    UINT  type;
    char  guid[64];
    char  desc[128];
    BYTE  mac[6];
    UINT  dhcp_enabled;
    char  ip[16];
    char  mask[16];
    char  gw[16];
    char  dhcp_srv[16];
    char  dns1[16];
    char  dns2[16];
    __time32_t lease_obt;
    __time32_t lease_exp;
    DWORD admin_st;
    DWORD oper_st;
    DWORD speed;
    DWORD mtu;
    DWORD rx_pkts;
    DWORD tx_pkts;
    DWORD rx_err;
    DWORD tx_err;
    UINT  autoconf_en;
    UINT  autoconf_act;
} SimAdapter;

#define MAX_SIM_KEYS   256
#define MAX_SIM_VALS   1024
#define MAX_SIM_FILES  64
#define MAX_SIM_NODES  32
#define MAX_SIM_ADAPTS 8
#define MAX_SIM_HANDLES 64

static OSVERSIONINFOA g_sim_os;
static int g_sim_cfgmgr_ok = 1;
static int g_sim_iphlp_ok = 1;
static int g_sim_can_renew = 1;
static char g_sim_windir[128] = "C:\\WINDOWS";
static char g_sim_sysdir[128] = "C:\\WINDOWS\\system32";

static SimKey     g_sim_keys[MAX_SIM_KEYS];
static int        g_sim_key_cnt = 0;
static SimVal     g_sim_vals[MAX_SIM_VALS];
static int        g_sim_val_cnt = 0;
static char       g_sim_files[MAX_SIM_FILES][256];
static int        g_sim_file_cnt = 0;
static SimDevNode g_sim_nodes[MAX_SIM_NODES];
static int        g_sim_node_cnt = 0;
static SimAdapter g_sim_adapts[MAX_SIM_ADAPTS];
static int        g_sim_adapt_cnt = 0;

/* Renewal tracking & simulated DHCP server transition */
static int   g_release_calls = 0;
static int   g_renew_calls = 0;
static DWORD g_last_release_idx = 0u;
static DWORD g_last_renew_idx = 0u;
static char  g_last_renew_name[128];
static DWORD g_force_release_err = NO_ERROR;
static DWORD g_force_renew_err = NO_ERROR;
static int   g_renew_grants_lease = 1;
static char  g_renew_new_ip[16] = "192.168.42.77";
static char  g_renew_new_mask[16] = "255.255.255.0";
static char  g_renew_new_gw[16] = "192.168.42.1";
static char  g_renew_new_srv[16] = "192.168.42.2";
static char  g_renew_new_dns[16] = "192.168.42.53";

static char  g_stdout_cap[32768];
static DWORD g_stdout_len = 0u;
static char  g_file_path_cap[256];
static char  g_file_cap[32768];
static DWORD g_file_len = 0u;

typedef struct { int used; HKEY root; char path[320]; } OpenKey;
static OpenKey g_open_keys[MAX_SIM_HANDLES];

static int sim_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static void sim_reset(void) {
    memset(&g_sim_os, 0, sizeof(g_sim_os));
    g_sim_os.dwOSVersionInfoSize = sizeof(g_sim_os);
    g_sim_os.dwPlatformId = VER_PLATFORM_WIN32_NT;
    g_sim_os.dwMajorVersion = 5u;
    g_sim_os.dwMinorVersion = 1u;
    g_sim_os.dwBuildNumber = 2600u;
    strcpy(g_sim_os.szCSDVersion, "Service Pack 3");
    strcpy(g_sim_windir, "C:\\WINDOWS");
    strcpy(g_sim_sysdir, "C:\\WINDOWS\\system32");
    g_sim_cfgmgr_ok = 1;
    g_sim_iphlp_ok = 1;
    g_sim_can_renew = 1;
    g_sim_key_cnt = 0;
    g_sim_val_cnt = 0;
    g_sim_file_cnt = 0;
    g_sim_node_cnt = 0;
    g_sim_adapt_cnt = 0;
    memset(g_open_keys, 0, sizeof(g_open_keys));
    g_release_calls = 0;
    g_renew_calls = 0;
    g_last_release_idx = 0u;
    g_last_renew_idx = 0u;
    g_last_renew_name[0] = '\0';
    g_force_release_err = NO_ERROR;
    g_force_renew_err = NO_ERROR;
    g_renew_grants_lease = 1;
    g_stdout_len = 0u; g_stdout_cap[0] = '\0';
    g_file_len = 0u; g_file_cap[0] = '\0'; g_file_path_cap[0] = '\0';
}

static void sim_set_win2k_sp4(void) {
    g_sim_os.dwPlatformId = VER_PLATFORM_WIN32_NT;
    g_sim_os.dwMajorVersion = 5u;
    g_sim_os.dwMinorVersion = 0u;
    g_sim_os.dwBuildNumber = 2195u;
    strcpy(g_sim_os.szCSDVersion, "Service Pack 4");
    strcpy(g_sim_windir, "C:\\WINNT");
    strcpy(g_sim_sysdir, "C:\\WINNT\\system32");
}

static void sim_add_file(const char *p) {
    if (g_sim_file_cnt < MAX_SIM_FILES) {
        strncpy(g_sim_files[g_sim_file_cnt], p, sizeof(g_sim_files[0]) - 1);
        g_sim_files[g_sim_file_cnt][sizeof(g_sim_files[0]) - 1] = '\0';
        g_sim_file_cnt++;
    }
}

static void sim_add_nt5_inbox_files(int win2k) {
    char buf[256];
    if (win2k) {
        snprintf(buf, sizeof(buf), "%s\\inf\\netamd.inf", g_sim_windir); sim_add_file(buf);
        snprintf(buf, sizeof(buf), "%s\\drivers\\pcntn5m.sys", g_sim_sysdir); sim_add_file(buf);
    } else {
        snprintf(buf, sizeof(buf), "%s\\inf\\netamd2.inf", g_sim_windir); sim_add_file(buf);
        snprintf(buf, sizeof(buf), "%s\\drivers\\pcntpci5.sys", g_sim_sysdir); sim_add_file(buf);
    }
    snprintf(buf, sizeof(buf), "%s\\Driver Cache\\i386\\driver.cab", g_sim_windir); sim_add_file(buf);
    snprintf(buf, sizeof(buf), "%s\\inf\\nete1000.inf", g_sim_windir); sim_add_file(buf);
    snprintf(buf, sizeof(buf), "%s\\drivers\\tcpip.sys", g_sim_sysdir); sim_add_file(buf);
    snprintf(buf, sizeof(buf), "%s\\drivers\\ndis.sys", g_sim_sysdir); sim_add_file(buf);
    snprintf(buf, sizeof(buf), "%s\\dhcpcsvc.dll", g_sim_sysdir); sim_add_file(buf);
}

static void sim_add_key(HKEY root, const char *path) {
    for (int i = 0; i < g_sim_key_cnt; i++) {
        if (g_sim_keys[i].root == root && sim_ieq(g_sim_keys[i].path, path)) return;
    }
    if (g_sim_key_cnt < MAX_SIM_KEYS) {
        g_sim_keys[g_sim_key_cnt].root = root;
        strncpy(g_sim_keys[g_sim_key_cnt].path, path, sizeof(g_sim_keys[0].path) - 1);
        g_sim_keys[g_sim_key_cnt].path[sizeof(g_sim_keys[0].path) - 1] = '\0';
        g_sim_key_cnt++;
    }
}

static void sim_set_sz(HKEY root, const char *path, const char *name, const char *val) {
    sim_add_key(root, path);
    if (g_sim_val_cnt < MAX_SIM_VALS) {
        SimVal *v = &g_sim_vals[g_sim_val_cnt++];
        v->root = root;
        strncpy(v->path, path, sizeof(v->path) - 1);
        strncpy(v->name, name, sizeof(v->name) - 1);
        v->type = REG_SZ;
        size_t n = strlen(val) + 1;
        if (n > sizeof(v->data)) n = sizeof(v->data);
        memcpy(v->data, val, n);
        v->data[sizeof(v->data) - 1] = '\0';
        v->len = (DWORD)n;
    }
}

static void sim_set_multisz(HKEY root, const char *path, const char *name,
                            const char *items[], int count) {
    sim_add_key(root, path);
    if (g_sim_val_cnt < MAX_SIM_VALS) {
        SimVal *v = &g_sim_vals[g_sim_val_cnt++];
        v->root = root;
        strncpy(v->path, path, sizeof(v->path) - 1);
        strncpy(v->name, name, sizeof(v->name) - 1);
        v->type = REG_MULTI_SZ;
        DWORD pos = 0u;
        for (int i = 0; i < count; i++) {
            size_t n = strlen(items[i]) + 1;
            if (pos + n + 1 >= sizeof(v->data)) break;
            memcpy(v->data + pos, items[i], n);
            pos += (DWORD)n;
        }
        v->data[pos++] = '\0';
        v->len = pos;
    }
}

static void sim_set_dword(HKEY root, const char *path, const char *name, DWORD val) {
    sim_add_key(root, path);
    if (g_sim_val_cnt < MAX_SIM_VALS) {
        SimVal *v = &g_sim_vals[g_sim_val_cnt++];
        v->root = root;
        strncpy(v->path, path, sizeof(v->path) - 1);
        strncpy(v->name, name, sizeof(v->name) - 1);
        v->type = REG_DWORD;
        memcpy(v->data, &val, 4);
        v->len = 4u;
    }
}

static void sim_add_services_default(DWORD tcpip_start, DWORD dhcp_start) {
    sim_set_dword(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\Tcpip", "Start", tcpip_start);
    sim_set_dword(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\Dhcp", "Start", dhcp_start);
    sim_add_key(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Linkage");
}

static void sim_add_devnode(const char *inst_id, DWORD status, DWORD problem) {
    if (g_sim_node_cnt < MAX_SIM_NODES) {
        strncpy(g_sim_nodes[g_sim_node_cnt].inst_id, inst_id,
                sizeof(g_sim_nodes[0].inst_id) - 1);
        g_sim_nodes[g_sim_node_cnt].status = status;
        g_sim_nodes[g_sim_node_cnt].problem = problem;
        g_sim_node_cnt++;
    }
}

static void sim_add_pci_dev(const char *devkey, const char *inst,
                            const char *cls, const char *svc, const char *drv,
                            const char *hwid, const char *compid,
                            DWORD cfg_flags, int is_live, DWORD dn_st, DWORD dn_pr) {
    char pdev[320], pinst[320], full_id[320];
    sim_add_key(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Enum\\PCI");
    snprintf(pdev, sizeof(pdev), "SYSTEM\\CurrentControlSet\\Enum\\PCI\\%s", devkey);
    sim_add_key(HKEY_LOCAL_MACHINE, pdev);
    snprintf(pinst, sizeof(pinst), "%s\\%s", pdev, inst);
    sim_add_key(HKEY_LOCAL_MACHINE, pinst);
    if (cls) sim_set_sz(HKEY_LOCAL_MACHINE, pinst, "Class", cls);
    if (svc) sim_set_sz(HKEY_LOCAL_MACHINE, pinst, "Service", svc);
    if (drv) sim_set_sz(HKEY_LOCAL_MACHINE, pinst, "Driver", drv);
    if (hwid) { const char *arr[1] = { hwid }; sim_set_multisz(HKEY_LOCAL_MACHINE, pinst, "HardwareID", arr, 1); }
    if (compid) { const char *arr[1] = { compid }; sim_set_multisz(HKEY_LOCAL_MACHINE, pinst, "CompatibleIDs", arr, 1); }
    sim_set_dword(HKEY_LOCAL_MACHINE, pinst, "ConfigFlags", cfg_flags);
    if (is_live) {
        snprintf(full_id, sizeof(full_id), "PCI\\%s\\%s", devkey, inst);
        sim_add_devnode(full_id, dn_st, dn_pr);
    }
}

static void sim_add_net_class(const char *slot, const char *guid, const char *inf, const char *ndi_svc) {
    char p[320], pndi[320];
    snprintf(p, sizeof(p), "SYSTEM\\CurrentControlSet\\Control\\Class\\{4D36E972-E325-11CE-BFC1-08002BE10318}\\%s", slot);
    sim_add_key(HKEY_LOCAL_MACHINE, p);
    if (guid) sim_set_sz(HKEY_LOCAL_MACHINE, p, "NetCfgInstanceId", guid);
    if (inf)  sim_set_sz(HKEY_LOCAL_MACHINE, p, "InfPath", inf);
    if (ndi_svc) {
        snprintf(pndi, sizeof(pndi), "%s\\Ndi", p);
        sim_set_sz(HKEY_LOCAL_MACHINE, pndi, "Service", ndi_svc);
    }
}

static void sim_bind_tcpip(const char *guids[], int count) {
    char bufs[8][96];
    const char *binds[8];
    for (int i = 0; i < count && i < 8; i++) {
        snprintf(bufs[i], sizeof(bufs[i]), "\\Device\\%s", guids[i]);
        binds[i] = bufs[i];
    }
    sim_set_multisz(HKEY_LOCAL_MACHINE,
                    "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Linkage",
                    "Bind", binds, count);
}

static SimAdapter *sim_add_adapter(DWORD idx, const char *guid, const char *desc,
                                   const BYTE mac[6], UINT dhcp, const char *ip,
                                   const char *mask, const char *gw, const char *srv,
                                   const char *dns1, DWORD oper_st, DWORD speed) {
    if (g_sim_adapt_cnt >= MAX_SIM_ADAPTS) return NULL;
    SimAdapter *a = &g_sim_adapts[g_sim_adapt_cnt++];
    memset(a, 0, sizeof(*a));
    a->used = 1;
    a->index = idx;
    a->type = MIB_IF_TYPE_ETHERNET;
    strncpy(a->guid, guid, sizeof(a->guid) - 1);
    strncpy(a->desc, desc, sizeof(a->desc) - 1);
    memcpy(a->mac, mac, 6);
    a->dhcp_enabled = dhcp;
    if (ip)   strncpy(a->ip, ip, sizeof(a->ip) - 1);
    if (mask) strncpy(a->mask, mask, sizeof(a->mask) - 1);
    if (gw)   strncpy(a->gw, gw, sizeof(a->gw) - 1);
    if (srv)  strncpy(a->dhcp_srv, srv, sizeof(a->dhcp_srv) - 1);
    if (dns1) strncpy(a->dns1, dns1, sizeof(a->dns1) - 1);
    a->lease_obt = dhcp ? 1700000000 : 0;
    a->lease_exp = dhcp ? 1700086400 : 0;
    a->admin_st = MIB_IF_ADMIN_STATUS_UP;
    a->oper_st = oper_st;
    a->speed = speed;
    a->mtu = 1500u;
    a->rx_pkts = 120u;
    a->tx_pkts = 95u;
    a->autoconf_en = 1u;
    return a;
}

/* ---------------- Win32 / API Shims Called by gxpnet.c ---------------- */

static int gxp_e2e_write_stdout(const char *data, DWORD len) {
    if (g_stdout_len + len >= sizeof(g_stdout_cap)) return 0;
    memcpy(g_stdout_cap + g_stdout_len, data, len);
    g_stdout_len += len;
    g_stdout_cap[g_stdout_len] = '\0';
    return 1;
}

static int gxp_e2e_write_file(const char *path, const char *data, DWORD len) {
    strncpy(g_file_path_cap, path, sizeof(g_file_path_cap) - 1);
    if (len >= sizeof(g_file_cap)) return 0;
    memcpy(g_file_cap, data, len);
    g_file_len = len;
    g_file_cap[len] = '\0';
    return 1;
}

static int gxp_e2e_file_exists(const char *path) {
    for (int i = 0; i < g_sim_file_cnt; i++) {
        if (sim_ieq(g_sim_files[i], path)) return 1;
    }
    return 0;
}

static void *gxp_e2e_alloc(DWORD bytes) { return calloc(1u, bytes); }
static void  gxp_e2e_free(void *p) { free(p); }
static int   gxp_e2e_cfgmgr_available(void) { return g_sim_cfgmgr_ok; }
static int   gxp_e2e_iphlp_available(void) { return g_sim_iphlp_ok; }
static int   gxp_e2e_can_renew(int need_rel) { (void)need_rel; return g_sim_can_renew; }

static DWORD gxp_e2e_query_devnode(char *inst_id, DWORD *out_st, DWORD *out_pr) {
    for (int i = 0; i < g_sim_node_cnt; i++) {
        if (sim_ieq(g_sim_nodes[i].inst_id, inst_id)) {
            *out_st = g_sim_nodes[i].status;
            *out_pr = g_sim_nodes[i].problem;
            return 0u; /* CR_SUCCESS */
        }
    }
    return 0x0Du; /* CR_NO_SUCH_DEVNODE */
}

static ULONG gxp_e2e_get_adapters_info(PIP_ADAPTER_INFO buf, PULONG sz) {
    ULONG need = (ULONG)(g_sim_adapt_cnt > 0 ? (size_t)g_sim_adapt_cnt * sizeof(IP_ADAPTER_INFO) : sizeof(IP_ADAPTER_INFO));
    if (g_sim_adapt_cnt == 0) return 232u; /* ERROR_NO_DATA */
    if (*sz < need) { *sz = need; return ERROR_BUFFER_OVERFLOW; }
    memset(buf, 0, need);
    for (int i = 0; i < g_sim_adapt_cnt; i++) {
        SimAdapter *s = &g_sim_adapts[i];
        IP_ADAPTER_INFO *d = &buf[i];
        d->Next = (i + 1 < g_sim_adapt_cnt) ? &buf[i + 1] : NULL;
        d->Index = s->index;
        d->Type = s->type;
        strncpy(d->AdapterName, s->guid, sizeof(d->AdapterName) - 1);
        strncpy(d->Description, s->desc, sizeof(d->Description) - 1);
        d->AddressLength = 6u;
        memcpy(d->Address, s->mac, 6);
        d->DhcpEnabled = s->dhcp_enabled;
        strncpy(d->IpAddressList.IpAddress.String, s->ip, 15);
        strncpy(d->IpAddressList.IpMask.String, s->mask, 15);
        strncpy(d->GatewayList.IpAddress.String, s->gw, 15);
        strncpy(d->DhcpServer.IpAddress.String, s->dhcp_srv, 15);
        d->LeaseObtained = s->lease_obt;
        d->LeaseExpires = s->lease_exp;
    }
    return ERROR_SUCCESS;
}

static DWORD gxp_e2e_get_if_entry(PMIB_IFROW row) {
    for (int i = 0; i < g_sim_adapt_cnt; i++) {
        if (g_sim_adapts[i].index == row->dwIndex) {
            SimAdapter *s = &g_sim_adapts[i];
            row->dwType = s->type;
            row->dwMtu = s->mtu;
            row->dwSpeed = s->speed;
            row->dwAdminStatus = s->admin_st;
            row->dwOperStatus = s->oper_st;
            row->dwInUcastPkts = s->rx_pkts;
            row->dwOutUcastPkts = s->tx_pkts;
            row->dwInErrors = s->rx_err;
            row->dwOutErrors = s->tx_err;
            return NO_ERROR;
        }
    }
    return ERROR_FILE_NOT_FOUND;
}

static DWORD gxp_e2e_get_interface_info(PIP_INTERFACE_INFO buf, PULONG sz) {
    ULONG need = (ULONG)(sizeof(LONG) + (size_t)(g_sim_adapt_cnt > 0 ? g_sim_adapt_cnt : 1) * sizeof(IP_ADAPTER_INDEX_MAP));
    if (*sz < need) { *sz = need; return ERROR_INSUFFICIENT_BUFFER; }
    memset(buf, 0, need);
    buf->NumAdapters = g_sim_adapt_cnt;
    for (int i = 0; i < g_sim_adapt_cnt; i++) {
        char tmp[128];
        buf->Adapter[i].Index = g_sim_adapts[i].index;
        snprintf(tmp, sizeof(tmp), "\\DEVICE\\TCPIP_%s", g_sim_adapts[i].guid);
        for (size_t j = 0; j < strlen(tmp) && j + 1 < MAX_ADAPTER_NAME; j++) {
            buf->Adapter[i].Name[j] = (WCHAR)(unsigned char)tmp[j];
        }
    }
    return NO_ERROR;
}

static DWORD gxp_e2e_get_per_adapter_info(ULONG idx, PIP_PER_ADAPTER_INFO buf, PULONG sz) {
    ULONG need = (ULONG)(sizeof(IP_PER_ADAPTER_INFO) + sizeof(IP_ADDR_STRING));
    if (*sz < need) { *sz = need; return ERROR_BUFFER_OVERFLOW; }
    for (int i = 0; i < g_sim_adapt_cnt; i++) {
        if (g_sim_adapts[i].index == idx) {
            SimAdapter *s = &g_sim_adapts[i];
            memset(buf, 0, need);
            buf->AutoconfigEnabled = s->autoconf_en;
            buf->AutoconfigActive = s->autoconf_act;
            strncpy(buf->DnsServerList.IpAddress.String, s->dns1, 15);
            if (s->dns2[0] != '\0') {
                IP_ADDR_STRING *next = (IP_ADDR_STRING *)(buf + 1);
                buf->DnsServerList.Next = next;
                strncpy(next->IpAddress.String, s->dns2, 15);
            }
            return ERROR_SUCCESS;
        }
    }
    return ERROR_FILE_NOT_FOUND;
}

static DWORD gxp_e2e_ip_release(PIP_ADAPTER_INDEX_MAP map) {
    g_release_calls++;
    g_last_release_idx = map->Index;
    if (g_force_release_err != NO_ERROR) return g_force_release_err;
    for (int i = 0; i < g_sim_adapt_cnt; i++) {
        if (g_sim_adapts[i].index == map->Index) {
            strcpy(g_sim_adapts[i].ip, "0.0.0.0");
            strcpy(g_sim_adapts[i].mask, "0.0.0.0");
            strcpy(g_sim_adapts[i].gw, "");
            g_sim_adapts[i].lease_obt = 0;
            g_sim_adapts[i].lease_exp = 0;
            return NO_ERROR;
        }
    }
    return ERROR_FILE_NOT_FOUND;
}

static DWORD gxp_e2e_ip_renew(PIP_ADAPTER_INDEX_MAP map) {
    g_renew_calls++;
    g_last_renew_idx = map->Index;
    for (size_t j = 0; j < sizeof(g_last_renew_name) - 1; j++) {
        g_last_renew_name[j] = (char)(map->Name[j] & 0x7Fu);
        if (map->Name[j] == 0u) break;
    }
    g_last_renew_name[sizeof(g_last_renew_name) - 1] = '\0';
    if (g_force_renew_err != NO_ERROR) return g_force_renew_err;
    for (int i = 0; i < g_sim_adapt_cnt; i++) {
        if (g_sim_adapts[i].index == map->Index && g_renew_grants_lease) {
            strcpy(g_sim_adapts[i].ip, g_renew_new_ip);
            strcpy(g_sim_adapts[i].mask, g_renew_new_mask);
            strcpy(g_sim_adapts[i].gw, g_renew_new_gw);
            strcpy(g_sim_adapts[i].dhcp_srv, g_renew_new_srv);
            strcpy(g_sim_adapts[i].dns1, g_renew_new_dns);
            g_sim_adapts[i].lease_obt = 1700001000;
            g_sim_adapts[i].lease_exp = 1700087400;
            g_sim_adapts[i].autoconf_act = 0u;
            g_sim_adapts[i].oper_st = MIB_IF_OPER_STATUS_OPERATIONAL;
            return NO_ERROR;
        }
    }
    return NO_ERROR;
}

static BOOL GetVersionExA(OSVERSIONINFOA *v) { *v = g_sim_os; return TRUE; }
static UINT GetWindowsDirectoryA(char *buf, UINT sz) {
    strncpy(buf, g_sim_windir, sz - 1); buf[sz - 1] = '\0'; return (UINT)strlen(buf);
}
static UINT GetSystemDirectoryA(char *buf, UINT sz) {
    strncpy(buf, g_sim_sysdir, sz - 1); buf[sz - 1] = '\0'; return (UINT)strlen(buf);
}

static LONG RegOpenKeyExA(HKEY root, const char *sub, DWORD opt, DWORD sam, HKEY *out) {
    (void)opt; (void)sam;
    char full[320];
    if (root == HKEY_LOCAL_MACHINE) {
        strncpy(full, sub, sizeof(full) - 1); full[sizeof(full) - 1] = '\0';
    } else {
        OpenKey *par = (OpenKey *)root;
        root = par->root;
        snprintf(full, sizeof(full), "%s\\%s", par->path, sub);
    }
    int found = 0;
    for (int i = 0; i < g_sim_key_cnt; i++) {
        if (g_sim_keys[i].root == root && sim_ieq(g_sim_keys[i].path, full)) { found = 1; break; }
    }
    if (!found) return ERROR_FILE_NOT_FOUND;
    for (int i = 0; i < MAX_SIM_HANDLES; i++) {
        if (!g_open_keys[i].used) {
            g_open_keys[i].used = 1;
            g_open_keys[i].root = root;
            strncpy(g_open_keys[i].path, full, sizeof(g_open_keys[i].path) - 1);
            *out = (HKEY)&g_open_keys[i];
            return ERROR_SUCCESS;
        }
    }
    return ERROR_FILE_NOT_FOUND;
}

static LONG RegCloseKey(HKEY k) {
    OpenKey *o = (OpenKey *)k;
    if (o) o->used = 0;
    return ERROR_SUCCESS;
}

static LONG RegQueryValueExA(HKEY k, const char *name, DWORD *rsv, DWORD *type, LPBYTE data, DWORD *sz) {
    (void)rsv;
    OpenKey *o = (OpenKey *)k;
    for (int i = 0; i < g_sim_val_cnt; i++) {
        if (g_sim_vals[i].root == o->root && sim_ieq(g_sim_vals[i].path, o->path) &&
            sim_ieq(g_sim_vals[i].name, name)) {
            if (type) *type = g_sim_vals[i].type;
            if (g_sim_vals[i].len > *sz) return 234L;
            memcpy(data, g_sim_vals[i].data, g_sim_vals[i].len);
            *sz = g_sim_vals[i].len;
            return ERROR_SUCCESS;
        }
    }
    return ERROR_FILE_NOT_FOUND;
}

static LONG RegEnumKeyExA(HKEY k, DWORD idx, char *name, DWORD *name_len,
                          DWORD *rsv, char *cls, DWORD *cls_len, void *ft) {
    (void)rsv; (void)cls; (void)cls_len; (void)ft;
    OpenKey *o = (OpenKey *)k;
    size_t plen = strlen(o->path);
    DWORD seen = 0u;
    for (int i = 0; i < g_sim_key_cnt; i++) {
        if (g_sim_keys[i].root != o->root) continue;
        if (strlen(g_sim_keys[i].path) <= plen + 1) continue;
        if (strncasecmp(g_sim_keys[i].path, o->path, plen) != 0) continue;
        if (g_sim_keys[i].path[plen] != '\\') continue;
        const char *rest = g_sim_keys[i].path + plen + 1;
        if (strchr(rest, '\\') != NULL) continue;
        if (seen == idx) {
            size_t rlen = strlen(rest);
            if (rlen + 1 > *name_len) return 234L;
            memcpy(name, rest, rlen + 1);
            *name_len = (DWORD)rlen;
            return ERROR_SUCCESS;
        }
        seen++;
    }
    return ERROR_NO_MORE_ITEMS;
}

#define GXPNET_HOST_E2E 1
#include "gxpnet.c"

/* ---------------- Scenario Helpers & Assertions ---------------- */

static const BYTE MAC_GLOBAL[6] = { 0xACu, 0xDEu, 0x48u, 0x11u, 0x22u, 0x33u };
static const BYTE MAC_LOCAL[6]  = { 0x52u, 0x54u, 0x00u, 0x12u, 0x34u, 0x56u };
static const char GUID_PCNET[]  = "{DEADBEEF-1234-5678-9ABC-DEF012345678}";
static const char GUID_PCNET2[] = "{CAFEBABE-2222-3333-4444-555566667777}";
static const char GUID_OTHER[]  = "{11112222-3333-4444-5555-666677778888}";

static int has_line(const char *buf, const char *needle) {
    const char *p = strstr(buf, needle);
    if (!p) return 0;
    if (p != buf && p[-1] != '\n') return 0;
    char end = p[strlen(needle)];
    return end == '\0' || end == '\r' || end == '\n';
}

static int assert_no_pii(const char *buf) {
    const char *forbidden[] = {
        "AC:DE:48", "AC-DE-48", "ACDE48", "52:54:00", "52-54-00",
        "192.168.42.77", "192.168.42.1", "192.168.42.2", "192.168.42.53",
        "10.13.37.99", "169.254.12.34", "8.8.4.4", "255.255.255.0",
        "DEADBEEF", "CAFEBABE", "11112222", "4&1A2B3C4D",
        "AliceSecret", "SecretCorp", "ALICE-LAPTOP", "secret.corp.local",
        "C:\\WINDOWS", "C:\\WINNT", "Documents and Settings"
    };
    for (size_t i = 0; i < sizeof(forbidden)/sizeof(forbidden[0]); i++) {
        if (strstr(buf, forbidden[i]) != NULL) return 0;
    }
    return 1;
}

static void setup_pcnet_ready(int win2k) {
    sim_reset();
    if (win2k) sim_set_win2k_sp4();
    sim_add_nt5_inbox_files(win2k);
    sim_add_services_default(1u, 2u);
    sim_set_sz(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\PCnet", "ImagePath",
               win2k ? "system32\\DRIVERS\\pcntn5m.sys" : "system32\\DRIVERS\\pcntpci5.sys");
    sim_add_pci_dev("VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "4&1A2B3C4D&0&18",
                    "Net", "PCnet", "{4D36E972-E325-11CE-BFC1-08002BE10318}\\0001",
                    "PCI\\VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "PCI\\CC_020000",
                    0u, 1, GXP_DN_STARTED, 0u);
    sim_add_net_class("0001", GUID_PCNET, win2k ? "netamd.inf" : "netamd2.inf", "PCNet5");
    {
        const char *g[1] = { GUID_PCNET };
        sim_bind_tcpip(g, 1);
    }
    sim_add_adapter(7u, GUID_PCNET, "AMD PCNET Family PCI Ethernet Adapter",
                    MAC_GLOBAL, 1u, "192.168.42.77", "255.255.255.0",
                    "192.168.42.1", "192.168.42.2", "192.168.42.53",
                    MIB_IF_OPER_STATUS_OPERATIONAL, 100000000u);
}

static DWORD run_cmd(const char *cmd) {
    g_stdout_len = 0u; g_stdout_cap[0] = '\0';
    g_file_len = 0u; g_file_cap[0] = '\0'; g_file_path_cap[0] = '\0';
    return RunGxpNet(cmd);
}

static void print_json_escaped(const char *s) {
    putchar('"');
    for (; *s; s++) {
        if (*s == '"') fputs("\\\"", stdout);
        else if (*s == '\\') fputs("\\\\", stdout);
        else if (*s == '\r') fputs("\\r", stdout);
        else if (*s == '\n') fputs("\\n", stdout);
        else putchar(*s);
    }
    putchar('"');
}

static int g_sc_idx = 0;
static int g_all_ok = 1;

static void emit_scenario(const char *id, int ok, const char *tier, const char *reason,
                          const char *detail) {
    if (!ok) g_all_ok = 0;
    if (g_sc_idx++ > 0) fputs(",\n", stdout);
    fputs("    {\"id\": ", stdout); print_json_escaped(id);
    printf(", \"pass\": %s, \"tier\": ", ok ? "true" : "false");
    print_json_escaped(tier ? tier : "");
    fputs(", \"reason\": ", stdout); print_json_escaped(reason ? reason : "");
    fputs(", \"detail\": ", stdout); print_json_escaped(detail ? detail : "");
    fputs("}", stdout);
}

int main(void) {
    fputs("{\n  \"scenarios\": [\n", stdout);

    /* 1. Windows 2000 SP4 + live PCnet 1022:2000 inbox (netamd.inf/pcntn5m.sys) + DHCP ready */
    setup_pcnet_ready(1);
    {
        DWORD rc = run_cmd("GXPNET.EXE");
        int ok = rc == 0u &&
                 has_line(g_stdout_cap, "OS_EDITION=WIN2000_SP4") &&
                 has_line(g_stdout_cap, "PCI_ID=1022:2000") &&
                 has_line(g_stdout_cap, "PCI_SUBSYS_MATCH=EXACT_PCNET_20001022") &&
                 has_line(g_stdout_cap, "PCI_REV_MATCH=EXACT_REV_02") &&
                 has_line(g_stdout_cap, "DRIVER_MATCH=INBOX_PCNET_PCNTN5M") &&
                 has_line(g_stdout_cap, "INF_MATCH=netamd.inf") &&
                 has_line(g_stdout_cap, "TCPIP_BIND_STATE=BOUND") &&
                 has_line(g_stdout_cap, "MAC_STATE=VALID_UNICAST_GLOBAL") &&
                 has_line(g_stdout_cap, "LINK_STATE=UP") &&
                 has_line(g_stdout_cap, "IPV4_SCOPE=RFC1918_192_168") &&
                 has_line(g_stdout_cap, "IPV4_PREFIX_LEN=24") &&
                 has_line(g_stdout_cap, "GATEWAY_PRESENT=YES") &&
                 has_line(g_stdout_cap, "DNS_COUNT=1") &&
                 has_line(g_stdout_cap, "DHCP_LEASE_STATE=ACTIVE") &&
                 has_line(g_stdout_cap, "DHCP_LEASE_DURATION_SEC=86400") &&
                 has_line(g_stdout_cap, "NET_TIER=TIER_READY_IP_DHCP") &&
                 has_line(g_stdout_cap, "RESULT=READY") &&
                 g_renew_calls == 0 && g_release_calls == 0 &&
                 assert_no_pii(g_stdout_cap);
        emit_scenario("win2000_sp4_pcnet_ready_dhcp", ok, g_snap.net_tier, g_snap.reason,
                      "Win2000 SP4 PCnet 1022:2000 inbox (netamd.inf/pcntn5m.sys) ready with RFC1918 DHCP lease and zero PII");
    }

    /* 2. Windows XP SP3 + live PCnet 1022:2000 inbox (netamd2.inf/pcntpci5.sys) + DHCP ready */
    setup_pcnet_ready(0);
    {
        DWORD rc = run_cmd("GXPNET.EXE /probe");
        int ok = rc == 0u &&
                 has_line(g_stdout_cap, "OS_EDITION=WINXP_SP3") &&
                 has_line(g_stdout_cap, "DRIVER_MATCH=INBOX_PCNET_PCNTPCI5") &&
                 has_line(g_stdout_cap, "INF_MATCH=netamd2.inf") &&
                 has_line(g_stdout_cap, "NET_TIER=TIER_READY_IP_DHCP") &&
                 has_line(g_stdout_cap, "RESULT=READY") &&
                 g_renew_calls == 0 && assert_no_pii(g_stdout_cap);
        emit_scenario("winxp_sp3_pcnet_ready_dhcp", ok, g_snap.net_tier, g_snap.reason,
                      "WinXP SP3 PCnet 1022:2000 inbox ready (netamd2.inf AddService=PCnet, Ndi=PCNet5, pcntpci5.sys)");
    }

    /* 3. Windows XP SP3 + stock AuroraCsm e1000 8086:100E unbound (no inbox driver) */
    sim_reset();
    sim_add_nt5_inbox_files(0);
    sim_add_services_default(1u, 2u);
    sim_add_pci_dev("VEN_8086&DEV_100E&SUBSYS_001E8086&REV_03", "4&1A2B3C4D&0&18",
                    "", "", "",
                    "PCI\\VEN_8086&DEV_100E&SUBSYS_001E8086&REV_03", "PCI\\CC_020000",
                    GXP_CFGFLAG_FAILEDINSTALL, 1, GXP_DN_HAS_PROBLEM, 28u);
    {
        DWORD rc = run_cmd("GXPNET.EXE");
        int ok = rc == 1u &&
                 has_line(g_stdout_cap, "PCI_ID=8086:100E") &&
                 has_line(g_stdout_cap, "PCI_SUBSYS_MATCH=EXACT_E1000_001E8086") &&
                 has_line(g_stdout_cap, "PCI_REV_MATCH=EXACT_REV_03") &&
                 has_line(g_stdout_cap, "PNP_STATE=LIVE_PROBLEM") &&
                 has_line(g_stdout_cap, "PNP_PROBLEM=28") &&
                 has_line(g_stdout_cap, "NET_TIER=TIER_E1000_NO_INBOX_DRIVER") &&
                 strstr(g_stdout_cap, "UsePcnet=1") != NULL &&
                 assert_no_pii(g_stdout_cap);
        emit_scenario("winxp_sp3_e1000_no_inbox_driver", ok, g_snap.net_tier, g_snap.reason,
                      "Flags stock AuroraCsm 8086:100E Problem 28 and guides UsePcnet=1 or OOB Intel driver");
    }

    /* 4. Windows 2000 SP4 + PCnet 1022:2000 unbound: netamd.inf + driver.cab (pre-install) vs missing */
    sim_reset();
    sim_set_win2k_sp4();
    sim_add_file("C:\\WINNT\\inf\\netamd.inf");
    sim_add_file("C:\\WINNT\\Driver Cache\\i386\\driver.cab");
    sim_add_services_default(1u, 2u);
    sim_add_pci_dev("VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "4&1A2B3C4D&0&18",
                    "", "", "",
                    "PCI\\VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "PCI\\CC_020000",
                    GXP_CFGFLAG_FAILEDINSTALL, 1, GXP_DN_HAS_PROBLEM, 28u);
    {
        DWORD rc1 = run_cmd("GXPNET.EXE");
        int ok1 = rc1 == 1u &&
                  has_line(g_stdout_cap, "NET_TIER=TIER_PCNET_UNBOUND_INBOX_AVAILABLE") &&
                  has_line(g_stdout_cap, "REASON=PCNET_NEEDS_INBOX_NETAMD_INSTALL") &&
                  has_line(g_stdout_cap, "INBOX_NETAMD_INF=YES") &&
                  has_line(g_stdout_cap, "INBOX_DRIVER_CAB=YES") &&
                  strstr(g_stdout_cap, "netamd.inf / pcntn5m.sys") != NULL;
        g_sim_file_cnt = 0; /* Remove inbox files */
        DWORD rc2 = run_cmd("GXPNET.EXE");
        int ok2 = rc2 == 1u &&
                  has_line(g_stdout_cap, "NET_TIER=TIER_PCNET_INBOX_FILES_MISSING");
        emit_scenario("win2000_sp4_pcnet_unbound_inbox_check", ok1 && ok2, g_snap.net_tier, g_snap.reason,
                      "Distinguishes Win2000 PCnet Problem 28 with netamd.inf+driver.cab present vs missing");
    }

    /* 5. Stale/ghost Enum\PCI entry must never be treated as live or renewed */
    sim_reset();
    sim_add_nt5_inbox_files(0);
    sim_add_services_default(1u, 2u);
    sim_add_pci_dev("VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "4&1A2B3C4D&0&18",
                    "Net", "PCnet", "{4D36E972-E325-11CE-BFC1-08002BE10318}\\0001",
                    "PCI\\VEN_1022&DEV_2000", "PCI\\CC_020000",
                    0u, 0 /* NOT live in CfgMgr32 */, 0u, 0u);
    {
        DWORD rc = run_cmd("GXPNET.EXE /renew");
        int ok = rc == 1u &&
                 has_line(g_stdout_cap, "LIVE_PCNET_COUNT=0") &&
                 has_line(g_stdout_cap, "STALE_NIC_COUNT=1") &&
                 has_line(g_stdout_cap, "NET_TIER=TIER_NO_NIC_FOUND") &&
                 has_line(g_stdout_cap, "REASON=ONLY_STALE_PCI_ENTRIES") &&
                 has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_NO_TARGET_ADAPTER") &&
                 g_renew_calls == 0;
        emit_scenario("ghost_stale_pci_ignored", ok, g_snap.net_tier, g_snap.reason,
                      "Phantom Enum\\PCI NIC counted as stale and refused for renewal");
    }

    /* 6. Live started PCnet with TCP/IP unbound -> refuses renewal */
    sim_reset();
    sim_add_nt5_inbox_files(0);
    sim_add_services_default(1u, 2u);
    sim_add_pci_dev("VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "4&1A2B3C4D&0&18",
                    "Net", "PCnet", "{4D36E972-E325-11CE-BFC1-08002BE10318}\\0001",
                    "PCI\\VEN_1022&DEV_2000", "PCI\\CC_020000",
                    0u, 1, GXP_DN_STARTED, 0u);
    sim_add_net_class("0001", GUID_PCNET, "netamd2.inf", "PCNet5");
    {
        const char *g[1] = { GUID_OTHER };
        sim_bind_tcpip(g, 1);
    }
    {
        DWORD rc = run_cmd("GXPNET.EXE /renew");
        int ok = rc == 1u &&
                 has_line(g_stdout_cap, "TCPIP_BIND_STATE=UNBOUND") &&
                 has_line(g_stdout_cap, "NET_TIER=TIER_DRIVER_STARTED_TCPIP_UNBOUND") &&
                 has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_TCPIP_UNBOUND") &&
                 g_renew_calls == 0;
        emit_scenario("tcpip_unbound_refuses_renew", ok, g_snap.net_tier, g_snap.reason,
                      "Started PCnet without Tcpip\\Linkage binding detected and renewal refused");
    }

    /* 7. Link DOWN refuses default /renew, allows /renew /force-link */
    setup_pcnet_ready(0);
    g_sim_adapts[0].oper_st = MIB_IF_OPER_STATUS_DISCONNECTED;
    strcpy(g_sim_adapts[0].ip, "0.0.0.0");
    strcpy(g_sim_adapts[0].gw, "");
    {
        DWORD rc1 = run_cmd("GXPNET.EXE /renew");
        int ok1 = rc1 == 1u &&
                  has_line(g_stdout_cap, "LINK_STATE=DOWN") &&
                  has_line(g_stdout_cap, "NET_TIER=TIER_DRIVER_BOUND_LINK_DOWN") &&
                  has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_LINK_DOWN") &&
                  g_renew_calls == 0;
        DWORD rc2 = run_cmd("GXPNET.EXE /renew /force-link");
        int ok2 = rc2 == 0u &&
                  has_line(g_stdout_cap, "RENEW_STATUS=OK") &&
                  has_line(g_stdout_cap, "NET_TIER=TIER_READY_IP_DHCP") &&
                  g_renew_calls == 1 && g_last_renew_idx == 7u;
        emit_scenario("link_down_gate_and_force_link", ok1 && ok2, g_snap.net_tier, g_snap.reason,
                      "Link-down refuses default /renew and allows explicit /force-link override");
    }

    /* 8. APIPA fallback + multi-adapter targeted renewal (must touch ONLY PCnet idx 7) */
    sim_reset();
    sim_set_win2k_sp4();
    sim_add_nt5_inbox_files(1);
    sim_add_services_default(1u, 2u);
    sim_set_sz(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\PCnet", "ImagePath",
               "system32\\DRIVERS\\pcntn5m.sys");
    sim_add_pci_dev("VEN_10EC&DEV_8139&SUBSYS_813910EC&REV_10", "4&AAAA&0&20",
                    "Net", "RTL8139", "{4D36E972-E325-11CE-BFC1-08002BE10318}\\0000",
                    "PCI\\VEN_10EC&DEV_8139", "PCI\\CC_020000",
                    0u, 1, GXP_DN_STARTED, 0u);
    sim_add_net_class("0000", GUID_OTHER, "netrtl.inf", "RTL8139");
    sim_add_pci_dev("VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "4&1A2B3C4D&0&18",
                    "Net", "PCnet", "{4D36E972-E325-11CE-BFC1-08002BE10318}\\0001",
                    "PCI\\VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "PCI\\CC_020000",
                    0u, 1, GXP_DN_STARTED, 0u);
    sim_add_net_class("0001", GUID_PCNET, "netamd.inf", "PCNet5");
    {
        const char *g[2] = { GUID_OTHER, GUID_PCNET };
        sim_bind_tcpip(g, 2);
    }
    sim_add_adapter(3u, GUID_OTHER, "Unrelated NIC", MAC_LOCAL, 1u,
                    "10.13.37.99", "255.0.0.0", "10.0.0.1", "10.0.0.2", "8.8.4.4",
                    MIB_IF_OPER_STATUS_OPERATIONAL, 100000000u);
    {
        SimAdapter *pc = sim_add_adapter(7u, GUID_PCNET, "AMD PCNET", MAC_LOCAL, 1u,
                                         "169.254.12.34", "255.255.0.0", "", "255.255.255.255", "",
                                         MIB_IF_OPER_STATUS_OPERATIONAL, 10000000u);
        pc->autoconf_act = 1u;
        pc->lease_obt = 0; pc->lease_exp = 0;
    }
    {
        DWORD rc1 = run_cmd("GXPNET.EXE");
        int ok1 = rc1 == 1u &&
                  has_line(g_stdout_cap, "IPV4_SCOPE=APIPA_LINK_LOCAL") &&
                  has_line(g_stdout_cap, "IPV4_CONFIGURED=NO") &&
                  has_line(g_stdout_cap, "DHCP_LEASE_STATE=APIPA_FALLBACK") &&
                  has_line(g_stdout_cap, "NET_TIER=TIER_LINK_UP_NO_IP") &&
                  g_renew_calls == 0 && assert_no_pii(g_stdout_cap);
        DWORD rc2 = run_cmd("GXPNET.EXE /renew");
        int ok2 = rc2 == 0u &&
                  g_renew_calls == 1 && g_release_calls == 0 &&
                  g_last_renew_idx == 7u &&
                  strstr(g_last_renew_name, GUID_PCNET) != NULL &&
                  has_line(g_stdout_cap, "RENEW_STATUS=OK") &&
                  has_line(g_stdout_cap, "RENEW_BEFORE_IPV4_SCOPE=APIPA_LINK_LOCAL") &&
                  has_line(g_stdout_cap, "RENEW_AFTER_IPV4_SCOPE=RFC1918_192_168") &&
                  has_line(g_stdout_cap, "NET_TIER=TIER_READY_IP_DHCP") &&
                  assert_no_pii(g_stdout_cap);
        emit_scenario("apipa_and_targeted_multi_adapter_renew", ok1 && ok2, g_snap.net_tier, g_snap.reason,
                      "Targets exact PCnet GUID+index 7 while leaving unrelated adapter index 3 untouched");
    }

    /* 9. Opt-in /release-renew executes release then renew on targeted adapter */
    setup_pcnet_ready(0);
    {
        DWORD rc = run_cmd("GXPNET.EXE /release-renew");
        int ok = rc == 0u &&
                 g_release_calls == 1 && g_renew_calls == 1 &&
                 g_last_release_idx == 7u && g_last_renew_idx == 7u &&
                 has_line(g_stdout_cap, "RENEW_STATUS=OK") &&
                 has_line(g_stdout_cap, "RENEW_RELEASE_WIN32_ERR=0") &&
                 has_line(g_stdout_cap, "RENEW_WIN32_ERR=0") &&
                 assert_no_pii(g_stdout_cap);
        emit_scenario("targeted_release_renew", ok, g_snap.net_tier, g_snap.reason,
                      "Executes IpReleaseAddress then IpRenewAddress on exact matched adapter");
    }

    /* 10. Static IP: ready on probe, REFUSED on /renew */
    setup_pcnet_ready(0);
    g_sim_adapts[0].dhcp_enabled = 0u;
    g_sim_adapts[0].dhcp_srv[0] = '\0';
    g_sim_adapts[0].lease_obt = 0; g_sim_adapts[0].lease_exp = 0;
    {
        DWORD rc1 = run_cmd("GXPNET.EXE");
        int ok1 = rc1 == 0u &&
                  has_line(g_stdout_cap, "DHCP_ENABLED=NO") &&
                  has_line(g_stdout_cap, "DHCP_LEASE_STATE=STATIC") &&
                  has_line(g_stdout_cap, "NET_TIER=TIER_READY_IP_STATIC");
        DWORD rc2 = run_cmd("GXPNET.EXE /renew");
        int ok2 = rc2 == 1u &&
                  has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_STATIC_IP") &&
                  g_renew_calls == 0;
        emit_scenario("static_ip_ready_and_renew_refused", ok1 && ok2, g_snap.net_tier, g_snap.reason,
                      "Reports static IP ready and fails closed on /renew without touching static config");
    }

    /* 11. Disabled Dhcp service refuses renewal */
    sim_reset();
    sim_add_nt5_inbox_files(0);
    sim_add_services_default(1u, 4u /* DISABLED */);
    sim_add_pci_dev("VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "4&1A2B3C4D&0&18",
                    "Net", "PCnet", "{4D36E972-E325-11CE-BFC1-08002BE10318}\\0001",
                    "PCI\\VEN_1022&DEV_2000", "PCI\\CC_020000",
                    0u, 1, GXP_DN_STARTED, 0u);
    sim_add_net_class("0001", GUID_PCNET, "netamd2.inf", "PCNet5");
    { const char *g[1] = { GUID_PCNET }; sim_bind_tcpip(g, 1); }
    sim_add_adapter(7u, GUID_PCNET, "AMD PCNET", MAC_LOCAL, 1u,
                    "0.0.0.0", "0.0.0.0", "", "", "",
                    MIB_IF_OPER_STATUS_OPERATIONAL, 100000000u);
    {
        DWORD rc = run_cmd("GXPNET.EXE /renew");
        int ok = rc == 1u &&
                 has_line(g_stdout_cap, "DHCP_SERVICE_START=DISABLED") &&
                 has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_DHCP_SERVICE_DISABLED") &&
                 g_renew_calls == 0;
        emit_scenario("dhcp_service_disabled_refuses_renew", ok, g_snap.net_tier, g_snap.reason,
                      "Detects disabled Dhcp service and refuses renewal");
    }

    /* 12. Ambiguous dual PCnet adapters refuse renewal */
    setup_pcnet_ready(0);
    sim_add_pci_dev("VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "4&9999&0&28",
                    "Net", "PCnet", "{4D36E972-E325-11CE-BFC1-08002BE10318}\\0002",
                    "PCI\\VEN_1022&DEV_2000", "PCI\\CC_020000",
                    0u, 1, GXP_DN_STARTED, 0u);
    sim_add_net_class("0002", GUID_PCNET2, "netamd2.inf", "PCNet5");
    {
        DWORD rc = run_cmd("GXPNET.EXE /renew");
        int ok = rc == 1u &&
                 has_line(g_stdout_cap, "LIVE_PCNET_COUNT=2") &&
                 has_line(g_stdout_cap, "TARGET_AMBIGUOUS=YES") &&
                 has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_AMBIGUOUS_ADAPTER") &&
                 g_renew_calls == 0;
        emit_scenario("ambiguous_dual_pcnet_refuses_renew", ok, g_snap.net_tier, g_snap.reason,
                      "Fails closed with zero renewals when multiple live PCnet adapters exist");
    }

    /* 13. PnP problems (Code 12), Safe Mode, Non-NT5 OS, and Apple PCI storage guard */
    {
        int ok_all = 1;
        /* Code 12 conflict */
        sim_reset(); sim_add_nt5_inbox_files(0); sim_add_services_default(1u, 2u);
        sim_add_pci_dev("VEN_1022&DEV_2000&SUBSYS_20001022&REV_02", "4&1A2B3C4D&0&18",
                        "Net", "PCnet", "", "PCI\\VEN_1022&DEV_2000", "PCI\\CC_020000",
                        0u, 1, GXP_DN_HAS_PROBLEM, 12u);
        ok_all &= (run_cmd("GXPNET.EXE") == 1u &&
                   has_line(g_stdout_cap, "PNP_PROBLEM=12") &&
                   has_line(g_stdout_cap, "REASON=PNP_RESOURCE_CONFLICT_CODE_12"));

        /* Safe Mode minimal */
        setup_pcnet_ready(0);
        sim_set_dword(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\SafeBoot\\Option", "OptionValue", 1u);
        ok_all &= (run_cmd("GXPNET.EXE /renew") == 1u &&
                   has_line(g_stdout_cap, "BOOT_MODE=SAFE_MINIMAL") &&
                   has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_SAFE_MODE") &&
                   g_renew_calls == 0);

        /* Non-NT5 (Win98 SE) */
        sim_reset();
        g_sim_os.dwPlatformId = VER_PLATFORM_WIN32_WINDOWS;
        g_sim_os.dwMajorVersion = 4u; g_sim_os.dwMinorVersion = 10u; g_sim_os.dwBuildNumber = 2222u;
        ok_all &= (run_cmd("GXPNET.EXE /renew") == 2u &&
                   has_line(g_stdout_cap, "NET_TIER=TIER_UNSUPPORTED_OS") &&
                   has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_UNSUPPORTED_OS") &&
                   g_renew_calls == 0);

        /* Apple PCI VEN_106B storage guard */
        setup_pcnet_ready(0);
        sim_add_pci_dev("VEN_106B&DEV_2005&SUBSYS_00000000&REV_00", "4&1111&0&08",
                        "DiskDrive", "", "", "PCI\\VEN_106B&DEV_2005", "",
                        0u, 1, GXP_DN_STARTED, 0u);
        ok_all &= (run_cmd("GXPNET.EXE /renew") == 2u &&
                   has_line(g_stdout_cap, "MAC_STORAGE_GUARD=FAIL_APPLE_PCI_EXPOSED") &&
                   has_line(g_stdout_cap, "NET_TIER=TIER_STORAGE_GUARD_FAIL") &&
                   has_line(g_stdout_cap, "RENEW_STATUS=REFUSED_STORAGE_GUARD") &&
                   g_renew_calls == 0);

        emit_scenario("pnp_problems_safemode_os_and_storage_guard", ok_all, g_snap.net_tier, g_snap.reason,
                      "Verifies Code 12, Safe Mode minimal, Win9x rejection, and Apple PCI 106B storage guard");
    }

    /* 14. Strict PII scrub torture test (stdout + /out:<user-path> file) */
    setup_pcnet_ready(0);
    strcpy(g_sim_adapts[0].desc, "SecretCorp ALICE-LAPTOP secret.corp.local NIC");
    strcpy(g_sim_adapts[0].dns2, "8.8.4.4");
    {
        DWORD rc = run_cmd("GXPNET.EXE /renew \"/out:C:\\Documents and Settings\\AliceSecret\\net.txt\"");
        int ok = rc == 0u &&
                 g_file_len > 0u &&
                 strcmp(g_file_path_cap, "C:\\Documents and Settings\\AliceSecret\\net.txt") == 0 &&
                 has_line(g_file_cap, "DNS_COUNT=2") &&
                 has_line(g_file_cap, "RENEW_STATUS=OK") &&
                 assert_no_pii(g_stdout_cap) &&
                 assert_no_pii(g_file_cap);
        emit_scenario("strict_privacy_pii_scrub_stdout_and_file", ok, g_snap.net_tier, g_snap.reason,
                      "Zero MAC, IP, DNS, DHCP server, GUID, PnP serial, hostname, or user path in stdout or /out file");
    }

    fputs("\n  ],\n  \"all_passed\": ", stdout);
    fputs(g_all_ok ? "true\n}\n" : "false\n}\n", stdout);
    return g_all_ok ? 0 : 1;
}
'''


def sha256_file(path: Path) -> str:
    return sha256(path.read_bytes()).hexdigest()


def parse_pe_imports(objdump: str, binary: Path):
    hdr = subprocess.run([objdump, "-p", str(binary)],
                         check=True, stdout=subprocess.PIPE, text=True).stdout
    imports = {}
    cur_dll = None
    for line in hdr.splitlines():
        m_dll = re.search(r"DLL Name:\s+(\S+)", line)
        if m_dll:
            cur_dll = m_dll.group(1)
            imports.setdefault(cur_dll, set())
            continue
        if cur_dll:
            m_sym = re.match(
                r"^\s+[0-9a-fA-F]+\s+(?:<none>|\d+)\s+[0-9a-fA-F]+\s+([A-Za-z0-9_@]+)\s*$",
                line,
            )
            if m_sym:
                imports[cur_dll].add(m_sym.group(1))
            elif re.match(r"^\s+[0-9a-fA-F]+\s+\d+\s+<none>", line):
                raise AssertionError(f"Unexpected ordinal-only import in {cur_dll}: {line.strip()}")
    return hdr, imports


def audit_pe_binary(binary: Path, cc32: str, objdump: str) -> dict:
    raw = binary.read_bytes()
    if raw[:2] != b"MZ":
        raise AssertionError("Missing MZ header")
    pe_off = struct.unpack_from("<I", raw, 0x3C)[0]
    if raw[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise AssertionError("Missing PE signature")
    machine, _nsect, timestamp, _psym, _nsym, opt_sz, _chars = struct.unpack_from(
        "<HHIIIHH", raw, pe_off + 4
    )
    if machine != 0x014C:
        raise AssertionError(f"Expected i386 machine 0x014c, got 0x{machine:04x}")
    if timestamp != 0:
        raise AssertionError(f"Expected deterministic zero timestamp, got {timestamp}")

    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", raw, opt_off)[0]
    if magic != 0x010B:
        raise AssertionError(f"Expected PE32 magic 0x010b, got 0x{magic:04x}")
    base_of_data = struct.unpack_from("<I", raw, opt_off + 24)[0]
    if base_of_data == 0:
        raise AssertionError("BaseOfData must be non-zero")
    maj_os, min_os = struct.unpack_from("<HH", raw, opt_off + 40)
    maj_sub, min_sub = struct.unpack_from("<HH", raw, opt_off + 48)
    subsystem, dll_chars = struct.unpack_from("<HH", raw, opt_off + 68)
    if (maj_os, min_os, maj_sub, min_sub) != (4, 0, 4, 0):
        raise AssertionError(
            f"Unexpected OS/Subsystem version {(maj_os, min_os, maj_sub, min_sub)}"
        )
    if subsystem != 3:
        raise AssertionError(f"Expected console subsystem 3, got {subsystem}")
    if (dll_chars & 0x0140) != 0:
        raise AssertionError(f"DYNAMIC_BASE/NX_COMPAT must be disabled, got 0x{dll_chars:04x}")

    hdr, imports = parse_pe_imports(objdump, binary)
    if set(imports.keys()) != set(WIN2000_EXPORTS.keys()):
        raise AssertionError(f"Unexpected static DLLs: {sorted(imports.keys())}")
    total_imports = 0
    for dll, syms in imports.items():
        extra = syms - WIN2000_EXPORTS[dll]
        if extra:
            raise AssertionError(f"Disallowed Win2000 import(s) in {dll}: {sorted(extra)}")
        total_imports += len(syms)
    if total_imports == 0:
        raise AssertionError("No imports parsed from PE32")

    dis = subprocess.run([objdump, "-d", str(binary)],
                         check=True, stdout=subprocess.PIPE, text=True).stdout
    bad_isa = re.findall(
        r"\b(?:cmov[a-z]+|rdtsc|cpuid|fcomi[a-z]*|fucomi[a-z]*|ud2|emms|sysenter|syscall|movd|movq|pxor|xmm[0-7]|mm[0-7])\b",
        dis, re.I,
    )
    if bad_isa:
        raise AssertionError(f"Disallowed non-i386/SIMD instructions: {bad_isa[:8]}")
    port_io = re.findall(r"\t(?:in[bwl]?|out[bwl]?|ins[bwd]?|outs[bwd]?)\s", dis, re.I)
    if port_io:
        raise AssertionError(f"Disallowed Ring-3 port I/O instructions: {port_io[:8]}")

    # Reproducibility check: rebuild into temp dir with identical flags.
    bin_hash = sha256_file(binary)
    with tempfile.TemporaryDirectory() as tmp:
        rebuilt = Path(tmp) / "GXPNET.EXE"
        subprocess.run(
            ["make", "-C", str(DIR), f"CC32={cc32}", f"OUT={rebuilt}", "all"],
            check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        rebuilt_hash = sha256_file(rebuilt)
        if rebuilt_hash != bin_hash:
            raise AssertionError(
                f"Non-deterministic build: {bin_hash} != {rebuilt_hash}"
            )

    return {
        "size_bytes": len(raw),
        "sha256": bin_hash,
        "reproducible_rebuild_match": True,
        "pe_machine": "0x014c",
        "pe_magic": "0x010b",
        "base_of_data": f"0x{base_of_data:08x}",
        "os_subsystem_version": "4.0",
        "subsystem": "Windows CUI",
        "static_dlls": sorted(imports.keys()),
        "static_import_count": total_imports,
        "static_imports": {k: sorted(v) for k, v in sorted(imports.items())},
        "port_io_instructions": 0,
        "non_i386_instructions": 0,
    }


def run_host_e2e(host_cc: str) -> dict:
    with tempfile.TemporaryDirectory() as tmp:
        harness_c = Path(tmp) / "e2e_harness.c"
        harness_bin = Path(tmp) / "e2e_harness"
        harness_c.write_text(E2E_HARNESS_C, encoding="ascii")
        subprocess.run(
            [
                host_cc, "-std=c99", "-O2",
                "-Wall", "-Wextra", "-Werror", "-Wshadow",
                f"-I{DIR}", str(harness_c), "-o", str(harness_bin),
            ],
            check=True,
        )
        proc = subprocess.run(
            [str(harness_bin)], check=False, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True,
        )
        if proc.stderr:
            sys.stderr.write(proc.stderr)
        data = json.loads(proc.stdout)
        if proc.returncode != 0 or not data.get("all_passed"):
            raise AssertionError("One or more host E2E scenarios failed")
        return data


def get_git_commit() -> str:
    try:
        return subprocess.run(
            ["git", "-C", str(REPO_ROOT), "rev-parse", "--short=12", "HEAD"],
            check=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
        ).stdout.strip()
    except Exception:
        return "unknown"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=REPO_ROOT / "build" / "GXPNET.EXE")
    parser.add_argument("--cc32", default=os.environ.get("CC32", "i686-w64-mingw32-gcc"))
    parser.add_argument("--objdump", default=os.environ.get("OBJDUMP", "i686-w64-mingw32-objdump"))
    parser.add_argument("--host-cc", default=os.environ.get("HOST_CC", "cc"))
    parser.add_argument("--report", type=Path, default=None)
    args = parser.parse_args()

    binary = args.binary.resolve()
    pe_audit = audit_pe_binary(binary, args.cc32, args.objdump)
    e2e = run_host_e2e(args.host_cc)

    report = {
        "component": "GlassXP/drivers/network",
        "repo_commit": get_git_commit(),
        "qualification_level": "cross_built_and_host_emulated_e2e_only",
        "guest_hardware_verified": False,
        "targets": ["Windows 2000 SP4 (5.0.2195 x86)", "Windows XP SP3 (5.1.2600 x86)"],
        "binary_audit": pe_audit,
        "e2e_summary": {
            "total": len(e2e["scenarios"]),
            "passed": sum(1 for s in e2e["scenarios"] if s["pass"]),
            "all_passed": e2e["all_passed"],
        },
        "scenarios": e2e["scenarios"],
    }

    text = json.dumps(report, indent=2, sort_keys=True) + "\n"
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(text, encoding="ascii")
    print(text, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
