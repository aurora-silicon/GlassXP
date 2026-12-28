/*
 * Host-automated E2E simulator for GlassXP NT 5.0 Trackpad Helper (gxpinput.c).
 *
 * Compiles gxpinput.c verbatim against the real ../../include/gxp.h ABI macros
 * and a simulated Windows 2000 Pro SP4 (5.0.2195) / Windows XP Pro SP3 (5.1.2600)
 * desktop, NT registry, and GlassXP kernel bridge DeviceIoControl environment.
 */
#define _POSIX_C_SOURCE 200809L
#define GXPINPUT_HOST_TEST 1

#include <ctype.h>
#include <errno.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* ------------------------------------------------------------------------- */
/* Win32 NT 5.0 ABI types & constants for host compilation of gxpinput.c     */
/* ------------------------------------------------------------------------- */

typedef uint8_t   BYTE;
typedef uint16_t  WORD;
typedef int16_t   SHORT;
typedef uint32_t  DWORD;
typedef uint32_t  ULONG;
typedef uint32_t  UINT;
typedef int32_t   LONG;
typedef int       BOOL;
typedef uintptr_t UINT_PTR;
typedef uintptr_t ULONG_PTR;
typedef uintptr_t DWORD_PTR;
typedef uintptr_t WPARAM;
typedef intptr_t  LPARAM;
typedef intptr_t  LRESULT;
typedef void     *HANDLE;
typedef void     *HWND;
typedef void     *HINSTANCE;
typedef void     *HMODULE;
typedef void     *HICON;
typedef void     *HCURSOR;
typedef void     *HBRUSH;
typedef void     *HMENU;
typedef void     *HFONT;
typedef void     *HHOOK;
typedef void     *HKEY;
typedef void     *PVOID;
typedef BYTE     *LPBYTE;
typedef const char *LPCSTR;
typedef int (*FARPROC)(void);
typedef LRESULT (*HOOKPROC)(int, WPARAM, LPARAM);

#define CALLBACK
#define WINAPI
#define TRUE  1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

/* Include the real GlassXP shared header to verify exact ABI macro usage! */
#include "../../include/gxp.h"

#define LOWORD(l) ((WORD)((DWORD_PTR)(l) & 0xFFFFu))
#define HIWORD(l) ((WORD)(((DWORD_PTR)(l) >> 16) & 0xFFFFu))
#define MAKEWPARAM(l, h) ((WPARAM)((DWORD)((WORD)(l)) | ((DWORD)((WORD)(h)) << 16)))

#define VER_PLATFORM_WIN32_WINDOWS 1u
#define VER_PLATFORM_WIN32_NT      2u

#define ERROR_SUCCESS        0u
#define ERROR_FILE_NOT_FOUND 2u
#define ERROR_GEN_FAILURE    31u
#define ERROR_ALREADY_EXISTS 183u

#define FILE_ATTRIBUTE_READONLY  0x00000001u
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010u
#define FILE_ATTRIBUTE_NORMAL    0x00000080u
#define FILE_SHARE_READ          0x00000001u
#define FILE_SHARE_WRITE         0x00000002u
#define GENERIC_READ             0x80000000u
#define GENERIC_WRITE            0x40000000u
#define CREATE_ALWAYS            2u
#define OPEN_EXISTING            3u
#define STD_OUTPUT_HANDLE        ((DWORD)-11)
#define FILE_TYPE_UNKNOWN        0x0000u
#define FILE_TYPE_DISK           0x0001u
#define FILE_TYPE_CHAR           0x0002u

#define HKEY_LOCAL_MACHINE ((HKEY)(uintptr_t)0x80000002u)
#define KEY_READ           0x20019u
#define REG_DWORD          4u

#define WM_NULL          0x0000u
#define WM_CREATE        0x0001u
#define WM_DESTROY       0x0002u
#define WM_CLOSE         0x0010u
#define WM_QUIT          0x0012u
#define WM_ENDSESSION    0x0016u
#define WM_SETFONT       0x0030u
#define WM_COMMAND       0x0111u
#define WM_TIMER         0x0113u
#define WM_VSCROLL       0x0115u
#define WM_MOUSEMOVE     0x0200u
#define WM_LBUTTONDOWN   0x0201u
#define WM_LBUTTONUP     0x0202u
#define WM_LBUTTONDBLCLK 0x0203u
#define WM_RBUTTONDOWN   0x0204u
#define WM_RBUTTONUP     0x0205u
#define WM_MOUSEWHEEL    0x020Au
#define WM_HOTKEY        0x0312u
#define WM_APP           0x8000u

#define WH_MOUSE_LL      14
#define HC_ACTION        0

#define SB_LINEUP   0
#define SB_LINEDOWN 1
#define SB_PAGEUP   2
#define SB_PAGEDOWN 3
#define SB_VERT     1
#define SIF_RANGE   0x0001u
#define SIF_PAGE    0x0002u

#define WS_OVERLAPPED     0x00000000L
#define WS_POPUP          0x80000000L
#define WS_CHILD          0x40000000L
#define WS_VISIBLE        0x10000000L
#define WS_VSCROLL        0x00200000L
#define WS_CAPTION        0x00C00000L
#define WS_SYSMENU        0x00080000L
#define WS_MINIMIZEBOX    0x00020000L
#define WS_TABSTOP        0x00010000L
#define WS_EX_TRANSPARENT 0x00000020L
#define WS_EX_TOOLWINDOW  0x00000080L

#define BS_PUSHBUTTON    0x0000L
#define BS_DEFPUSHBUTTON 0x0001L
#define BS_AUTOCHECKBOX  0x0003L
#define BS_GROUPBOX      0x0007L
#define BS_TYPEMASK      0x000FL
#define BM_GETCHECK      0x00F0u
#define BM_SETCHECK      0x00F1u
#define BST_UNCHECKED    0
#define BST_CHECKED      1
#define BN_CLICKED       0

#define CBS_DROPDOWNLIST 0x0003L
#define CB_ADDSTRING     0x0143u
#define CB_GETCURSEL     0x0147u
#define CB_SETCURSEL     0x014Eu
#define CBN_SELCHANGE    1

#define SS_LEFT          0x0000L
#define SBS_VERT         0x0001L
#define SBS_SIZEBOX      0x0008L
#define SBS_SIZEGRIP     0x0010L

#define GW_HWNDNEXT      2
#define GWL_STYLE        (-16)
#define GWL_EXSTYLE      (-20)
#define PM_NOREMOVE      0x0000u
#define PM_REMOVE        0x0001u
#define SMTO_ABORTIFHUNG 0x0002u

#define SM_CXSCREEN          0
#define SM_CYSCREEN          1
#define SM_MOUSEPRESENT      19
#define SM_SWAPBUTTON        23
#define SM_CMOUSEBUTTONS     43
#define SM_CLEANBOOT         67
#define SM_MOUSEWHEELPRESENT 75

#define SPI_GETMOUSE       0x0003u
#define SPI_SETMOUSE       0x0004u
#define SPIF_UPDATEINIFILE 0x0001u
#define SPIF_SENDCHANGE    0x0002u

#define MOD_ALT     0x0001u
#define MOD_CONTROL 0x0002u
#define VK_LBUTTON  0x01
#define VK_RBUTTON  0x02
#define VK_TAB      0x09
#define VK_UP       0x26u
#define VK_DOWN     0x28u

#define SW_SHOWNORMAL 1
#define SW_SHOW       5
#define SW_RESTORE    9

#define MF_STRING    0x0000u
#define MF_GRAYED    0x0001u
#define MF_CHECKED   0x0008u
#define MF_POPUP     0x0010u
#define MF_SEPARATOR 0x0800u
#define TPM_RIGHTBUTTON 0x0002u
#define TPM_RETURNCMD   0x0100u

#define IDOK     1
#define IDCANCEL 2
#define MB_OK    0x0000u
#define MB_ICONINFORMATION 0x0040u
#define COLOR_BTNFACE    15
#define DEFAULT_GUI_FONT 17
#define SYSTEM_FONT      13
#define IDC_ARROW ((LPCSTR)(UINT_PTR)32512u)

#define NIM_ADD     0u
#define NIM_MODIFY  1u
#define NIM_DELETE  2u
#define NIF_MESSAGE 0x0001u
#define NIF_ICON    0x0002u
#define NIF_TIP     0x0004u

typedef struct { LONG x; LONG y; } POINT;
typedef struct { LONG left; LONG top; LONG right; LONG bottom; } RECT;
typedef struct {
    POINT     pt;
    DWORD     mouseData;
    DWORD     flags;
    DWORD     time;
    ULONG_PTR dwExtraInfo;
} MSLLHOOKSTRUCT;
typedef struct {
    UINT cbSize;
    UINT fMask;
    int  nMin;
    int  nMax;
    UINT nPage;
    int  nPos;
    int  nTrackPos;
} SCROLLINFO;

typedef struct {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    char  szCSDVersion[128];
} OSVERSIONINFOA;

typedef struct {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    char  szCSDVersion[128];
    WORD  wServicePackMajor;
    WORD  wServicePackMinor;
    WORD  wSuiteMask;
    BYTE  wProductType;
    BYTE  wReserved;
} OSVERSIONINFOEXA;

typedef LRESULT (CALLBACK *WNDPROC)(HWND, UINT, WPARAM, LPARAM);

typedef struct {
    UINT      style;
    WNDPROC   lpfnWndProc;
    int       cbClsExtra;
    int       cbWndExtra;
    HINSTANCE hInstance;
    HICON     hIcon;
    HCURSOR   hCursor;
    HBRUSH    hbrBackground;
    LPCSTR    lpszMenuName;
    LPCSTR    lpszClassName;
} WNDCLASSA;

typedef struct {
    HWND   hwnd;
    UINT   message;
    WPARAM wParam;
    LPARAM lParam;
    DWORD  time;
    POINT  pt;
} MSG;

typedef struct {
    DWORD cbSize;
    HWND  hWnd;
    UINT  uID;
    UINT  uFlags;
    UINT  uCallbackMessage;
    HICON hIcon;
    char  szTip[64];
} NOTIFYICONDATAA;

/* Forward declarations for mocked Win32 APIs */
static BOOL CloseHandle(HANDLE h);
static HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, void *sa, DWORD disp, DWORD flags, HANDLE tmpl);
static HANDLE CreateMutexA(void *sa, BOOL owner, LPCSTR name);
static BOOL DeviceIoControl(HANDLE h, DWORD code, void *inb, DWORD insz, void *outb, DWORD outsz, DWORD *ret, void *ov);
static void __attribute__((noreturn)) ExitProcess(UINT code);
static BOOL FreeConsole(void);
static LPCSTR GetCommandLineA(void);
static DWORD GetFileAttributesA(LPCSTR path);
static DWORD GetFileType(HANDLE h);
static DWORD GetLastError(void);
static DWORD GetModuleFileNameA(HINSTANCE hi, char *buf, DWORD sz);
static HMODULE GetModuleHandleA(LPCSTR name);
static DWORD GetPrivateProfileStringA(LPCSTR sec, LPCSTR key, LPCSTR def, char *buf, DWORD sz, LPCSTR path);
static FARPROC GetProcAddress(HMODULE mod, LPCSTR name);
static HANDLE GetStdHandle(DWORD which);
static DWORD GetTickCount(void);
static BOOL GetVersionExA(OSVERSIONINFOA *osvi);
static UINT GetWindowsDirectoryA(char *buf, UINT sz);
static void Sleep(DWORD ms);
static BOOL WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *written, void *ov);
static BOOL WritePrivateProfileStringA(LPCSTR sec, LPCSTR key, LPCSTR val, LPCSTR path);
static LONG RegCloseKey(HKEY k);
static LONG RegOpenKeyExA(HKEY k, LPCSTR sub, DWORD opt, DWORD sam, HKEY *out);
static LONG RegQueryValueExA(HKEY k, LPCSTR val, DWORD *rsv, DWORD *type, LPBYTE data, DWORD *cb);
static BOOL AdjustWindowRectEx(RECT *r, DWORD st, BOOL menu, DWORD ex);
static BOOL AppendMenuA(HMENU m, UINT fl, UINT_PTR id, LPCSTR text);
static LRESULT CallNextHookEx(HHOOK hh, int code, WPARAM wp, LPARAM lp);
static BOOL ClientToScreen(HWND hw, POINT *pt);
static HICON CreateIcon(HINSTANCE hi, int w, int h, BYTE planes, BYTE bpp, const BYTE *andb, const BYTE *xorb);
static HMENU CreatePopupMenu(void);
static HWND CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR txt, DWORD st, int x, int y, int w, int h, HWND par, HMENU menu, HINSTANCE hi, void *param);
static LRESULT DefWindowProcA(HWND hw, UINT msg, WPARAM wp, LPARAM lp);
static BOOL DestroyIcon(HICON hi);
static BOOL DestroyMenu(HMENU m);
static BOOL DestroyWindow(HWND hw);
static LRESULT DispatchMessageA(const MSG *m);
static BOOL EnableWindow(HWND hw, BOOL en);
static HWND FindWindowA(LPCSTR cls, LPCSTR title);
static SHORT GetAsyncKeyState(int vk);
static int GetClassNameA(HWND hw, char *buf, int maxc);
static BOOL GetClientRect(HWND hw, RECT *r);
static BOOL GetCursorPos(POINT *pt);
static HWND GetDlgItem(HWND parent, int id);
static int GetKeyboardType(int idx);
static BOOL GetMessageA(MSG *m, HWND hw, UINT lo, UINT hi);
static HWND GetParent(HWND hw);
static BOOL GetScrollInfo(HWND hw, int bar, SCROLLINFO *si);
static int GetSystemMetrics(int idx);
static HWND GetWindow(HWND hw, UINT cmd);
static LONG GetWindowLongA(HWND hw, int idx);
static BOOL GetWindowRect(HWND hw, RECT *r);
static BOOL IsDialogMessageA(HWND dlg, MSG *m);
static BOOL IsIconic(HWND hw);
static BOOL IsWindowEnabled(HWND hw);
static BOOL IsWindowVisible(HWND hw);
static BOOL KillTimer(HWND hw, UINT_PTR id);
static HCURSOR LoadCursorA(HINSTANCE hi, LPCSTR name);
static int MessageBoxA(HWND hw, LPCSTR text, LPCSTR cap, UINT type);
static BOOL PeekMessageA(MSG *m, HWND hw, UINT lo, UINT hi, UINT rm);
static BOOL PostMessageA(HWND hw, UINT msg, WPARAM wp, LPARAM lp);
static void PostQuitMessage(int code);
static WORD RegisterClassA(const WNDCLASSA *wc);
static BOOL RegisterHotKey(HWND hw, int id, UINT mod, UINT vk);
static UINT RegisterWindowMessageA(LPCSTR name);
static LRESULT SendMessageA(HWND hw, UINT msg, WPARAM wp, LPARAM lp);
static LRESULT SendMessageTimeoutA(HWND hw, UINT msg, WPARAM wp, LPARAM lp, UINT flags, UINT timeout, DWORD_PTR *res);
static HWND SetFocus(HWND hw);
static BOOL SetForegroundWindow(HWND hw);
static UINT_PTR SetTimer(HWND hw, UINT_PTR id, UINT ms, void *proc);
static BOOL SetWindowTextA(HWND hw, LPCSTR txt);
static HHOOK SetWindowsHookExA(int idHook, HOOKPROC lpfn, HINSTANCE hMod, DWORD dwThreadId);
static BOOL ShowWindow(HWND hw, int cmd);
static BOOL SystemParametersInfoA(UINT act, UINT up, PVOID pv, UINT fwi);
static BOOL TrackPopupMenu(HMENU m, UINT fl, int x, int y, int rsv, HWND hw, const RECT *rc);
static BOOL TranslateMessage(const MSG *m);
static BOOL UnhookWindowsHookEx(HHOOK hh);
static BOOL UnregisterHotKey(HWND hw, int id);
static BOOL UpdateWindow(HWND hw);
static HWND WindowFromPoint(POINT pt);
static void *GetStockObject(int id);
static BOOL Shell_NotifyIconA(DWORD msg, NOTIFYICONDATAA *nid);

/* Include the exact production source under test! */
#include "gxpinput.c"

/* ------------------------------------------------------------------------- */
/* Simulated Windows 2000 Pro SP4 / Windows XP Pro SP3 environment           */
/* ------------------------------------------------------------------------- */

typedef struct MockWnd {
    int   used;
    char  cls[64];
    char  text[512];
    DWORD style;
    DWORD exstyle;
    RECT  rect;
    int   visible;
    int   enabled;
    int   id;
    int   checked;
    int   cursel;
    int   item_count;
    int   scrollable;
    int   scroll_min, scroll_max;
    UINT  scroll_page;
    struct MockWnd *parent;
    struct MockWnd *next;
    WNDPROC wndproc;
} MockWnd;

typedef struct {
    HWND   target;
    UINT   msg;
    UINT   cmd;
    int    wheel_delta;
    LPARAM sb_lp;
} ScrollRec;

