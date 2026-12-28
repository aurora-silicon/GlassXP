/*
 * Host-emulated end-to-end verification harness for GlassXP DCP Panel.
 *
 * Exercises the verbatim production modules together:
 *   gxppanel.c -> simulated NT5 bridge (access checks, METHOD_BUFFERED aliasing,
 *   J516c identity gate, exclusive panel owner & cleanup) ->
 *   panel_kernel.c (GxpPanelStatus / GxpPanelStep / GxpPanelClose) ->
 *   strict DXP1 32-bit I/O port emulator (0x50D0..0x50DC).
 *
 * Covers every failure mode in FAILURE_MODES.md (P01..P15, U01..U12) across
 * both Windows 2000 Pro SP4 (5.0.2195 SP4) and Windows XP Pro SP3 (5.1.2600 SP3).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ddk/ntddk.h>
#include "../../include/gxp.h"
#include "panel_abi.h"
#include "panel_kernel.h"

/* Use the same Win32 declarations as the client compiled into this harness. */
#include <windows.h>

#define ERROR_BAD_UNIT 20u
#define PROCESSOR_ARCHITECTURE_INTEL 0u
#define PROCESSOR_ARCHITECTURE_IA64 6u
#define PROCESSOR_ARCHITECTURE_AMD64 9u

extern int gxppanel_run_cmdline(const char *cmdline, char *out_buf, DWORD out_cap, DWORD *out_len);

/* -------------------------------------------------------------------------- */
/* Test bookkeeping                                                           */
/* -------------------------------------------------------------------------- */

static int g_checks = 0;
static int g_failures = 0;
static int g_scenarios = 0;

static void check_cond(int cond, const char *id, const char *msg, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        fprintf(stderr, "FAIL [%s] line %d: %s\n", id, line, msg);
    }
}

#define CHECK(id, cond, msg) check_cond((cond) ? 1 : 0, (id), (msg), __LINE__)

/* -------------------------------------------------------------------------- */
/* Strict DXP1 32-bit I/O port emulator (0x50D0..0x50DC)                      */
/* -------------------------------------------------------------------------- */

typedef struct {
    /* Hardware state */
    ULONG magic;            /* 0x50D0 */
    ULONG refresh_hz;       /* 0x50D4 */
    ULONG brightness_nits;  /* 0x50D8 */
    ULONG hw_status;        /* 0x50DC */
    ULONG min_nits;         /* default 20 */
    ULONG max_nits;         /* default 500 */

    /* Async completion simulation */
    int   busy_polls_per_step; /* 0 = sync immediate ready, >0 = busy for N status polls */
    int   busy_remaining;
    ULONG pending_nits;
    ULONG pending_final_status;

    /* Fault injection hooks */
    int   drop_magic_on_second_read; /* P11 torn snapshot */
    int   magic_read_count_in_snap;
    int   post_write_failure;        /* P12 immediate failure after write */
    int   post_write_drop_magic;     /* P12 drop DXP1 after write */
    int   ignore_step_change;        /* U09 step completes ready, nits unchanged */
    int   wrong_direction_step;      /* U10 step moves in wrong direction */
    int   drop_nits_to_zero_on_step; /* U10 brightness becomes 0 after step */
    int   custom_delta_step1;        /* U11 custom non-25 delta on 1st step */
    int   corrupt_restore_nits;      /* U11 corrupt 2nd step brightness */
    int   fail_on_second_step;       /* U11 hw failure on 2nd step */
    int   stay_busy_forever;         /* U08 timeout */

    /* Strict contract audit counters */
    int   reads_50d0;
    int   reads_50d4;
    int   reads_50d8;
    int   reads_50dc;
    int   writes_50dc;
    int   contract_violations;
    ULONG write_log[32];
    int   write_log_len;
} Dxp1Emu;

static Dxp1Emu g_hw;
static KIRQL   g_irql = PASSIVE_LEVEL;

static void hw_reset_live(ULONG nits, int busy_polls) {
    memset(&g_hw, 0, sizeof(g_hw));
    g_hw.magic = GXP_PANEL_MAGIC;
    g_hw.refresh_hz = 120u;
    g_hw.brightness_nits = nits;
    g_hw.hw_status = GXP_PANEL_HW_READY;
    g_hw.min_nits = 20u;
    g_hw.max_nits = 500u;
    g_hw.busy_polls_per_step = busy_polls;
    g_irql = PASSIVE_LEVEL;
}

static void hw_reset_absent(void) {
    memset(&g_hw, 0, sizeof(g_hw));
    g_hw.magic = GXP_PANEL_HW_ABSENT;
    g_hw.refresh_hz = GXP_PANEL_HW_ABSENT;
    g_hw.brightness_nits = GXP_PANEL_HW_ABSENT;
    g_hw.hw_status = GXP_PANEL_HW_ABSENT;
    g_irql = PASSIVE_LEVEL;
}

KIRQL gxp_panel_test_irql(VOID) {
    return g_irql;
}

ULONG gxp_panel_test_in32(ULONG port) {
    if (port == GXP_PANEL_PORT_MAGIC) {
        ++g_hw.reads_50d0;
        ++g_hw.magic_read_count_in_snap;
        if (g_hw.drop_magic_on_second_read && g_hw.magic_read_count_in_snap >= 2) {
            return 0u;
        }
        return g_hw.magic;
    }
    if (port == GXP_PANEL_PORT_RATE) {
        ++g_hw.reads_50d4;
        return g_hw.refresh_hz;
    }
    if (port == GXP_PANEL_PORT_NITS) {
        ++g_hw.reads_50d8;
        return g_hw.brightness_nits;
    }
    if (port == GXP_PANEL_PORT_CTL) {
        ++g_hw.reads_50dc;
        return g_hw.hw_status;
    }
    ++g_hw.contract_violations;
    fprintf(stderr, "CONTRACT VIOLATION: read from unauthorized port 0x%04X\n", (unsigned)port);
    return 0xFFFFFFFFu;
}

static void hw_advance_async(void) {
    if (g_hw.hw_status != GXP_PANEL_HW_BUSY || g_hw.stay_busy_forever) {
        return;
    }
    if (g_hw.busy_remaining > 0) {
        --g_hw.busy_remaining;
    }
    if (g_hw.busy_remaining == 0) {
        g_hw.brightness_nits = g_hw.pending_nits;
        g_hw.hw_status = g_hw.pending_final_status;
    }
}

