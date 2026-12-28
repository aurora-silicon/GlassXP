/*
 * Windows 2000 SP4 / Windows XP SP3 Ring-3 client of GXP_IOCTL_WIFI.
 * Communicates exclusively via CreateFileA(GXP_PATH, ...) and DeviceIoControl;
 * performs zero ring-3 port I/O and zero physical memory reads.
 */
#ifndef GXP_WIFI_HOST_TEST
#ifndef WINVER
#define WINVER 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#include <windows.h>
#include "../../include/gxp.h"
#include "wifi_abi.h"
#include "bridge.h"

#define POLL_TIMEOUT_MS 35000u

static HANDLE g_handle = INVALID_HANDLE_VALUE;
static DWORD g_started;
static int g_pending;
static ULONG g_expected;
static int g_last_err = BRIDGE_ERR_NONE;

/* Kept in .bss so Ring-3 stack frames stay well below 4 KiB. */
static GXP_WIFI_POLL_REPLY g_poll_buf;

static void secure_zero(void *ptr, unsigned int len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len > 0u) {
        *p++ = 0u;
        --len;
    }
}

static void copy_cstr(char *dst, unsigned int cap, const char *src) {
    unsigned int i = 0u;
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static void init_req(GXP_WIFI_REQ *req, ULONG cmd) {
    secure_zero(req, (unsigned int)sizeof(*req));
    req->version = GXP_WIFI_ABI_VERSION;
    req->size = (ULONG)sizeof(*req);
    req->cmd = cmd;
}

static int map_open_error(DWORD err) {
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
        return BRIDGE_ERR_NO_DRIVER;
    }
    if (err == ERROR_ACCESS_DENIED) {
        return BRIDGE_ERR_ACCESS_DENIED;
    }
    if (err == ERROR_BUSY || err == ERROR_SHARING_VIOLATION) {
        return BRIDGE_ERR_IN_USE;
    }
    if (err == ERROR_NOT_READY || err == ERROR_DEV_NOT_EXIST) {
        return BRIDGE_ERR_UNAVAILABLE;
    }
    return BRIDGE_ERR_IO;
}

static int map_ioctl_error(DWORD err) {
    if (err == ERROR_BUSY || err == ERROR_SHARING_VIOLATION) {
        return BRIDGE_ERR_IN_USE;
    }
    if (err == ERROR_ACCESS_DENIED) {
        return BRIDGE_ERR_ACCESS_DENIED;
    }
    if (err == ERROR_NOT_READY || err == ERROR_DEV_NOT_EXIST ||
        err == ERROR_NOT_SUPPORTED) {
        return BRIDGE_ERR_UNAVAILABLE;
    }
    return BRIDGE_ERR_IO;
}

static int send_cancel_ioctl(void) {
    GXP_WIFI_REQ req;
    GXP_WIFI_BASIC_REPLY rep;
    DWORD returned = 0u;
    BOOL ok;

    if (g_handle == INVALID_HANDLE_VALUE) return 0;
    init_req(&req, GXP_WIFI_CMD_CANCEL);
    secure_zero(&rep, (unsigned int)sizeof(rep));
    ok = DeviceIoControl(g_handle, GXP_IOCTL_WIFI,
                         &req, (DWORD)sizeof(req),
                         &rep, (DWORD)sizeof(rep),
                         &returned, NULL);
    secure_zero(&req, (unsigned int)sizeof(req));
    if (!ok || returned != (DWORD)sizeof(rep) ||
        rep.version != GXP_WIFI_ABI_VERSION ||
        rep.size != (ULONG)sizeof(rep)) {
        return 0;
    }
    return 1;
}

static void close_handle_internal(void) {
    if (g_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(g_handle);
        g_handle = INVALID_HANDLE_VALUE;
    }
    g_pending = 0;
    g_expected = 0u;
    g_started = 0u;
}