typedef struct {
    int  used;
    HWND hw;
    int  id;
    UINT mod;
    UINT vk;
} HotkeyRec;

typedef struct {
    char name[64];
    WNDPROC proc;
} WndClassRec;

typedef struct {
    /* OS identity */
    DWORD os_major, os_minor, os_build, os_platform;
    WORD  os_sp_major, os_sp_minor;
    BYTE  os_product_type;
    int   has_attach_console; /* 0 on Win2000, 1 on WinXP */

    /* Paths & CLI stdout/console */
    char  exe_path[260];
    char  win_dir[260];
    char  cmdline[512];
    int   stdout_redirected;
    int   console_attached;
    int   attach_console_calls;
    int   free_console_calls;
    char  stdout_buf[8192];
    size_t stdout_len;
    int   msgbox_calls;
    char  last_msgbox[4096];

    /* GlassXP kernel bridge simulation & strict ABI auditing */
    int   gxp_present;
    int   gxp_ioctl_fail;
    DWORD gxp_ioctl_return_bytes;
    BYTE  gxp_raw[16];
    int   gxp_info_present;
    GXP_INFO gxp_info;
    int   gxp_open_calls;
    int   gxp_open_handles;
    int   gxp_ioctl_tp_calls;
    int   gxp_bad_open_params;
    int   gxp_bad_ioctl_params;
    void (*on_sample_sleep)(DWORD ms);

    /* NT 5.0 registry input stack simulation */
    int   reg_open_calls;
    int   reg_i8042_start;
    int   reg_i8042_wheel_detect; /* -1 absent */
    int   reg_i8042_count;
    int   reg_kbdclass_count;
    int   reg_mouclass_count;
    int   reg_mouhid_count;
    int   reg_acpi_pnp0303;
    int   reg_root_pnp0303;
    int   reg_acpi_pnp0f13;
    int   reg_root_pnp0f13;

    /* Native wheel & desktop input capabilities */
    int   kbd_type;
    int   mouse_present;
    int   mouse_buttons;
    int   sm_swapbutton;
    int   sm_mousewheelpresent;
    int   intellipoint_active;
    int   shell_tray_present;

    /* /observe hook, thread timer, and GetAsyncKeyState simulation */
    int   hook_fail;
    int   hook_active;
    int   hook_install_calls;
    int   hook_unhook_calls;
    int   hook_call_next_calls;
    HOOKPROC hook_proc;
    int   obs_timer_fail;
    int   obs_timer_active;
    UINT  obs_timer_ms;
    int   obs_timer_kill_calls;
    int   obs_ticks;
    int   obs_quit_at_tick;
    void (*on_observe_tick)(int step);
    SHORT async_key_state[256];
    int   async_key_calls;

    /* SPI state + call counters */
    int   mouse_spi[3];
    UINT  mousespeed_nt;
    UINT  wheel_lines;
    int   spi_setmouse_calls;
    int   spi_setmousespeed_calls;
    int   spi_setwheellines_calls;
    int   spi_update_inifile_calls;

    /* Process / mutex / timer / tray / hotkey tracking */
    DWORD last_error;
    DWORD tick;
    int   mutex_held;
    int   timer_active;
    UINT  timer_ms;
    int   tray_added;
    int   tray_add_calls;
    int   tray_mod_calls;
    int   tray_del_calls;
    char  tray_tip[64];
    int   tray_bad_cbsize;
    int   menu_next_choice;
    int   hotkey_fail_id;
    HotkeyRec hotkeys[16];
    int   ini_flushes;

    /* Windows */
    WndClassRec classes[16];
    int         class_count;
    MockWnd     wnds[64];
    MockWnd    *cursor_wnd;
    POINT       cursor_pt;
    MockWnd    *w_tray;
    MockWnd    *w_mousez;
    MockWnd    *w_notepad;
    MockWnd    *w_groupbox;
    MockWnd    *w_scrollbar;
    MockWnd    *w_sb_parent;
    MockWnd    *w_ie;
    MockWnd    *w_dialog;

    /* Scroll log */
    ScrollRec   scrolls[256];
    int         scroll_count;

    /* Registered messages */
    char  reg_msgs[16][64];
    int   reg_msg_count;

    /* Process lifecycle */
    jmp_buf exit_jmp;
    int     exited;
    UINT    exit_code;
    int     quit_posted;
    void  (*on_message_loop_enter)(void);
} SimEnv;

static SimEnv g_env;
static int g_total_bad_open_params = 0;
static int g_total_bad_ioctl_params = 0;
static int g_total_spi_inifile_calls = 0;
static int g_total_bad_hook_params = 0;
static int g_total_bad_async_vk = 0;

static void SimSendMouseHook(WPARAM wp, LONG x, LONG y, DWORD mouseData) {
    if (g_env.hook_active && g_env.hook_proc) {
        MSLLHOOKSTRUCT ms;
        memset(&ms, 0, sizeof(ms));
        ms.pt.x = x;
        ms.pt.y = y;
        ms.mouseData = mouseData;
        ms.time = g_env.tick;
        (void)g_env.hook_proc(HC_ACTION, wp, (LPARAM)&ms);
    }
}

static void SetG9tpRaw(DWORD magic, BYTE ver, BYTE size, WORD flags, DWORD counter, DWORD reserved) {
    g_env.gxp_raw[0]  = (BYTE)(magic & 0xFFu);
    g_env.gxp_raw[1]  = (BYTE)((magic >> 8) & 0xFFu);
    g_env.gxp_raw[2]  = (BYTE)((magic >> 16) & 0xFFu);
    g_env.gxp_raw[3]  = (BYTE)((magic >> 24) & 0xFFu);
    g_env.gxp_raw[4]  = ver;
    g_env.gxp_raw[5]  = size;
    g_env.gxp_raw[6]  = (BYTE)(flags & 0xFFu);
    g_env.gxp_raw[7]  = (BYTE)((flags >> 8) & 0xFFu);
    g_env.gxp_raw[8]  = (BYTE)(counter & 0xFFu);
    g_env.gxp_raw[9]  = (BYTE)((counter >> 8) & 0xFFu);
    g_env.gxp_raw[10] = (BYTE)((counter >> 16) & 0xFFu);
    g_env.gxp_raw[11] = (BYTE)((counter >> 24) & 0xFFu);
    g_env.gxp_raw[12] = (BYTE)(reserved & 0xFFu);
    g_env.gxp_raw[13] = (BYTE)((reserved >> 8) & 0xFFu);
    g_env.gxp_raw[14] = (BYTE)((reserved >> 16) & 0xFFu);
    g_env.gxp_raw[15] = (BYTE)((reserved >> 24) & 0xFFu);
}

static DWORD GetG9tpCounter(void) {
    return (DWORD)g_env.gxp_raw[8] | ((DWORD)g_env.gxp_raw[9] << 8) |
           ((DWORD)g_env.gxp_raw[10] << 16) | ((DWORD)g_env.gxp_raw[11] << 24);
}

static void SetG9tpCounter(DWORD c) {
    g_env.gxp_raw[8]  = (BYTE)(c & 0xFFu);
    g_env.gxp_raw[9]  = (BYTE)((c >> 8) & 0xFFu);
    g_env.gxp_raw[10] = (BYTE)((c >> 16) & 0xFFu);
    g_env.gxp_raw[11] = (BYTE)((c >> 24) & 0xFFu);
}

static void SetG9tpFlags(WORD f) {
    g_env.gxp_raw[6] = (BYTE)(f & 0xFFu);
    g_env.gxp_raw[7] = (BYTE)((f >> 8) & 0xFFu);
}

static void SimResetScrollLog(void) { g_env.scroll_count = 0; }
static void SimResetStdout(void) {
    g_env.stdout_len = 0;
    g_env.stdout_buf[0] = '\0';
    g_env.msgbox_calls = 0;
    g_env.last_msgbox[0] = '\0';
}

static MockWnd *AllocWnd(const char *cls, DWORD style, DWORD exstyle, MockWnd *parent) {
    int i;
    for (i = 0; i < 64; i++) {
        if (!g_env.wnds[i].used) {
            MockWnd *w = &g_env.wnds[i];
            memset(w, 0, sizeof(*w));
            w->used = 1;
            snprintf(w->cls, sizeof(w->cls), "%s", cls);
            w->style = style;
            w->exstyle = exstyle;
            w->visible = (style & WS_VISIBLE) ? 1 : 0;
            w->enabled = 1;
            w->parent = parent;
            w->rect.left = 0; w->rect.top = 0; w->rect.right = 400; w->rect.bottom = 300;
            return w;
        }
    }
    return NULL;
}

static void SimSetupDesktopWindows(void) {
    g_env.w_tray = AllocWnd("Shell_TrayWnd", WS_POPUP | WS_VISIBLE, 0, NULL);
    g_env.w_mousez = AllocWnd("MouseZ", WS_POPUP, 0, NULL);
    snprintf(g_env.w_mousez->text, sizeof(g_env.w_mousez->text), "Magellan MSWHEEL");

    g_env.w_notepad = AllocWnd("Edit", WS_OVERLAPPED | WS_VISIBLE | WS_VSCROLL, 0, NULL);
    g_env.w_notepad->scrollable = 1;
    g_env.w_notepad->scroll_min = 0;
    g_env.w_notepad->scroll_max = 100;
    g_env.w_notepad->scroll_page = 20;

    g_env.w_groupbox = AllocWnd("Button", WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 0, g_env.w_notepad);
    g_env.w_groupbox->next = g_env.w_notepad;

    g_env.w_sb_parent = AllocWnd("CustomView", WS_OVERLAPPED | WS_VISIBLE, 0, NULL);
    g_env.w_scrollbar = AllocWnd("ScrollBar", WS_CHILD | WS_VISIBLE | SBS_VERT, 0, g_env.w_sb_parent);

    g_env.w_ie = AllocWnd("Internet Explorer_Server", WS_OVERLAPPED | WS_VISIBLE, 0, NULL);
    g_env.w_dialog = AllocWnd("#32770", WS_OVERLAPPED | WS_VISIBLE, 0, NULL);

    g_env.cursor_wnd = g_env.w_notepad;
    g_env.cursor_pt.x = 50;
    g_env.cursor_pt.y = 50;
}

static void SimInitEnv(const char *root_dir, DWORD plat, DWORD maj, DWORD min,
                       DWORD bld, WORD sp_maj, int has_attach_console) {
    memset(&g_env, 0, sizeof(g_env));
    g_env.os_platform = plat;
    g_env.os_major = maj;
    g_env.os_minor = min;
    g_env.os_build = bld;
    g_env.os_sp_major = sp_maj;
    g_env.os_sp_minor = 0u;
    g_env.os_product_type = VER_NT_WORKSTATION;
    g_env.has_attach_console = has_attach_console;

    snprintf(g_env.exe_path, sizeof(g_env.exe_path), "%s/gxp/GXPINPUT.EXE", root_dir);
    snprintf(g_env.win_dir, sizeof(g_env.win_dir), "%s/winnt", root_dir);
    snprintf(g_env.cmdline, sizeof(g_env.cmdline), "\"%s\"", g_env.exe_path);

    g_env.gxp_present = 1;
    g_env.gxp_ioctl_fail = 0;
    g_env.gxp_ioctl_return_bytes = 16u;
    SetG9tpRaw(G9TP_MAGIC, G9TP_VER, G9TP_SIZE, G9TP_ENABLE, 100u, 0u);
    g_env.gxp_info_present = 1;
    g_env.gxp_info.version = GXP_VERSION;
    g_env.gxp_info.size = (ULONG)sizeof(GXP_INFO);
    g_env.gxp_info.chip = 0x6031u;
    g_env.gxp_info.board = 0x46u;
    g_env.gxp_info.capabilities = GXP_CAP_SMC | GXP_CAP_TRACKPAD;

    g_env.reg_i8042_start = 1;
    g_env.reg_i8042_wheel_detect = 2;
    g_env.reg_i8042_count = 2;
    g_env.reg_kbdclass_count = 1;
    g_env.reg_mouclass_count = 1;
    g_env.reg_mouhid_count = 0;
    g_env.reg_acpi_pnp0303 = 1;
    g_env.reg_acpi_pnp0f13 = 1;

    g_env.kbd_type = 4;
    g_env.mouse_present = 1;
    g_env.mouse_buttons = 2;
    g_env.shell_tray_present = 1;

    g_env.mouse_spi[0] = 6;
    g_env.mouse_spi[1] = 10;
    g_env.mouse_spi[2] = 1;
    g_env.mousespeed_nt = 10u;
    g_env.wheel_lines = 3u;
    g_env.tick = 1000u;

    SimSetupDesktopWindows();
}

/* Simple POSIX INI file backing Get/WritePrivateProfileStringA */
static DWORD GetPrivateProfileStringA(LPCSTR sec, LPCSTR key, LPCSTR def, char *buf, DWORD sz, LPCSTR path) {
    FILE *f;
    char line[512];
    int in_sec = 0;
    size_t klen = strlen(key);
    snprintf(buf, sz, "%s", def ? def : "");
    f = fopen(path, "r");
    if (!f) return (DWORD)strlen(buf);
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        size_t l = strlen(p);
        while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == '\n')) p[--l] = '\0';
        if (p[0] == '[') {
            char *end = strchr(p, ']');
            if (end) {
                *end = '\0';
                in_sec = (strcasecmp(p + 1, sec) == 0);
            }
            continue;
        }
        if (in_sec && strncasecmp(p, key, klen) == 0 && p[klen] == '=') {
            snprintf(buf, sz, "%s", p + klen + 1);
            break;
        }
    }
    fclose(f);
    return (DWORD)strlen(buf);
}

static BOOL WritePrivateProfileStringA(LPCSTR sec, LPCSTR key, LPCSTR val, LPCSTR path) {
    FILE *f;
    char keys[32][64];
    char vals[32][128];
    int count = 0, found = 0, i, in_sec = 0;
    char line[512];

    if (!sec && !key && !val) {
        g_env.ini_flushes++;
        return TRUE;
    }

    f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            char *p = line;
            size_t l = strlen(p);
            while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == '\n')) p[--l] = '\0';
            if (p[0] == '[') {
                char *end = strchr(p, ']');
                if (end) { *end = '\0'; in_sec = (strcasecmp(p + 1, sec) == 0); }
                continue;
            }
            if (in_sec) {
                char *eq = strchr(p, '=');
                if (eq && count < 32) {
                    *eq = '\0';
                    snprintf(keys[count], sizeof(keys[count]), "%s", p);
                    snprintf(vals[count], sizeof(vals[count]), "%s", eq + 1);
                    count++;
                }
            }
        }
        fclose(f);
    }

    for (i = 0; i < count; i++) {
        if (strcasecmp(keys[i], key) == 0) {
            snprintf(vals[i], sizeof(vals[i]), "%s", val);
            found = 1;
            break;
        }
    }
    if (!found && count < 32) {
        snprintf(keys[count], sizeof(keys[count]), "%s", key);
        snprintf(vals[count], sizeof(vals[count]), "%s", val);
        count++;
    }

    f = fopen(path, "w");
    if (!f) return FALSE;
    fprintf(f, "[%s]\r\n", sec);
    for (i = 0; i < count; i++) {
        fprintf(f, "%s=%s\r\n", keys[i], vals[i]);
    }
    fclose(f);
    return TRUE;
}

/* Mocked kernel32 / bridge / registry / user32 APIs */
#define HANDLE_MUTEX_OWNER ((HANDLE)(uintptr_t)0xCAFE0001u)
#define HANDLE_MUTEX_DUP   ((HANDLE)(uintptr_t)0xCAFE0002u)
#define HANDLE_GXP_BRIDGE  ((HANDLE)(uintptr_t)0xCAFE0010u)
#define HANDLE_STDOUT_MOCK ((HANDLE)(uintptr_t)0xCAFE0020u)

static BOOL WINAPI MockAttachConsole(DWORD pid) {
    g_env.attach_console_calls++;
    if (pid != ATTACH_PARENT_PROCESS || !g_env.has_attach_console) return FALSE;
    g_env.console_attached = 1;
    return TRUE;
}

static BOOL FreeConsole(void) {
    g_env.free_console_calls++;
    g_env.console_attached = 0;
    return TRUE;
}

static FARPROC GetProcAddress(HMODULE mod, LPCSTR name) {
    (void)mod;
    if (name && strcmp(name, "AttachConsole") == 0 && g_env.has_attach_console) {
        union { BOOL (WINAPI *fn)(DWORD); FARPROC raw; } u;
        u.fn = MockAttachConsole;
        return u.raw;
    }
    return NULL;
}

static HANDLE GetStdHandle(DWORD which) {
    if (which != STD_OUTPUT_HANDLE) return INVALID_HANDLE_VALUE;
    if (g_env.stdout_redirected || g_env.console_attached) return HANDLE_STDOUT_MOCK;
    return NULL;
}

