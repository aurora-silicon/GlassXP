#!/usr/bin/env python3
"""End-to-end PE32 audit and NT5 host-emulation verification for GlassXP GXPSMC.EXE.

Audits the real cross-built i686 PE32 binary (headers, Windows 2000 SP4 export
allowlist, i486-only ISA, zero port I/O, zero hardcoded BIOS physical addresses,
and deterministic rebuild SHA-256) and compiles/executes gxpsmc.c + ../../include/gxp.h
against a simulated Windows 2000 SP4 / XP SP3 kernel & Win32 environment covering
all documented failure modes, tray/GUI lifecycle, CLI, and privacy-safe reports.
"""

from __future__ import annotations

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
SRC = DIR / "gxpsmc.c"
GXP_H = (DIR / "../../include/gxp.h").resolve()

# Strict Windows 2000 SP4 (NT 5.0) + Windows XP SP3 (NT 5.1) static export allowlist.
# Explicitly excludes XP-only APIs (e.g. AttachConsole, GetNativeSystemInfo,
# IsWow64Process, WTSRegisterSessionNotification) and Vista+ APIs (GetTickCount64).
WIN2000_SP4_EXPORTS = {
    "KERNEL32.dll": {
        "CloseHandle",
        "CreateFileA",
        "DeviceIoControl",
        "ExitProcess",
        "FlushFileBuffers",
        "FreeConsole",
        "GetCommandLineA",
        "GetLastError",
        "GetModuleHandleA",
        "GetProcAddress",
        "GetStdHandle",
        "GetSystemInfo",
        "GetSystemPowerStatus",
        "GetTickCount",
        "GetVersionExA",
        "SetConsoleCtrlHandler",
        "SetLastError",
        "Sleep",
        "WriteFile",
    },
    "USER32.dll": {
        "AdjustWindowRectEx",
        "AppendMenuA",
        "BeginPaint",
        "CreateIcon",
        "CreatePopupMenu",
        "CreateWindowExA",
        "DefWindowProcA",
        "DestroyIcon",
        "DestroyMenu",
        "DestroyWindow",
        "DispatchMessageA",
        "DrawTextA",
        "EndPaint",
        "FillRect",
        "FindWindowA",
        "FrameRect",
        "GetClientRect",
        "GetCursorPos",
        "GetMessageA",
        "GetSystemMetrics",
        "InvalidateRect",
        "IsWindowVisible",
        "KillTimer",
        "LoadCursorA",
        "LoadIconA",
        "PostMessageA",
        "PostQuitMessage",
        "RegisterClassA",
        "RegisterWindowMessageA",
        "SetForegroundWindow",
        "SetTimer",
        "SetWindowTextA",
        "ShowWindow",
        "TrackPopupMenu",
        "TranslateMessage",
        "UpdateWindow",
    },
    "GDI32.dll": {
        "CreateSolidBrush",
        "DeleteObject",
        "GetStockObject",
        "SelectObject",
        "SetBkMode",
        "SetTextColor",
    },
    "SHELL32.dll": {
        "Shell_NotifyIconA",
    },
}