int bridge_open(void) {
    GXP_WIFI_REQ req;
    GXP_WIFI_BASIC_REPLY rep;
    DWORD returned = 0u;
    BOOL ok;
    int had_handle = (g_handle != INVALID_HANDLE_VALUE) ? 1 : 0;

    g_last_err = BRIDGE_ERR_NONE;

    if (g_handle == INVALID_HANDLE_VALUE) {
        g_handle = CreateFileA(
            GXP_PATH,
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            NULL,
            OPEN_EXISTING,
            0,
            NULL);
        if (g_handle == INVALID_HANDLE_VALUE) {
            g_last_err = map_open_error(GetLastError());
            g_pending = 0;
            g_expected = 0u;
            return 0;
        }
    }

    init_req(&req, GXP_WIFI_CMD_PROBE);
    secure_zero(&rep, (unsigned int)sizeof(rep));
    ok = DeviceIoControl(g_handle, GXP_IOCTL_WIFI,
                         &req, (DWORD)sizeof(req),
                         &rep, (DWORD)sizeof(rep),
                         &returned, NULL);
    if (!ok && had_handle && GetLastError() == ERROR_INVALID_HANDLE) {
        close_handle_internal();
        g_handle = CreateFileA(
            GXP_PATH,
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            NULL,
            OPEN_EXISTING,
            0,
            NULL);
        if (g_handle == INVALID_HANDLE_VALUE) {
            g_last_err = map_open_error(GetLastError());
            return 0;
        }
        init_req(&req, GXP_WIFI_CMD_PROBE);
        secure_zero(&rep, (unsigned int)sizeof(rep));
        returned = 0u;
        ok = DeviceIoControl(g_handle, GXP_IOCTL_WIFI,
                             &req, (DWORD)sizeof(req),
                             &rep, (DWORD)sizeof(rep),
                             &returned, NULL);
    }
    secure_zero(&req, (unsigned int)sizeof(req));

    if (!ok) {
        g_last_err = map_ioctl_error(GetLastError());
        close_handle_internal();
        return 0;
    }

    if (returned != (DWORD)sizeof(rep) ||
        rep.version != GXP_WIFI_ABI_VERSION ||
        rep.size != (ULONG)sizeof(rep)) {
        g_last_err = BRIDGE_ERR_IO;
        close_handle_internal();
        return 0;
    }

    if (rep.pending != 0u || g_pending) {
        if (!send_cancel_ioctl()) {
            g_last_err = map_ioctl_error(GetLastError());
            close_handle_internal();
            return 0;
        }
    }

    g_pending = 0;
    g_expected = 0u;
    g_last_err = BRIDGE_ERR_NONE;
    return 1;
}

int bridge_send(int op, int x, int y, const char *text) {
    GXP_WIFI_REQ req;
    GXP_WIFI_SEND_REPLY rep;
    DWORD returned = 0u;
    int len = 0;
    int i;
    BOOL ok;

    if (g_handle == INVALID_HANDLE_VALUE || g_pending) return 0;
    if (op < (int)GXP_WIFI_OP_SCAN || op > (int)GXP_WIFI_OP_DISCONNECT) return 0;
    if (x < 0 || y < 0) return 0;

    if (text && text[0] != '\0') {
        if (op != (int)GXP_WIFI_OP_JOIN) return 0;
        len = lstrlenA(text);
        if (len < (int)GXP_WIFI_MIN_PASS_LEN || len > (int)GXP_WIFI_MAX_PASS_LEN) {
            return 0;
        }
    }

    init_req(&req, GXP_WIFI_CMD_SEND);
    req.op = (ULONG)op;
    req.x = (ULONG)x;
    req.y = (ULONG)y;
    req.text_len = (ULONG)len;
    for (i = 0; i < len; ++i) {
        req.text[i] = (unsigned char)text[i];
    }

    secure_zero(&rep, (unsigned int)sizeof(rep));
    ok = DeviceIoControl(g_handle, GXP_IOCTL_WIFI,
                         &req, (DWORD)sizeof(req),
                         &rep, (DWORD)sizeof(rep),
                         &returned, NULL);
    /* Always scrub passphrase from Ring-3 request buffer immediately. */
    secure_zero(&req, (unsigned int)sizeof(req));

    if (!ok) {
        g_last_err = map_ioctl_error(GetLastError());
        return 0;
    }

    if (returned != (DWORD)sizeof(rep) ||
        rep.version != GXP_WIFI_ABI_VERSION ||
        rep.size != (ULONG)sizeof(rep) ||
        rep.seq == 0u || rep.seq == 0xFFFFFFFFu) {
        g_last_err = BRIDGE_ERR_IO;
        return 0;
    }

    g_expected = rep.seq;
    g_started = GetTickCount();
    g_pending = 1;
    g_last_err = BRIDGE_ERR_NONE;
    return 1;
}