static DWORD GetFileType(HANDLE h) {
    if (h == HANDLE_STDOUT_MOCK) {
        return g_env.console_attached ? FILE_TYPE_CHAR : FILE_TYPE_DISK;
    }
    return FILE_TYPE_UNKNOWN;
}

static BOOL CloseHandle(HANDLE h) {
    if (h == HANDLE_MUTEX_OWNER) {
        g_env.mutex_held = 0;
        return TRUE;
    }
    if (h == HANDLE_MUTEX_DUP) {
        return TRUE;
    }
    if (h == HANDLE_GXP_BRIDGE) {
        g_env.gxp_open_handles--;
        return TRUE;
    }
    if (h && h != INVALID_HANDLE_VALUE && h != HANDLE_STDOUT_MOCK) {
        fclose((FILE *)h);
    }
    return TRUE;
}

static HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, void *sa, DWORD disp, DWORD flags, HANDLE tmpl) {
    if (path && strcmp(path, GXP_PATH) == 0) {
        g_env.gxp_open_calls++;
        if (access != GENERIC_READ ||
            share != (FILE_SHARE_READ | FILE_SHARE_WRITE) ||
            sa != NULL || disp != OPEN_EXISTING || flags != 0u || tmpl != NULL) {
            g_env.gxp_bad_open_params++;
            g_total_bad_open_params++;
        }
        if (!g_env.gxp_present) {
            g_env.last_error = ERROR_FILE_NOT_FOUND;
            return INVALID_HANDLE_VALUE;
        }
        g_env.gxp_open_handles++;
        g_env.last_error = ERROR_SUCCESS;
        return HANDLE_GXP_BRIDGE;
    }

    {
        FILE *f = fopen(path, "wb");
        if (!f) {
            g_env.last_error = ERROR_FILE_NOT_FOUND;
            return INVALID_HANDLE_VALUE;
        }
        return (HANDLE)f;
    }
}

static BOOL DeviceIoControl(HANDLE h, DWORD code, void *inb, DWORD insz,
                            void *outb, DWORD outsz, DWORD *ret, void *ov) {
    if (h != HANDLE_GXP_BRIDGE) {
        g_env.last_error = ERROR_GEN_FAILURE;
        return FALSE;
    }
    if (code == GXP_IOCTL_TRACKPAD) {
        g_env.gxp_ioctl_tp_calls++;
        if (inb != NULL || insz != 0u || outb == NULL || outsz != 16u || ret == NULL || ov != NULL) {
            g_env.gxp_bad_ioctl_params++;
            g_total_bad_ioctl_params++;
        }
        if (g_env.gxp_ioctl_fail || !g_env.gxp_present) {
            if (ret) *ret = 0u;
            g_env.last_error = ERROR_GEN_FAILURE;
            return FALSE;
        }
        {
            DWORD n = g_env.gxp_ioctl_return_bytes;
            DWORD copy_n = (n <= outsz) ? n : outsz;
            if (copy_n > 0u) memcpy(outb, g_env.gxp_raw, copy_n);
            if (ret) *ret = n;
        }
        g_env.last_error = ERROR_SUCCESS;
        return TRUE;
    }
    if (code == GXP_IOCTL_INFO) {
        if (!g_env.gxp_info_present || inb != NULL || insz != 0u ||
            outb == NULL || outsz != (DWORD)sizeof(GXP_INFO) || ret == NULL || ov != NULL) {
            if (ret) *ret = 0u;
            g_env.last_error = ERROR_GEN_FAILURE;
            return FALSE;
        }
        memcpy(outb, &g_env.gxp_info, sizeof(GXP_INFO));
        *ret = (DWORD)sizeof(GXP_INFO);
        g_env.last_error = ERROR_SUCCESS;
        return TRUE;
    }
    g_env.last_error = ERROR_GEN_FAILURE;
    return FALSE;
}

static BOOL WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *written, void *ov) {
    (void)ov;
    if (h == HANDLE_STDOUT_MOCK) {
        size_t avail = sizeof(g_env.stdout_buf) - 1u - g_env.stdout_len;
        size_t take = (len < avail) ? (size_t)len : avail;
        if (take > 0) {
            memcpy(g_env.stdout_buf + g_env.stdout_len, buf, take);
            g_env.stdout_len += take;
            g_env.stdout_buf[g_env.stdout_len] = '\0';
        }
        if (written) *written = len;
        return TRUE;
    }
    if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
    {
        size_t n = fwrite(buf, 1, len, (FILE *)h);
        if (written) *written = (DWORD)n;
        return n == len;
    }
}

static void Sleep(DWORD ms) {
    g_env.tick += ms;
    if (g_env.on_sample_sleep) g_env.on_sample_sleep(ms);
    if (g_env.on_observe_tick && !g_env.obs_timer_active) {
        g_env.obs_ticks++;
        g_env.on_observe_tick(g_env.obs_ticks);
    }
}

static HANDLE CreateMutexA(void *sa, BOOL owner, LPCSTR name) {
    (void)sa; (void)owner; (void)name;
    if (g_env.mutex_held) {
        g_env.last_error = ERROR_ALREADY_EXISTS;
        return HANDLE_MUTEX_DUP;
    }
    g_env.mutex_held = 1;
    g_env.last_error = ERROR_SUCCESS;
    return HANDLE_MUTEX_OWNER;
}

static void __attribute__((noreturn)) ExitProcess(UINT code) {
    g_env.exited = 1;
    g_env.exit_code = code;
    longjmp(g_env.exit_jmp, 1);
}

static LPCSTR GetCommandLineA(void) { return g_env.cmdline; }

static DWORD GetFileAttributesA(LPCSTR path) {
    struct stat st;
    DWORD attr = FILE_ATTRIBUTE_NORMAL;
    if (stat(path, &st) != 0) return INVALID_FILE_ATTRIBUTES;
    if (S_ISDIR(st.st_mode)) attr |= FILE_ATTRIBUTE_DIRECTORY;
    if ((st.st_mode & 0222) == 0) attr |= FILE_ATTRIBUTE_READONLY;
    return attr;
}

static DWORD GetLastError(void) { return g_env.last_error; }

static DWORD GetModuleFileNameA(HINSTANCE hi, char *buf, DWORD sz) {
    (void)hi;
    snprintf(buf, sz, "%s", g_env.exe_path);
    return (DWORD)strlen(buf);
}

static HMODULE GetModuleHandleA(LPCSTR name) {
    if (name && strcasecmp(name, "kernel32.dll") == 0) return (HMODULE)(uintptr_t)0x7C800000u;
    return (HMODULE)(uintptr_t)0x00400000u;
}

static DWORD GetTickCount(void) {
    if (g_env.obs_timer_active || g_env.on_observe_tick) {
        return g_env.tick;
    }
    g_env.tick += 50u;
    return g_env.tick;
}

static BOOL GetVersionExA(OSVERSIONINFOA *osvi) {
    osvi->dwMajorVersion = g_env.os_major;
    osvi->dwMinorVersion = g_env.os_minor;
    osvi->dwBuildNumber = g_env.os_build;
    osvi->dwPlatformId = g_env.os_platform;
    snprintf(osvi->szCSDVersion, sizeof(osvi->szCSDVersion), "Service Pack %u", g_env.os_sp_major);
    if (osvi->dwOSVersionInfoSize == sizeof(OSVERSIONINFOEXA)) {
        OSVERSIONINFOEXA *ex = (OSVERSIONINFOEXA *)osvi;
        ex->wServicePackMajor = g_env.os_sp_major;
        ex->wServicePackMinor = g_env.os_sp_minor;
        ex->wProductType = g_env.os_product_type;
    }
    return TRUE;
}

static UINT GetWindowsDirectoryA(char *buf, UINT sz) {
    snprintf(buf, sz, "%s", g_env.win_dir);
    return (UINT)strlen(buf);
}

/* Mocked read-only HKLM registry for NT 5.0 input stack diagnostics */
enum {
    RK_I8042 = 1,
    RK_I8042_PARAMS = 2,
    RK_I8042_ENUM = 3,
    RK_KBDCLASS_ENUM = 4,
    RK_MOUCLASS_ENUM = 5,
    RK_MOUHID_ENUM = 6,
    RK_EXIST_ONLY = 7
};

static LONG RegOpenKeyExA(HKEY k, LPCSTR sub, DWORD opt, DWORD sam, HKEY *out) {
    (void)opt; (void)sam;
    g_env.reg_open_calls++;
    if (k != HKEY_LOCAL_MACHINE || !sub) return ERROR_FILE_NOT_FOUND;
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Services\\i8042prt") == 0) {
        *out = (HKEY)(uintptr_t)RK_I8042; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Services\\i8042prt\\Parameters") == 0) {
        *out = (HKEY)(uintptr_t)RK_I8042_PARAMS; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Services\\i8042prt\\Enum") == 0) {
        *out = (HKEY)(uintptr_t)RK_I8042_ENUM; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Services\\kbdclass\\Enum") == 0) {
        *out = (HKEY)(uintptr_t)RK_KBDCLASS_ENUM; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Services\\mouclass\\Enum") == 0) {
        *out = (HKEY)(uintptr_t)RK_MOUCLASS_ENUM; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Services\\mouhid\\Enum") == 0) {
        *out = (HKEY)(uintptr_t)RK_MOUHID_ENUM; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Enum\\ACPI\\PNP0303") == 0 && g_env.reg_acpi_pnp0303) {
        *out = (HKEY)(uintptr_t)RK_EXIST_ONLY; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Enum\\Root\\*PNP0303") == 0 && g_env.reg_root_pnp0303) {
        *out = (HKEY)(uintptr_t)RK_EXIST_ONLY; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Enum\\ACPI\\PNP0F13") == 0 && g_env.reg_acpi_pnp0f13) {
        *out = (HKEY)(uintptr_t)RK_EXIST_ONLY; return ERROR_SUCCESS;
    }
    if (strcasecmp(sub, "SYSTEM\\CurrentControlSet\\Enum\\Root\\*PNP0F13") == 0 && g_env.reg_root_pnp0f13) {
        *out = (HKEY)(uintptr_t)RK_EXIST_ONLY; return ERROR_SUCCESS;
    }
    return ERROR_FILE_NOT_FOUND;
}

static LONG RegQueryValueExA(HKEY k, LPCSTR val, DWORD *rsv, DWORD *type, LPBYTE data, DWORD *cb) {
    int id = (int)(uintptr_t)k;
    int v = -1;
    (void)rsv;
    if (id == RK_I8042 && strcasecmp(val, "Start") == 0) v = g_env.reg_i8042_start;
    else if (id == RK_I8042_PARAMS && strcasecmp(val, "EnableWheelDetection") == 0) v = g_env.reg_i8042_wheel_detect;
    else if (id == RK_I8042_ENUM && strcasecmp(val, "Count") == 0) v = g_env.reg_i8042_count;
    else if (id == RK_KBDCLASS_ENUM && strcasecmp(val, "Count") == 0) v = g_env.reg_kbdclass_count;
    else if (id == RK_MOUCLASS_ENUM && strcasecmp(val, "Count") == 0) v = g_env.reg_mouclass_count;
    else if (id == RK_MOUHID_ENUM && strcasecmp(val, "Count") == 0) v = g_env.reg_mouhid_count;
    if (v < 0) return ERROR_FILE_NOT_FOUND;
    if (type) *type = REG_DWORD;
    if (data && cb && *cb >= sizeof(DWORD)) {
        DWORD dv = (DWORD)v;
        memcpy(data, &dv, sizeof(DWORD));
        *cb = sizeof(DWORD);
        return ERROR_SUCCESS;
    }
    return ERROR_GEN_FAILURE;
}

static LONG RegCloseKey(HKEY k) { (void)k; return ERROR_SUCCESS; }

static BOOL AdjustWindowRectEx(RECT *r, DWORD st, BOOL menu, DWORD ex) {
    (void)st; (void)menu; (void)ex;
    r->right += 10; r->bottom += 30;
    return TRUE;
}
static BOOL AppendMenuA(HMENU m, UINT fl, UINT_PTR id, LPCSTR text) {
    (void)m; (void)fl; (void)id; (void)text; return TRUE;
}
static LRESULT CallNextHookEx(HHOOK hh, int code, WPARAM wp, LPARAM lp) {
    (void)hh; (void)code; (void)wp; (void)lp;
    g_env.hook_call_next_calls++;
    return 0;
}
static SHORT GetAsyncKeyState(int vk) {
    g_env.async_key_calls++;
    if (vk != VK_TAB && vk != VK_RBUTTON && vk != VK_LBUTTON) {
        g_total_bad_async_vk++;
        return 0;
    }
    {
        SHORT st = g_env.async_key_state[vk];
        g_env.async_key_state[vk] = (SHORT)((unsigned short)st & 0xFFFEu);
        return st;
    }
}
static HHOOK SetWindowsHookExA(int idHook, HOOKPROC lpfn, HINSTANCE hMod, DWORD dwThreadId) {
    g_env.hook_install_calls++;
    if (idHook != WH_MOUSE_LL || hMod == NULL || dwThreadId != 0u || lpfn == NULL) {
        g_total_bad_hook_params++;
    }
    if (g_env.hook_fail) return NULL;
    g_env.hook_active = 1;
    g_env.hook_proc = lpfn;
    return (HHOOK)(uintptr_t)0xCAFE0099u;
}
static BOOL UnhookWindowsHookEx(HHOOK hh) {
    if (hh != (HHOOK)(uintptr_t)0xCAFE0099u || !g_env.hook_active) return FALSE;
    g_env.hook_active = 0;
    g_env.hook_proc = NULL;
    g_env.hook_unhook_calls++;
    return TRUE;
}
static BOOL ClientToScreen(HWND hw, POINT *pt) {
    MockWnd *w = (MockWnd *)hw;
    if (!w) return FALSE;
    pt->x += w->rect.left; pt->y += w->rect.top;
    return TRUE;
}
static HICON CreateIcon(HINSTANCE hi, int w, int h, BYTE planes, BYTE bpp, const BYTE *andb, const BYTE *xorb) {
    static uintptr_t next_id = 0x100u;
    (void)hi; (void)w; (void)h; (void)planes; (void)bpp; (void)andb; (void)xorb;
    return (HICON)(++next_id);
}
static HMENU CreatePopupMenu(void) { return (HMENU)(uintptr_t)0x200u; }

static WNDPROC LookupClassProc(const char *cls) {
    int i;
    for (i = 0; i < g_env.class_count; i++) {
        if (strcasecmp(g_env.classes[i].name, cls) == 0) return g_env.classes[i].proc;
    }
    return NULL;
}

static HWND CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR txt, DWORD st, int x, int y, int w, int h, HWND par, HMENU menu, HINSTANCE hi, void *param) {
    MockWnd *mw;
    (void)hi; (void)param;
    mw = AllocWnd(cls, st, ex, (MockWnd *)par);
    if (!mw) return NULL;
    if (txt) snprintf(mw->text, sizeof(mw->text), "%s", txt);
    mw->rect.left = x; mw->rect.top = y; mw->rect.right = x + w; mw->rect.bottom = y + h;
    mw->id = (int)(uintptr_t)menu;
    mw->wndproc = LookupClassProc(cls);
    if (mw->wndproc) (void)mw->wndproc((HWND)mw, WM_CREATE, 0u, 0);
    return (HWND)mw;
}

static LRESULT DefWindowProcA(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    (void)hw; (void)msg; (void)wp; (void)lp; return 0;
}
static BOOL DestroyIcon(HICON hi) { (void)hi; return TRUE; }
static BOOL DestroyMenu(HMENU m) { (void)m; return TRUE; }

static BOOL DestroyWindow(HWND hw) {
    MockWnd *w = (MockWnd *)hw;
    int i;
    if (!w || !w->used) return FALSE;
    if (w->wndproc) (void)w->wndproc(hw, WM_DESTROY, 0u, 0);
    for (i = 0; i < 64; i++) {
        if (g_env.wnds[i].used && g_env.wnds[i].parent == w) g_env.wnds[i].used = 0;
    }
    w->used = 0;
    return TRUE;
}

static LRESULT DispatchMessageA(const MSG *m) {
    MockWnd *w = (MockWnd *)m->hwnd;
    if (w && w->used && w->wndproc) return w->wndproc(m->hwnd, m->message, m->wParam, m->lParam);
    return 0;
}

static BOOL EnableWindow(HWND hw, BOOL en) {
    MockWnd *w = (MockWnd *)hw;
    if (!w) return FALSE;
    w->enabled = en ? 1 : 0;
    return TRUE;
}