E2E_HARNESS_C = r'''
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Minimal NT5 Win32 surface for host E2E execution of gxpsmc.c ---- */
#define GXP_SMC_HOST_TEST 1

typedef uint8_t   BYTE;
typedef uint16_t  WORD;
typedef uint32_t  DWORD;
typedef uint32_t  ULONG;
typedef int32_t   LONG;
typedef uint32_t  UINT;
typedef int       BOOL;
typedef int      *PBOOL;
typedef uintptr_t UINT_PTR;
typedef intptr_t  INT_PTR;
typedef intptr_t  LONG_PTR;
typedef uintptr_t WPARAM;
typedef intptr_t  LPARAM;
typedef intptr_t  LRESULT;
typedef void     *PVOID;
typedef void     *HANDLE;
typedef void     *HWND;
typedef void     *HINSTANCE;
typedef void     *HMODULE;
typedef void    (*FARPROC)(void);
#define VOID void
typedef void     *HDC;
typedef void     *HICON;
typedef void     *HCURSOR;
typedef void     *HBRUSH;
typedef void     *HFONT;
typedef void     *HGDIOBJ;
typedef void     *HMENU;
typedef DWORD     COLORREF;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef BOOL    (*PHANDLER_ROUTINE)(DWORD);

#define WINAPI
#define CALLBACK
#define TRUE  1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define FIELD_OFFSET(type, field) ((DWORD)offsetof(type, field))
#define RGB(r,g,b) ((COLORREF)(((BYTE)(r)) | ((WORD)((BYTE)(g)) << 8) | (((DWORD)(BYTE)(b)) << 16)))

#define GENERIC_READ            0x80000000u
#define GENERIC_WRITE           0x40000000u
#define FILE_SHARE_READ         0x00000001u
#define FILE_SHARE_WRITE        0x00000002u
#define CREATE_ALWAYS           2u
#define OPEN_EXISTING           3u
#define FILE_ATTRIBUTE_NORMAL   0x00000080u

#define STD_OUTPUT_HANDLE       ((DWORD)-11)
#define STD_ERROR_HANDLE        ((DWORD)-12)

#define ERROR_SUCCESS           0u
#define ERROR_FILE_NOT_FOUND    2u
#define ERROR_PATH_NOT_FOUND    3u
#define ERROR_ACCESS_DENIED     5u
#define ERROR_GEN_FAILURE       31u
#define ERROR_NOT_READY         21u
#define ERROR_WRITE_FAULT       29u

#define VER_PLATFORM_WIN32_WINDOWS 1u
#define VER_PLATFORM_WIN32_NT      2u
#define PROCESSOR_ARCHITECTURE_INTEL 0u
#define PROCESSOR_ARCHITECTURE_AMD64 9u

#define CTRL_C_EVENT            0u
#define CTRL_BREAK_EVENT        1u

#define CS_VREDRAW              0x0001u
#define CS_HREDRAW              0x0002u
#define WS_OVERLAPPED           0x00000000u
#define WS_CAPTION              0x00C00000u
#define WS_SYSMENU              0x00080000u
#define WS_MINIMIZEBOX          0x00020000u
#define SW_HIDE                 0
#define SW_SHOWNORMAL           1
#define SW_RESTORE              9
#define SM_CXSCREEN             0
#define SM_CYSCREEN             1
#define IDI_APPLICATION         ((const char *)(uintptr_t)32512u)
#define IDC_ARROW               ((const char *)(uintptr_t)32512u)
#define DEFAULT_GUI_FONT        17
#define SYSTEM_FONT             13
#define TRANSPARENT             1
#define DT_LEFT                 0x0000u
#define DT_CENTER               0x0001u
#define DT_VCENTER              0x0004u
#define DT_SINGLELINE           0x0020u

#define WM_CREATE               0x0001u
#define WM_DESTROY              0x0002u
#define WM_PAINT                0x000Fu
#define WM_CLOSE                0x0010u
#define WM_QUERYENDSESSION      0x0011u
#define WM_QUIT                 0x0012u
#define WM_ERASEBKGND           0x0014u
#define WM_ENDSESSION           0x0016u
#define WM_COMMAND              0x0111u
#define WM_TIMER                0x0113u
#define WM_LBUTTONUP            0x0202u
#define WM_RBUTTONUP            0x0205u
#define WM_POWERBROADCAST       0x0218u
#define WM_APP                  0x8000u

#define NIM_ADD                 0x00000000u
#define NIM_MODIFY              0x00000001u
#define NIM_DELETE              0x00000002u
#define NIF_MESSAGE             0x00000001u
#define NIF_ICON                0x00000002u
#define NIF_TIP                 0x00000004u

#define MF_STRING               0x00000000u
#define MF_SEPARATOR            0x00000800u
#define TPM_RIGHTBUTTON         0x0002u
#define TPM_BOTTOMALIGN         0x0020u
#define TPM_NONOTIFY            0x0080u
#define TPM_RETURNCMD           0x0100u

typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { LONG x, y; } POINT;
typedef struct {
    DWORD dwOSVersionInfoSize, dwMajorVersion, dwMinorVersion, dwBuildNumber, dwPlatformId;
    char  szCSDVersion[128];
} OSVERSIONINFOA;
typedef struct {
    DWORD dwOSVersionInfoSize, dwMajorVersion, dwMinorVersion, dwBuildNumber, dwPlatformId;
    char  szCSDVersion[128];
    WORD  wServicePackMajor, wServicePackMinor, wSuiteMask;
    BYTE  wProductType, wReserved;
} OSVERSIONINFOEXA;
typedef struct {
    WORD  wProcessorArchitecture, wReserved;
    DWORD dwPageSize;
    void *lpMinimumApplicationAddress, *lpMaximumApplicationAddress;
    DWORD dwActiveProcessorMask, dwNumberOfProcessors, dwProcessorType, dwAllocationGranularity;
    WORD  wProcessorLevel, wProcessorRevision;
} SYSTEM_INFO, *LPSYSTEM_INFO;
typedef struct {
    BYTE  ACLineStatus, BatteryFlag, BatteryLifePercent, Reserved1;
    DWORD BatteryLifeTime, BatteryFullLifeTime;
} SYSTEM_POWER_STATUS;
typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra, cbWndExtra;
    HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground;
    const char *lpszMenuName, *lpszClassName;
} WNDCLASSA;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef struct { HDC hdc; BOOL fErase; RECT rcPaint; BOOL fRestore, fIncUpdate; BYTE rgbReserved[32]; } PAINTSTRUCT;
typedef struct {
    DWORD cbSize; HWND hWnd; UINT uID, uFlags, uCallbackMessage; HICON hIcon; char szTip[128];
} NOTIFYICONDATAA;

/* ---- Simulation state ---- */
#define SIM_OUT_CAP  32768
#define SIM_MAX_EVTS 64
#define SIM_MAX_POLLS 32

typedef struct {
    int   fail_ioctl;
    DWORD ioctl_err;
    DWORD ret_len;
    BYTE  data[32];
} SimIoctlResp;

typedef struct {
    UINT   msg;
    WPARAM wp;
    LPARAM lp;
    DWORD  advance_ms;
    int    set_drv_present; /* -1 no change, 0 absent, 1 present */
    int    set_taskbar;     /* -1 no change, 0 absent, 1 present */
} SimGuiEvt;

static jmp_buf g_exit_jmp;
static UINT    g_exit_code;
static DWORD   g_last_err;
static DWORD   g_tick_ms;
static char    g_cmdline[1024];

static DWORD   g_os_platform;
static DWORD   g_os_major;
static DWORD   g_os_minor;
static DWORD   g_os_build;
static WORD    g_os_sp_major;
static WORD    g_os_sp_minor;
static WORD    g_arch;
static BYTE    g_os_product_type;
static int     g_is_wow64;

static BOOL    g_win32_pwr_ok;
static SYSTEM_POWER_STATUS g_win32_sps;

/* Kernel driver & IOCTL contract tracking */
static int     g_drv_present;
static DWORD   g_drv_open_err;
static int     g_drv_open_calls;
static int     g_drv_close_calls;
static int     g_drv_open_handles;
static int     g_drv_contract_violations;
static int     g_ioctl_calls;
static SimIoctlResp g_ioctl_seq[SIM_MAX_POLLS];
static int     g_ioctl_seq_len;
static int     g_ioctl_seq_idx;

/* File / stdout / stderr capture */
static char    g_stdout_buf[SIM_OUT_CAP];
static size_t  g_stdout_len;
static char    g_stderr_buf[SIM_OUT_CAP];
static size_t  g_stderr_len;
static char    g_sim_report_buf[SIM_OUT_CAP];
static size_t  g_sim_report_len;
static char    g_report_path_seen[512];
static int     g_report_write_fail;
static int     g_file_open_handles;
static int     g_file_flushed;

/* Console / Ctrl+C simulation */
static PHANDLER_ROUTINE g_ctrl_handler;
static int     g_ctrl_c_on_sleep;
static int     g_sleep_calls;
static int     g_free_console_calls;

/* GUI / Tray simulation */
static int     g_taskbar_present;
static int     g_existing_window;
static int     g_existing_restored;
static int     g_win_visible;
static int     g_win_destroyed;
static int     g_timer_armed;
static int     g_timer_killed;
static int     g_tray_add_calls;
static int     g_tray_mod_calls;
static int     g_tray_del_calls;
static int     g_tray_active;
static DWORD   g_tray_last_cbsize;
static char    g_tray_last_tip[128];
static int     g_tray_tip_overflow;
static int     g_icons_created;
static int     g_icons_destroyed;
static int     g_defwnd_pbt_calls;
static char    g_win_title[128];
static WNDPROC g_wndproc;
static HWND    g_main_hwnd;
static UINT    g_taskbar_msg = 0xC123u;
static SimGuiEvt g_gui_evts[SIM_MAX_EVTS];
static int     g_gui_evt_len;
static int     g_gui_evt_idx;
static int     g_quit_posted;
static UINT    g_menu_return_cmd;
static int     g_paint_calls;

static HANDLE H_STDOUT = (HANDLE)(uintptr_t)0x101u;
static HANDLE H_STDERR = (HANDLE)(uintptr_t)0x102u;
static HANDLE H_DRV    = (HANDLE)(uintptr_t)0x201u;
static HANDLE H_FILE   = (HANDLE)(uintptr_t)0x301u;

static void sim_reset(void) {
    g_exit_code = 0u;
    g_last_err = 0u;
    g_tick_ms = 1000u;
    g_cmdline[0] = '\0';

    g_os_platform = VER_PLATFORM_WIN32_NT;
    g_os_major = 5u;
    g_os_minor = 1u;
    g_os_build = 2600u;
    g_os_sp_major = 3u;
    g_os_sp_minor = 0u;
    g_arch = PROCESSOR_ARCHITECTURE_INTEL;
    g_os_product_type = 1u; /* VER_NT_WORKSTATION */
    g_is_wow64 = 0;

    g_win32_pwr_ok = TRUE;
    g_win32_sps.ACLineStatus = 1u;
    g_win32_sps.BatteryFlag = 0x80u; /* typical AuroraCsm without PNP0C0A */
    g_win32_sps.BatteryLifePercent = 0xFFu;
    g_win32_sps.Reserved1 = 0u;
    g_win32_sps.BatteryLifeTime = 0xFFFFFFFFu;
    g_win32_sps.BatteryFullLifeTime = 0xFFFFFFFFu;

    g_drv_present = 1;
    g_drv_open_err = ERROR_FILE_NOT_FOUND;
    g_drv_open_calls = 0;
    g_drv_close_calls = 0;
    g_drv_open_handles = 0;
    g_drv_contract_violations = 0;
    g_ioctl_calls = 0;
    g_ioctl_seq_len = 0;
    g_ioctl_seq_idx = 0;

    g_stdout_len = 0u; g_stdout_buf[0] = '\0';
    g_stderr_len = 0u; g_stderr_buf[0] = '\0';
    g_sim_report_len = 0u; g_sim_report_buf[0] = '\0';
    g_report_path_seen[0] = '\0';
    g_report_write_fail = 0;
    g_file_open_handles = 0;
    g_file_flushed = 0;

    g_ctrl_handler = NULL;
    g_ctrl_c_on_sleep = 0;
    g_sleep_calls = 0;
    g_free_console_calls = 0;

    g_taskbar_present = 1;
    g_existing_window = 0;
    g_existing_restored = 0;
    g_win_visible = 0;
    g_win_destroyed = 0;
    g_timer_armed = 0;
    g_timer_killed = 0;
    g_tray_add_calls = 0;
    g_tray_mod_calls = 0;
    g_tray_del_calls = 0;
    g_tray_active = 0;
    g_tray_last_cbsize = 0u;
    g_tray_last_tip[0] = '\0';
    g_tray_tip_overflow = 0;
    g_icons_created = 0;
    g_icons_destroyed = 0;
    g_defwnd_pbt_calls = 0;
    g_win_title[0] = '\0';
    g_wndproc = NULL;
    g_main_hwnd = NULL;
    g_gui_evt_len = 0;
    g_gui_evt_idx = 0;
    g_quit_posted = 0;
    g_menu_return_cmd = 0u;
    g_paint_calls = 0;
}

static void wr_le16(BYTE *p, WORD v) { p[0] = (BYTE)(v & 0xFFu); p[1] = (BYTE)((v >> 8) & 0xFFu); }
static void wr_le32(BYTE *p, DWORD v) {
    p[0] = (BYTE)(v & 0xFFu); p[1] = (BYTE)((v >> 8) & 0xFFu);
    p[2] = (BYTE)((v >> 16) & 0xFFu); p[3] = (BYTE)((v >> 24) & 0xFFu);
}

static void make_g9sm(BYTE out[32], DWORD seq, WORD valid,
                      BYTE batt, BYTE ext, BYTE chg, BYTE pol,
                      int16_t soc, int16_t btmp,
                      WORD f0, WORD f1, WORD f0m, WORD f1m) {
    memset(out, 0, 32);
    wr_le32(out + 0, 0x4D533947u);
    out[4] = 1u;
    out[5] = 32u;
    wr_le16(out + 6, valid);
    wr_le32(out + 8, seq);
    out[12] = batt;
    out[13] = ext;
    out[14] = chg;
    out[15] = pol;
    wr_le16(out + 16, (WORD)(uint16_t)soc);
    wr_le16(out + 18, (WORD)(uint16_t)btmp);
    wr_le16(out + 20, f0);
    wr_le16(out + 22, f1);
    wr_le16(out + 24, f0m);
    wr_le16(out + 26, f1m);
    wr_le32(out + 28, 0u);
}

static void push_sample(const BYTE raw[32]) {
    if (g_ioctl_seq_len >= SIM_MAX_POLLS) return;
    g_ioctl_seq[g_ioctl_seq_len].fail_ioctl = 0;
    g_ioctl_seq[g_ioctl_seq_len].ioctl_err = 0u;
    g_ioctl_seq[g_ioctl_seq_len].ret_len = 32u;
    memcpy(g_ioctl_seq[g_ioctl_seq_len].data, raw, 32);
    g_ioctl_seq_len++;
}

static void push_ioctl_err(int fail, DWORD err, DWORD ret_len) {
    if (g_ioctl_seq_len >= SIM_MAX_POLLS) return;
    memset(&g_ioctl_seq[g_ioctl_seq_len], 0, sizeof(SimIoctlResp));
    g_ioctl_seq[g_ioctl_seq_len].fail_ioctl = fail;
    g_ioctl_seq[g_ioctl_seq_len].ioctl_err = err;
    g_ioctl_seq[g_ioctl_seq_len].ret_len = ret_len;
    g_ioctl_seq_len++;
}

static void push_gui_evt(UINT msg, WPARAM wp, LPARAM lp, DWORD adv_ms, int drv, int tb) {
    if (g_gui_evt_len >= SIM_MAX_EVTS) return;
    g_gui_evts[g_gui_evt_len].msg = msg;
    g_gui_evts[g_gui_evt_len].wp = wp;
    g_gui_evts[g_gui_evt_len].lp = lp;
    g_gui_evts[g_gui_evt_len].advance_ms = adv_ms;
    g_gui_evts[g_gui_evt_len].set_drv_present = drv;
    g_gui_evts[g_gui_evt_len].set_taskbar = tb;
    g_gui_evt_len++;
}

/* ---- Mock Win32 APIs ---- */
static DWORD GetLastError(void) { return g_last_err; }
static void  SetLastError(DWORD e) { g_last_err = e; }
static DWORD GetTickCount(void) { return g_tick_ms; }
static char *GetCommandLineA(void) { return g_cmdline; }
static HMODULE GetModuleHandleA(const char *n) { (void)n; return (HMODULE)(uintptr_t)0x00400000u; }
static HANDLE GetStdHandle(DWORD id) {
    if (id == STD_OUTPUT_HANDLE) return H_STDOUT;
    if (id == STD_ERROR_HANDLE) return H_STDERR;
    return INVALID_HANDLE_VALUE;
}
static BOOL FreeConsole(void) { g_free_console_calls++; return TRUE; }
static BOOL SetConsoleCtrlHandler(PHANDLER_ROUTINE fn, BOOL add) {
    g_ctrl_handler = add ? fn : NULL;
    return TRUE;
}
static void Sleep(DWORD ms) {
    g_tick_ms += ms;
    g_sleep_calls++;
    if (g_ctrl_c_on_sleep > 0 && g_sleep_calls == g_ctrl_c_on_sleep && g_ctrl_handler) {
        g_ctrl_handler(CTRL_C_EVENT);
    }
}
static BOOL GetVersionExA(OSVERSIONINFOA *v) {
    if (!v) return FALSE;
    v->dwMajorVersion = g_os_major;
    v->dwMinorVersion = g_os_minor;
    v->dwBuildNumber = g_os_build;
    v->dwPlatformId = g_os_platform;
    /* Deliberately inject sensitive-looking string in szCSDVersion to verify gxpsmc never echoes it */
    snprintf(v->szCSDVersion, sizeof(v->szCSDVersion), "Service Pack SecretOEM-SN123456");
    if (v->dwOSVersionInfoSize >= sizeof(OSVERSIONINFOEXA)) {
        OSVERSIONINFOEXA *ex = (OSVERSIONINFOEXA *)v;
        ex->wServicePackMajor = g_os_sp_major;
        ex->wServicePackMinor = g_os_sp_minor;
        ex->wSuiteMask = 0u;
        ex->wProductType = g_os_product_type;
    }
    return TRUE;
}
static void sim_GetNativeSystemInfo(SYSTEM_INFO *si) {
    memset(si, 0, sizeof(*si));
    si->wProcessorArchitecture = g_arch;
    si->dwPageSize = 4096u;
}
static BOOL sim_IsWow64Process(HANDLE p, PBOOL out) {
    (void)p;
    if (!out) return FALSE;
    *out = g_is_wow64 ? TRUE : FALSE;
    return TRUE;
}
static FARPROC GetProcAddress(HMODULE mod, const char *name) {
    (void)mod;
    if (!name) return NULL;
    if (g_os_major == 5u && g_os_minor >= 1u) {
        if (strcmp(name, "GetNativeSystemInfo") == 0)
            return (FARPROC)(void (*)(void))sim_GetNativeSystemInfo;
        if (strcmp(name, "IsWow64Process") == 0)
            return (FARPROC)(void (*)(void))sim_IsWow64Process;
    }
    return NULL;
}
static void GetSystemInfo(SYSTEM_INFO *si) {
    memset(si, 0, sizeof(*si));
    si->wProcessorArchitecture = g_is_wow64 ? PROCESSOR_ARCHITECTURE_INTEL : g_arch;
    si->dwPageSize = 4096u;
}
static BOOL GetSystemPowerStatus(SYSTEM_POWER_STATUS *sps) {
    if (!g_win32_pwr_ok) { g_last_err = ERROR_GEN_FAILURE; return FALSE; }
    *sps = g_win32_sps;
    return TRUE;
}
static void __attribute__((noreturn)) ExitProcess(UINT code) {
    g_exit_code = code;
    longjmp(g_exit_jmp, 1);
}

static HANDLE CreateFileA(const char *path, DWORD access, DWORD share, void *sa,
                          DWORD disp, DWORD flags, HANDLE tmpl) {
    (void)sa; (void)tmpl;
    if (path && strcmp(path, "\\\\.\\GlassXP") == 0) {
        g_drv_open_calls++;
        if (access != GENERIC_READ ||
            share != (FILE_SHARE_READ | FILE_SHARE_WRITE) ||
            disp != OPEN_EXISTING || flags != 0u) {
            g_drv_contract_violations++;
        }
        if (!g_drv_present) {
            g_last_err = g_drv_open_err;
            return INVALID_HANDLE_VALUE;
        }
        g_drv_open_handles++;
        g_last_err = 0u;
        return H_DRV;
    }
    /* Report file write */
    if (access != GENERIC_WRITE || disp != CREATE_ALWAYS) {
        g_last_err = ERROR_ACCESS_DENIED;
        return INVALID_HANDLE_VALUE;
    }
    if (g_report_write_fail == 1) {
        g_last_err = ERROR_ACCESS_DENIED;
        return INVALID_HANDLE_VALUE;
    }
    snprintf(g_report_path_seen, sizeof(g_report_path_seen), "%s", path ? path : "");
    g_sim_report_len = 0u;
    g_sim_report_buf[0] = '\0';
    g_file_open_handles++;
    g_file_flushed = 0;
    return H_FILE;
}

static BOOL DeviceIoControl(HANDLE h, DWORD code, void *inb, DWORD inlen,
                            void *outb, DWORD outlen, DWORD *ret, void *ov) {
    int idx;
    (void)ov;
    g_ioctl_calls++;
    /* Enforce exact contract from ../../include/gxp.h */
    if (h != H_DRV || code != ((0x22u << 16) | (1u << 14) | (0x800u << 2)) ||
        inb != NULL || inlen != 0u || outb == NULL || outlen != 32u || ret == NULL) {
        g_drv_contract_violations++;
        g_last_err = ERROR_GEN_FAILURE;
        return FALSE;
    }
    if (g_ioctl_seq_len == 0) {
        g_last_err = ERROR_NOT_READY;
        *ret = 0u;
        return FALSE;
    }
    idx = (g_ioctl_seq_idx < g_ioctl_seq_len) ? g_ioctl_seq_idx++ : (g_ioctl_seq_len - 1);
    if (g_ioctl_seq[idx].fail_ioctl) {
        g_last_err = g_ioctl_seq[idx].ioctl_err ? g_ioctl_seq[idx].ioctl_err : ERROR_GEN_FAILURE;
        *ret = 0u;
        return FALSE;
    }
    *ret = g_ioctl_seq[idx].ret_len;
    if (g_ioctl_seq[idx].ret_len > 0u) {
        DWORD n = (g_ioctl_seq[idx].ret_len <= outlen) ? g_ioctl_seq[idx].ret_len : outlen;
        memcpy(outb, g_ioctl_seq[idx].data, n);
    }
    g_last_err = 0u;
    return TRUE;
}

static BOOL WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *written, void *ov) {
    (void)ov;
    if (h == H_STDOUT) {
        DWORD c = (g_stdout_len + len < SIM_OUT_CAP) ? len : (DWORD)(SIM_OUT_CAP - 1u - g_stdout_len);
        memcpy(g_stdout_buf + g_stdout_len, buf, c);
        g_stdout_len += c;
        g_stdout_buf[g_stdout_len] = '\0';
        if (written) *written = len;
        return TRUE;
    }
    if (h == H_STDERR) {
        DWORD c = (g_stderr_len + len < SIM_OUT_CAP) ? len : (DWORD)(SIM_OUT_CAP - 1u - g_stderr_len);
        memcpy(g_stderr_buf + g_stderr_len, buf, c);
        g_stderr_len += c;
        g_stderr_buf[g_stderr_len] = '\0';
        if (written) *written = len;
        return TRUE;
    }
    if (h == H_FILE) {
        if (g_report_write_fail == 2) { g_last_err = ERROR_WRITE_FAULT; if (written) *written = 0u; return FALSE; }
        DWORD c = (g_sim_report_len + len < SIM_OUT_CAP) ? len : (DWORD)(SIM_OUT_CAP - 1u - g_sim_report_len);
        memcpy(g_sim_report_buf + g_sim_report_len, buf, c);
        g_sim_report_len += c;
        g_sim_report_buf[g_sim_report_len] = '\0';
        if (written) *written = len;
        return TRUE;
    }
    g_last_err = ERROR_GEN_FAILURE;
    if (written) *written = 0u;
    return FALSE;
}

static BOOL FlushFileBuffers(HANDLE h) {
    if (h == H_FILE) { g_file_flushed = 1; return TRUE; }
    return TRUE;
}

static BOOL CloseHandle(HANDLE h) {
    if (h == H_DRV) { g_drv_close_calls++; if (g_drv_open_handles > 0) g_drv_open_handles--; return TRUE; }
    if (h == H_FILE) { if (g_file_open_handles > 0) g_file_open_handles--; return TRUE; }
    return TRUE;
}

/* Mock USER32 / GDI32 / SHELL32 */
static HWND FindWindowA(const char *cls, const char *title) {
    (void)title;
    if (cls && strcmp(cls, "Shell_TrayWnd") == 0)
        return g_taskbar_present ? (HWND)(uintptr_t)0x9001u : NULL;
    if (g_existing_window) return (HWND)(uintptr_t)0x9002u;
    return NULL;
}
static BOOL ShowWindow(HWND h, int cmd) {
    if (h == (HWND)(uintptr_t)0x9002u) { g_existing_restored = 1; return TRUE; }
    g_win_visible = (cmd != SW_HIDE);
    return TRUE;
}
static BOOL UpdateWindow(HWND h) { (void)h; return TRUE; }
static BOOL IsWindowVisible(HWND h) { (void)h; return g_win_visible ? TRUE : FALSE; }
static BOOL SetForegroundWindow(HWND h) { (void)h; return TRUE; }
static BOOL SetWindowTextA(HWND h, const char *t) {
    (void)h;
    snprintf(g_win_title, sizeof(g_win_title), "%s", t ? t : "");
    return TRUE;
}
static WORD RegisterClassA(const WNDCLASSA *wc) { g_wndproc = wc->lpfnWndProc; return 1u; }
static BOOL AdjustWindowRectEx(RECT *r, DWORD s, BOOL m, DWORD e) { (void)r; (void)s; (void)m; (void)e; return TRUE; }
static int  GetSystemMetrics(int idx) { return (idx == SM_CXSCREEN) ? 1024 : 768; }
static HICON LoadIconA(HINSTANCE h, const char *n) { (void)h; (void)n; return (HICON)(uintptr_t)1u; }
static HCURSOR LoadCursorA(HINSTANCE h, const char *n) { (void)h; (void)n; return (HCURSOR)(uintptr_t)1u; }
static HICON CreateIcon(HINSTANCE hi, int w, int h, BYTE pl, BYTE bpp, const BYTE *m, const BYTE *p) {
    (void)hi; (void)w; (void)h; (void)pl; (void)bpp; (void)m; (void)p;
    g_icons_created++;
    return (HICON)(uintptr_t)(0x5000u + (uintptr_t)g_icons_created);
}
static BOOL DestroyIcon(HICON ic) { if (ic) g_icons_destroyed++; return TRUE; }
static UINT RegisterWindowMessageA(const char *s) { (void)s; return g_taskbar_msg; }
static UINT_PTR SetTimer(HWND h, UINT_PTR id, UINT ms, void *cb) { (void)h; (void)id; (void)ms; (void)cb; g_timer_armed++; return 1u; }
static BOOL KillTimer(HWND h, UINT_PTR id) { (void)h; (void)id; g_timer_killed++; return TRUE; }
static BOOL InvalidateRect(HWND h, const RECT *r, BOOL e) { (void)h; (void)r; (void)e; return TRUE; }
static BOOL GetClientRect(HWND h, RECT *r) { (void)h; r->left = 0; r->top = 0; r->right = 440; r->bottom = 356; return TRUE; }
static HDC  BeginPaint(HWND h, PAINTSTRUCT *ps) { (void)h; memset(ps, 0, sizeof(*ps)); g_paint_calls++; return (HDC)(uintptr_t)0x6001u; }
static BOOL EndPaint(HWND h, const PAINTSTRUCT *ps) { (void)h; (void)ps; return TRUE; }
static HGDIOBJ GetStockObject(int i) { (void)i; return (HGDIOBJ)(uintptr_t)0x7001u; }
static HGDIOBJ SelectObject(HDC d, HGDIOBJ o) { (void)d; return o; }
static int  SetBkMode(HDC d, int m) { (void)d; return m; }
static COLORREF SetTextColor(HDC d, COLORREF c) { (void)d; return c; }
static HBRUSH CreateSolidBrush(COLORREF c) { (void)c; return (HBRUSH)(uintptr_t)0x7002u; }
static BOOL DeleteObject(HGDIOBJ o) { (void)o; return TRUE; }
static int  FillRect(HDC d, const RECT *r, HBRUSH b) { (void)d; (void)r; (void)b; return 1; }
static int  FrameRect(HDC d, const RECT *r, HBRUSH b) { (void)d; (void)r; (void)b; return 1; }
static int  DrawTextA(HDC d, const char *s, int n, RECT *r, UINT f) { (void)d; (void)s; (void)n; (void)r; (void)f; return 16; }
static HMENU CreatePopupMenu(void) { return (HMENU)(uintptr_t)0x8001u; }
static BOOL AppendMenuA(HMENU m, UINT f, UINT_PTR id, const char *t) { (void)m; (void)f; (void)id; (void)t; return TRUE; }
static BOOL DestroyMenu(HMENU m) { (void)m; return TRUE; }
static BOOL GetCursorPos(POINT *pt) { pt->x = 900; pt->y = 750; return TRUE; }
static BOOL TrackPopupMenu(HMENU m, UINT f, int x, int y, int r, HWND h, const RECT *rc) {
    (void)m; (void)f; (void)x; (void)y; (void)r; (void)h; (void)rc;
    return (BOOL)g_menu_return_cmd;
}
static BOOL PostMessageA(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_wndproc) g_wndproc(h, m, w, l);
    return TRUE;
}
static void PostQuitMessage(int code) { (void)code; g_quit_posted = 1; }
static BOOL DestroyWindow(HWND h) {
    g_win_destroyed = 1;
    if (g_wndproc) g_wndproc(h, WM_DESTROY, 0u, 0);
    return TRUE;
}
static LRESULT DefWindowProcA(HWND h, UINT m, WPARAM w, LPARAM l) {
    (void)w; (void)l;
    if (m == WM_POWERBROADCAST) { g_defwnd_pbt_calls++; return TRUE; }
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    return 0;
}
static HWND CreateWindowExA(DWORD ex, const char *cls, const char *title, DWORD st,
                            int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE hi, void *lp) {
    (void)ex; (void)cls; (void)st; (void)x; (void)y; (void)w; (void)h; (void)p; (void)m; (void)hi; (void)lp;
    snprintf(g_win_title, sizeof(g_win_title), "%s", title ? title : "");
    g_main_hwnd = (HWND)(uintptr_t)0x4001u;
    if (g_wndproc) g_wndproc(g_main_hwnd, WM_CREATE, 0u, 0);
    return g_main_hwnd;
}
static BOOL Shell_NotifyIconA(DWORD msg, NOTIFYICONDATAA *nid) {
    if (!g_taskbar_present && msg != NIM_DELETE) return FALSE;
    g_tray_last_cbsize = nid->cbSize;
    if (msg == NIM_ADD || msg == NIM_MODIFY) {
        size_t len = strnlen(nid->szTip, 64);
        if (len >= 64) g_tray_tip_overflow = 1;
        memcpy(g_tray_last_tip, nid->szTip, len);
        g_tray_last_tip[len] = '\0';
        if (msg == NIM_ADD) { g_tray_add_calls++; g_tray_active = 1; }
        else                { g_tray_mod_calls++; g_tray_active = 1; }
    } else if (msg == NIM_DELETE) {
        g_tray_del_calls++;
        g_tray_active = 0;
    }
    return TRUE;
}
static BOOL GetMessageA(MSG *m, HWND h, UINT fmin, UINT fmax) {
    (void)h; (void)fmin; (void)fmax;
    if (g_quit_posted || g_gui_evt_idx >= g_gui_evt_len) return 0;
    SimGuiEvt *ev = &g_gui_evts[g_gui_evt_idx++];
    g_tick_ms += ev->advance_ms;
    if (ev->set_drv_present >= 0) g_drv_present = ev->set_drv_present;
    if (ev->set_taskbar >= 0)     g_taskbar_present = ev->set_taskbar;
    m->hwnd = g_main_hwnd;
    m->message = ev->msg;
    m->wParam = ev->wp;
    m->lParam = ev->lp;
    return 1;
}
static BOOL TranslateMessage(const MSG *m) { (void)m; return TRUE; }
static LRESULT DispatchMessageA(const MSG *m) {
    return g_wndproc ? g_wndproc(m->hwnd, m->message, m->wParam, m->lParam) : 0;
}

/* ---- Include real implementation (which includes real ../../include/gxp.h) ---- */
#include "gxpsmc.c"

static UINT run_cmd(const char *cmd) {
    snprintf(g_cmdline, sizeof(g_cmdline), "%s", cmd);
    if (setjmp(g_exit_jmp) == 0) {
        entry();
    }
    return g_exit_code;
}

static int has_line(const char *text, const char *needle) {
    size_t nlen = strlen(needle);
    const char *p = text;
    while (*p) {
        const char *eol = p;
        while (*eol && *eol != '\r' && *eol != '\n') eol++;
        if ((size_t)(eol - p) == nlen && memcmp(p, needle, nlen) == 0) return 1;
        while (*eol == '\r' || *eol == '\n') eol++;
        p = eol;
    }
    return 0;
}

static int assert_privacy_safe(const char *text) {
    static const char * const forbidden[] = {
        "SecretUser", "Documents and Settings", "C:\\", "c:\\",
        "SecretOEM", "SN123456", "0x000FD000", "000FD000", "0x000FE000",
        "SMCREP.TXT", "/Users/", "/Volumes/"
    };
    size_t i;
    for (i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
        if (strstr(text, forbidden[i]) != NULL) return 0;
    }
    /* Ensure strictly 7-bit printable ASCII + CR/LF */
    for (i = 0; text[i] != '\0'; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c != '\r' && c != '\n' && (c < 0x20u || c > 0x7Eu)) return 0;
    }
    return 1;
}

static int g_all_ok = 1;
static int g_sc_count = 0;

static void emit_scenario(const char *name, int ok, const char *detail) {
    if (!ok) g_all_ok = 0;
    if (g_sc_count > 0) fputs(",\n", stdout);
    g_sc_count++;
    printf("    {\"name\": \"%s\", \"pass\": %s, \"detail\": \"%s\"}",
           name, ok ? "true" : "false", detail);
}

int main(void) {
    BYTE s1[32], s2[32], s3[32];
    UINT rc;

    fputs("{\n  \"scenarios\": [\n", stdout);

    /* 1. Exact kernel IOCTL contract + Windows 2000 SP4 CLI & privacy-safe report */
    {
        sim_reset();
        g_os_minor = 0u; g_os_build = 2195u; g_os_sp_major = 4u; g_os_sp_minor = 0u;
        make_g9sm(s1, 10u, 0x03FFu, 84u, 1u, 1u, 1u, 523, 315, 1400u, 1420u, 5349u, 5777u);
        make_g9sm(s2, 12u, 0x03FFu, 85u, 1u, 1u, 1u, 528, 316, 1450u, 1460u, 5349u, 5777u);
        make_g9sm(s3, 14u, 0x03FFu, 85u, 1u, 1u, 1u, 530, 316, 1455u, 1465u, 5349u, 5777u);
        push_sample(s1); push_sample(s2); push_sample(s3);
        rc = run_cmd("GXPSMC.EXE --report \"C:\\Documents and Settings\\SecretUser\\SMCREP.TXT\"");
        int ok = (rc == 0u &&
                  g_drv_contract_violations == 0 &&
                  g_drv_open_calls == 3 &&
                  g_drv_close_calls == 3 &&
                  g_drv_open_handles == 0 &&
                  g_file_open_handles == 0 &&
                  g_file_flushed == 1 &&
                  g_free_console_calls == 0 &&
                  strcmp(g_report_path_seen, "C:\\Documents and Settings\\SecretUser\\SMCREP.TXT") == 0 &&
                  has_line(g_sim_report_buf, "privacy=sanitized_no_identifiers") &&
                  has_line(g_sim_report_buf, "access_mode=read_only_ioctl") &&
                  has_line(g_sim_report_buf, "cooling_ownership=firmware") &&
                  has_line(g_sim_report_buf, "os_version=5.0.2195") &&
                  has_line(g_sim_report_buf, "os_sp=4.0") &&
                  has_line(g_sim_report_buf, "os_target=win2000_sp4") &&
                  has_line(g_sim_report_buf, "arch=x86") &&
                  has_line(g_sim_report_buf, "poll.1.soc_temp_c=52.3") &&
                  has_line(g_sim_report_buf, "poll.1.fan0_rpm=1400") &&
                  has_line(g_sim_report_buf, "summary.seq_advanced=yes") &&
                  has_line(g_sim_report_buf, "summary.result=PASS") &&
                  assert_privacy_safe(g_sim_report_buf) &&
                  assert_privacy_safe(g_stdout_buf));
        emit_scenario("ioctl_contract_win2000_sp4_report_and_privacy", ok,
                      "Verifies CreateFileA(GXP_PATH, GENERIC_READ) + GXP_IOCTL_SMC 32B, Win2000 SP4, and zero PII/path leakage");
    }

    /* 2. Windows XP SP3 CLI, watch + Ctrl+C, stdout report, and Win32 xcheck */
    {
        sim_reset();
        g_os_minor = 1u; g_os_build = 2600u; g_os_sp_major = 3u; g_os_sp_minor = 0u;
        make_g9sm(s1, 20u, 0x03FFu, 76u, 1u, 1u, 1u, 612, 320, 1800u, 1850u, 5349u, 5777u);
        make_g9sm(s2, 22u, 0x03FFu, 76u, 1u, 1u, 1u, 615, 320, 1810u, 1860u, 5349u, 5777u);
        push_sample(s1); push_sample(s2);
        rc = run_cmd("GXPSMC.EXE --cli --polls 2 --interval 1000");
        int ok_cli = (rc == 0u && g_drv_contract_violations == 0 &&
                      strstr(g_stdout_buf, "state=live") != NULL &&
                      strstr(g_stdout_buf, "soc_temp=61.2 C") != NULL &&
                      strstr(g_stdout_buf, "cooling=firmware") != NULL);

        /* --report to stdout on XP SP3 with matching Win32 power */
        sim_reset();
        g_win32_sps.ACLineStatus = 1u; g_win32_sps.BatteryFlag = 0x09u; g_win32_sps.BatteryLifePercent = 76u;
        push_sample(s1); push_sample(s2);
        rc = run_cmd("GXPSMC.EXE --report - --polls 2 --interval 1000");
        int ok_rep = (rc == 0u &&
                      has_line(g_stdout_buf, "os_target=winxp_sp3") &&
                      has_line(g_stdout_buf, "poll.1.xcheck=match") &&
                      has_line(g_stdout_buf, "summary.xcheck=match") &&
                      has_line(g_stdout_buf, "summary.result=PASS") &&
                      assert_privacy_safe(g_stdout_buf));

        /* --watch interrupted cleanly by Ctrl+C on 2nd sleep */
        sim_reset();
        g_ctrl_c_on_sleep = 1;
        push_sample(s1); push_sample(s2);
        rc = run_cmd("GXPSMC.EXE --watch --interval 1000");
        int ok_watch = (rc == 0u && g_drv_open_handles == 0 && g_ioctl_calls == 1);
        emit_scenario("winxp_sp3_cli_watch_and_stdout_report", ok_cli && ok_rep && ok_watch,
                      "Verifies XP SP3 --cli, --report -, Win32 xcheck, and Ctrl+C exit in --watch");
    }

    /* 3. Unsupported OS gate (Win9x and NT 4.0) performs zero device I/O */
    {
        sim_reset();
        g_os_platform = VER_PLATFORM_WIN32_WINDOWS; g_os_major = 4u; g_os_minor = 10u; g_os_build = 2222u;
        rc = run_cmd("GXPSMC.EXE --report");
        int ok_9x = (rc == 10u && g_drv_open_calls == 0 && g_ioctl_calls == 0 &&
                     has_line(g_stdout_buf, "os_supported=no") &&
                     has_line(g_stdout_buf, "summary.result=UNSUPPORTED_OS"));

        sim_reset();
        g_os_platform = VER_PLATFORM_WIN32_NT; g_os_major = 4u; g_os_minor = 0u; g_os_build = 1381u;
        rc = run_cmd("GXPSMC.EXE --cli");
        int ok_nt4 = (rc == 10u && g_drv_open_calls == 0 && g_ioctl_calls == 0);

        /* Windows Server 2003 x64 (VER_NT_SERVER) & IA64 must be rejected */
        sim_reset();
        g_os_minor = 2u; g_os_build = 3790u; g_os_sp_major = 2u;
        g_os_product_type = 3u; /* VER_NT_SERVER */
        g_arch = PROCESSOR_ARCHITECTURE_AMD64; g_is_wow64 = 1;
        rc = run_cmd("GXPSMC.EXE --report");
        int ok_s2k3 = (rc == 10u && g_drv_open_calls == 0 && g_ioctl_calls == 0 &&
                       has_line(g_stdout_buf, "os_supported=no"));

        /* Windows XP Pro x64 SP2 Workstation (AMD64 WOW64) must pass with arch=x64 */
        sim_reset();
        g_os_minor = 2u; g_os_build = 3790u; g_os_sp_major = 2u;
        g_os_product_type = 1u; /* VER_NT_WORKSTATION */
        g_arch = PROCESSOR_ARCHITECTURE_AMD64; g_is_wow64 = 1;
        make_g9sm(s1, 30u, 0x03FFu, 80u, 1u, 1u, 1u, 540, 310, 1500u, 1520u, 5349u, 5777u);
        make_g9sm(s2, 32u, 0x03FFu, 80u, 1u, 1u, 1u, 542, 310, 1510u, 1530u, 5349u, 5777u);
        push_sample(s1); push_sample(s2);
        rc = run_cmd("GXPSMC.EXE --report - --polls 2 --interval 1000");
        int ok_xp64 = (rc == 0u &&
                       has_line(g_stdout_buf, "os_version=5.2.3790") &&
                       has_line(g_stdout_buf, "os_target=winxp_x64_sp2") &&
                       has_line(g_stdout_buf, "os_supported=yes") &&
                       has_line(g_stdout_buf, "arch=x64") &&
                       has_line(g_stdout_buf, "summary.result=PASS"));

        emit_scenario("unsupported_os_gate_no_device_io", ok_9x && ok_nt4 && ok_s2k3 && ok_xp64,
                      "Rejects Win9x, NT 4.0, and Server 2003 x64 with zero device I/O; admits XP Pro x64 SP2 Workstation (arch=x64)");
    }

    /* 4. Driver missing, access denied, IOCTL failure, short length */
    {
        sim_reset(); g_drv_present = 0; g_drv_open_err = ERROR_FILE_NOT_FOUND;
        rc = run_cmd("GXPSMC.EXE --cli");
        int ok_miss = (rc == 3u && g_drv_open_handles == 0 && g_ioctl_calls == 0);

        sim_reset(); g_drv_present = 0; g_drv_open_err = ERROR_ACCESS_DENIED;
        rc = run_cmd("GXPSMC.EXE --report --polls 1");
        int ok_den = (rc == 3u && g_drv_contract_violations == 0 &&
                      has_line(g_stdout_buf, "poll.1.ioctl_status=access_denied") &&
                      has_line(g_stdout_buf, "summary.result=DRIVER_UNAVAILABLE"));

        sim_reset(); push_ioctl_err(1, ERROR_NOT_READY, 0u);
        rc = run_cmd("GXPSMC.EXE --cli");
        int ok_fail = (rc == 4u && g_drv_open_handles == 0);

        sim_reset(); push_ioctl_err(0, 0u, 16u);
        rc = run_cmd("GXPSMC.EXE --report --polls 1");
        int ok_short = (rc == 4u && g_drv_open_handles == 0 &&
                        has_line(g_stdout_buf, "poll.1.ioctl_status=bad_ioctl_len") &&
                        has_line(g_stdout_buf, "summary.result=IOCTL_ERROR"));

        emit_scenario("driver_absent_denied_and_ioctl_failures", ok_miss && ok_den && ok_fail && ok_short,
                      "Cleanly handles missing driver, access denied, IOCTL failure, and short 16-byte response");
    }

    /* 5. Schema checks, seqlock retries, seq==0, and valid==0 */
    {
        int ok = 1;
        /* Bad magic */
        sim_reset(); make_g9sm(s1, 2u, 0x03FFu, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        s1[0] = 'X'; push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 5u);

        /* Bad version */
        sim_reset(); make_g9sm(s1, 2u, 0x03FFu, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        s1[4] = 2u; push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 5u);

        /* Bad size */
        sim_reset(); make_g9sm(s1, 2u, 0x03FFu, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        s1[5] = 28u; push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 5u);

        /* Undefined valid mask bits 10..15 */
        sim_reset(); make_g9sm(s1, 2u, 0x07FFu, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 5u);

        /* Non-zero reserved bytes */
        sim_reset(); make_g9sm(s1, 2u, 0x03FFu, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        s1[31] = 1u; push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 5u);

        /* seq == 0 */
        sim_reset(); make_g9sm(s1, 0u, 0x03FFu, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 5u);

        /* Transient odd seq recovers on retry #3 */
        sim_reset();
        make_g9sm(s1, 7u, 0x03FFu, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        make_g9sm(s2, 8u, 0x03FFu, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        push_sample(s1); push_sample(s1); push_sample(s2);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 0u && g_ioctl_calls == 3);

        /* Persistent odd seq fails after exact 8 retries */
        sim_reset();
        push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 5u && g_ioctl_calls == 8);

        /* valid == 0 (no fields) rejected, never LIVE */
        sim_reset();
        make_g9sm(s1, 10u, 0x0000u, 50u, 1u, 1u, 1u, 450, 300, 1200u, 1200u, 5000u, 5000u);
        push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --cli") == 5u && strstr(g_stdout_buf, "50%") == NULL);

        emit_scenario("schema_seqlock_and_empty_mask_enforcement", ok,
                      "Rejects bad magic/ver/size/valid/reserved/seq=0/unstable/valid=0 and recovers transient odd seq");
    }

    /* 6. Field range boundary & out-of-range enforcement + unset mask suppression */
    {
        int ok = 1;
        /* Min valid bounds */
        sim_reset();
        make_g9sm(s1, 2u, 0x03FFu, 0u, 0u, 0u, 0u, -400, -400, 0u, 0u, 1u, 1u);
        push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --report --polls 1") == 0u &&
               has_line(g_stdout_buf, "poll.1.soc_temp_c=-40.0") &&
               has_line(g_stdout_buf, "poll.1.battery_temp_c=-40.0"));

        /* Max valid bounds */
        sim_reset();
        make_g9sm(s1, 2u, 0x03FFu, 100u, 1u, 1u, 2u, 1500, 1000, 20000u, 20000u, 20000u, 20000u);
        push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --report --polls 1") == 0u &&
               has_line(g_stdout_buf, "poll.1.soc_temp_c=150.0") &&
               has_line(g_stdout_buf, "poll.1.fan_policy=boost"));

        /* Out-of-range tests across every field */
        struct { BYTE b, e, c, p; int16_t s, bt; WORD f0, f1, f0m, f1m; } bads[] = {
            { 101, 1, 1, 1, 450, 300, 1200, 1200, 5000, 5000 },
            { 50,  2, 1, 1, 450, 300, 1200, 1200, 5000, 5000 },
            { 50,  1, 2, 1, 450, 300, 1200, 1200, 5000, 5000 },
            { 50,  1, 1, 3, 450, 300, 1200, 1200, 5000, 5000 },
            { 50,  1, 1, 1, -401, 300, 1200, 1200, 5000, 5000 },
            { 50,  1, 1, 1, 1501, 300, 1200, 1200, 5000, 5000 },
            { 50,  1, 1, 1, 450, -401, 1200, 1200, 5000, 5000 },
            { 50,  1, 1, 1, 450, 1001, 1200, 1200, 5000, 5000 },
            { 50,  1, 1, 1, 450, 300, 20001, 1200, 5000, 5000 },
            { 50,  1, 1, 1, 450, 300, 1200, 20001, 5000, 5000 },
            { 50,  1, 1, 1, 450, 300, 1200, 1200, 0, 5000 },
            { 50,  1, 1, 1, 450, 300, 1200, 1200, 5000, 20001 },
        };
        size_t i;
        for (i = 0; i < sizeof(bads) / sizeof(bads[0]); i++) {
            sim_reset();
            make_g9sm(s1, 4u, 0x03FFu, bads[i].b, bads[i].e, bads[i].c, bads[i].p,
                      bads[i].s, bads[i].bt, bads[i].f0, bads[i].f1, bads[i].f0m, bads[i].f1m);
            push_sample(s1);
            rc = run_cmd("GXPSMC.EXE --report --polls 1");
            ok &= (rc == 6u && has_line(g_stdout_buf, "summary.result=RANGE_ERROR") &&
                   strstr(g_stdout_buf, "=invalid") != NULL);
        }

        /* Unset valid bits suppress garbage out-of-range raw bytes */
        sim_reset();
        make_g9sm(s1, 6u, 0x0010u, 255u, 9u, 9u, 9u, 480, 9999, 65000u, 65000u, 0u, 0u);
        push_sample(s1);
        rc = run_cmd("GXPSMC.EXE --report --polls 1");
        ok &= (rc == 0u && has_line(g_stdout_buf, "poll.1.soc_temp_c=48.0") &&
               has_line(g_stdout_buf, "poll.1.battery_pct=unavailable") &&
               has_line(g_stdout_buf, "poll.1.bad_mask=0x0000"));

        emit_scenario("field_range_and_validity_mask_enforcement", ok,
                      "Validates all 10 field boundary ranges, rejects out-of-range with exit 6, suppresses unset bits");
    }

    /* 7. Staleness, 32-bit GetTickCount rollover, and 32-bit sequence wraparound */
    {
        /* Frozen seq over 3 polls -> STALE (exit 7) */
        sim_reset();
        g_tick_ms = 0xFFFFF000u; /* Forces 32-bit rollover across polls */
        make_g9sm(s1, 100u, 0x03FFu, 70u, 1u, 1u, 1u, 550, 310, 1500u, 1500u, 5349u, 5777u);
        push_sample(s1);
        rc = run_cmd("GXPSMC.EXE --report --polls 3 --interval 6000");
        int ok_stale = (rc == 7u &&
                        has_line(g_stdout_buf, "poll.3.stale=yes") &&
                        has_line(g_stdout_buf, "summary.seq_advanced=no") &&
                        has_line(g_stdout_buf, "summary.result=STALE"));

        /* Sequence wraparound 0xFFFFFFFE -> 0x00000002 -> 0x00000004 */
        sim_reset();
        make_g9sm(s1, 0xFFFFFFFEu, 0x03FFu, 70u, 1u, 1u, 1u, 550, 310, 1500u, 1500u, 5349u, 5777u);
        make_g9sm(s2, 0x00000002u, 0x03FFu, 70u, 1u, 1u, 1u, 551, 310, 1500u, 1500u, 5349u, 5777u);
        make_g9sm(s3, 0x00000004u, 0x03FFu, 70u, 1u, 1u, 1u, 552, 310, 1500u, 1500u, 5349u, 5777u);
        push_sample(s1); push_sample(s2); push_sample(s3);
        rc = run_cmd("GXPSMC.EXE --report --polls 3 --interval 2000");
        int ok_wrap = (rc == 0u &&
                       has_line(g_stdout_buf, "summary.seq_advanced=yes") &&
                       has_line(g_stdout_buf, "summary.seq_steps=2") &&
                       has_line(g_stdout_buf, "summary.result=PASS"));

        emit_scenario("staleness_tick_rollover_and_seq_wraparound", ok_stale && ok_wrap,
                      "Latches STALE across 32-bit GetTickCount wrap and advances cleanly across 32-bit seq wrap");
    }

    /* 8. Thermal bands, hysteresis, stalled-fan warning, and fanless/desktop Macs */
    {
        /* Hysteresis: 79.0 -> 85.0 (high) -> 95.0 (very_high) -> 82.0 (held_very_high) -> 80.0 (off) */
        BYTE t1[32], t2[32], t3[32], t4[32], t5[32];
        sim_reset();
        make_g9sm(t1, 2u, 0x03FFu, 80u, 1u, 0u, 1u, 790, 310, 1800u, 1800u, 5349u, 5777u);
        make_g9sm(t2, 4u, 0x03FFu, 80u, 1u, 0u, 1u, 850, 310, 0u, 0u, 5349u, 5777u); /* 0 RPM hot! */
        make_g9sm(t3, 6u, 0x03FFu, 80u, 1u, 0u, 2u, 950, 310, 4800u, 5100u, 5349u, 5777u);
        make_g9sm(t4, 8u, 0x03FFu, 80u, 1u, 0u, 2u, 820, 310, 4000u, 4200u, 5349u, 5777u);
        make_g9sm(t5, 10u, 0x03FFu, 80u, 1u, 0u, 1u, 800, 310, 2000u, 2000u, 5349u, 5777u);
        push_sample(t1); push_sample(t2); push_sample(t3); push_sample(t4); push_sample(t5);
        rc = run_cmd("GXPSMC.EXE --report --polls 5 --interval 1000");
        int ok_hyst = (rc == 0u &&
                       has_line(g_stdout_buf, "poll.1.thermal_band=off") &&
                       has_line(g_stdout_buf, "poll.2.thermal_band=high") &&
                       has_line(g_stdout_buf, "poll.2.fans_zero_hot=yes") &&
                       has_line(g_stdout_buf, "poll.3.thermal_band=very_high") &&
                       has_line(g_stdout_buf, "poll.3.fans_zero_hot=no") &&
                       has_line(g_stdout_buf, "poll.4.thermal_band=held_very_high") &&
                       has_line(g_stdout_buf, "poll.5.thermal_band=off") &&
                       has_line(g_stdout_buf, "summary.fans_zero_hot_polls=1"));

        /* Fanless Mac (no fan bits): high temp must NOT falsely claim fans_zero_hot */
        sim_reset();
        make_g9sm(s1, 2u, 0x0037u, 80u, 1u, 1u, 0u, 900, 340, 0u, 0u, 0u, 0u);
        make_g9sm(s2, 4u, 0x0037u, 80u, 1u, 1u, 0u, 910, 340, 0u, 0u, 0u, 0u);
        push_sample(s1); push_sample(s2);
        rc = run_cmd("GXPSMC.EXE --report --polls 2 --interval 1000");
        int ok_fanless = (rc == 0u &&
                          has_line(g_stdout_buf, "poll.1.thermal_band=high") &&
                          has_line(g_stdout_buf, "poll.1.fans_zero_hot=no") &&
                          has_line(g_stdout_buf, "summary.result=PASS_PARTIAL"));

        /* Single-fan Mac (only B_F0 valid, 0 RPM at 88 C): MUST flag fans_zero_hot */
        sim_reset();
        make_g9sm(s1, 2u, 0x0150u, 0u, 0u, 0u, 0u, 880, 0, 0u, 0u, 5200u, 0u);
        make_g9sm(s2, 4u, 0x0150u, 0u, 0u, 0u, 0u, 885, 0, 0u, 0u, 5200u, 0u);
        push_sample(s1); push_sample(s2);
        rc = run_cmd("GXPSMC.EXE --report --polls 2 --interval 1000");
        int ok_single = (rc == 0u &&
                         has_line(g_stdout_buf, "poll.1.fans_zero_hot=yes") &&
                         has_line(g_stdout_buf, "summary.result=PASS_PARTIAL"));

        emit_scenario("thermal_bands_hysteresis_and_diverse_macs", ok_hyst && ok_fanless && ok_single,
                      "Verifies thermal band hysteresis, stalled fan alerts, and fanless/single-fan partial Macs");
    }

    /* 9. Battery alerts and AC-charging deficit drain */
    {
        BYTE b1[32], b2[32], b3[32], b4[32];
        sim_reset();
        /* On AC & charging at 12% -> ok; then drops to 10% on AC & charging -> draining -> low; then unplugged 5% -> critical */
        make_g9sm(b1, 2u, 0x03FFu, 12u, 1u, 1u, 1u, 500, 310, 1200u, 1200u, 5349u, 5777u);
        make_g9sm(b2, 4u, 0x03FFu, 12u, 1u, 1u, 1u, 500, 310, 1200u, 1200u, 5349u, 5777u);
        make_g9sm(b3, 6u, 0x03FFu, 10u, 1u, 1u, 1u, 500, 310, 1200u, 1200u, 5349u, 5777u);
        make_g9sm(b4, 8u, 0x03FFu, 5u,  0u, 0u, 1u, 500, 310, 1200u, 1200u, 5349u, 5777u);
        push_sample(b1); push_sample(b2); push_sample(b3); push_sample(b4);
        rc = run_cmd("GXPSMC.EXE --report --polls 4 --interval 1000");
        int ok = (rc == 0u &&
                  has_line(g_stdout_buf, "poll.1.battery_alert=ok") &&
                  has_line(g_stdout_buf, "poll.2.battery_alert=ok") &&
                  has_line(g_stdout_buf, "poll.3.battery_alert=low") &&
                  has_line(g_stdout_buf, "poll.4.battery_alert=critical") &&
                  has_line(g_stdout_buf, "summary.worst_battery_alert=critical"));
        emit_scenario("battery_alerts_and_ac_deficit_drain", ok,
                      "Detects AC-charging deficit drain (12%->10% -> low) and critical 5% threshold");
    }

    /* 10. Tray + GUI lifecycle (FreeConsole, V1 NOTIFYICONDATAA, TaskbarCreated, resume grace, WM_ENDSESSION, concurrency) */
    {
        sim_reset();
        g_drv_present = 0; /* Start with driver missing, then recover on timer! */
        make_g9sm(s1, 10u, 0x03FFu, 84u, 1u, 1u, 1u, 523, 315, 1400u, 1420u, 5349u, 5777u);
        make_g9sm(s2, 12u, 0x03FFu, 84u, 1u, 1u, 1u, 525, 315, 1410u, 1430u, 5349u, 5777u);
        push_sample(s1); push_sample(s2); push_sample(s2); push_sample(s2); push_sample(s2);
        /* Driver comes online at t+2s -> sample 1 (WAITING), t+4s -> sample 2 (LIVE) */
        push_gui_evt(WM_TIMER, 1u, 0, 2000u, 1, -1);
        push_gui_evt(WM_TIMER, 1u, 0, 2000u, -1, -1);
        push_gui_evt(WM_PAINT, 0u, 0, 0u, -1, -1);
        /* Left click on tray opens window, WM_CLOSE in --tray hides back to tray */
        push_gui_evt(WM_APP + 17u, 1u, WM_LBUTTONUP, 0u, -1, -1);
        push_gui_evt(WM_CLOSE, 0u, 0, 0u, -1, -1);
        /* Explorer restart triggers TaskbarCreated -> NIM_ADD */
        push_gui_evt(g_taskbar_msg, 0u, 0, 0u, -1, 1);
        /* Suspend + paired resume broadcasts -> non-vetoed, single grace window, then frozen 11s -> STALE */
        push_gui_evt(WM_POWERBROADCAST, 0x0004u, 0, 0u, -1, -1);
        push_gui_evt(WM_POWERBROADCAST, 0x0012u, 0, 20000u, -1, -1);
        push_gui_evt(WM_POWERBROADCAST, 0x0007u, 0, 5000u, -1, -1);
        push_gui_evt(WM_TIMER, 1u, 0, 6000u, -1, -1); /* 5s + 6s = 11s >= 10s -> MUST trip STALE! */
        /* Clean OS shutdown */
        push_gui_evt(WM_QUERYENDSESSION, 0u, 0, 0u, -1, -1);
        push_gui_evt(WM_ENDSESSION, 1u, 0, 0u, -1, -1);

        rc = run_cmd("GXPSMC.EXE --tray");
        int ok_tray = (rc == 0u &&
                       g_free_console_calls == 1 &&
                       g_drv_contract_violations == 0 &&
                       g_drv_open_handles == 0 &&
                       g_tray_last_cbsize == FIELD_OFFSET(NOTIFYICONDATAA, szTip) + 64u &&
                       g_tray_tip_overflow == 0 &&
                       g_tray_add_calls >= 2 &&
                       g_tray_del_calls >= 1 &&
                       g_tray_active == 0 &&
                       g_icons_created > 0 &&
                       g_icons_created == g_icons_destroyed &&
                       g_defwnd_pbt_calls == 3 &&
                       g_timer_killed >= 1 &&
                       g_win_destroyed == 1 &&
                       g_paint_calls >= 1 &&
                       strstr(g_win_title, "STALE") != NULL);

        /* Right-click tray context menu Exit cleanly destroys --tray window */
        sim_reset();
        push_sample(s1);
        g_menu_return_cmd = 1003u; /* IDM_EXIT */
        push_gui_evt(WM_APP + 17u, 1u, WM_RBUTTONUP, 0u, -1, -1);
        rc = run_cmd("GXPSMC.EXE --tray");
        int ok_menu = (rc == 0u && g_win_destroyed == 1 && g_tray_active == 0 &&
                       g_icons_created == g_icons_destroyed);

        /* --fallback-tray suppresses tray icon when Win32 native battery exists */
        sim_reset();
        g_win32_sps.ACLineStatus = 1u; g_win32_sps.BatteryFlag = 0x09u; g_win32_sps.BatteryLifePercent = 84u;
        push_sample(s1);
        push_gui_evt(WM_CLOSE, 0u, 0, 0u, -1, -1);
        rc = run_cmd("GXPSMC.EXE --gui --fallback-tray");
        int ok_fb = (rc == 0u && g_tray_add_calls == 0 && g_win_destroyed == 1);

        /* Single-instance GUI activates existing window, while --cli STILL runs concurrently */
        sim_reset();
        g_existing_window = 1;
        rc = run_cmd("GXPSMC.EXE --gui");
        int ok_dup = (rc == 0u && g_existing_restored == 1 && g_drv_open_calls == 0);

        sim_reset();
        g_existing_window = 1;
        push_sample(s1);
        rc = run_cmd("GXPSMC.EXE --cli");
        int ok_conc = (rc == 0u && g_existing_restored == 0 && g_drv_open_calls == 1);

        emit_scenario("tray_gui_lifecycle_resume_and_concurrency",
                      ok_tray && ok_menu && ok_fb && ok_dup && ok_conc,
                      "Verifies --tray V1 icon/tooltip, menu Exit, --fallback-tray, TaskbarCreated, paired resume stale, WM_ENDSESSION, and CLI concurrency");
    }

    /* 11. CLI help, version, argument validation, and report write error */
    {
        int ok = 1;
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --help") == 0u && strstr(g_stdout_buf, "--report") != NULL);
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --version") == 0u && strstr(g_stdout_buf, "GXPSMC") != NULL);
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --unknown-flag") == 2u);
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --tray --cli") == 2u);
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --cli --polls 0") == 2u);
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --cli --interval 100") == 2u);
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --cli --polls") == 2u);
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --report --polls 33") == 2u);
        sim_reset(); ok &= (run_cmd("GXPSMC.EXE --report a.txt --report b.txt") == 2u);

        /* Report write error -> exit 8 */
        sim_reset();
        g_report_write_fail = 1;
        make_g9sm(s1, 2u, 0x03FFu, 80u, 1u, 1u, 1u, 500, 310, 1200u, 1200u, 5349u, 5777u);
        push_sample(s1);
        ok &= (run_cmd("GXPSMC.EXE --report C:\\NOPE\\OUT.TXT --polls 1") == 8u && g_file_open_handles == 0);

        emit_scenario("cli_usage_help_version_and_write_error", ok,
                      "Verifies --help, --version, usage rejection (exit 2), and report write failure (exit 8)");
    }

    fputs("\n  ],\n", stdout);
    printf("  \"all_passed\": %s\n}\n", g_all_ok ? "true" : "false");
    return g_all_ok ? 0 : 1;
}
'''