VOID gxp_panel_test_out32(ULONG port, ULONG value) {
    ULONG next_nits;
    ULONG final_st = GXP_PANEL_HW_READY;

    if (port != GXP_PANEL_PORT_CTL) {
        ++g_hw.contract_violations;
        fprintf(stderr, "CONTRACT VIOLATION: write to non-CTL port 0x%04X\n", (unsigned)port);
        return;
    }
    if (value != GXP_PANEL_STEP_UP && value != GXP_PANEL_STEP_DOWN) {
        ++g_hw.contract_violations;
        fprintf(stderr, "CONTRACT VIOLATION: invalid step value %u written to 0x50DC\n", (unsigned)value);
        return;
    }
    if (g_hw.magic != GXP_PANEL_MAGIC || g_hw.hw_status != GXP_PANEL_HW_READY) {
        ++g_hw.contract_violations;
        fprintf(stderr, "CONTRACT VIOLATION: write to 0x50DC when not live+ready (magic=0x%08X st=0x%08X)\n",
                (unsigned)g_hw.magic, (unsigned)g_hw.hw_status);
        return;
    }

    ++g_hw.writes_50dc;
    if (g_hw.write_log_len < 32) {
        g_hw.write_log[g_hw.write_log_len++] = value;
    }

    if (g_hw.post_write_failure) {
        g_hw.hw_status = GXP_PANEL_HW_FAILURE;
        return;
    }
    if (g_hw.post_write_drop_magic) {
        g_hw.magic = 0u;
        return;
    }

    next_nits = g_hw.brightness_nits;
    if (g_hw.fail_on_second_step && g_hw.writes_50dc == 2) {
        final_st = GXP_PANEL_HW_FAILURE;
    } else if (g_hw.drop_nits_to_zero_on_step && g_hw.writes_50dc == 1) {
        next_nits = 0u;
    } else if (g_hw.ignore_step_change && g_hw.writes_50dc == 1) {
        next_nits = g_hw.brightness_nits;
    } else if (g_hw.wrong_direction_step && g_hw.writes_50dc == 1) {
        next_nits = (value == GXP_PANEL_STEP_DOWN)
                        ? (g_hw.brightness_nits + GXP_PANEL_STEP_NITS)
                        : ((g_hw.brightness_nits > g_hw.min_nits + GXP_PANEL_STEP_NITS)
                               ? g_hw.brightness_nits - GXP_PANEL_STEP_NITS
                               : g_hw.min_nits);
    } else if (g_hw.custom_delta_step1 != 0 && g_hw.writes_50dc == 1) {
        if (value == GXP_PANEL_STEP_DOWN) {
            next_nits = g_hw.brightness_nits - (ULONG)g_hw.custom_delta_step1;
        } else {
            next_nits = g_hw.brightness_nits + (ULONG)g_hw.custom_delta_step1;
        }
    } else if (g_hw.corrupt_restore_nits && g_hw.writes_50dc == 2) {
        next_nits = (ULONG)g_hw.corrupt_restore_nits;
    } else {
        /* Exact Glass9x panel.c adjusted() DCP bounds */
        if (value == GXP_PANEL_STEP_UP) {
            next_nits = (g_hw.brightness_nits >= g_hw.max_nits - GXP_PANEL_STEP_NITS)
                            ? g_hw.max_nits
                            : g_hw.brightness_nits + GXP_PANEL_STEP_NITS;
        } else {
            next_nits = (g_hw.brightness_nits > g_hw.min_nits + GXP_PANEL_STEP_NITS)
                            ? g_hw.brightness_nits - GXP_PANEL_STEP_NITS
                            : g_hw.min_nits;
        }
    }

    if (g_hw.busy_polls_per_step > 0 || g_hw.stay_busy_forever) {
        g_hw.hw_status = GXP_PANEL_HW_BUSY;
        g_hw.busy_remaining = g_hw.busy_polls_per_step;
        g_hw.pending_nits = next_nits;
        g_hw.pending_final_status = final_st;
    } else {
        g_hw.brightness_nits = next_nits;
        g_hw.hw_status = final_st;
    }
}

/* -------------------------------------------------------------------------- */
/* Simulated NT5 I/O Manager + Central Bridge (faithful to bridge.c)          */
/* -------------------------------------------------------------------------- */

#define MAX_SIM_HANDLES 16

typedef struct {
    int   used;
    int   is_file; /* 0 = \\.\GlassXP bridge handle, 1 = output report file */
    DWORD access;
    FILE *fp;
} SimHandle;

typedef struct {
    /* OS profile */
    DWORD os_platform;
    DWORD os_major;
    DWORD os_minor;
    DWORD os_build;
    WORD  os_sp_major;
    BYTE  os_product_type;
    WORD  os_native_arch;
    int   os_is_wow64;

    /* Bridge profile */
    int      bridge_present;
    int      is_admin;
    int      legacy_bridge_no_panel;
    GXP_INFO info;
    int      panel_owner; /* -1 = none, else handle index */
    int      gpu_owner;
    int      wifi_owner;

    /* Handle table & audit counters */
    SimHandle handles[MAX_SIM_HANDLES];
    DWORD     last_error;
    DWORD     tick_ms;
    int       bridge_opens;
    DWORD     last_open_access;
    int       last_step_buf_scrubbed;
} SimEnv;

static SimEnv g_env;

static void env_reset_os(int is_xp) {
    int i;
    for (i = 0; i < MAX_SIM_HANDLES; ++i) {
        if (g_env.handles[i].used && g_env.handles[i].fp) {
            fclose(g_env.handles[i].fp);
        }
    }
    memset(&g_env, 0, sizeof(g_env));
    g_env.os_platform = VER_PLATFORM_WIN32_NT;
    g_env.os_major = 5u;
    g_env.os_minor = is_xp ? 1u : 0u;
    g_env.os_build = is_xp ? 2600u : 2195u;
    g_env.os_sp_major = is_xp ? 3u : 4u;
    g_env.os_product_type = VER_NT_WORKSTATION;
    g_env.os_native_arch = PROCESSOR_ARCHITECTURE_INTEL;
    g_env.os_is_wow64 = 0;

    g_env.bridge_present = 1;
    g_env.is_admin = 1;
    g_env.info.version = GXP_VERSION;
    g_env.info.size = (ULONG)sizeof(GXP_INFO);
    g_env.info.chip = 0x6031u;
    g_env.info.board = 0x46u;
    g_env.info.capabilities = GXP_CAP_SMC | GXP_CAP_TRACKPAD | GXP_CAP_GPU;
    g_env.panel_owner = -1;
    g_env.gpu_owner = -1;
    g_env.wifi_owner = -1;
    g_env.tick_ms = 1000u;
    GxpPanelClose();
}

static DWORD ntstatus_to_win32(NTSTATUS st) {
    switch (st) {
    case STATUS_SUCCESS:               return ERROR_SUCCESS;
    case STATUS_INVALID_DEVICE_REQUEST: return ERROR_INVALID_FUNCTION;
    case STATUS_NO_SUCH_DEVICE:        return ERROR_BAD_UNIT;
    case STATUS_DEVICE_NOT_READY:      return ERROR_NOT_READY;
    case STATUS_DEVICE_DATA_ERROR:     return ERROR_CRC;
    case STATUS_INFO_LENGTH_MISMATCH:  return ERROR_BAD_LENGTH;
    case STATUS_SHARING_VIOLATION:     return ERROR_SHARING_VIOLATION;
    case STATUS_NOT_SUPPORTED:         return ERROR_NOT_SUPPORTED;
    case STATUS_INVALID_PARAMETER:     return ERROR_INVALID_PARAMETER;
    case STATUS_DEVICE_BUSY:           return ERROR_BUSY;
    case STATUS_IO_DEVICE_ERROR:       return ERROR_IO_DEVICE;
    case STATUS_ACCESS_DENIED:         return ERROR_ACCESS_DENIED;
    case STATUS_INVALID_DEVICE_STATE:  return ERROR_NOT_READY;
    default:                           return ERROR_IO_DEVICE;
    }
}