static HWND FindWindowA(LPCSTR cls, LPCSTR title) {
    int i;
    if (cls && strcasecmp(cls, "Shell_TrayWnd") == 0) {
        return g_env.shell_tray_present ? (HWND)g_env.w_tray : NULL;
    }
    if (cls && strcasecmp(cls, "MouseZ") == 0) {
        return g_env.intellipoint_active ? (HWND)g_env.w_mousez : NULL;
    }
    for (i = 0; i < 64; i++) {
        if (!g_env.wnds[i].used) continue;
        if (g_env.wnds[i].parent != NULL) continue;
        if (cls && strcasecmp(g_env.wnds[i].cls, cls) != 0) continue;
        if (title && strcasecmp(g_env.wnds[i].text, title) != 0) continue;
        return (HWND)&g_env.wnds[i];
    }
    return NULL;
}

static int GetClassNameA(HWND hw, char *buf, int maxc) {
    MockWnd *w = (MockWnd *)hw;
    if (!w || maxc <= 0) return 0;
    snprintf(buf, (size_t)maxc, "%s", w->cls);
    return (int)strlen(buf);
}

static BOOL GetClientRect(HWND hw, RECT *r) {
    MockWnd *w = (MockWnd *)hw;
    if (!w) return FALSE;
    r->left = 0; r->top = 0;
    r->right = w->rect.right - w->rect.left;
    r->bottom = w->rect.bottom - w->rect.top;
    return TRUE;
}

static BOOL GetCursorPos(POINT *pt) { *pt = g_env.cursor_pt; return TRUE; }

static HWND GetDlgItem(HWND parent, int id) {
    int i;
    for (i = 0; i < 64; i++) {
        if (g_env.wnds[i].used && g_env.wnds[i].parent == (MockWnd *)parent && g_env.wnds[i].id == id) {
            return (HWND)&g_env.wnds[i];
        }
    }
    return NULL;
}

static int GetKeyboardType(int idx) {
    if (idx == 0) return g_env.kbd_type;
    if (idx == 2) return 12;
    return 0;
}

static BOOL GetMessageA(MSG *m, HWND hw, UINT lo, UINT hi) {
    (void)hw; (void)lo; (void)hi;
    if (g_env.obs_timer_active) {
        g_env.tick += g_env.obs_timer_ms;
        g_env.obs_ticks++;
        if (g_env.on_observe_tick) {
            g_env.on_observe_tick(g_env.obs_ticks);
        }
        if (g_env.obs_quit_at_tick > 0 && g_env.obs_ticks >= g_env.obs_quit_at_tick) {
            if (m) {
                memset(m, 0, sizeof(*m));
                m->message = WM_QUIT;
            }
            return FALSE;
        }
        if (m) {
            memset(m, 0, sizeof(*m));
            m->hwnd = NULL;
            m->message = WM_TIMER;
            m->wParam = 0x5555u;
        }
        return TRUE;
    }
    (void)m;
    if (g_env.on_message_loop_enter && !g_env.quit_posted) {
        void (*cb)(void) = g_env.on_message_loop_enter;
        g_env.on_message_loop_enter = NULL;
        cb();
    }
    return FALSE;
}

static HWND GetParent(HWND hw) { MockWnd *w = (MockWnd *)hw; return w ? (HWND)w->parent : NULL; }

static BOOL GetScrollInfo(HWND hw, int bar, SCROLLINFO *si) {
    MockWnd *w = (MockWnd *)hw;
    (void)bar;
    if (!w || !w->scrollable) return FALSE;
    si->nMin = w->scroll_min; si->nMax = w->scroll_max; si->nPage = w->scroll_page;
    return TRUE;
}

static int GetSystemMetrics(int idx) {
    if (idx == SM_CXSCREEN) return 1024;
    if (idx == SM_CYSCREEN) return 768;
    if (idx == SM_MOUSEPRESENT) return g_env.mouse_present;
    if (idx == SM_CMOUSEBUTTONS) return g_env.mouse_buttons;
    if (idx == SM_SWAPBUTTON) return g_env.sm_swapbutton;
    if (idx == SM_CLEANBOOT) return 0;
    if (idx == SM_MOUSEWHEELPRESENT) return g_env.sm_mousewheelpresent;
    return 0;
}

static HWND GetWindow(HWND hw, UINT cmd) { MockWnd *w = (MockWnd *)hw; (void)cmd; return w ? (HWND)w->next : NULL; }

static LONG GetWindowLongA(HWND hw, int idx) {
    MockWnd *w = (MockWnd *)hw;
    if (!w) return 0L;
    if (idx == GWL_STYLE) return (LONG)w->style;
    if (idx == GWL_EXSTYLE) return (LONG)w->exstyle;
    return 0L;
}

static BOOL GetWindowRect(HWND hw, RECT *r) { MockWnd *w = (MockWnd *)hw; if (!w) return FALSE; *r = w->rect; return TRUE; }
static BOOL IsDialogMessageA(HWND dlg, MSG *m) { (void)dlg; (void)m; return FALSE; }
static BOOL IsIconic(HWND hw) { (void)hw; return FALSE; }
static BOOL IsWindowEnabled(HWND hw) { MockWnd *w = (MockWnd *)hw; return w && w->used && w->enabled; }
static BOOL IsWindowVisible(HWND hw) { MockWnd *w = (MockWnd *)hw; return w && w->used && w->visible; }

static BOOL KillTimer(HWND hw, UINT_PTR id) {
    if (hw == NULL && id == 0x5555u) {
        g_env.obs_timer_active = 0;
        g_env.obs_timer_kill_calls++;
        return TRUE;
    }
    if (id == TIMER_ID) g_env.timer_active = 0;
    return TRUE;
}

static HCURSOR LoadCursorA(HINSTANCE hi, LPCSTR name) { (void)hi; (void)name; return (HCURSOR)(uintptr_t)1u; }
static int MessageBoxA(HWND hw, LPCSTR text, LPCSTR cap, UINT type) {
    (void)hw; (void)cap; (void)type;
    g_env.msgbox_calls++;
    snprintf(g_env.last_msgbox, sizeof(g_env.last_msgbox), "%s", text ? text : "");
    return IDOK;
}
static BOOL PeekMessageA(MSG *m, HWND hw, UINT lo, UINT hi, UINT rm) { (void)m; (void)hw; (void)lo; (void)hi; (void)rm; return FALSE; }
static BOOL PostMessageA(HWND hw, UINT msg, WPARAM wp, LPARAM lp) { (void)hw; (void)msg; (void)wp; (void)lp; return TRUE; }
static void PostQuitMessage(int code) { (void)code; g_env.quit_posted = 1; }

static WORD RegisterClassA(const WNDCLASSA *wc) {
    int i;
    for (i = 0; i < g_env.class_count; i++) {
        if (strcasecmp(g_env.classes[i].name, wc->lpszClassName) == 0) {
            g_env.classes[i].proc = wc->lpfnWndProc;
            return (WORD)(i + 1);
        }
    }
    if (g_env.class_count < 16) {
        snprintf(g_env.classes[g_env.class_count].name, 64, "%s", wc->lpszClassName);
        g_env.classes[g_env.class_count].proc = wc->lpfnWndProc;
        g_env.class_count++;
        return (WORD)g_env.class_count;
    }
    return 0u;
}