def sha256_file(path: Path) -> str:
    return sha256(path.read_bytes()).hexdigest()


def git_rev() -> str:
    try:
        return subprocess.check_output(
            ["git", "-C", str(DIR), "rev-parse", "--short=12", "HEAD"],
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
    except Exception:
        return "unknown"


def audit_pe32(binary: Path, objdump: str) -> dict:
    data = binary.read_bytes()
    if len(data) < 0x100 or data[:2] != b"MZ":
        raise ValueError("not an MZ/PE binary")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise ValueError("missing PE signature")
    machine, num_sec, timestamp, _, _, opt_sz, _ = struct.unpack_from("<HHIIIHH", data, pe_off + 4)
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    base_of_data = struct.unpack_from("<I", data, opt_off + 24)[0]
    os_maj, os_min, _, _, sub_maj, sub_min = struct.unpack_from("<HHHHHH", data, opt_off + 40)
    subsystem, dll_chars = struct.unpack_from("<HH", data, opt_off + 68)

    checks = {
        "machine_i386": machine == 0x014C,
        "pe32_magic": magic == 0x010B,
        "timestamp_zero": timestamp == 0,
        "base_of_data_nonzero": base_of_data != 0,
        "os_version_5_0": (os_maj, os_min) == (5, 0),
        "subsystem_version_5_0": (sub_maj, sub_min) == (5, 0),
        "subsystem_windows_cui": subsystem == 3,
        "no_dynamicbase_or_nxcompat": (dll_chars & (0x0040 | 0x0100)) == 0,
    }

    hdr = subprocess.check_output([objdump, "-p", str(binary)], text=True)
    imports: dict[str, list[str]] = {}
    cur_dll = None
    for line in hdr.splitlines():
        m = re.match(r"^\s*DLL Name:\s*(\S+)", line)
        if m:
            cur_dll = m.group(1)
            imports[cur_dll] = []
            continue
        if cur_dll:
            m2 = re.match(r"^\s*[0-9a-fA-F]+\s+(?:<none>|\d+)\s+[0-9a-fA-F]+\s+(\S+)\s*$", line)
            if m2:
                imports[cur_dll].append(m2.group(1))
            elif line.strip() == "":
                cur_dll = None

    unexpected_dlls = sorted(set(imports) - set(WIN2000_SP4_EXPORTS))
    unexpected_syms = {}
    for dll, syms in imports.items():
        bad = sorted(set(syms) - WIN2000_SP4_EXPORTS.get(dll, set()))
        if bad:
            unexpected_syms[dll] = bad

    checks["dll_allowlist_ok"] = len(unexpected_dlls) == 0 and set(imports) == set(WIN2000_SP4_EXPORTS)
    checks["imports_nonempty"] = bool(imports) and all(len(v) > 0 for v in imports.values())
    checks["win2000_sp4_and_xp_sp3_exports_ok"] = checks["imports_nonempty"] and len(unexpected_syms) == 0

    dis = subprocess.check_output([objdump, "-d", str(binary)], text=True)
    bad_isa = re.findall(
        r"\b(cmov[a-z]+|rdtsc|cpuid|fcomi[a-z]*|fucomi[a-z]*|ud2|emms|sysenter|syscall|movd|movq|pxor|xmm[0-7]|mm[0-7])\b",
        dis,
        re.I,
    )
    port_ops = re.findall(r"\t(in[bwl]?|out[bwl]?|ins[bwd]?|outs[bwd]?)\s", dis, re.I)
    bios_addrs_dis = re.findall(r"0x0*f[de]000\b|0x0*e0000\b", dis, re.I)
    bios_addrs_bin = any(
        struct.pack("<I", addr) in data for addr in (0x000FD000, 0x000FE000, 0x000E0000)
    )

    checks["i486_only_isa"] = len(bad_isa) == 0
    checks["zero_port_io"] = len(port_ops) == 0
    checks["zero_direct_bios_addresses"] = (len(bios_addrs_dis) == 0) and (not bios_addrs_bin)
    checks["contains_gxp_device_path"] = b"\\\\.\\GlassXP\x00" in data

    # Deterministic rebuild check into isolated temp file.
    with tempfile.TemporaryDirectory() as tmp:
        rebuilt = Path(tmp) / "GXPSMC.EXE"
        subprocess.run(
            ["make", "-C", str(DIR), "all", f"OUT={rebuilt}"],
            check=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        checks["deterministic_rebuild"] = sha256_file(rebuilt) == sha256_file(binary)

    return {
        "binary_name": binary.name,
        "size_bytes": len(data),
        "sha256": sha256_file(binary),
        "sections": num_sec,
        "base_of_data": f"0x{base_of_data:08x}",
        "dll_characteristics": f"0x{dll_chars:04x}",
        "imports": {k: sorted(v) for k, v in sorted(imports.items())},
        "import_count": sum(len(v) for v in imports.values()),
        "unexpected_dlls": unexpected_dlls,
        "unexpected_symbols": unexpected_syms,
        "checks": checks,
        "all_passed": all(checks.values()),
    }


def run_e2e_scenarios(host_cc: str) -> dict:
    with tempfile.TemporaryDirectory() as tmp:
        tdir = Path(tmp)
        harness = tdir / "e2e_harness.c"
        exe = tdir / "e2e_harness"
        harness.write_text(E2E_HARNESS_C, encoding="ascii")
        subprocess.run(
            [
                host_cc,
                "-std=c99",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I",
                str(DIR),
                str(harness),
                "-o",
                str(exe),
            ],
            check=True,
        )
        proc = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        if not proc.stdout.strip():
            raise RuntimeError(f"E2E harness produced no output (rc={proc.returncode}): {proc.stderr}")
        data = json.loads(proc.stdout)
        if proc.returncode != 0:
            data["all_passed"] = False
        return data


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True, help="Path to built GXPSMC.EXE")
    parser.add_argument("--objdump", default="i686-w64-mingw32-objdump")
    parser.add_argument("--host-cc", default="clang")
    parser.add_argument("--report", type=Path, help="Optional output path for JSON artifact")
    args = parser.parse_args()

    pe_audit = audit_pe32(args.binary.resolve(), args.objdump)
    e2e = run_e2e_scenarios(args.host_cc)
    result = {
        "component": "GlassXP/drivers/smc/GXPSMC.EXE",
        "git_commit": git_rev(),
        "qualification_scope": "cross_build_and_host_e2e_only",
        "targets": ["Windows 2000 SP4 (NT 5.0 x86)", "Windows XP SP3 (NT 5.1 x86)"],
        "on_device_verified": False,
        "source_sha256": sha256_file(SRC),
        "gxp_header_sha256": sha256_file(GXP_H),
        "pe32_audit": pe_audit,
        "e2e_scenarios": e2e,
        "overall_pass": bool(pe_audit["all_passed"] and e2e["all_passed"]),
    }

    text = json.dumps(result, indent=2, sort_keys=True) + "\n"
    if args.report:
        os.umask(0o077)
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 0 if result["overall_pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