static NTSTATUS bridge_dispatch_ioctl(int hidx, DWORD code,
                                      void *in_buf, DWORD in_len,
                                      void *out_buf, DWORD out_len,
                                      DWORD *written_out) {
    /* Faithful METHOD_BUFFERED aliased SystemBuffer simulation. */
    DWORD sys_len = (in_len > out_len) ? in_len : out_len;
    unsigned char sys_buf[256];
    ULONG done = 0u;
    NTSTATUS status;
    DWORD req_access;

    *written_out = 0u;
    if (sys_len > sizeof(sys_buf)) {
        return STATUS_INVALID_PARAMETER;
    }

    /* NT I/O Manager CTL_CODE access check (bits 14..15). */
    req_access = (code >> 14) & 3u;
    if ((req_access & 1u) != 0u && (g_env.handles[hidx].access & GENERIC_READ) == 0u) {
        return STATUS_ACCESS_DENIED;
    }
    if ((req_access & 2u) != 0u && (g_env.handles[hidx].access & GENERIC_WRITE) == 0u) {
        return STATUS_ACCESS_DENIED;
    }

    memset(sys_buf, 0xCC, sizeof(sys_buf));
    if (in_len > 0u) {
        if (!in_buf) return STATUS_INVALID_PARAMETER;
        memcpy(sys_buf, in_buf, in_len);
    }

    if (code == (DWORD)GXP_IOCTL_INFO) {
        if (in_len != 0u) return STATUS_INVALID_PARAMETER;
        if (out_len != (DWORD)sizeof(GXP_INFO)) return STATUS_INVALID_DEVICE_REQUEST;
        memcpy(sys_buf, &g_env.info, sizeof(GXP_INFO));
        done = (ULONG)sizeof(GXP_INFO);
        status = STATUS_SUCCESS;
    } else if (code == (DWORD)GXP_IOCTL_PANEL_STATUS) {
        if (g_env.legacy_bridge_no_panel) return STATUS_INVALID_DEVICE_REQUEST;
        if (in_len != 0u) return STATUS_INVALID_PARAMETER;
        if (g_env.info.chip != 0x6031u || g_env.info.board != 0x46u) {
            return STATUS_NOT_SUPPORTED;
        }
        status = GxpPanelStatus((out_len > 0u) ? (PVOID)sys_buf : NULL, out_len, &done);
    } else if (code == (DWORD)GXP_IOCTL_PANEL_STEP) {
        if (g_env.legacy_bridge_no_panel) return STATUS_INVALID_DEVICE_REQUEST;
        if (g_env.info.chip != 0x6031u || g_env.info.board != 0x46u) {
            status = STATUS_NOT_SUPPORTED;
        } else if (g_env.panel_owner >= 0 && g_env.panel_owner != hidx) {
            status = STATUS_SHARING_VIOLATION;
        } else {
            status = GxpPanelStep((sys_len > 0u) ? (PVOID)sys_buf : NULL, in_len, out_len, &done);
            if (NT_SUCCESS(status)) {
                g_env.panel_owner = hidx;
            }
        }
        /* Match bridge.c aliased buffer scrub */
        {
            ULONG keep = (NT_SUCCESS(status) && done <= out_len) ? done : 0u;
            if (in_len > keep) {
                memset(sys_buf + keep, 0, in_len - keep);
            }
            /* Verify zero residue past keep */
            g_env.last_step_buf_scrubbed = 1;
            for (ULONG i = keep; i < in_len; ++i) {
                if (sys_buf[i] != 0u) g_env.last_step_buf_scrubbed = 0;
            }
        }
    } else {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    if (NT_SUCCESS(status)) {
        if (done > out_len) {
            return STATUS_IO_DEVICE_ERROR;
        }
        if (done > 0u && out_buf != NULL) {
            memcpy(out_buf, sys_buf, done);
        }
        *written_out = done;
    }
    return status;
}

BOOL gxp_win32_GetVersionExA(OSVERSIONINFOA *info) {
    if (!info) return FALSE;
    if (info->dwOSVersionInfoSize == sizeof(OSVERSIONINFOEXA)) {
        OSVERSIONINFOEXA *ex = (OSVERSIONINFOEXA *)info;
        ex->dwMajorVersion = g_env.os_major;
        ex->dwMinorVersion = g_env.os_minor;
        ex->dwBuildNumber = g_env.os_build;
        ex->dwPlatformId = g_env.os_platform;
        ex->wServicePackMajor = g_env.os_sp_major;
        ex->wServicePackMinor = 0u;
        ex->wSuiteMask = 0u;
        ex->wProductType = g_env.os_product_type;
        ex->wReserved = 0u;
        return TRUE;
    }
    return FALSE;
}

static void gxp_sim_GetNativeSystemInfo(SYSTEM_INFO *si) {
    if (!si) return;
    memset(si, 0, sizeof(*si));
    si->wProcessorArchitecture = g_env.os_native_arch;
    si->dwPageSize = 4096u;
}

static BOOL gxp_sim_IsWow64Process(HANDLE proc, PBOOL is_wow64) {
    (void)proc;
    if (!is_wow64) return FALSE;
    *is_wow64 = g_env.os_is_wow64 ? TRUE : FALSE;
    return TRUE;
}

void gxp_win32_GetSystemInfo(SYSTEM_INFO *si) {
    if (!si) return;
    memset(si, 0, sizeof(*si));
    si->wProcessorArchitecture = g_env.os_is_wow64
        ? PROCESSOR_ARCHITECTURE_INTEL
        : g_env.os_native_arch;
    si->dwPageSize = 4096u;
}

HMODULE gxp_win32_GetModuleHandleA(LPCSTR name) {
    if (name && strcmp(name, "kernel32.dll") == 0) {
        return (HMODULE)(uintptr_t)0x7C800000u;
    }
    return NULL;
}

FARPROC gxp_win32_GetProcAddress(HMODULE mod, LPCSTR name) {
    if (!mod || !name) return NULL;
    if (g_env.os_major == 5u && g_env.os_minor >= 1u) {
        if (strcmp(name, "GetNativeSystemInfo") == 0)
            return (FARPROC)(void (*)(void))gxp_sim_GetNativeSystemInfo;
        if (strcmp(name, "IsWow64Process") == 0)
            return (FARPROC)(void (*)(void))gxp_sim_IsWow64Process;
    }
    return NULL;
}

HANDLE gxp_win32_CreateFileA(LPCSTR name, DWORD access, DWORD share,
                             LPVOID sec, DWORD disp, DWORD flags, HANDLE tmpl) {
    int i;
    (void)share; (void)sec; (void)flags; (void)tmpl;
    if (!name) {
        g_env.last_error = ERROR_INVALID_PARAMETER;
        return INVALID_HANDLE_VALUE;
    }
    if (strcmp(name, GXP_PATH) == 0) {
        ++g_env.bridge_opens;
        g_env.last_open_access = access;
        if (disp != OPEN_EXISTING || !g_env.bridge_present) {
            g_env.last_error = ERROR_FILE_NOT_FOUND;
            return INVALID_HANDLE_VALUE;
        }
        if (!g_env.is_admin) {
            g_env.last_error = ERROR_ACCESS_DENIED;
            return INVALID_HANDLE_VALUE;
        }
        for (i = 0; i < MAX_SIM_HANDLES; ++i) {
            if (!g_env.handles[i].used) {
                g_env.handles[i].used = 1;
                g_env.handles[i].is_file = 0;
                g_env.handles[i].access = access;
                g_env.handles[i].fp = NULL;
                g_env.last_error = ERROR_SUCCESS;
                return (HANDLE)(intptr_t)(i + 1);
            }
        }
        g_env.last_error = ERROR_ACCESS_DENIED;
        return INVALID_HANDLE_VALUE;
    }

    /* Report file output for /out:<path> */
    if (disp == CREATE_ALWAYS) {
        FILE *fp = fopen(name, "wb");
        if (!fp) {
            g_env.last_error = ERROR_ACCESS_DENIED;
            return INVALID_HANDLE_VALUE;
        }
        for (i = 0; i < MAX_SIM_HANDLES; ++i) {
            if (!g_env.handles[i].used) {
                g_env.handles[i].used = 1;
                g_env.handles[i].is_file = 1;
                g_env.handles[i].access = access;
                g_env.handles[i].fp = fp;
                g_env.last_error = ERROR_SUCCESS;
                return (HANDLE)(intptr_t)(i + 1);
            }
        }
        fclose(fp);
    }
    g_env.last_error = ERROR_FILE_NOT_FOUND;
    return INVALID_HANDLE_VALUE;
}

BOOL gxp_win32_DeviceIoControl(HANDLE h, DWORD code, LPVOID in_buf, DWORD in_len,
                               LPVOID out_buf, DWORD out_len, LPDWORD bytes, LPVOID ovl) {
    int idx = (int)(intptr_t)h - 1;
    DWORD written = 0u;
    NTSTATUS st;
    (void)ovl;
    if (idx < 0 || idx >= MAX_SIM_HANDLES || !g_env.handles[idx].used || g_env.handles[idx].is_file) {
        g_env.last_error = ERROR_INVALID_HANDLE;
        return FALSE;
    }
    st = bridge_dispatch_ioctl(idx, code, in_buf, in_len, out_buf, out_len, &written);
    if (bytes) *bytes = written;
    if (!NT_SUCCESS(st)) {
        g_env.last_error = ntstatus_to_win32(st);
        return FALSE;
    }
    g_env.last_error = ERROR_SUCCESS;
    return TRUE;
}

BOOL gxp_win32_CloseHandle(HANDLE h) {
    int idx = (int)(intptr_t)h - 1;
    if (idx < 0 || idx >= MAX_SIM_HANDLES || !g_env.handles[idx].used) {
        g_env.last_error = ERROR_INVALID_HANDLE;
        return FALSE;
    }
    if (g_env.handles[idx].is_file) {
        if (g_env.handles[idx].fp) fclose(g_env.handles[idx].fp);
    } else {
        /* IRP_MJ_CLEANUP independent owner release */
        if (g_env.panel_owner == idx) {
            GxpPanelClose();
            g_env.panel_owner = -1;
        }
        if (g_env.gpu_owner == idx) g_env.gpu_owner = -1;
        if (g_env.wifi_owner == idx) g_env.wifi_owner = -1;
    }
    g_env.handles[idx].used = 0;
    g_env.handles[idx].fp = NULL;
    return TRUE;
}

BOOL gxp_win32_WriteFile(HANDLE h, const void *buf, DWORD len, LPDWORD written, LPVOID ovl) {
    int idx = (int)(intptr_t)h - 1;
    size_t n;
    (void)ovl;
    if (idx < 0 || idx >= MAX_SIM_HANDLES || !g_env.handles[idx].used || !g_env.handles[idx].fp) {
        return FALSE;
    }
    n = fwrite(buf, 1u, len, g_env.handles[idx].fp);
    if (written) *written = (DWORD)n;
    return (n == len) ? TRUE : FALSE;
}

BOOL gxp_win32_FlushFileBuffers(HANDLE h) {
    int idx = (int)(intptr_t)h - 1;
    if (idx < 0 || idx >= MAX_SIM_HANDLES || !g_env.handles[idx].used || !g_env.handles[idx].fp) {
        return FALSE;
    }
    return (fflush(g_env.handles[idx].fp) == 0) ? TRUE : FALSE;
}

HANDLE gxp_win32_GetStdHandle(DWORD id) { (void)id; return INVALID_HANDLE_VALUE; }
DWORD  gxp_win32_GetLastError(void) { return g_env.last_error; }
void   gxp_win32_SetLastError(DWORD err) { g_env.last_error = err; }
DWORD  gxp_win32_GetTickCount(void) { return g_env.tick_ms; }
UINT   gxp_win32_SetErrorMode(UINT mode) { return mode; }

void gxp_win32_Sleep(DWORD ms) {
    g_env.tick_ms += ms;
    hw_advance_async();
}

/* -------------------------------------------------------------------------- */
/* Scenarios                                                                  */
/* -------------------------------------------------------------------------- */

static void test_kernel_security_and_validation(void) {
    HANDLE h_ro, h_rw1, h_rw2, h_gpu;
    GXP_PANEL_STATUS st;
    GXP_PANEL_STEP_REQ req;
    DWORD got = 0u;
    NTSTATUS nt;

    ++g_scenarios;
    /* P01: Non-J516c identity rejected with zero port I/O */
    env_reset_os(1);
    hw_reset_live(140u, 0);
    g_env.info.chip = 0x6000u;
    h_rw1 = gxp_win32_CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE, 3u, NULL, OPEN_EXISTING, 0u, NULL);
    CHECK("P01", h_rw1 != INVALID_HANDLE_VALUE, "open bridge");
    CHECK("P01", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, sizeof(st), &got, NULL),
          "non-J516c chip rejected on STATUS");
    CHECK("P01", g_env.last_error == ERROR_NOT_SUPPORTED, "non-J516c error is NOT_SUPPORTED");
    req.version = 1u; req.size = sizeof(req); req.direction = GXP_PANEL_STEP_DOWN; req.reserved = 0u;
    CHECK("P01", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL),
          "non-J516c chip rejected on STEP");
    CHECK("P01", g_hw.reads_50d0 == 0 && g_hw.writes_50dc == 0, "zero port access on non-J516c");
    gxp_win32_CloseHandle(h_rw1);

    /* P02: Non-admin refused */
    env_reset_os(1);
    g_env.is_admin = 0;
    CHECK("P02", gxp_win32_CreateFileA(GXP_PATH, GENERIC_READ, 3u, NULL, OPEN_EXISTING, 0u, NULL) == INVALID_HANDLE_VALUE &&
                 g_env.last_error == ERROR_ACCESS_DENIED, "non-admin denied");

    /* P03: Read-only handle cannot call GXP_IOCTL_PANEL_STEP */
    env_reset_os(1);
    hw_reset_live(140u, 0);
    h_ro = gxp_win32_CreateFileA(GXP_PATH, GENERIC_READ, 3u, NULL, OPEN_EXISTING, 0u, NULL);
    CHECK("P03", gxp_win32_DeviceIoControl(h_ro, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, sizeof(st), &got, NULL) &&
                 got == sizeof(st) && (st.flags & GXP_PANEL_FLAG_LIVE), "RO handle reads STATUS");
    CHECK("P03", !gxp_win32_DeviceIoControl(h_ro, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_ACCESS_DENIED, "RO handle denied STEP");
    CHECK("P03", g_hw.writes_50dc == 0, "zero writes from RO handle");
    gxp_win32_CloseHandle(h_ro);

    /* P04 & P05 & P06: Length, IRQL, ABI field validation, aliased buffer scrubbing */
    env_reset_os(1);
    hw_reset_live(140u, 0);
    h_rw1 = gxp_win32_CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE, 3u, NULL, OPEN_EXISTING, 0u, NULL);
    CHECK("P04", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STATUS, &req, 4u, &st, sizeof(st), &got, NULL),
          "STATUS rejects non-zero input");
    CHECK("P04", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, 16u, &got, NULL),
          "STATUS rejects undersized output");
    CHECK("P04", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STEP, &req, 12u, &st, sizeof(st), &got, NULL),
          "STEP rejects undersized input");
    CHECK("P04", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, 16u, &got, NULL),
          "STEP rejects undersized output");
    /* Direct kernel call at DISPATCH_LEVEL */
    g_irql = DISPATCH_LEVEL;
    nt = GxpPanelStatus(&st, sizeof(st), &got);
    CHECK("P04", nt == STATUS_INVALID_DEVICE_STATE && got == 0u, "STATUS rejects DISPATCH_LEVEL");
    nt = GxpPanelStep(&req, sizeof(req), sizeof(st), &got);
    CHECK("P04", nt == STATUS_INVALID_DEVICE_STATE && got == 0u, "STEP rejects DISPATCH_LEVEL");
    g_irql = PASSIVE_LEVEL;

    /* Invalid ABI fields */
    {
        GXP_PANEL_STEP_REQ bads[6] = {
            { 2u, 16u, 1u, 0u },
            { 1u, 12u, 1u, 0u },
            { 1u, 16u, 1u, 1u },
            { 1u, 16u, 0u, 0u },
            { 1u, 16u, 3u, 0u },
            { 1u, 16u, 0xFFFFFFFFu, 0u }
        };
        for (int i = 0; i < 6; ++i) {
            CHECK("P05", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STEP,
                                                    &bads[i], sizeof(bads[i]), &st, sizeof(st), &got, NULL),
                  "STEP rejects invalid request fields");
            CHECK("P06", g_env.last_step_buf_scrubbed == 1, "rejected STEP scrubbed aliased buffer");
        }
    }
    CHECK("P05", g_hw.reads_50d0 == 0 && g_hw.writes_50dc == 0, "zero port I/O on malformed STEP requests");

    /* P13: Rejected invalid request did not hijack b->panel; exclusive owner + independent cleanup */
    h_rw2 = gxp_win32_CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE, 3u, NULL, OPEN_EXISTING, 0u, NULL);
    h_gpu = gxp_win32_CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE, 3u, NULL, OPEN_EXISTING, 0u, NULL);
    g_env.gpu_owner = (int)(intptr_t)h_gpu - 1;
    req.version = 1u; req.size = sizeof(req); req.direction = GXP_PANEL_STEP_DOWN; req.reserved = 0u;
    CHECK("P13", gxp_win32_DeviceIoControl(h_rw2, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL),
          "handle 2 acquires panel after handle 1's invalid requests");
    CHECK("P13", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_SHARING_VIOLATION,
          "foreign handle gets SHARING_VIOLATION while panel owned");
    CHECK("P13", gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, sizeof(st), &got, NULL),
          "read-only STATUS still works while panel owned by another handle");
    /* Closing unrelated GPU handle does not release panel owner */
    gxp_win32_CloseHandle(h_gpu);
    CHECK("P13", !gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_SHARING_VIOLATION,
          "closing GPU handle leaves panel ownership intact");
    /* Closing panel owner releases ownership with zero port writes */
    {
        int writes_before = g_hw.writes_50dc;
        gxp_win32_CloseHandle(h_rw2);
        CHECK("P13", g_hw.writes_50dc == writes_before, "closing panel handle issues zero port writes");
    }
    req.direction = GXP_PANEL_STEP_UP;
    CHECK("P13", gxp_win32_DeviceIoControl(h_rw1, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 st.brightness_nits == 140u,
          "handle 1 acquires panel cleanly after handle 2 closes");
    gxp_win32_CloseHandle(h_rw1);
    CHECK("P14", g_hw.contract_violations == 0, "zero hardware port contract violations");
}