static BOOL RegisterHotKey(HWND hw, int id, UINT mod, UINT vk) {
    int i;
    if (g_env.hotkey_fail_id == id) return FALSE;
    for (i = 0; i < 16; i++) {
        if (!g_env.hotkeys[i].used) {
            g_env.hotkeys[i].used = 1;
            g_env.hotkeys[i].hw = hw;
            g_env.hotkeys[i].id = id;
            g_env.hotkeys[i].mod = mod;
            g_env.hotkeys[i].vk = vk;
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL UnregisterHotKey(HWND hw, int id) {
    int i;
    for (i = 0; i < 16; i++) {
        if (g_env.hotkeys[i].used && g_env.hotkeys[i].hw == hw && g_env.hotkeys[i].id == id) {
            g_env.hotkeys[i].used = 0;
            return TRUE;
        }
    }
    return FALSE;
}

static UINT RegisterWindowMessageA(LPCSTR name) {
    int i;
    for (i = 0; i < g_env.reg_msg_count; i++) {
        if (strcmp(g_env.reg_msgs[i], name) == 0) return (UINT)(0xC000u + (UINT)i);
    }
    if (g_env.reg_msg_count < 16) {
        snprintf(g_env.reg_msgs[g_env.reg_msg_count], 64, "%s", name);
        return (UINT)(0xC000u + (UINT)(g_env.reg_msg_count++));
    }
    return 0u;
}

static LRESULT SendMessageA(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    MockWnd *w = (MockWnd *)hw;
    if (!w || !w->used) return 0;
    if (msg == CB_ADDSTRING) return (LRESULT)(w->item_count++);
    if (msg == CB_SETCURSEL) { w->cursel = (int)wp; return (LRESULT)w->cursel; }
    if (msg == CB_GETCURSEL) return (LRESULT)w->cursel;
    if (msg == BM_SETCHECK) { w->checked = (int)wp; return 0; }
    if (msg == BM_GETCHECK) return (LRESULT)w->checked;
    if (w->wndproc) return w->wndproc(hw, msg, wp, lp);
    return 0;
}

static LRESULT SendMessageTimeoutA(HWND hw, UINT msg, WPARAM wp, LPARAM lp, UINT flags, UINT timeout, DWORD_PTR *res) {
    MockWnd *w = (MockWnd *)hw;
    (void)flags; (void)timeout;
    if (!w || !w->used) return 0;
    if (w == g_env.w_mousez && msg == g_msh_msg) {
        if (res) *res = g_env.intellipoint_active ? 1u : 0u;
        return 1;
    }
    if (msg == WM_VSCROLL || msg == WM_MOUSEWHEEL) {
        if (g_env.scroll_count < 256) {
            g_env.scrolls[g_env.scroll_count].target = hw;
            g_env.scrolls[g_env.scroll_count].msg = msg;
            g_env.scrolls[g_env.scroll_count].cmd = (msg == WM_VSCROLL) ? LOWORD(wp) : 0u;
            g_env.scrolls[g_env.scroll_count].wheel_delta = (msg == WM_MOUSEWHEEL) ? (int)(short)HIWORD(wp) : 0;
            g_env.scrolls[g_env.scroll_count].sb_lp = lp;
            g_env.scroll_count++;
        }
        if (res) *res = 0u;
        return 1;
    }
    if (w->wndproc) {
        LRESULT r = w->wndproc(hw, msg, wp, lp);
        if (res) *res = (DWORD_PTR)r;
        return 1;
    }
    return 1;
}

static HWND SetFocus(HWND hw) { return hw; }
static BOOL SetForegroundWindow(HWND hw) { (void)hw; return TRUE; }

static UINT_PTR SetTimer(HWND hw, UINT_PTR id, UINT ms, void *proc) {
    (void)proc;
    if (hw == NULL) {
        if (g_env.obs_timer_fail) return 0u;
        g_env.obs_timer_active = 1;
        g_env.obs_timer_ms = ms;
        return 0x5555u;
    }
    if (id == TIMER_ID) {
        g_env.timer_active = 1;
        g_env.timer_ms = ms;
    }
    return id;
}

static BOOL SetWindowTextA(HWND hw, LPCSTR txt) {
    MockWnd *w = (MockWnd *)hw;
    if (!w) return FALSE;
    snprintf(w->text, sizeof(w->text), "%s", txt ? txt : "");
    return TRUE;
}

static BOOL ShowWindow(HWND hw, int cmd) { MockWnd *w = (MockWnd *)hw; (void)cmd; if (!w) return FALSE; w->visible = 1; return TRUE; }

static BOOL SystemParametersInfoA(UINT act, UINT up, PVOID pv, UINT fwi) {
    if ((fwi & SPIF_UPDATEINIFILE) != 0u) {
        g_env.spi_update_inifile_calls++;
        g_total_spi_inifile_calls++;
    }
    if (act == SPI_GETMOUSE) {
        int *p = (int *)pv;
        p[0] = g_env.mouse_spi[0]; p[1] = g_env.mouse_spi[1]; p[2] = g_env.mouse_spi[2];
        return TRUE;
    }
    if (act == SPI_SETMOUSE) {
        int *p = (int *)pv;
        g_env.mouse_spi[0] = p[0]; g_env.mouse_spi[1] = p[1]; g_env.mouse_spi[2] = p[2];
        g_env.spi_setmouse_calls++;
        return TRUE;
    }
    if (act == SPI_GETMOUSESPEED) {
        *(UINT *)pv = g_env.mousespeed_nt;
        return TRUE;
    }
    if (act == SPI_SETMOUSESPEED) {
        g_env.mousespeed_nt = (UINT)(UINT_PTR)pv;
        g_env.spi_setmousespeed_calls++;
        return TRUE;
    }
    if (act == SPI_GETWHEELSCROLLLINES) {
        *(UINT *)pv = g_env.wheel_lines;
        return TRUE;
    }
    if (act == SPI_SETWHEELSCROLLLINES) {
        g_env.wheel_lines = up;
        g_env.spi_setwheellines_calls++;
        return TRUE;
    }
    return FALSE;
}

static BOOL TrackPopupMenu(HMENU m, UINT fl, int x, int y, int rsv, HWND hw, const RECT *rc) {
    int c = g_env.menu_next_choice;
    (void)m; (void)fl; (void)x; (void)y; (void)rsv; (void)hw; (void)rc;
    g_env.menu_next_choice = 0;
    return c;
}
static BOOL TranslateMessage(const MSG *m) { (void)m; return TRUE; }
static BOOL UpdateWindow(HWND hw) { (void)hw; return TRUE; }
static HWND WindowFromPoint(POINT pt) { (void)pt; return (HWND)g_env.cursor_wnd; }
static void *GetStockObject(int id) { (void)id; return (void *)(uintptr_t)0x300u; }

static BOOL Shell_NotifyIconA(DWORD msg, NOTIFYICONDATAA *nid) {
    if (!g_env.shell_tray_present) return FALSE;
    if (nid->cbSize != NID_V1_SIZE) g_env.tray_bad_cbsize++;
    if (msg == NIM_ADD) {
        g_env.tray_added = 1;
        g_env.tray_add_calls++;
        snprintf(g_env.tray_tip, sizeof(g_env.tray_tip), "%s", nid->szTip);
        return TRUE;
    }
    if (msg == NIM_MODIFY) {
        if (!g_env.tray_added) return FALSE;
        g_env.tray_mod_calls++;
        snprintf(g_env.tray_tip, sizeof(g_env.tray_tip), "%s", nid->szTip);
        return TRUE;
    }
    if (msg == NIM_DELETE) {
        g_env.tray_added = 0;
        g_env.tray_del_calls++;
        return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------------- */
/* Test harness helpers                                                      */
/* ------------------------------------------------------------------------- */

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } \
} while (0)

static UINT RunProcess(const char *args, void (*on_loop)(void)) {
    jmp_buf saved_jmp;
    int saved_exited = g_env.exited;
    UINT saved_code = g_env.exit_code;
    UINT rc;

    memcpy(&saved_jmp, &g_env.exit_jmp, sizeof(saved_jmp));
    if (args && args[0] != '\0') {
        snprintf(g_env.cmdline, sizeof(g_env.cmdline), "\"%s\" %s", g_env.exe_path, args);
    } else {
        snprintf(g_env.cmdline, sizeof(g_env.cmdline), "\"%s\"", g_env.exe_path);
    }
    g_env.exited = 0;
    g_env.exit_code = 99u;
    g_env.quit_posted = 0;
    g_env.on_message_loop_enter = on_loop;
    if (setjmp(g_env.exit_jmp) == 0) {
        WinMainCRTStartup();
    }
    rc = g_env.exit_code;
    memcpy(&g_env.exit_jmp, &saved_jmp, sizeof(saved_jmp));
    g_env.exited = saved_exited;
    g_env.exit_code = saved_code;
    return rc;
}

typedef struct {
    HWND h, ui;
    HANDLE dev;
    DWORD last;
    WORD flags;
    UINT msh, tb, show, reload, ex;
    int ossup, armed, idle, busy, rem, nw, ho, sync, end;
    TpReadStatus rstat;
    DWORD oplat, omaj, omin, obld, ospmaj, ospmin;
    const char *oed, *oprod, *iscope;
    TrackpadConfig cfg;
    char p1[MAX_PATH_BUF], p2[MAX_PATH_BUF], pa[MAX_PATH_BUF];
    int cini, sfail, po, hom, om[3], hms, wo, hwl;
    UINT oms, owl;
    NOTIFYICONDATAA tr;
    HICON ia, ip;
    int tp, tim, hkr, hko;
    char ttip[64];
    DWORD ltt;
} DaemonSnap;

static void SaveDaemon(DaemonSnap *s) {
    s->h = g_hwnd; s->ui = g_ui_hwnd; s->dev = g_dev; s->last = g_last; s->flags = g_flags;
    s->msh = g_msh_msg; s->tb = g_msg_taskbar; s->show = g_msg_show_ui;
    s->reload = g_msg_reload; s->ex = g_msg_exit;
    s->ossup = g_os_supported; s->armed = g_armed; s->idle = g_idle; s->busy = g_busy;
    s->rem = g_scroll_rem; s->nw = g_native_wheel_last; s->ho = g_header_ok_last;
    s->rstat = g_read_status_last; s->sync = g_ui_syncing; s->end = g_ending_session;
    s->oplat = g_os_platform; s->omaj = g_os_major; s->omin = g_os_minor; s->obld = g_os_build;
    s->ospmaj = g_os_sp_major; s->ospmin = g_os_sp_minor;
    s->oed = g_os_edition; s->oprod = g_os_product; s->iscope = g_ini_scope;
    s->cfg = g_cfg;
    memcpy(s->p1, g_ini_primary, sizeof(s->p1));
    memcpy(s->p2, g_ini_fallback, sizeof(s->p2));
    memcpy(s->pa, g_ini_active, sizeof(s->pa));
    s->cini = g_custom_ini; s->sfail = g_save_failed;
    s->po = g_ptr_overridden; s->hom = g_has_orig_mouse;
    memcpy(s->om, g_orig_mouse, sizeof(s->om));
    s->hms = g_has_mousespeed; s->oms = g_orig_mousespeed;
    s->wo = g_wheel_overridden; s->hwl = g_has_wheel_lines; s->owl = g_orig_wheel_lines;
    s->tr = g_tray; s->ia = g_icon_active; s->ip = g_icon_paused;
    s->tp = g_tray_present; s->tim = g_tray_icon_mode;
    memcpy(s->ttip, g_tray_tip, sizeof(s->ttip));
    s->ltt = g_last_tray_try; s->hkr = g_hotkeys_registered; s->hko = g_hotkeys_ok;
}

static void RestoreDaemon(const DaemonSnap *s) {
    g_hwnd = s->h; g_ui_hwnd = s->ui; g_dev = s->dev; g_last = s->last; g_flags = s->flags;
    g_msh_msg = s->msh; g_msg_taskbar = s->tb; g_msg_show_ui = s->show;
    g_msg_reload = s->reload; g_msg_exit = s->ex;
    g_os_supported = s->ossup; g_armed = s->armed; g_idle = s->idle; g_busy = s->busy;
    g_scroll_rem = s->rem; g_native_wheel_last = s->nw; g_header_ok_last = s->ho;
    g_read_status_last = s->rstat; g_ui_syncing = s->sync; g_ending_session = s->end;
    g_os_platform = s->oplat; g_os_major = s->omaj; g_os_minor = s->omin; g_os_build = s->obld;
    g_os_sp_major = s->ospmaj; g_os_sp_minor = s->ospmin;
    g_os_edition = s->oed; g_os_product = s->oprod; g_ini_scope = s->iscope;
    g_cfg = s->cfg;
    memcpy(g_ini_primary, s->p1, sizeof(g_ini_primary));
    memcpy(g_ini_fallback, s->p2, sizeof(g_ini_fallback));
    memcpy(g_ini_active, s->pa, sizeof(g_ini_active));
    g_custom_ini = s->cini; g_save_failed = s->sfail;
    g_ptr_overridden = s->po; g_has_orig_mouse = s->hom;
    memcpy(g_orig_mouse, s->om, sizeof(g_orig_mouse));
    g_has_mousespeed = s->hms; g_orig_mousespeed = s->oms;
    g_wheel_overridden = s->wo; g_has_wheel_lines = s->hwl; g_orig_wheel_lines = s->owl;
    g_tray = s->tr; g_icon_active = s->ia; g_icon_paused = s->ip;
    g_tray_present = s->tp; g_tray_icon_mode = s->tim;
    memcpy(g_tray_tip, s->ttip, sizeof(g_tray_tip));
    g_last_tray_try = s->ltt; g_hotkeys_registered = s->hkr; g_hotkeys_ok = s->hko;
}

static UINT RunSecondProcessWhileDaemonAlive(const char *args) {
    DaemonSnap snap;
    int had_mutex = g_env.mutex_held;
    UINT rc;
    int ipc_kind = 0;

    SaveDaemon(&snap);
    if (args && strstr(args, "/exit")) ipc_kind = 3;
    else if (args && (strstr(args, "/ptr:") || strstr(args, "/scroll:") ||
                      strstr(args, "/dir:") || strstr(args, "/enable:") ||
                      strstr(args, "/hotkeys:") || strstr(args, "/reset"))) ipc_kind = 2;
    else if (args && strstr(args, "/settings")) ipc_kind = 1;

    ((MockWnd *)snap.h)->wndproc = NULL;
    rc = RunProcess(args, NULL);
    ((MockWnd *)snap.h)->wndproc = WndProc;
    g_env.mutex_held = had_mutex;
    RestoreDaemon(&snap);

    if (rc == 0u && ipc_kind == 1) (void)WndProc(g_hwnd, g_msg_show_ui, 0u, 0);
    else if (rc == 0u && ipc_kind == 2) (void)WndProc(g_hwnd, g_msg_reload, 0u, 0);
    else if (rc == 0u && ipc_kind == 3) (void)WndProc(g_hwnd, g_msg_exit, 0u, 0);
    return rc;
}

static void FirePollTimer(void) { (void)WndProc(g_hwnd, WM_TIMER, TIMER_ID, 0); }

static int FileContains(const char *path, const char *needle) {
    FILE *f = fopen(path, "rb");
    char buf[8192];
    size_t n;
    if (!f) return 0;
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return strstr(buf, needle) != NULL;
}

static int CountRegisteredHotkeys(void) {
    int i, n = 0;
    for (i = 0; i < 16; i++) if (g_env.hotkeys[i].used) n++;
    return n;
}

static void MkDirP(const char *p) { (void)mkdir(p, 0700); }

/* ------------------------------------------------------------------------- */
/* Scenario 1: Windows 2000 Pro SP4 (5.0.2195) 3-byte PS/2 fallback & reboot */
/* ------------------------------------------------------------------------- */

static char g_root[256];
static char g_report_path[320];

static int g_sample_step = 0;
static void OnSampleSleepCb(DWORD ms) {
    static const int deltas[4] = { 2, 3, -1, 0 };
    (void)ms;
    if (g_sample_step < 4) {
        SetG9tpCounter(GetG9tpCounter() + (DWORD)deltas[g_sample_step]);
        g_sample_step++;
    }
}

static void Scen1_Win2kFallbackSession1(void) {
    UINT rc;
    CHECK(g_hwnd != NULL, "Win2k 3-byte: hidden helper window created");
    CHECK(FindWindowA("GlassXPTrackpadHelper", NULL) == g_hwnd, "Win2k 3-byte: helper window findable");
    CHECK(!IsWindowVisible(g_hwnd), "Win2k 3-byte: hidden owner window stays hidden");
    CHECK(g_ui_hwnd == NULL, "Win2k 3-byte: Settings UI closed on bare launch");
    CHECK(g_env.gxp_open_handles == 1, "Win2k 3-byte: single GXP bridge handle kept open");
    CHECK(g_env.gxp_bad_open_params == 0 && g_env.gxp_bad_ioctl_params == 0,
          "Win2k 3-byte: exact CreateFileA(GXP_PATH) & DeviceIoControl(GXP_IOCTL_TRACKPAD) ABI");
    CHECK(g_env.spi_setmouse_calls == 0 && g_env.spi_setmousespeed_calls == 0 &&
          g_env.spi_setwheellines_calls == 0,
          "Win2k 3-byte: untouched default pointer/wheel SPI on unconfigured boot");
    CHECK(!FileExistsA(g_ini_primary), "Win2k 3-byte: zero INI writes on unconfigured boot");
    CHECK(g_env.timer_active && g_env.timer_ms == POLL_MS, "Win2k 3-byte: 40ms active cadence");
    CHECK(g_env.tray_added && g_env.tray_bad_cbsize == 0, "Win2k 3-byte: 88-byte tray icon added");
    CHECK(CountRegisteredHotkeys() == HK_TOTAL, "Win2k 3-byte: 7/7 hotkeys registered");

    /* Duplicate bare launch must exit 0 quietly */
    rc = RunSecondProcessWhileDaemonAlive("");
    CHECK(rc == 0u && g_ui_hwnd == NULL, "Win2k 3-byte: duplicate bare launch exits 0 quietly");

    /* Default 1x natural two-finger scroll over Notepad */
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 3u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 3 && g_env.scrolls[0].msg == WM_VSCROLL &&
          g_env.scrolls[0].target == (HWND)g_env.w_notepad && g_env.scrolls[0].cmd == SB_LINEDOWN,
          "Win2k 3-byte: +3 ticks sends 3 SB_LINEDOWN WM_VSCROLL to Notepad");

    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() - 2u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 2 && g_env.scrolls[0].cmd == SB_LINEUP,
          "Win2k 3-byte: -2 ticks sends 2 SB_LINEUP WM_VSCROLL");

    /* GroupBox transparent sibling, child ScrollBar, Internet Explorer_Server, and Dialog */
    SimResetScrollLog();
    g_env.cursor_wnd = g_env.w_groupbox;
    SetG9tpCounter(GetG9tpCounter() + 1u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 1 && g_env.scrolls[0].target == (HWND)g_env.w_notepad,
          "Win2k 3-byte: scrolls Notepad behind transparent GroupBox");

    SimResetScrollLog();
    g_env.cursor_wnd = g_env.w_scrollbar;
    SetG9tpCounter(GetG9tpCounter() + 1u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 1 && g_env.scrolls[0].target == (HWND)g_env.w_sb_parent &&
          g_env.scrolls[0].sb_lp == (LPARAM)g_env.w_scrollbar,
          "Win2k 3-byte: vertical child ScrollBar targets parent");

    SimResetScrollLog();
    g_env.cursor_wnd = g_env.w_ie;
    SetG9tpCounter(GetG9tpCounter() + 2u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 2 && g_env.scrolls[0].msg == WM_MOUSEWHEEL &&
          g_env.scrolls[0].target == (HWND)g_env.w_ie && g_env.scrolls[0].wheel_delta == -WHEEL_DELTA,
          "Win2k 3-byte: Internet Explorer_Server receives WM_MOUSEWHEEL -120 only (no double scroll)");

    SimResetScrollLog();
    g_env.cursor_wnd = g_env.w_dialog;
    SetG9tpCounter(GetG9tpCounter() + 2u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "Win2k 3-byte: non-scrollable dialog receives 0 scroll messages");
    g_env.cursor_wnd = g_env.w_notepad;

    /* IntelliPoint MouseZ suppression & clean disarm/rearm */
    SimResetScrollLog();
    g_env.intellipoint_active = 1;
    SetG9tpCounter(GetG9tpCounter() + 5u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0 && g_env.timer_ms == IDLE_POLL_MS,
          "Win2k 3-byte: IntelliPoint suppresses fallback & enters 500ms idle");
    SetG9tpCounter(GetG9tpCounter() + 4u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "Win2k 3-byte: IntelliPoint stays at 0 scroll messages");
    g_env.intellipoint_active = 0;
    SetG9tpCounter(GetG9tpCounter() + 3u);
    FirePollTimer(); /* Re-arm baseline; must not replay old 3 ticks */
    CHECK(g_env.scroll_count == 0 && g_env.timer_ms == POLL_MS,
          "Win2k 3-byte: re-arm after IntelliPoint drops stale delta");
    SetG9tpCounter(GetG9tpCounter() + 2u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 2, "Win2k 3-byte: fallback resumes cleanly after baseline");

    /* Settings UI + hotkeys + SPI_SETMOUSE + SPI_SETMOUSESPEED + INI persistence */
    (void)WndProc(g_hwnd, WM_TRAY_ICON, 1u, WM_LBUTTONUP);
    CHECK(g_ui_hwnd != NULL, "Win2k 3-byte: tray click opens Settings UI");
    {
        HWND cb = GetDlgItem(g_ui_hwnd, IDC_PTR_COMBO);
        ((MockWnd *)cb)->cursel = PTR_FAST;
        (void)UiWndProc(g_ui_hwnd, WM_COMMAND, MAKEWPARAM(IDC_PTR_COMBO, CBN_SELCHANGE), (LPARAM)cb);
    }
    (void)WndProc(g_hwnd, WM_HOTKEY, HK_SCRL_FASTER, 0);
    (void)WndProc(g_hwnd, WM_HOTKEY, HK_TOGGLE_DIR, 0);
    CHECK(g_cfg.ptr_speed == PTR_FAST && g_cfg.scroll_speed == SCROLL_MEDIUM &&
          g_cfg.scroll_dir == DIR_CLASSIC,
          "Win2k 3-byte: UI+hotkeys set Fast pointer, Medium 2x scroll, Classic dir");
    CHECK(g_env.mouse_spi[0] == 4 && g_env.mouse_spi[1] == 12 && g_env.mouse_spi[2] == 2 &&
          g_env.mousespeed_nt == 14u && g_env.wheel_lines == 5u,
          "Win2k 3-byte: live SPI_SETMOUSE, SPI_SETMOUSESPEED=14, SPI_SETWHEELSCROLLLINES=5");
    CHECK(FileExistsA(g_ini_primary) && FileContains(g_ini_primary, "PointerSpeed=fast"),
          "Win2k 3-byte: GXPINPUT.INI saved");

    /* Verify 2x Classic scroll */
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 2u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 4 && g_env.scrolls[0].cmd == SB_LINEUP,
          "Win2k 3-byte: 2x Classic turns +2 ticks into 4 SB_LINEUP");

    /* Close Settings UI -> helper keeps running */
    (void)UiWndProc(g_ui_hwnd, WM_CLOSE, 0u, 0);
    CHECK(g_ui_hwnd == NULL && FindWindowA("GlassXPTrackpadHelper", NULL) == g_hwnd,
          "Win2k 3-byte: closing Settings keeps helper alive");

    /* Reboot via WM_ENDSESSION */
    (void)WndProc(g_hwnd, WM_ENDSESSION, 1u, 0);
    CHECK(g_env.quit_posted && !g_env.tray_added && CountRegisteredHotkeys() == 0,
          "Win2k 3-byte: WM_ENDSESSION cleans up tray & hotkeys");
}