int bridge_poll(char *generation, char *status, char *networks) {
    GXP_WIFI_REQ req;
    DWORD returned = 0u;
    BOOL ok;

    if (!g_pending) return BRIDGE_POLL_PENDING;
    if (g_handle == INVALID_HANDLE_VALUE) {
        g_pending = 0;
        g_expected = 0u;
        if (generation) generation[0] = '\0';
        if (status) status[0] = '\0';
        if (networks) networks[0] = '\0';
        return BRIDGE_POLL_ERR_IO;
    }

    init_req(&req, GXP_WIFI_CMD_POLL);
    secure_zero(&g_poll_buf.hdr, (unsigned int)sizeof(g_poll_buf.hdr));
    ok = DeviceIoControl(g_handle, GXP_IOCTL_WIFI,
                         &req, (DWORD)sizeof(req),
                         &g_poll_buf, (DWORD)sizeof(g_poll_buf),
                         &returned, NULL);
    secure_zero(&req, (unsigned int)sizeof(req));

    if (!ok) {
        g_last_err = map_ioctl_error(GetLastError());
        g_pending = 0;
        g_expected = 0u;
        if (generation) generation[0] = '\0';
        if (status) status[0] = '\0';
        if (networks) networks[0] = '\0';
        return BRIDGE_POLL_ERR_IO;
    }

    if (returned < (DWORD)sizeof(GXP_WIFI_POLL_HEADER) ||
        g_poll_buf.hdr.version != GXP_WIFI_ABI_VERSION ||
        g_poll_buf.hdr.seq != g_expected) {
        g_last_err = BRIDGE_ERR_IO;
        g_pending = 0;
        g_expected = 0u;
        if (generation) generation[0] = '\0';
        if (status) status[0] = '\0';
        if (networks) networks[0] = '\0';
        return BRIDGE_POLL_ERR_IO;
    }

    if (g_poll_buf.hdr.kind == GXP_WIFI_POLL_PENDING) {
        if (g_poll_buf.hdr.size != (ULONG)sizeof(GXP_WIFI_POLL_HEADER)) {
            g_last_err = BRIDGE_ERR_IO;
            g_pending = 0;
            g_expected = 0u;
            (void)send_cancel_ioctl();
            if (generation) generation[0] = '\0';
            if (status) status[0] = '\0';
            if (networks) networks[0] = '\0';
            return BRIDGE_POLL_ERR_IO;
        }
        if ((DWORD)(GetTickCount() - g_started) < POLL_TIMEOUT_MS) {
            return BRIDGE_POLL_PENDING;
        }
        /* Cancel in-flight kernel op so subsequent SEND will not hit DEVICE_BUSY. */
        (void)send_cancel_ioctl();
        g_pending = 0;
        g_expected = 0u;
        if (generation) generation[0] = '\0';
        if (status) status[0] = '\0';
        if (networks) networks[0] = '\0';
        return BRIDGE_POLL_ERR_TIMEOUT;
    }

    g_pending = 0;
    g_expected = 0u;

    if (returned != (DWORD)sizeof(GXP_WIFI_POLL_REPLY) ||
        g_poll_buf.hdr.size != (ULONG)sizeof(GXP_WIFI_POLL_REPLY) ||
        (g_poll_buf.hdr.kind != GXP_WIFI_POLL_LIST &&
         g_poll_buf.hdr.kind != GXP_WIFI_POLL_STATUS)) {
        g_last_err = BRIDGE_ERR_IO;
        if (generation) generation[0] = '\0';
        if (status) status[0] = '\0';
        if (networks) networks[0] = '\0';
        return BRIDGE_POLL_ERR_IO;
    }

    g_poll_buf.generation[GXP_WIFI_GEN_CAP - 1u] = '\0';
    g_poll_buf.status[GXP_WIFI_STATUS_CAP - 1u] = '\0';
    g_poll_buf.networks[GXP_WIFI_NETWORKS_CAP - 1u] = '\0';

    copy_cstr(generation, GXP_WIFI_GEN_CAP, g_poll_buf.generation);
    copy_cstr(status, GXP_WIFI_STATUS_CAP, g_poll_buf.status);
    copy_cstr(networks, GXP_WIFI_NETWORKS_CAP, g_poll_buf.networks);

    g_last_err = BRIDGE_ERR_NONE;
    return (int)g_poll_buf.hdr.kind;
}

void bridge_close(void) {
    if (g_pending && g_handle != INVALID_HANDLE_VALUE) {
        (void)send_cancel_ioctl();
    }
    close_handle_internal();
    secure_zero(&g_poll_buf, (unsigned int)sizeof(g_poll_buf));
    g_last_err = BRIDGE_ERR_NONE;
}

int bridge_last_error(void) {
    return g_last_err;
}

const char *bridge_error_message(int err) {
    switch (err) {
    case BRIDGE_ERR_NO_DRIVER:
        return "GlassXP bridge driver (\\\\.\\GlassXP) is not available.";
    case BRIDGE_ERR_IN_USE:
        return "Built-in Wi-Fi bridge is already in use by another session.";
    case BRIDGE_ERR_ACCESS_DENIED:
        return "Access denied opening GlassXP Wi-Fi bridge (Administrator required).";
    case BRIDGE_ERR_UNAVAILABLE:
        return "Built-in Wi-Fi needs AuroraCSM G9WB radio support.";
    case BRIDGE_ERR_IO:
        return "GlassXP Wi-Fi bridge I/O error. Click Refresh to retry.";
    default:
        return "Built-in Wi-Fi needs AuroraCSM G9WB radio support.";
    }
}