static void test_kernel_hw_states(void) {
    HANDLE h;
    GXP_PANEL_STATUS st;
    GXP_PANEL_STEP_REQ req = { 1u, sizeof(GXP_PANEL_STEP_REQ), GXP_PANEL_STEP_DOWN, 0u };
    DWORD got = 0u;

    ++g_scenarios;
    env_reset_os(1);
    /* P15: works even with minimal capabilities (SMC-only, no GXP_CAP_GPU) */
    g_env.info.capabilities = GXP_CAP_SMC;
    h = gxp_win32_CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE, 3u, NULL, OPEN_EXISTING, 0u, NULL);

    /* P07: Absent firmware */
    hw_reset_absent();
    CHECK("P07", gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, sizeof(st), &got, NULL) &&
                 st.magic == GXP_PANEL_HW_ABSENT && st.hw_status == GXP_PANEL_HW_ABSENT &&
                 (st.flags & GXP_PANEL_FLAG_ABSENT) && !(st.flags & GXP_PANEL_FLAG_LIVE) &&
                 g_hw.reads_50d4 == 0 && g_hw.reads_50d8 == 0,
          "absent DXP1 reports FLAG_ABSENT without touching 0x50D4/0x50D8");
    CHECK("P07", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_BAD_UNIT && g_hw.writes_50dc == 0,
          "absent DXP1 refuses STEP with zero writes");

    /* P08: Magic 0 (unmeasured / not live) */
    hw_reset_live(140u, 0);
    g_hw.magic = 0u;
    CHECK("P08", gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, sizeof(st), &got, NULL) &&
                 !(st.flags & GXP_PANEL_FLAG_LIVE) && st.refresh_hz == 0u && st.brightness_nits == 0u &&
                 g_hw.reads_50d4 == 0 && g_hw.reads_50d8 == 0,
          "non-DXP1 magic zeroes rate/nits and skips 0x50D4/0x50D8");
    CHECK("P08", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_NOT_READY && g_hw.writes_50dc == 0,
          "non-DXP1 refuses STEP with zero writes");

    /* P09: Busy, Failure, Malformed status */
    hw_reset_live(140u, 0);
    g_hw.hw_status = GXP_PANEL_HW_BUSY;
    CHECK("P09", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_BUSY && g_hw.writes_50dc == 0,
          "BUSY refuses STEP with zero writes");

    hw_reset_live(140u, 0);
    g_hw.hw_status = GXP_PANEL_HW_FAILURE;
    CHECK("P09", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_IO_DEVICE && g_hw.writes_50dc == 0,
          "FAILURE refuses STEP with zero writes");

    hw_reset_live(140u, 0);
    g_hw.hw_status = 7u;
    CHECK("P09", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_CRC && g_hw.writes_50dc == 0,
          "malformed status 7 refuses STEP with zero writes");

    /* P10: Bad refresh rate / bad nits */
    hw_reset_live(140u, 0);
    g_hw.refresh_hz = 0u;
    CHECK("P10", gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, sizeof(st), &got, NULL) &&
                 !(st.flags & GXP_PANEL_FLAG_LIVE) && (st.flags & GXP_PANEL_FLAG_DATA_INVALID),
          "0 Hz flagged DATA_INVALID and not LIVE");
    CHECK("P10", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_hw.writes_50dc == 0, "0 Hz refuses STEP");

    hw_reset_live(0xFFFFFFFFu, 0);
    CHECK("P10", gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, sizeof(st), &got, NULL) &&
                 !(st.flags & GXP_PANEL_FLAG_LIVE) && (st.flags & GXP_PANEL_FLAG_DATA_INVALID),
          "0xFFFFFFFF nits flagged DATA_INVALID");
    CHECK("P10", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_hw.writes_50dc == 0, "0xFFFFFFFF nits refuses STEP");

    /* P11: Torn snapshot (DXP1 disappears mid-read) */
    hw_reset_live(140u, 0);
    g_hw.drop_magic_on_second_read = 1;
    CHECK("P11", gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u, &st, sizeof(st), &got, NULL) &&
                 !(st.flags & GXP_PANEL_FLAG_LIVE) && st.refresh_hz == 0u && st.brightness_nits == 0u,
          "torn snapshot discards rate/nits and clears LIVE");

    /* P12: Post-write immediate failure */
    hw_reset_live(140u, 0);
    g_hw.post_write_failure = 1;
    CHECK("P12", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_IO_DEVICE && g_hw.writes_50dc == 1,
          "post-write FAILURE returns IO_DEVICE_ERROR");

    hw_reset_live(140u, 0);
    g_hw.post_write_drop_magic = 1;
    CHECK("P12", !gxp_win32_DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP, &req, sizeof(req), &st, sizeof(st), &got, NULL) &&
                 g_env.last_error == ERROR_IO_DEVICE && g_hw.writes_50dc == 1,
          "post-write dropped DXP1 returns IO_DEVICE_ERROR");

    gxp_win32_CloseHandle(h);
    CHECK("P14", g_hw.contract_violations == 0, "zero hardware port contract violations");
}