static void Scen1b_Win2kFallbackPostReboot(void) {
    char arg[384];
    UINT rc;

    CHECK(g_cfg.ptr_speed == PTR_FAST && g_cfg.scroll_speed == SCROLL_MEDIUM &&
          g_cfg.scroll_dir == DIR_CLASSIC,
          "Win2k reboot: persisted options reloaded");
    CHECK(g_env.mouse_spi[0] == 4 && g_env.mousespeed_nt == 14u && g_env.wheel_lines == 5u,
          "Win2k reboot: persisted SPI mouse & wheel settings applied");

    /* Diagnostic CLI /probe -> file */
    snprintf(arg, sizeof(arg), "/probe /out:%s", g_report_path);
    rc = RunSecondProcessWhileDaemonAlive(arg);
    CHECK(rc == 0u, "Win2k CLI: /probe /out:<file> exits 0");
    CHECK(FileContains(g_report_path, "GXPINPUT_DIAGNOSTIC=1\r\n") &&
          FileContains(g_report_path, "MODE=PROBE\r\n") &&
          FileContains(g_report_path, "DIAG_RESULT=PASS\r\n") &&
          FileContains(g_report_path, "DIAG_REASON=G9TP_FALLBACK_READY\r\n") &&
          FileContains(g_report_path, "OS_EDITION=WIN2000\r\n") &&
          FileContains(g_report_path, "OS_BUILD=2195\r\n") &&
          FileContains(g_report_path, "OS_SP_MAJOR=4\r\n") &&
          FileContains(g_report_path, "NT_I8042_WHEEL_DETECT=0\r\n") &&
          FileContains(g_report_path, "NT_I8042_ACTIVE_COUNT=2\r\n") &&
          FileContains(g_report_path, "GXP_DEVICE_OPEN=1\r\n") &&
          FileContains(g_report_path, "GXP_IOCTL_BYTES=16\r\n") &&
          FileContains(g_report_path, "G9TP_STATUS=OK\r\n") &&
          FileContains(g_report_path, "G9TP_VALID=1\r\n") &&
          FileContains(g_report_path, "GXP_INFO_CAP_TRACKPAD=1\r\n") &&
          FileContains(g_report_path, "HELPER_RUNNING=1\r\n") &&
          FileContains(g_report_path, "SCROLL_MODE=FALLBACK_ACTIVE\r\n") &&
          FileContains(g_report_path, "INI_SCOPE=EXE_DIR\r\n") &&
          !FileContains(g_report_path, g_root),
          "Win2k CLI: /probe report verified with zero leaked local paths");

    /* Diagnostic CLI /status -> redirected stdout */
    SimResetStdout();
    g_env.stdout_redirected = 1;
    rc = RunSecondProcessWhileDaemonAlive("/status");
    g_env.stdout_redirected = 0;
    CHECK(rc == 0u && strstr(g_env.stdout_buf, "MODE=STATUS\r\n") != NULL &&
          strstr(g_env.stdout_buf, "CFG_POINTER_SPEED=fast\r\n") != NULL &&
          g_env.msgbox_calls == 0,
          "Win2k CLI: /status to redirected stdout works with zero MessageBox");

    /* Diagnostic CLI /sample:5 -> redirected stdout with live deltas & 0 scroll injection */
    SimResetStdout();
    SimResetScrollLog();
    g_env.stdout_redirected = 1;
    g_sample_step = 0;
    g_env.on_sample_sleep = OnSampleSleepCb;
    rc = RunSecondProcessWhileDaemonAlive("/sample:5 /interval:20");
    g_env.on_sample_sleep = NULL;
    g_env.stdout_redirected = 0;
    CHECK(rc == 0u && g_env.scroll_count == 0 &&
          strstr(g_env.stdout_buf, "SAMPLE=2 STATUS=OK BYTES=16") != NULL &&
          strstr(g_env.stdout_buf, "DELTA=2 ") != NULL &&
          strstr(g_env.stdout_buf, "DELTA=3 ") != NULL &&
          strstr(g_env.stdout_buf, "DELTA=-1 ") != NULL &&
          strstr(g_env.stdout_buf, "SUMMARY OK=5 ERR=0 NONZERO_DELTAS=3 RESULT=PASS") != NULL,
          "Win2k CLI: /sample:5 captures signed deltas cleanly without scroll injection");

    /* Live CLI update -> 0.5x fractional carry + reversal reset */
    rc = RunSecondProcessWhileDaemonAlive("/ptr:slow /scroll:slow /dir:natural");
    CHECK(rc == 0u && g_cfg.ptr_speed == PTR_SLOW && g_cfg.scroll_speed == SCROLL_SLOW,
          "Win2k CLI: live IPC reload updated running helper");

    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 1u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "Win2k 0.5x: 1st +1 tick buffers remainder");
    SetG9tpCounter(GetG9tpCounter() + 1u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 1 && g_env.scrolls[0].cmd == SB_LINEDOWN,
          "Win2k 0.5x: 2nd +1 tick emits 1 SB_LINEDOWN");
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 1u);
    FirePollTimer();
    SetG9tpCounter(GetG9tpCounter() - 1u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "Win2k 0.5x: direction reversal clears opposite carry");
    SetG9tpCounter(GetG9tpCounter() - 1u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 1 && g_env.scrolls[0].cmd == SB_LINEUP,
          "Win2k 0.5x: second -1 emits 1 SB_LINEUP");

    /* Page mode + Pause/Resume without stale replay */
    g_env.menu_next_choice = IDM_SCRL_BASE + SCROLL_PAGE;
    (void)WndProc(g_hwnd, WM_TRAY_ICON, 1u, WM_RBUTTONUP);
    CHECK(g_cfg.scroll_speed == SCROLL_PAGE && g_env.wheel_lines == WHEEL_PAGESCROLL,
          "Win2k tray menu: Page mode updates fallback & SPI_SETWHEELSCROLLLINES");
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 2u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 1 && g_env.scrolls[0].cmd == SB_PAGEDOWN,
          "Win2k Page: +2 ticks emits 1 SB_PAGEDOWN");

    g_env.menu_next_choice = IDM_TOGGLE_ENABLE;
    (void)WndProc(g_hwnd, WM_TRAY_ICON, 1u, WM_RBUTTONUP);
    CHECK(!g_cfg.scroll_enabled && g_env.timer_ms == IDLE_POLL_MS, "Win2k pause: 500ms idle");
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 9u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "Win2k pause: 0 scroll messages");
    g_env.menu_next_choice = IDM_TOGGLE_ENABLE;
    (void)WndProc(g_hwnd, WM_TRAY_ICON, 1u, WM_RBUTTONUP);
    CHECK(g_cfg.scroll_enabled && g_env.timer_ms == POLL_MS && g_env.scroll_count == 0,
          "Win2k resume: re-arms without replaying paused ticks");

    /* Reset + 32-bit wraparound + >64 implausible guard + burst cap + /exit */
    rc = RunSecondProcessWhileDaemonAlive("/reset");
    CHECK(rc == 0u && g_env.mouse_spi[0] == 6 && g_env.mousespeed_nt == 10u && g_env.wheel_lines == 3u,
          "Win2k /reset: restores boot SPI mouse, speed=10, wheel_lines=3");

    SetG9tpCounter(0xFFFFFFFEu);
    DisarmScroll();
    FirePollTimer();
    SimResetScrollLog();
    SetG9tpCounter(0x00000002u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 4 && g_env.scrolls[0].cmd == SB_LINEDOWN,
          "Win2k wraparound: 0xFFFFFFFE -> 0x00000002 emits 4 SB_LINEDOWN");
    SimResetScrollLog();
    SetG9tpCounter(0xFFFFFFFEu);
    FirePollTimer();
    CHECK(g_env.scroll_count == 4 && g_env.scrolls[0].cmd == SB_LINEUP,
          "Win2k wraparound: 0x00000002 -> 0xFFFFFFFE emits 4 SB_LINEUP");

    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 200u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "Win2k guard: implausible jump >64 ignored");

    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 30u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 12, "Win2k guard: 1x burst capped at 12");

    rc = RunSecondProcessWhileDaemonAlive("/exit");
    CHECK(rc == 0u && g_env.quit_posted && !g_env.tray_added, "Win2k /exit: clean exit");
}

/* ------------------------------------------------------------------------- */
/* Scenario 2: Windows 2000 Pro SP4 Native PS/2 Wheel (zero double scroll)   */
/* ------------------------------------------------------------------------- */

static void Scen2_Win2kNativeWheelNoDoubleScroll(void) {
    UINT rc;
    CHECK(g_env.timer_ms == IDLE_POLL_MS, "Win2k native wheel: starts in 500ms idle");
    CHECK(g_env.spi_setmouse_calls == 0 && g_env.spi_setmousespeed_calls == 0 &&
          g_env.spi_setwheellines_calls == 0, "Win2k native wheel: zero SPI mutations at default");

    /* Case A: G9TP bit 0 == 0 AND SM_MOUSEWHEELPRESENT == 1 */
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 8u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "Win2k native wheel (flags=0): ZERO double scroll");

    /* Case B: USB wheel present (SM_MOUSEWHEELPRESENT == 1) while G9TP bit 0 STILL == 1! */
    SetG9tpFlags(G9TP_ENABLE);
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 8u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0 && g_env.timer_ms == IDLE_POLL_MS,
          "Win2k native wheel (flags=1 + SM_MOUSEWHEELPRESENT=1): ZERO double scroll");

    /* Settings UI disables fallback-only controls */
    (void)WndProc(g_hwnd, WM_TRAY_ICON, 1u, WM_LBUTTONUP);
    CHECK(g_ui_hwnd != NULL &&
          !IsWindowEnabled(GetDlgItem(g_ui_hwnd, IDC_DIR_CHK)) &&
          !IsWindowEnabled(GetDlgItem(g_ui_hwnd, IDC_EN_CHK)),
          "Win2k native wheel: fallback-only UI controls disabled");

    /* /probe reports NATIVE_WHEEL_OK and NATIVE_SUPPRESSED */
    SimResetStdout();
    g_env.stdout_redirected = 1;
    rc = RunSecondProcessWhileDaemonAlive("/probe");
    g_env.stdout_redirected = 0;
    CHECK(rc == 0u &&
          strstr(g_env.stdout_buf, "DIAG_RESULT=PASS\r\n") != NULL &&
          strstr(g_env.stdout_buf, "DIAG_REASON=NATIVE_WHEEL_OK\r\n") != NULL &&
          strstr(g_env.stdout_buf, "SCROLL_MODE=NATIVE_SUPPRESSED\r\n") != NULL &&
          strstr(g_env.stdout_buf, "DOUBLE_SCROLL_GUARD=NATIVE_WHEEL_ACTIVE\r\n") != NULL,
          "Win2k native wheel: /probe confirms NATIVE_SUPPRESSED");

    /* Pointer speed & native wheel lines still configurable, still 0 double scroll */
    rc = RunSecondProcessWhileDaemonAlive("/ptr:fastest /scroll:fast");
    CHECK(rc == 0u && g_env.mousespeed_nt == 18u && g_env.wheel_lines == 8u,
          "Win2k native wheel: pointer speed & native wheel lines configurable");
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 6u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "Win2k native wheel: still ZERO double scroll after config");

    (void)WndProc(g_hwnd, g_msg_exit, 0u, 0);
    CHECK(g_env.mousespeed_nt == 10u && g_env.wheel_lines == 3u,
          "Win2k native wheel /exit: restores boot mouse & wheel settings");
}

/* ------------------------------------------------------------------------- */
/* Scenario 3: Windows XP Pro SP3 (5.1.2600) native wheel + AttachConsole    */
/* ------------------------------------------------------------------------- */

static void Scen3_WinXpNativeAndFallback(void) {
    UINT rc;
    CHECK(g_env.timer_ms == IDLE_POLL_MS, "WinXP native wheel: starts in 500ms idle");
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 10u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0, "WinXP native wheel: ZERO double scroll");

    /* Unredirected /probe on WinXP uses dynamic AttachConsole + FreeConsole */
    SimResetStdout();
    g_env.stdout_redirected = 0;
    rc = RunSecondProcessWhileDaemonAlive("/probe");
    CHECK(rc == 0u && g_env.attach_console_calls >= 1 && g_env.free_console_calls >= 1 &&
          g_env.msgbox_calls == 0 &&
          strstr(g_env.stdout_buf, "OS_EDITION=WINXP\r\n") != NULL &&
          strstr(g_env.stdout_buf, "OS_BUILD=2600\r\n") != NULL &&
          strstr(g_env.stdout_buf, "OS_SP_MAJOR=3\r\n") != NULL &&
          strstr(g_env.stdout_buf, "SCROLL_MODE=NATIVE_SUPPRESSED\r\n") != NULL,
          "WinXP CLI: unredirected /probe uses dynamic AttachConsole cleanly");

    /* Simulate forced 3-byte PS/2 fallback activation on WinXP */
    g_env.sm_mousewheelpresent = 0;
    SetG9tpFlags(G9TP_ENABLE);
    FirePollTimer(); /* Re-arm baseline cleanly */
    CHECK(g_env.timer_ms == POLL_MS && g_env.scroll_count == 0,
          "WinXP 3-byte transition: activates 40ms cadence with fresh baseline");
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 3u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 3 && g_env.scrolls[0].cmd == SB_LINEDOWN,
          "WinXP 3-byte fallback: +3 ticks sends 3 SB_LINEDOWN");

    (void)WndProc(g_hwnd, g_msg_exit, 0u, 0);
}

/* ------------------------------------------------------------------------- */
/* Scenario 4: Bridge validation failures, reconnect, and robustness         */
/* ------------------------------------------------------------------------- */

static void Scen4_BridgeDisconnectAndReconnect(void) {
    /* Start healthy, verify scroll */
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 2u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 2, "Reconnect: initial fallback scroll works");

    /* Inject short read (8 bytes) -> must disarm & emit 0 scroll */
    SimResetScrollLog();
    g_env.gxp_ioctl_return_bytes = 8u;
    SetG9tpCounter(GetG9tpCounter() + 3u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0 && g_env.timer_ms == IDLE_POLL_MS,
          "Validation: short read disarms & enters 500ms idle");

    /* Restore 16 bytes -> re-arms on fresh baseline without replaying old +3 */
    g_env.gxp_ioctl_return_bytes = 16u;
    FirePollTimer();
    CHECK(g_env.scroll_count == 0 && g_env.timer_ms == POLL_MS,
          "Validation: recovery after short read drops stale delta");

    /* Inject bad magic -> disarms & emits 0 scroll */
    SimResetScrollLog();
    SetG9tpRaw(0x4D533947u, G9TP_VER, G9TP_SIZE, G9TP_ENABLE, 200u, 0u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0 && g_env.timer_ms == IDLE_POLL_MS,
          "Validation: bad magic disarms & emits 0 scroll");

    /* Inject non-zero reserved -> disarms & emits 0 scroll */
    SetG9tpRaw(G9TP_MAGIC, G9TP_VER, G9TP_SIZE, G9TP_ENABLE, 205u, 1u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 0 && g_env.timer_ms == IDLE_POLL_MS,
          "Validation: non-zero reserved disarms & emits 0 scroll");

    /* Inject mid-session IOCTL failure -> closes stale bridge handle immediately! */
    SetG9tpRaw(G9TP_MAGIC, G9TP_VER, G9TP_SIZE, G9TP_ENABLE, 210u, 0u);
    g_env.gxp_ioctl_fail = 1;
    FirePollTimer();
    CHECK(g_env.gxp_open_handles == 0 && g_env.scroll_count == 0 && g_env.timer_ms == IDLE_POLL_MS,
          "Reconnect: IOCTL failure closes stale handle & disarms");

    /* Bridge comes back with counter jumped +15 -> reopens, takes fresh baseline, 0 replay! */
    g_env.gxp_ioctl_fail = 0;
    SetG9tpCounter(225u);
    FirePollTimer();
    CHECK(g_env.gxp_open_handles == 1 && g_env.scroll_count == 0 && g_env.timer_ms == POLL_MS,
          "Reconnect: bridge reopen takes fresh baseline with 0 stale delta replay");

    /* Next +2 ticks scroll cleanly */
    SimResetScrollLog();
    SetG9tpCounter(227u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 2 && g_env.scrolls[0].cmd == SB_LINEDOWN,
          "Reconnect: active scroll works cleanly after bridge recovery");

    (void)WndProc(g_hwnd, g_msg_exit, 0u, 0);
}

static void Scen4b_SettingsWithoutBridgeAndRoIni(void) {
    UINT tb_msg = g_msg_taskbar;
    CHECK(g_ui_hwnd != NULL, "No-bridge /settings: opens Settings UI cleanly");
    CHECK(g_env.timer_ms == IDLE_POLL_MS, "No-bridge /settings: 500ms idle cadence");
    CHECK(strstr(((MockWnd *)GetDlgItem(g_ui_hwnd, IDC_STATUS_TXT))->text, "DEVICE_UNAVAILABLE") != NULL,
          "No-bridge /settings: status clearly indicates DEVICE_UNAVAILABLE");
    CHECK(!IsWindowEnabled(GetDlgItem(g_ui_hwnd, IDC_DIR_CHK)),
          "No-bridge /settings: fallback checkboxes disabled");

    /* Partial hotkey conflict tolerance */
    CHECK(g_hotkeys_ok == HK_TOTAL - 1 && CountRegisteredHotkeys() == HK_TOTAL - 1,
          "Robustness: tolerates single hotkey conflict (6/7 registered)");

    /* Toggle hotkeys off -> saves to WINDIR fallback since EXE dir is read-only */
    {
        HWND chk = GetDlgItem(g_ui_hwnd, IDC_HK_CHK);
        ((MockWnd *)chk)->checked = BST_UNCHECKED;
        (void)UiWndProc(g_ui_hwnd, WM_COMMAND, MAKEWPARAM(IDC_HK_CHK, BN_CLICKED), (LPARAM)chk);
    }
    CHECK(CountRegisteredHotkeys() == 0 && !g_cfg.hotkeys_enabled,
          "Robustness: unchecking hotkeys unregisters all hotkeys");
    CHECK(FileExistsA(g_ini_fallback) && FileContains(g_ini_fallback, "HotkeysEnabled=0"),
          "Robustness: read-only EXE dir falls back cleanly to WINDIR\\GXPINPUT.INI");

    /* TaskbarCreated & delayed Shell_TrayWnd */
    g_env.tray_added = 0;
    (void)WndProc(g_hwnd, tb_msg, 0u, 0);
    CHECK(g_env.tray_added, "Robustness: TaskbarCreated re-registers tray icon");

    g_env.tray_added = 0;
    g_tray_present = 0;
    g_env.shell_tray_present = 0;
    g_env.tick += 5000u;
    FirePollTimer();
    CHECK(!g_env.tray_added, "Robustness: no tray icon while Shell_TrayWnd absent");
    g_env.shell_tray_present = 1;
    g_env.tick += 5000u;
    FirePollTimer();
    CHECK(g_env.tray_added, "Robustness: delayed Shell_TrayWnd registers tray icon");

    (void)WndProc(g_hwnd, g_msg_exit, 0u, 0);
}

static void Scen4c_CorruptIniSafeDefaults(void) {
    CHECK(g_cfg.ptr_speed == PTR_DEFAULT && g_cfg.scroll_speed == SCROLL_DEFAULT &&
          g_cfg.scroll_dir == DIR_NATURAL && g_cfg.scroll_enabled == 1 &&
          g_cfg.hotkeys_enabled == 1 && g_env.spi_setmouse_calls == 0,
          "Robustness: corrupt INI values safely fall back to untouched defaults");
    (void)WndProc(g_hwnd, g_msg_exit, 0u, 0);
}

/* ------------------------------------------------------------------------- */
/* Scenario 5: Bounded privacy-safe /observe:<sec> on Win2000 SP4 & WinXP    */
/* ------------------------------------------------------------------------- */

static void ObsCb_AllViaHookAndTab(int step) {
    if (step == 2) {
        /* No-op WM_MOUSEMOVE at exact start point must NOT trigger motion */
        SimSendMouseHook(WM_MOUSEMOVE, g_env.cursor_pt.x, g_env.cursor_pt.y, 0u);
    } else if (step == 3) {
        /* Zero-delta WM_MOUSEWHEEL must NOT trigger wheel_gesture */
        SimSendMouseHook(WM_MOUSEWHEEL, g_env.cursor_pt.x, g_env.cursor_pt.y, 0u);
    } else if (step == 4) {
        /* Distinct pointer motion */
        g_env.cursor_pt.x = 137;
        g_env.cursor_pt.y = 249;
        SimSendMouseHook(WM_MOUSEMOVE, 137, 249, 0u);
    } else if (step == 6) {
        /* Secondary click (physical right button when unswapped) */
        SimSendMouseHook(WM_RBUTTONDOWN, 137, 249, 0u);
    } else if (step == 8) {
        /* Native Win32 WM_MOUSEWHEEL (-120) */
        DWORD mdata = ((DWORD)(WORD)(short)(-WHEEL_DELTA)) << 16;
        SimSendMouseHook(WM_MOUSEWHEEL, 137, 249, mdata);
    } else if (step == 10) {
        /* Tab key press */
        g_env.async_key_state[VK_TAB] = (SHORT)0x8001u;
    }
}

static void ObsCb_NativeWheelIgnoresG9tp(int step) {
    if (step == 2) {
        g_env.cursor_pt.x = 91;
        SimSendMouseHook(WM_MOUSEMOVE, 91, 50, 0u);
    } else if (step == 4) {
        SimSendMouseHook(WM_RBUTTONDOWN, 91, 50, 0u);
    } else if (step == 6) {
        /* Increment G9TP counter while native wheel is active: MUST NOT satisfy WHEEL_GESTURE */
        SetG9tpCounter(GetG9tpCounter() + 4u);
    } else if (step == 8) {
        g_env.async_key_state[VK_TAB] = (SHORT)0x8001u;
    }
}

static void ObsCb_StaleReleaseOnly(int step) {
    if (step == 2) {
        /* Release pre-held Tab -> must NOT trigger TAB=1 */
        g_env.async_key_state[VK_TAB] = 0;
    }
}

static void ObsCb_SwappedButtons(int step) {
    if (step == 2) {
        /* Physical right click when buttons are swapped is PRIMARY, must NOT trigger SECONDARY_CLICK */
        SimSendMouseHook(WM_RBUTTONDOWN, 50, 50, 0u);
        g_env.async_key_state[VK_RBUTTON] = (SHORT)0x8001u;
    } else if (step == 4) {
        g_env.cursor_pt.x = 77;
        SimSendMouseHook(WM_MOUSEMOVE, 77, 50, 0u);
    } else if (step == 6) {
        DWORD mdata = ((DWORD)(WORD)(short)(WHEEL_DELTA)) << 16;
        SimSendMouseHook(WM_MOUSEWHEEL, 77, 50, mdata);
    } else if (step == 8) {
        g_env.async_key_state[VK_TAB] = (SHORT)0x8001u;
    } else if (step == 10) {
        /* Physical left click when SM_SWAPBUTTON=1 IS secondary click */
        SimSendMouseHook(WM_LBUTTONDOWN, 77, 50, 0u);
    }
}

static void ObsCb_FallbackPollingNoHook(int step) {
    if (step == 4) {
        /* Motion via GetCursorPos only (hook intentionally unavailable) */
        g_env.cursor_pt.x = 185;
        g_env.cursor_pt.y = 215;
    } else if (step == 8) {
        /* Fast secondary tap via GetAsyncKeyState LSB only */
        g_env.async_key_state[VK_RBUTTON] = (SHORT)0x0001u;
    } else if (step == 12) {
        /* Valid plausible 3-byte fallback G9TP two-finger gesture (+2 ticks) */
        SetG9tpCounter(GetG9tpCounter() + 2u);
    } else if (step == 16) {
        /* Held Tab via GetAsyncKeyState MSB */
        g_env.async_key_state[VK_TAB] = (SHORT)0x8000u;
    }
}

static void ObsCb_FallbackG9tpGuardAndReconnect(int step) {
    if (step == 2) {
        g_env.cursor_pt.x = 142;
        SimSendMouseHook(WM_MOUSEMOVE, 142, 50, 0u);
        SimSendMouseHook(WM_RBUTTONDOWN, 142, 50, 0u);
        g_env.async_key_state[VK_TAB] = (SHORT)0x8001u;
    } else if (step == 4) {
        /* Implausible jump (>64) must NOT trigger WHEEL_GESTURE */
        SetG9tpCounter(GetG9tpCounter() + 200u);
    } else if (step == 7) {
        /* Mid-observation IOCTL failure closes handle & clears baseline */
        g_env.gxp_ioctl_fail = 1;
    } else if (step == 35) {
        /* Bridge returns after IDLE_POLL_MS with stale +5 jump: must re-baseline without triggering */
        g_env.gxp_ioctl_fail = 0;
        SetG9tpCounter(GetG9tpCounter() + 5u);
    } else if (step == 40) {
        /* Firmware clears G9TP_ENABLE bit -> counter change must NOT trigger */
        SetG9tpFlags(0u);
        SetG9tpCounter(GetG9tpCounter() + 3u);
    }
}

static void ObsCb_PartialMotionAndTab(int step) {
    if (step == 3) {
        g_env.cursor_pt.y = 180;
        SimSendMouseHook(WM_MOUSEMOVE, 50, 180, 0u);
    } else if (step == 6) {
        g_env.async_key_state[VK_TAB] = (SHORT)0x8001u;
    }
}

static void Scen5_Win2kFallbackObserveWithDaemon(void) {
    UINT rc;
    SimResetStdout();
    SimResetScrollLog();
    g_env.stdout_redirected = 1;
    g_env.hook_fail = 1; /* Exercise polling + G9TP fallback when WH_MOUSE_LL is unavailable */
    g_env.obs_ticks = 0;
    g_env.on_observe_tick = ObsCb_FallbackPollingNoHook;
    rc = RunSecondProcessWhileDaemonAlive("/observe:5");
    g_env.on_observe_tick = NULL;
    g_env.hook_fail = 0;
    g_env.stdout_redirected = 0;

    CHECK(rc == 0u && !g_env.hook_active && !g_env.obs_timer_active && g_env.scroll_count == 0 &&
          strstr(g_env.stdout_buf, "GXPINPUT_OBSERVE=1\r\n") != NULL &&
          strstr(g_env.stdout_buf, "OBSERVE_RESULT=PASS\r\n") != NULL &&
          strstr(g_env.stdout_buf, "OBSERVE_REASON=ALL_OBSERVED\r\n") != NULL &&
          strstr(g_env.stdout_buf, "OS_EDITION=WIN2000\r\n") != NULL &&
          strstr(g_env.stdout_buf, "COMPLETED_EARLY=1\r\n") != NULL &&
          strstr(g_env.stdout_buf, "MOUSE_HOOK_OK=0\r\n") != NULL &&
          strstr(g_env.stdout_buf, "NATIVE_WHEEL=0\r\n") != NULL &&
          strstr(g_env.stdout_buf, "G9TP_AVAILABLE=1\r\n") != NULL &&
          strstr(g_env.stdout_buf, "MOTION=1\r\n") != NULL &&
          strstr(g_env.stdout_buf, "SECONDARY_CLICK=1\r\n") != NULL &&
          strstr(g_env.stdout_buf, "WHEEL_GESTURE=1\r\n") != NULL &&
          strstr(g_env.stdout_buf, "TAB=1\r\n") != NULL &&
          strstr(g_env.stdout_buf, "185") == NULL &&
          strstr(g_env.stdout_buf, "215") == NULL,
          "Win2k 3-byte /observe:5 passes alongside live daemon via polling + G9TP with zero coordinates leaked");

    /* Daemon stays alive and handles normal fallback scroll right after /observe */
    FirePollTimer();
    SimResetScrollLog();
    SetG9tpCounter(GetG9tpCounter() + 2u);
    FirePollTimer();
    CHECK(g_env.scroll_count == 2 && g_env.scrolls[0].cmd == SB_LINEDOWN,
          "Win2k 3-byte: resident daemon continues scrolling cleanly after /observe");

    (void)WndProc(g_hwnd, g_msg_exit, 0u, 0);
}