static void test_cli_probe_and_errors(const char *tmp_report_path) {
    char out[4096];
    DWORD len = 0u;
    int rc;

    ++g_scenarios;
    /* U01: Unsupported OS */
    env_reset_os(1);
    g_env.os_build = 2601u;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U01", rc == 1 && strstr(out, "OS=UNSUPPORTED") != NULL && g_env.bridge_opens == 0,
          "wrong NT build rejected before opening bridge");

    env_reset_os(1);
    g_env.os_product_type = VER_NT_SERVER;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U01", rc == 1 && strstr(out, "OS=UNSUPPORTED") != NULL && g_env.bridge_opens == 0,
          "Server OS rejected before opening bridge");

    /* XP x64 SP2 Workstation (5.2.3790 SP2 AMD64 WOW64) admitted; Server 2003 & IA64 rejected */
    env_reset_os(1);
    g_env.os_minor = 2u; g_env.os_build = 3790u; g_env.os_sp_major = 2u;
    g_env.os_product_type = VER_NT_WORKSTATION;
    g_env.os_native_arch = PROCESSOR_ARCHITECTURE_AMD64;
    g_env.os_is_wow64 = 1;
    hw_reset_live(140u, 0);
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U01", rc == 0 && strstr(out, "OS=NT 5.2.3790 SP2") != NULL &&
                 strstr(out, "PANEL_PROBE=PASS") != NULL,
          "XP x64 SP2 Workstation AMD64 WOW64 admitted cleanly");

    env_reset_os(1);
    g_env.os_minor = 2u; g_env.os_build = 3790u; g_env.os_sp_major = 2u;
    g_env.os_product_type = VER_NT_SERVER;
    g_env.os_native_arch = PROCESSOR_ARCHITECTURE_AMD64;
    g_env.os_is_wow64 = 1;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U01", rc == 1 && strstr(out, "OS=UNSUPPORTED") != NULL && g_env.bridge_opens == 0,
          "Server 2003 x64 SP2 explicitly rejected before opening bridge");

    env_reset_os(1);
    g_env.os_minor = 2u; g_env.os_build = 3790u; g_env.os_sp_major = 2u;
    g_env.os_product_type = VER_NT_WORKSTATION;
    g_env.os_native_arch = PROCESSOR_ARCHITECTURE_IA64;
    g_env.os_is_wow64 = 1;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U01", rc == 1 && strstr(out, "OS=UNSUPPORTED") != NULL && g_env.bridge_opens == 0,
          "XP IA64 5.2.3790 rejected before opening bridge");

    /* U02: CLI parsing & usage */
    env_reset_os(1);
    CHECK("U02", gxppanel_run_cmdline("GXPPANEL.EXE", out, sizeof(out), &len) == 2 && g_env.bridge_opens == 0,
          "no args exits 2");
    CHECK("U02", gxppanel_run_cmdline("GXPPANEL.EXE /probe /test", out, sizeof(out), &len) == 2,
          "conflicting modes exits 2");
    CHECK("U02", gxppanel_run_cmdline("GXPPANEL.EXE /bogus", out, sizeof(out), &len) == 2,
          "unknown flag exits 2");
    CHECK("U02", gxppanel_run_cmdline("GXPPANEL.EXE /test /timeout:50", out, sizeof(out), &len) == 2,
          "timeout below min exits 2");
    CHECK("U02", gxppanel_run_cmdline("GXPPANEL.EXE /test /timeout:20000", out, sizeof(out), &len) == 2,
          "timeout above max exits 2");
    CHECK("U02", gxppanel_run_cmdline("GXPPANEL.EXE /help", out, sizeof(out), &len) == 0 && g_env.bridge_opens == 0,
          "/help exits 0 with zero bridge opens");

    /* U03: Bridge missing / access denied / legacy bridge */
    env_reset_os(1);
    g_env.bridge_present = 0;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U03", rc == 1 && strstr(out, "BRIDGE=UNAVAILABLE") != NULL && strstr(out, "PANEL_PROBE=UNAVAILABLE") != NULL,
          "missing bridge reported cleanly");

    env_reset_os(1);
    g_env.is_admin = 0;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U03", rc == 1 && strstr(out, "BRIDGE=ACCESS_DENIED") != NULL, "non-admin reported cleanly");

    env_reset_os(1);
    g_env.legacy_bridge_no_panel = 1;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U03", rc == 1 && strstr(out, "PANEL_IOCTL=UNSUPPORTED") != NULL, "legacy bridge reported cleanly");

    /* U04: /probe on absent DXP1 and FAILURE */
    env_reset_os(1);
    hw_reset_absent();
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U04", rc == 1 && g_env.last_open_access == GENERIC_READ &&
                 strstr(out, "PANEL_HW_STATUS=absent") != NULL &&
                 strstr(out, "PANEL_PROBE=UNAVAILABLE") != NULL && g_hw.writes_50dc == 0,
          "/probe opens GENERIC_READ only and reports absent");

    env_reset_os(0); /* Win2000 SP4 */
    hw_reset_live(140u, 0);
    g_hw.hw_status = GXP_PANEL_HW_FAILURE;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
    CHECK("U04", rc == 1 && strstr(out, "OS=NT 5.0.2195 SP4") != NULL &&
                 strstr(out, "PANEL_HW_STATUS=failure") != NULL &&
                 strstr(out, "PANEL_PROBE=FAIL") != NULL && g_hw.writes_50dc == 0,
          "/probe reports FAILURE on Win2000 SP4");

    /* U05: /probe live on Win2000 SP4 & WinXP SP3, including brightness=0 unavailable and BUSY */
    for (int is_xp = 0; is_xp <= 1; ++is_xp) {
        env_reset_os(is_xp);
        g_env.info.capabilities = GXP_CAP_SMC; /* P15: no new BIOS capability */
        hw_reset_live(140u, 0);
        rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
        CHECK("U05", rc == 0 && g_env.last_open_access == GENERIC_READ &&
                     strstr(out, "PANEL_MAGIC=0x31505844") != NULL &&
                     strstr(out, "PANEL_LIVE=1") != NULL &&
                     strstr(out, "PANEL_REFRESH_HZ=120") != NULL &&
                     strstr(out, "PANEL_BRIGHTNESS_NITS=140") != NULL &&
                     strstr(out, "PANEL_BRIGHTNESS_VALID=1") != NULL &&
                     strstr(out, "PANEL_PROBE=PASS") != NULL &&
                     g_hw.writes_50dc == 0 && g_hw.contract_violations == 0,
              "/probe PASS on live J516c DXP1");

        hw_reset_live(0u, 0);
        rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
        CHECK("U05", rc == 0 && strstr(out, "PANEL_LIVE=1") != NULL &&
                     strstr(out, "PANEL_BRIGHTNESS_NITS=0") != NULL &&
                     strstr(out, "PANEL_BRIGHTNESS_VALID=0") != NULL &&
                     strstr(out, "PANEL_PROBE=PASS") != NULL,
              "/probe PASS when brightness is unavailable (0)");

        hw_reset_live(140u, 0);
        g_hw.hw_status = GXP_PANEL_HW_BUSY;
        rc = gxppanel_run_cmdline("GXPPANEL.EXE /probe", out, sizeof(out), &len);
        CHECK("U05", rc == 0 && strstr(out, "PANEL_HW_STATUS=busy") != NULL &&
                     strstr(out, "PANEL_PROBE=PASS") != NULL,
              "/probe PASS when live and momentarily busy");
    }

    /* /out:<path> file write check */
    if (tmp_report_path && tmp_report_path[0]) {
        char cmd[512];
        FILE *fp;
        char file_buf[4096];
        size_t nread;
        env_reset_os(1);
        hw_reset_live(140u, 0);
        snprintf(cmd, sizeof(cmd), "GXPPANEL.EXE /probe /out:\"%s\"", tmp_report_path);
        rc = gxppanel_run_cmdline(cmd, out, sizeof(out), &len);
        CHECK("U12", rc == 0 && strstr(out, tmp_report_path) == NULL,
              "/out report succeeds and does not echo local path into report");
        fp = fopen(tmp_report_path, "rb");
        CHECK("U12", fp != NULL, "/out report file created");
        if (fp) {
            nread = fread(file_buf, 1u, sizeof(file_buf) - 1u, fp);
            file_buf[nread] = '\0';
            fclose(fp);
            CHECK("U12", nread == len && memcmp(file_buf, out, len) == 0,
                  "/out report contents match stdout exactly");
        }
    }
}