int main(int argc, char **argv) {
    char d1[300], d2[300], ini_p[320];
    UINT rc;
    FILE *f;

    if (argc < 2) {
        fprintf(stderr, "Usage: %s <temp_dir>\n", argv[0]);
        return 2;
    }
    snprintf(g_root, sizeof(g_root), "%s", argv[1]);

    /* --- Scenario 1: Windows 2000 Pro SP4 (5.0.2195) 3-byte fallback + reboot --- */
    snprintf(d1, sizeof(d1), "%s/win2k_fb", g_root);
    MkDirP(d1);
    snprintf(d2, sizeof(d2), "%s/gxp", d1); MkDirP(d2);
    snprintf(d2, sizeof(d2), "%s/winnt", d1); MkDirP(d2);
    snprintf(g_report_path, sizeof(g_report_path), "%s/W2K_PROBE.TXT", d1);

    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
    g_env.sm_mousewheelpresent = 0;
    g_env.reg_i8042_wheel_detect = 0;
    rc = RunProcess("", Scen1_Win2kFallbackSession1);
    CHECK(rc == 0u && g_env.gxp_open_handles == 0, "Win2k 3-byte session 1 exited 0 & closed handle");

    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
    g_env.sm_mousewheelpresent = 0;
    g_env.reg_i8042_wheel_detect = 0;
    rc = RunProcess("", Scen1b_Win2kFallbackPostReboot);
    CHECK(rc == 0u && g_env.gxp_open_handles == 0, "Win2k 3-byte post-reboot exited 0 & closed handle");

    /* --- Scenario 2: Windows 2000 Pro SP4 Native Wheel (zero double scroll) --- */
    snprintf(d1, sizeof(d1), "%s/win2k_nw", g_root);
    MkDirP(d1);
    snprintf(d2, sizeof(d2), "%s/gxp", d1); MkDirP(d2);
    snprintf(d2, sizeof(d2), "%s/winnt", d1); MkDirP(d2);

    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
    g_env.sm_mousewheelpresent = 1;
    SetG9tpFlags(0u);
    rc = RunProcess("", Scen2_Win2kNativeWheelNoDoubleScroll);
    CHECK(rc == 0u && g_env.gxp_open_handles == 0, "Win2k native wheel session exited 0 & closed handle");

    /* --- Scenario 3: Windows XP Pro SP3 (5.1.2600) Native Wheel + Fallback --- */
    snprintf(d1, sizeof(d1), "%s/winxp", g_root);
    MkDirP(d1);
    snprintf(d2, sizeof(d2), "%s/gxp", d1); MkDirP(d2);
    snprintf(d2, sizeof(d2), "%s/winnt", d1); MkDirP(d2);

    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 1u, 2600u, 3u, 1);
    g_env.sm_mousewheelpresent = 1;
    SetG9tpFlags(0u);
    rc = RunProcess("", Scen3_WinXpNativeAndFallback);
    CHECK(rc == 0u && g_env.gxp_open_handles == 0, "WinXP session exited 0 & closed handle");

    /* --- Scenario 4a: Bridge validation errors & mid-session reconnect --- */
    snprintf(d1, sizeof(d1), "%s/reconnect", g_root);
    MkDirP(d1);
    snprintf(d2, sizeof(d2), "%s/gxp", d1); MkDirP(d2);
    snprintf(d2, sizeof(d2), "%s/winnt", d1); MkDirP(d2);

    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
    g_env.sm_mousewheelpresent = 0;
    rc = RunProcess("", Scen4_BridgeDisconnectAndReconnect);
    CHECK(rc == 0u && g_env.gxp_open_handles == 0, "Reconnect session exited 0 & closed handle");

    /* --- Scenario 4b: Diagnostic CLI error matrix (short read, bad magic/ver/size/reserved, absent bridge) --- */
    {
        static const struct {
            const char *label;
            int present;
            DWORD bytes;
            DWORD magic;
            BYTE ver;
            BYTE sz;
            DWORD rsv;
            const char *expect_status;
        } cases[] = {
            { "bridge absent",    0, 16u, G9TP_MAGIC, 1u, 16u, 0u, "G9TP_STATUS=DEVICE_UNAVAILABLE\r\n" },
            { "short read 0B",    1,  0u, G9TP_MAGIC, 1u, 16u, 0u, "G9TP_STATUS=SHORT_READ\r\n" },
            { "short read 15B",   1, 15u, G9TP_MAGIC, 1u, 16u, 0u, "G9TP_STATUS=SHORT_READ\r\n" },
            { "bad magic",        1, 16u, 0x4D533947u, 1u, 16u, 0u, "G9TP_STATUS=BAD_MAGIC\r\n" },
            { "bad version",      1, 16u, G9TP_MAGIC, 2u, 16u, 0u, "G9TP_STATUS=BAD_VERSION\r\n" },
            { "bad size",         1, 16u, G9TP_MAGIC, 1u, 32u, 0u, "G9TP_STATUS=BAD_SIZE\r\n" },
            { "nonzero reserved", 1, 16u, G9TP_MAGIC, 1u, 16u, 1u, "G9TP_STATUS=NONZERO_RESERVED\r\n" }
        };
        size_t i;
        for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
            g_env.sm_mousewheelpresent = 0;
            g_env.gxp_present = cases[i].present;
            g_env.gxp_ioctl_return_bytes = cases[i].bytes;
            SetG9tpRaw(cases[i].magic, cases[i].ver, cases[i].sz, G9TP_ENABLE, 42u, cases[i].rsv);
            g_env.stdout_redirected = 1;
            SimResetStdout();
            rc = RunProcess("/probe", NULL);
            CHECK(rc == 1u && g_env.gxp_open_handles == 0 &&
                  strstr(g_env.stdout_buf, "DIAG_RESULT=FAIL\r\n") != NULL &&
                  strstr(g_env.stdout_buf, cases[i].expect_status) != NULL,
                  cases[i].label);

            SimResetStdout();
            rc = RunProcess("/status", NULL);
            CHECK(rc == 0u && g_env.gxp_open_handles == 0 &&
                  strstr(g_env.stdout_buf, cases[i].expect_status) != NULL,
                  "status returns 0 with exact error status");
        }
    }

    /* --- Scenario 4c: Bare launch without bridge + /settings with RO EXE dir --- */
    snprintf(d1, sizeof(d1), "%s/robust", g_root);
    MkDirP(d1);
    snprintf(d2, sizeof(d2), "%s/gxp", d1); MkDirP(d2);
    snprintf(d2, sizeof(d2), "%s/winnt", d1); MkDirP(d2);

    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
    g_env.gxp_present = 0;
    rc = RunProcess("", NULL);
    CHECK(rc == 0u && g_hwnd == NULL && g_env.spi_setmouse_calls == 0 && g_env.gxp_open_handles == 0,
          "Robustness: bare launch without bridge exits 0 quietly with 0 SPI writes");

    snprintf(d2, sizeof(d2), "%s/gxp", d1);
    chmod(d2, 0500);
    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
    g_env.gxp_present = 0;
    g_env.hotkey_fail_id = HK_PTR_FASTER;
    rc = RunProcess("/settings", Scen4b_SettingsWithoutBridgeAndRoIni);
    chmod(d2, 0700);
    CHECK(rc == 0u && g_env.gxp_open_handles == 0, "Robustness: /settings without bridge exited 0");

    /* --- Scenario 4d: Unsupported OS fails closed with 0 device/registry/SPI calls --- */
    SimInitEnv(d1, VER_PLATFORM_WIN32_WINDOWS, 4u, 10u, 2222u, 0u, 0);
    rc = RunProcess("", NULL);
    CHECK(rc == 1u && g_env.gxp_open_calls == 0 && g_env.reg_open_calls == 0 && g_env.spi_setmouse_calls == 0,
          "Unsupported Win98: bare launch fails closed with 0 device/registry/SPI calls");

    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 4u, 0u, 1381u, 6u, 0);
    g_env.stdout_redirected = 1;
    SimResetStdout();
    rc = RunProcess("/probe", NULL);
    CHECK(rc == 1u && g_env.gxp_open_calls == 0 && g_env.reg_open_calls == 0 &&
          strstr(g_env.stdout_buf, "OS_SUPPORTED=0\r\n") != NULL &&
          strstr(g_env.stdout_buf, "DIAG_REASON=UNSUPPORTED_OS\r\n") != NULL,
          "Unsupported NT 4.0: /probe fails closed cleanly");

    /* --- Scenario 4e: Corrupt INI + Bad CLI arguments --- */
    snprintf(d1, sizeof(d1), "%s/corrupt", g_root);
    MkDirP(d1);
    snprintf(d2, sizeof(d2), "%s/gxp", d1); MkDirP(d2);
    snprintf(d2, sizeof(d2), "%s/winnt", d1); MkDirP(d2);
    snprintf(ini_p, sizeof(ini_p), "%s/gxp/GXPINPUT.INI", d1);
    f = fopen(ini_p, "w");
    if (f) {
        fprintf(f, "[Trackpad]\r\nPointerSpeed=warp9\r\nScrollSpeed=999\r\n"
                   "ScrollDirection=sideways\r\nScrollEnabled=maybe\r\nHotkeysEnabled=banana\r\n");
        fclose(f);
    }
    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
    rc = RunProcess("", Scen4c_CorruptIniSafeDefaults);
    CHECK(rc == 0u && g_env.gxp_open_handles == 0, "Robustness: corrupt INI exited 0");

    SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
    CHECK(RunProcess("/ptr:invalid", NULL) == 2u, "CLI: invalid /ptr returns 2");
    CHECK(RunProcess("/sample:0", NULL) == 2u, "CLI: /sample:0 returns 2");
    CHECK(RunProcess("/sample:1001", NULL) == 2u, "CLI: /sample:1001 returns 2");
    CHECK(RunProcess("/interval:10", NULL) == 2u, "CLI: /interval:10 returns 2");
    CHECK(RunProcess("/out:foo.txt", NULL) == 2u, "CLI: stray /out: returns 2");
    CHECK(RunProcess("/probe /status", NULL) == 2u, "CLI: conflicting /probe /status returns 2");
    CHECK(RunProcess("/observe:0", NULL) == 2u, "CLI: /observe:0 returns 2");
    CHECK(RunProcess("/observe:121", NULL) == 2u, "CLI: /observe:121 returns 2");
    CHECK(RunProcess("/observe:abc", NULL) == 2u, "CLI: /observe:abc returns 2");
    CHECK(RunProcess("/observe:", NULL) == 2u, "CLI: /observe: returns 2");
    CHECK(RunProcess("/observe:5 /probe", NULL) == 2u, "CLI: conflicting /observe /probe returns 2");
    CHECK(RunProcess("/observe:5 /ptr:fast", NULL) == 2u, "CLI: conflicting /observe /ptr returns 2");

    /* --- Scenario 5: Bounded privacy-safe /observe:<sec> (Win2000 SP4 & WinXP SP3) --- */
    {
        char obs_path[320];
        char arg[384];
        snprintf(d1, sizeof(d1), "%s/observe", g_root);
        MkDirP(d1);
        snprintf(d2, sizeof(d2), "%s/gxp", d1); MkDirP(d2);
        snprintf(d2, sizeof(d2), "%s/winnt", d1); MkDirP(d2);
        snprintf(obs_path, sizeof(obs_path), "%s/W2K_OBS.TXT", d1);

        /* 5a: Win2000 unredirected without /out: must fail fast (exit 2), 0 popups, 0 wait */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        g_env.sm_mousewheelpresent = 1;
        g_env.stdout_redirected = 0;
        rc = RunProcess("/observe:5", NULL);
        CHECK(rc == 2u && g_env.msgbox_calls == 0 && g_env.hook_install_calls == 0 &&
              g_env.obs_ticks == 0 && g_env.gxp_open_handles == 0,
              "Win2k /observe: unredirected without /out: fails fast (exit 2) with 0 popups & 0 wait");

        /* 5b: Win2000 /out:<file> full pass via WH_MOUSE_LL + VK_TAB, zero coords/paths */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        g_env.sm_mousewheelpresent = 1;
        SetG9tpFlags(0u);
        g_env.on_observe_tick = ObsCb_AllViaHookAndTab;
        snprintf(arg, sizeof(arg), "/observe:10 /out:%s", obs_path);
        rc = RunProcess(arg, NULL);
        g_env.on_observe_tick = NULL;
        CHECK(rc == 0u && !g_env.hook_active && g_env.hook_unhook_calls == 1 &&
              g_env.hook_call_next_calls >= 5 && !g_env.obs_timer_active &&
              g_env.obs_timer_kill_calls == 1 && g_env.gxp_open_handles == 0 &&
              g_env.msgbox_calls == 0 && g_env.spi_setmouse_calls == 0 &&
              FileContains(obs_path, "GXPINPUT_OBSERVE=1\r\n") &&
              FileContains(obs_path, "MODE=OBSERVE\r\n") &&
              FileContains(obs_path, "OBSERVE_RESULT=PASS\r\n") &&
              FileContains(obs_path, "OBSERVE_REASON=ALL_OBSERVED\r\n") &&
              FileContains(obs_path, "OS_EDITION=WIN2000\r\n") &&
              FileContains(obs_path, "OS_BUILD=2195\r\n") &&
              FileContains(obs_path, "OS_SP_MAJOR=4\r\n") &&
              FileContains(obs_path, "WINDOW_SECONDS=10\r\n") &&
              FileContains(obs_path, "COMPLETED_EARLY=1\r\n") &&
              FileContains(obs_path, "MOUSE_HOOK_OK=1\r\n") &&
              FileContains(obs_path, "NATIVE_WHEEL=1\r\n") &&
              FileContains(obs_path, "G9TP_AVAILABLE=1\r\n") &&
              FileContains(obs_path, "MOTION=1\r\n") &&
              FileContains(obs_path, "SECONDARY_CLICK=1\r\n") &&
              FileContains(obs_path, "WHEEL_GESTURE=1\r\n") &&
              FileContains(obs_path, "TAB=1\r\n") &&
              !FileContains(obs_path, "137") &&
              !FileContains(obs_path, "249") &&
              !FileContains(obs_path, g_root),
              "Win2k /observe:10 /out:<file> verifies all 4 booleans with zero leaked coords/paths");

        /* 5c: Native wheel mode must NOT accept G9TP counter in place of Win32 WM_MOUSEWHEEL */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        g_env.sm_mousewheelpresent = 1;
        SetG9tpFlags(G9TP_ENABLE);
        g_env.stdout_redirected = 1;
        SimResetStdout();
        g_env.on_observe_tick = ObsCb_NativeWheelIgnoresG9tp;
        rc = RunProcess("/observe:1", NULL);
        g_env.on_observe_tick = NULL;
        CHECK(rc == 1u && !g_env.hook_active && g_env.gxp_open_handles == 0 &&
              strstr(g_env.stdout_buf, "OBSERVE_RESULT=FAIL\r\n") != NULL &&
              strstr(g_env.stdout_buf, "OBSERVE_REASON=PARTIAL\r\n") != NULL &&
              strstr(g_env.stdout_buf, "MOTION=1\r\n") != NULL &&
              strstr(g_env.stdout_buf, "SECONDARY_CLICK=1\r\n") != NULL &&
              strstr(g_env.stdout_buf, "WHEEL_GESTURE=0\r\n") != NULL &&
              strstr(g_env.stdout_buf, "TAB=1\r\n") != NULL &&
              strstr(g_env.stdout_buf, "COMPLETED_EARLY=0\r\n") != NULL,
              "Win2k native wheel /observe: G9TP counter does NOT mask missing Win32 WM_MOUSEWHEEL");

        /* 5d: Pre-held key release & stale LSB + 32-bit GetTickCount rollover -> NO_INPUT (exit 1) */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        g_env.sm_mousewheelpresent = 1;
        g_env.tick = 0xFFFFFF00u; /* Rollover across 0xFFFFFFFF -> 0x00000000 during 1s window */
        g_env.async_key_state[VK_TAB] = (SHORT)0x8001u;     /* Held + stale LSB at t=0 */
        g_env.async_key_state[VK_RBUTTON] = (SHORT)0x0001u; /* Stale LSB from before /observe */
        g_env.stdout_redirected = 1;
        SimResetStdout();
        g_env.on_observe_tick = ObsCb_StaleReleaseOnly;
        rc = RunProcess("/observe:1", NULL);
        g_env.on_observe_tick = NULL;
        CHECK(rc == 1u && g_env.obs_ticks == 50 && !g_env.hook_active &&
              strstr(g_env.stdout_buf, "OBSERVE_RESULT=FAIL\r\n") != NULL &&
              strstr(g_env.stdout_buf, "OBSERVE_REASON=NO_INPUT\r\n") != NULL &&
              strstr(g_env.stdout_buf, "MOTION=0\r\n") != NULL &&
              strstr(g_env.stdout_buf, "SECONDARY_CLICK=0\r\n") != NULL &&
              strstr(g_env.stdout_buf, "WHEEL_GESTURE=0\r\n") != NULL &&
              strstr(g_env.stdout_buf, "TAB=0\r\n") != NULL,
              "Win2k /observe:1 ignores stale latches/releases and handles 32-bit tick rollover");

        /* 5e: SM_SWAPBUTTON=1 treats physical left click as secondary click, plus SetTimer=0 fallback */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        g_env.sm_mousewheelpresent = 1;
        g_env.sm_swapbutton = 1;
        g_env.gxp_present = 0; /* Bridge absent must still allow full Win32 observation! */
        g_env.obs_timer_fail = 1; /* Exercise PeekMessage + Sleep fallback loop */
        g_env.stdout_redirected = 1;
        SimResetStdout();
        g_env.on_observe_tick = ObsCb_SwappedButtons;
        rc = RunProcess("/observe:5", NULL);
        g_env.on_observe_tick = NULL;
        CHECK(rc == 0u && !g_env.hook_active && g_env.gxp_open_handles == 0 &&
              strstr(g_env.stdout_buf, "OBSERVE_RESULT=PASS\r\n") != NULL &&
              strstr(g_env.stdout_buf, "G9TP_AVAILABLE=0\r\n") != NULL &&
              strstr(g_env.stdout_buf, "SECONDARY_CLICK=1\r\n") != NULL &&
              g_env.obs_ticks == 10,
              "Win2k /observe:5 respects SM_SWAPBUTTON=1, works without bridge, and supports SetTimer=0 fallback");

        /* 5f: Win2000 3-byte fallback /observe alongside running resident helper (no hook -> polling + G9TP) */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        g_env.sm_mousewheelpresent = 0;
        g_env.reg_i8042_wheel_detect = 0;
        rc = RunProcess("", Scen5_Win2kFallbackObserveWithDaemon);
        CHECK(rc == 0u && g_env.gxp_open_handles == 0,
              "Win2k 3-byte /observe alongside daemon exited 0 & closed handles");

        /* 5g: WinXP SP3 (5.1.2600) unredirected /observe via dynamic AttachConsole -> full PASS + PARTIAL */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 1u, 2600u, 3u, 1);
        g_env.sm_mousewheelpresent = 1;
        SetG9tpFlags(0u);
        g_env.stdout_redirected = 0;
        SimResetStdout();
        g_env.on_observe_tick = ObsCb_AllViaHookAndTab;
        rc = RunProcess("/observe:5", NULL);
        g_env.on_observe_tick = NULL;
        CHECK(rc == 0u && g_env.attach_console_calls == 1 && g_env.free_console_calls == 1 &&
              g_env.msgbox_calls == 0 && !g_env.hook_active && g_env.gxp_open_handles == 0 &&
              strstr(g_env.stdout_buf, "OS_EDITION=WINXP\r\n") != NULL &&
              strstr(g_env.stdout_buf, "OS_BUILD=2600\r\n") != NULL &&
              strstr(g_env.stdout_buf, "OS_SP_MAJOR=3\r\n") != NULL &&
              strstr(g_env.stdout_buf, "OBSERVE_RESULT=PASS\r\n") != NULL &&
              strstr(g_env.stdout_buf, "MOTION=1\r\n") != NULL &&
              strstr(g_env.stdout_buf, "SECONDARY_CLICK=1\r\n") != NULL &&
              strstr(g_env.stdout_buf, "WHEEL_GESTURE=1\r\n") != NULL &&
              strstr(g_env.stdout_buf, "TAB=1\r\n") != NULL,
              "WinXP /observe:5 writes directly to parent console via AttachConsole and passes");

        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 1u, 2600u, 3u, 1);
        g_env.sm_mousewheelpresent = 1;
        g_env.stdout_redirected = 0;
        SimResetStdout();
        g_env.on_observe_tick = ObsCb_PartialMotionAndTab;
        rc = RunProcess("/observe:1", NULL);
        g_env.on_observe_tick = NULL;
        CHECK(rc == 1u && g_env.msgbox_calls == 0 && !g_env.hook_active &&
              strstr(g_env.stdout_buf, "OBSERVE_RESULT=FAIL\r\n") != NULL &&
              strstr(g_env.stdout_buf, "OBSERVE_REASON=PARTIAL\r\n") != NULL &&
              strstr(g_env.stdout_buf, "MOTION=1\r\n") != NULL &&
              strstr(g_env.stdout_buf, "SECONDARY_CLICK=0\r\n") != NULL &&
              strstr(g_env.stdout_buf, "WHEEL_GESTURE=0\r\n") != NULL &&
              strstr(g_env.stdout_buf, "TAB=1\r\n") != NULL,
              "WinXP /observe:1 partial input returns exit 1 with exact booleans");

        /* 5h: Unsupported OS fails closed immediately (0 wait, 0 hooks, 0 device/SPI calls) */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 4u, 0u, 1381u, 6u, 0);
        g_env.stdout_redirected = 1;
        SimResetStdout();
        rc = RunProcess("/observe:5", NULL);
        CHECK(rc == 1u && g_env.obs_ticks == 0 && g_env.hook_install_calls == 0 &&
              g_env.gxp_open_calls == 0 && g_env.async_key_calls == 0 &&
              strstr(g_env.stdout_buf, "OS_SUPPORTED=0\r\n") != NULL &&
              strstr(g_env.stdout_buf, "OBSERVE_REASON=UNSUPPORTED_OS\r\n") != NULL,
              "Unsupported NT 4.0 /observe:5 fails closed immediately with 0 wait & 0 hooks");

        /* 5i: Unwritable /out path fails fast with exit 2 and 0 wait */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        snprintf(arg, sizeof(arg), "/observe:5 /out:%s/no_such_dir/obs.txt", d1);
        rc = RunProcess(arg, NULL);
        CHECK(rc == 2u && g_env.obs_ticks == 0 && g_env.hook_install_calls == 0 &&
              g_env.msgbox_calls == 0,
              "Unwritable /observe /out: fails fast (exit 2) with 0 wait & 0 popups");

        /* 5j: 3-byte fallback G9TP guards (implausible >64 jump, IOCTL reconnect, flags=0) + WM_QUIT */
        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        g_env.sm_mousewheelpresent = 0;
        g_env.stdout_redirected = 1;
        SimResetStdout();
        g_env.on_observe_tick = ObsCb_FallbackG9tpGuardAndReconnect;
        rc = RunProcess("/observe:1", NULL);
        g_env.on_observe_tick = NULL;
        CHECK(rc == 1u && !g_env.hook_active && g_env.gxp_open_handles == 0 &&
              strstr(g_env.stdout_buf, "OBSERVE_RESULT=FAIL\r\n") != NULL &&
              strstr(g_env.stdout_buf, "OBSERVE_REASON=PARTIAL\r\n") != NULL &&
              strstr(g_env.stdout_buf, "WHEEL_GESTURE=0\r\n") != NULL,
              "Win2k 3-byte /observe: ignores >64 G9TP jump, reconnect stale jump, and flags=0");

        SimInitEnv(d1, VER_PLATFORM_WIN32_NT, 5u, 0u, 2195u, 4u, 0);
        g_env.sm_mousewheelpresent = 1;
        g_env.stdout_redirected = 1;
        g_env.obs_quit_at_tick = 5;
        SimResetStdout();
        rc = RunProcess("/observe:10", NULL);
        CHECK(rc == 1u && g_env.obs_ticks == 5 && !g_env.hook_active &&
              !g_env.obs_timer_active && g_env.gxp_open_handles == 0 &&
              strstr(g_env.stdout_buf, "OBSERVE_REASON=NO_INPUT\r\n") != NULL,
              "Win2k /observe: WM_QUIT exits cleanly with full hook/timer/handle cleanup");
    }

    /* Global security/ABI/privacy invariants across all scenarios */
    CHECK(g_total_bad_open_params == 0, "Global ABI: every CreateFileA(GXP_PATH) used exact flags");
    CHECK(g_total_bad_ioctl_params == 0, "Global ABI: every DeviceIoControl(GXP_IOCTL_TRACKPAD) used NULL/0 input & 16B output");
    CHECK(g_total_spi_inifile_calls == 0, "Global SPI: never passed SPIF_UPDATEINIFILE");
    CHECK(g_total_bad_hook_params == 0, "Global Hook: only WH_MOUSE_LL with non-NULL hMod & thread 0 (zero keyboard hooks)");
    CHECK(g_total_bad_async_vk == 0, "Global Privacy: GetAsyncKeyState queried ONLY VK_TAB or secondary mouse button");

    printf("{\"checks\": %d, \"failures\": %d, \"result\": \"%s\"}\n",
           g_checks, g_failures, g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