static void test_cli_reversible_test_and_steps(void) {
    char out[4096];
    DWORD len = 0u;
    int rc;

    ++g_scenarios;
    /* U06: /test refusals before any write */
    env_reset_os(1);
    hw_reset_live(0u, 0);
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U06", rc == 1 && strstr(out, "PANEL_TEST=REFUSED_NO_BRIGHTNESS") != NULL && g_hw.writes_50dc == 0,
          "/test refuses when brightness unavailable (0)");

    hw_reset_live(140u, 0);
    g_hw.hw_status = GXP_PANEL_HW_BUSY;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U06", rc == 1 && strstr(out, "PANEL_TEST=REFUSED_BUSY") != NULL && g_hw.writes_50dc == 0,
          "/test refuses when initially BUSY");

    hw_reset_live(140u, 0);
    g_hw.hw_status = GXP_PANEL_HW_FAILURE;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U06", rc == 1 && strstr(out, "PANEL_TEST=REFUSED_FAILURE") != NULL && g_hw.writes_50dc == 0,
          "/test refuses when initially FAILURE");

    hw_reset_absent();
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U06", rc == 1 && strstr(out, "PANEL_TEST=REFUSED_UNAVAILABLE") != NULL && g_hw.writes_50dc == 0,
          "/test refuses when DXP1 absent");

    /* U07 + U08: Full reversible /test across all key brightness levels (Win2K SP4 & WinXP SP3, sync & async) */
    {
        struct {
            int   is_xp;
            ULONG start_nits;
            int   busy_polls;
            ULONG exp_dir1;
            ULONG exp_dir2;
            ULONG exp_mid;
            const char *plan;
        } cases[] = {
            { 1, 140u, 3, GXP_PANEL_STEP_DOWN, GXP_PANEL_STEP_UP,   115u, "down_then_up" },
            { 0,  45u, 2, GXP_PANEL_STEP_DOWN, GXP_PANEL_STEP_UP,    20u, "down_then_up" },
            { 1, 500u, 0, GXP_PANEL_STEP_DOWN, GXP_PANEL_STEP_UP,   475u, "down_then_up" },
            { 0,  44u, 2, GXP_PANEL_STEP_UP,   GXP_PANEL_STEP_DOWN,  69u, "up_then_down" },
            { 1,  20u, 4, GXP_PANEL_STEP_UP,   GXP_PANEL_STEP_DOWN,  45u, "up_then_down" }
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            char expected_plan[64];
            char expected_mid[64];
            char expected_final[64];
            env_reset_os(cases[i].is_xp);
            hw_reset_live(cases[i].start_nits, cases[i].busy_polls);
            rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
            snprintf(expected_plan, sizeof(expected_plan), "PANEL_TEST_PLAN=%s", cases[i].plan);
            snprintf(expected_mid, sizeof(expected_mid), "PANEL_STEP1_NITS=%u", (unsigned)cases[i].exp_mid);
            snprintf(expected_final, sizeof(expected_final), "PANEL_STEP2_NITS=%u", (unsigned)cases[i].start_nits);
            CHECK("U07", rc == 0 &&
                         strstr(out, expected_plan) != NULL &&
                         strstr(out, expected_mid) != NULL &&
                         strstr(out, expected_final) != NULL &&
                         strstr(out, "PANEL_RESTORE=PASS") != NULL &&
                         strstr(out, "PANEL_TEST=PASS") != NULL &&
                         g_hw.writes_50dc == 2 &&
                         g_hw.write_log[0] == cases[i].exp_dir1 &&
                         g_hw.write_log[1] == cases[i].exp_dir2 &&
                         g_hw.brightness_nits == cases[i].start_nits &&
                         g_hw.contract_violations == 0,
                  "reversible /test sequence exact step + restore");
        }
    }

    /* U08: Async BUSY timeout + 32-bit GetTickCount() wraparound safety */
    env_reset_os(1);
    hw_reset_live(140u, 0);
    g_hw.stay_busy_forever = 1;
    g_env.tick_ms = 0xFFFFFFD0u; /* wraps across 0xFFFFFFFF during 100ms timeout */
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test /timeout:100", out, sizeof(out), &len);
    CHECK("U08", rc == 1 && strstr(out, "PANEL_STEP1=TIMEOUT") != NULL &&
                 strstr(out, "PANEL_RESTORE=SKIPPED_STEP1_FAIL") != NULL &&
                 strstr(out, "PANEL_TEST=FAIL") != NULL &&
                 g_hw.writes_50dc == 1 && g_hw.contract_violations == 0,
          "timeout wraps safely and skips Step 2");

    /* U09: Step 1 unchanged -> MUST avoid blind restore! */
    env_reset_os(1);
    hw_reset_live(140u, 2);
    g_hw.ignore_step_change = 1;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U09", rc == 1 && strstr(out, "PANEL_STEP1=UNCHANGED") != NULL &&
                 strstr(out, "PANEL_RESTORE=SKIPPED_UNCHANGED") != NULL &&
                 strstr(out, "PANEL_TEST=FAIL") != NULL &&
                 g_hw.writes_50dc == 1 && g_hw.write_log[0] == GXP_PANEL_STEP_DOWN &&
                 g_hw.brightness_nits == 140u && g_hw.contract_violations == 0,
          "unchanged Step 1 avoids blind restore (writes == 1)");

    /* U10: Step 1 wrong direction -> MUST avoid blind restore! */
    env_reset_os(0);
    hw_reset_live(140u, 1);
    g_hw.wrong_direction_step = 1;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U10", rc == 1 && strstr(out, "PANEL_STEP1=WRONG_DIRECTION") != NULL &&
                 strstr(out, "PANEL_RESTORE=SKIPPED_WRONG_DIRECTION") != NULL &&
                 g_hw.writes_50dc == 1 && g_hw.contract_violations == 0,
          "wrong-direction Step 1 avoids blind restore (writes == 1)");

    /* U10: Step 1 brightness drops to 0 -> MUST avoid blind restore! */
    env_reset_os(1);
    hw_reset_live(140u, 1);
    g_hw.drop_nits_to_zero_on_step = 1;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U10", rc == 1 && strstr(out, "PANEL_STEP1=NO_BRIGHTNESS") != NULL &&
                 strstr(out, "PANEL_RESTORE=SKIPPED_NO_BRIGHTNESS") != NULL &&
                 g_hw.writes_50dc == 1 && g_hw.contract_violations == 0,
          "zero brightness after Step 1 avoids blind restore");

    /* U11: Step 1 non-25 delta in right direction -> still attempts restore, fails test */
    env_reset_os(1);
    hw_reset_live(140u, 1);
    g_hw.custom_delta_step1 = 15;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U11", rc == 1 && strstr(out, "PANEL_STEP1=DELTA_MISMATCH") != NULL &&
                 g_hw.writes_50dc == 2 && strstr(out, "PANEL_TEST=FAIL") != NULL &&
                 g_hw.contract_violations == 0,
          "non-25 Step 1 delta still attempts Step 2 restore and fails test");

    /* U11: Step 2 restore mismatch */
    env_reset_os(1);
    hw_reset_live(140u, 1);
    g_hw.corrupt_restore_nits = 130;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U11", rc == 1 && strstr(out, "PANEL_STEP2=RESTORE_MISMATCH") != NULL &&
                 strstr(out, "PANEL_RESTORE=FAIL") != NULL &&
                 strstr(out, "PANEL_TEST=FAIL") != NULL && g_hw.writes_50dc == 2,
          "restore mismatch fails /test");

    /* U11: Step 2 hardware failure */
    env_reset_os(0);
    hw_reset_live(140u, 1);
    g_hw.fail_on_second_step = 1;
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /test", out, sizeof(out), &len);
    CHECK("U11", rc == 1 && strstr(out, "PANEL_STEP2=HW_FAILURE") != NULL &&
                 strstr(out, "PANEL_RESTORE=FAIL") != NULL && g_hw.writes_50dc == 2,
          "Step 2 HW failure fails /test");

    /* Explicit single-step /up and /down including floor clamp */
    env_reset_os(1);
    hw_reset_live(140u, 2);
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /up", out, sizeof(out), &len);
    CHECK("U07", rc == 0 && strstr(out, "PANEL_AFTER_NITS=165") != NULL &&
                 strstr(out, "PANEL_STEP=PASS") != NULL && g_hw.writes_50dc == 1,
          "/up steps +25 nits");

    env_reset_os(0);
    hw_reset_live(20u, 1);
    rc = gxppanel_run_cmdline("GXPPANEL.EXE /down", out, sizeof(out), &len);
    CHECK("U07", rc == 0 && strstr(out, "PANEL_AFTER_NITS=20") != NULL &&
                 strstr(out, "PANEL_STEP=UNCHANGED") != NULL && g_hw.writes_50dc == 1,
          "/down at 20-nit floor reports bounded UNCHANGED");
}

int main(int argc, char **argv) {
    const char *report_json = NULL;
    const char *tmp_out_txt = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--report") == 0 && i + 1 < argc) {
            report_json = argv[++i];
        } else if (strcmp(argv[i], "--tmp-out") == 0 && i + 1 < argc) {
            tmp_out_txt = argv[++i];
        }
    }

    test_kernel_security_and_validation();
    test_kernel_hw_states();
    test_cli_probe_and_errors(tmp_out_txt);
    test_cli_reversible_test_and_steps();

    if (report_json) {
        FILE *fp = fopen(report_json, "wb");
        if (!fp) {
            fprintf(stderr, "ERROR: cannot write report %s\n", report_json);
            return 2;
        }
        fprintf(fp,
                "{\n"
                "  \"suite\": \"glassxp_panel_host_e2e\",\n"
                "  \"scenarios\": %d,\n"
                "  \"checks\": %d,\n"
                "  \"failures\": %d,\n"
                "  \"passed\": %s\n"
                "}\n",
                g_scenarios, g_checks, g_failures,
                (g_failures == 0) ? "true" : "false");
        fclose(fp);
    }

    printf("GlassXP panel host E2E: %d scenarios, %d checks, %d failures\n",
           g_scenarios, g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
