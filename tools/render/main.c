/* GXPDRAW: Original NT5 x86 pixel readback conformance workload.
 * Freestanding Win32 console entrypoint (-nostdlib), CLI parser,
 * environment collector, and deterministic self-verifying report emitter.
 */
#include "gxpdraw.h"

typedef BOOL (WINAPI *PFN_EnumDisplayDevicesA)(LPCSTR, DWORD, PDISPLAY_DEVICEA, DWORD);

static int write_all(HANDLE h, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        DWORD chunk = (len > 65536u) ? 65536u : (DWORD)len;
        DWORD written = 0;
        if (!WriteFile(h, p, chunk, &written, NULL) || written == 0)
            return 0;
        p += written;
        len -= written;
    }
    return 1;
}

static int write_stdout(const char *s, size_t len) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE)
        return 0;
    return write_all(h, s, len);
}

static int write_file_path(const char *path, const char *s, size_t len) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    int ok = write_all(h, s, len);
    CloseHandle(h);
    return ok;
}

/* Simple Win32 command-line tokenizer (no CRT CommandLineToArgvA needed). */
static int parse_cmdline(const char *cmd, char *storage, size_t storage_cap,
                         char **argv, int max_args) {
    int argc = 0;
    size_t out = 0;
    const char *p = cmd;

    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t')
            ++p;
        if (!*p)
            break;
        argv[argc++] = storage + out;
        int in_quote = 0;
        while (*p) {
            if (*p == '"') {
                in_quote = !in_quote;
                ++p;
                continue;
            }
            if (!in_quote && (*p == ' ' || *p == '\t'))
                break;
            if (out + 1 < storage_cap)
                storage[out++] = *p;
            ++p;
        }
        if (out < storage_cap)
            storage[out++] = '\0';
        else
            storage[storage_cap - 1] = '\0';
    }
    return argc;
}

static void strip_filename(const char *path, char *dir_out, size_t cap) {
    gxp_strlcpy(dir_out, path, cap);
    size_t len = gxp_strlen(dir_out);
    while (len > 0 && dir_out[len - 1] != '\\' && dir_out[len - 1] != '/')
        --len;
    if (len > 0)
        dir_out[len - 1] = '\0';
    else
        dir_out[0] = '\0';
}

static void query_display_driver(char *out, size_t cap) {
    gxp_strlcpy(out, "unknown", cap);
    HMODULE u32 = GetModuleHandleA("user32.dll");
    if (!u32)
        return;
    union {
        FARPROC fp;
        PFN_EnumDisplayDevicesA fn;
    } u;
    u.fp = GetProcAddress(u32, "EnumDisplayDevicesA");
    if (!u.fn)
        return;

    DISPLAY_DEVICEA *dd = (DISPLAY_DEVICEA *)gxp_alloc(sizeof(DISPLAY_DEVICEA));
    if (!dd)
        return;

    for (DWORD i = 0; i < 8; ++i) {
        memset(dd, 0, sizeof(*dd));
        dd->cb = sizeof(*dd);
        if (!u.fn(NULL, i, dd, 0))
            break;
        if (i == 0 && dd->DeviceString[0])
            gxp_sanitize_copy(out, dd->DeviceString, cap);
        if ((dd->StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) && dd->DeviceString[0]) {
            gxp_sanitize_copy(out, dd->DeviceString, cap);
            break;
        }
    }
    gxp_free(dd);
}

static const char *os_short_name(DWORD platform, DWORD maj, DWORD min) {
    if (platform != VER_PLATFORM_WIN32_NT)
        return "Windows 9x/Other";
    if (maj == 5 && min == 0) return "Windows 2000";
    if (maj == 5 && min == 1) return "Windows XP";
    if (maj == 5 && min == 2) return "Windows XP x64/Server 2003";
    return "Windows NT";
}

static void emit_backend_section(GxpBuf *b, const GxpBackendResult *r) {
    gxp_buf_puts(b, "\r\n[backend.");
    gxp_buf_puts(b, r->id);
    gxp_buf_puts(b, "]\r\n");

    gxp_buf_kv_str(b, "status", gxp_status_str(r->status));
    gxp_buf_kv_u(b, "available", (uint32_t)r->available);
    gxp_buf_kv_u(b, "pixels_passed", (uint32_t)r->pixels_passed);
    gxp_buf_kv_u(b, "accelerated", (uint32_t)r->accelerated);
    gxp_buf_kv_u(b, "hal_available", (uint32_t)r->hal_available);
    gxp_buf_kv_str(b, "renderer_class", gxp_class_str(r->rclass));
    gxp_buf_kv_str(b, "reason", r->reason);

    gxp_buf_kv_str(b, "module_name", r->mod.name);
    gxp_buf_kv_str(b, "module_origin", gxp_origin_str(r->mod.origin));
    gxp_buf_kv_u(b, "module_bytes", r->mod.bytes);
    gxp_buf_kv_str(b, "module_sha256", r->mod.sha256);

    if (r->vendor[0])      gxp_buf_kv_str(b, "vendor", r->vendor);
    if (r->renderer[0])    gxp_buf_kv_str(b, "renderer", r->renderer);
    if (r->version[0])     gxp_buf_kv_str(b, "version", r->version);
    if (r->driver[0])      gxp_buf_kv_str(b, "driver", r->driver);
    if (r->device_name[0]) gxp_buf_kv_str(b, "device_name", r->device_name);
    if (r->d3d_devtype[0]) gxp_buf_kv_str(b, "d3d_devtype", r->d3d_devtype);
    if (r->sdk_version)    gxp_buf_kv_u(b, "sdk_version", r->sdk_version);
    if (r->pfd_flags)      gxp_buf_kv_hex(b, "pfd_flags", r->pfd_flags, 8);
    if (r->hal_caps || r->hel_caps) {
        gxp_buf_kv_hex(b, "hal_caps", r->hal_caps, 8);
        gxp_buf_kv_hex(b, "hel_caps", r->hel_caps, 8);
    }
    if (r->surface_mem[0])   gxp_buf_kv_str(b, "surface_mem", r->surface_mem);
    if (r->readback_path[0]) gxp_buf_kv_str(b, "readback_path", r->readback_path);
    if (r->pixel_format[0])  gxp_buf_kv_str(b, "pixel_format", r->pixel_format);
    if (r->tex_format[0])    gxp_buf_kv_str(b, "tex_format", r->tex_format);
    if (r->d3d_ref_dll[0])   gxp_buf_kv_str(b, "d3d_ref_dll", r->d3d_ref_dll);
    if (r->d3d_dev_caps)     gxp_buf_kv_hex(b, "d3d_dev_caps", r->d3d_dev_caps, 8);
    if (r->d3d_texop_caps)   gxp_buf_kv_hex(b, "d3d_texop_caps", r->d3d_texop_caps, 8);
    if (r->tex_set_hr)       gxp_buf_kv_hex(b, "tex_set_hr", r->tex_set_hr, 8);
    if (r->has_validate_diag) {
        gxp_buf_kv_hex(b, "validate_hr", r->validate_hr, 8);
        gxp_buf_kv_u(b, "validate_passes", r->validate_passes);
    }

    if (r->r_bits || r->g_bits || r->b_bits) {
        gxp_buf_puts(b, "rgb_bits=");
        gxp_buf_putu(b, r->r_bits);
        gxp_buf_putc(b, ',');
        gxp_buf_putu(b, r->g_bits);
        gxp_buf_putc(b, ',');
        gxp_buf_putu(b, r->b_bits);
        gxp_buf_puts(b, "\r\n");
    }
    if (r->depth_bits)
        gxp_buf_kv_u(b, "depth_bits", r->depth_bits);

    if (r->hresult)   gxp_buf_kv_hex(b, "hresult", r->hresult, 8);
    if (r->win32_err) gxp_buf_kv_hex(b, "win32_err", r->win32_err, 8);
    if (r->gl_err)    gxp_buf_kv_hex(b, "gl_err", r->gl_err, 8);
    if (r->exc_code) {
        gxp_buf_kv_hex(b, "exception_code", r->exc_code, 8);
        gxp_buf_kv_hex(b, "exception_addr", r->exc_addr, 8);
    }

    gxp_buf_kv_u(b, "checks_passed", r->checks_passed);
    gxp_buf_kv_u(b, "checks_total", r->checks_total);
    gxp_buf_kv_u(b, "max_channel_delta", r->max_channel_delta);
    gxp_buf_kv_str(b, "canvas_sha256", r->canvas_sha256);

    for (unsigned i = 0; i < r->checks_total && i < GXP_MAX_PROBES; ++i) {
        const GxpProbeResult *pr = &r->probes[i];
        gxp_buf_puts(b, "probe.");
        gxp_buf_puts(b, pr->name);
        gxp_buf_putc(b, '=');
        gxp_buf_puthex(b, pr->expected_rgb, 6);
        gxp_buf_putc(b, '/');
        gxp_buf_puthex(b, pr->actual_rgb, 6);
        gxp_buf_putc(b, '/');
        gxp_buf_putu(b, pr->max_delta);
        gxp_buf_putc(b, '/');
        gxp_buf_putu(b, pr->tol);
        gxp_buf_putc(b, '/');
        gxp_buf_puts(b, pr->passed ? "pass\r\n" : "fail\r\n");
    }
}

static void print_usage(void) {
    static const char usage[] =
        "GXPDRAW - NT5 x86 pixel readback conformance workload\r\n"
        "Usage: GXPDRAW.EXE [options]\r\n"
        "  --only <name>      Run one backend/group: all, opengl11, ddraw, d3d7,\r\n"
        "                     d3d7_hal, d3d7_rgb, d3d8, d3d9 (default: all)\r\n"
        "  --out <file>       Write deterministic report to file as well as stdout\r\n"
        "  --dump <prefix>    Write 128x128 canonical P6 PPM images (<prefix>_<id>.ppm)\r\n"
        "  --dll-dir <dir>    Search <dir> for app-local converter DLLs\r\n"
        "  --require-accel    Exit 0 only when >=1 accelerated/converter pass occurs\r\n"
        "  --help             Show this message\r\n"
        "Exit codes: 0=pass, 1=pixel/runtime failure or unmet requirement, 2=CLI/IO error\r\n";
    write_stdout(usage, sizeof(usage) - 1);
}

void entry(void) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    GxpRunConfig *cfg = (GxpRunConfig *)gxp_alloc(sizeof(GxpRunConfig));
    char *cmd_store = (char *)gxp_alloc(2048);
    char *out_path = (char *)gxp_alloc(MAX_PATH);
    GxpBackendResult *results = (GxpBackendResult *)gxp_alloc(sizeof(GxpBackendResult) * 6);
    if (!cfg || !cmd_store || !out_path || !results)
        ExitProcess(2);

    char *argv[32];
    int argc = parse_cmdline(GetCommandLineA(), cmd_store, 2048, argv, 32);

    int run_gl = 1, run_dd = 1, run_d3d7_hal = 1, run_d3d7_rgb = 1, run_d3d8 = 1, run_d3d9 = 1;
    int require_accel = 0;

    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        if (gxp_stricmp(a, "--help") == 0 || gxp_stricmp(a, "-h") == 0 || gxp_strcmp(a, "/?") == 0) {
            print_usage();
            ExitProcess(0);
        } else if (gxp_stricmp(a, "--require-accel") == 0) {
            require_accel = 1;
        } else if (gxp_stricmp(a, "--out") == 0 && i + 1 < argc) {
            gxp_strlcpy(out_path, argv[++i], MAX_PATH);
        } else if (gxp_stricmp(a, "--dump") == 0 && i + 1 < argc) {
            gxp_strlcpy(cfg->dump_prefix, argv[++i], sizeof(cfg->dump_prefix));
            cfg->dump_ppm = 1;
        } else if (gxp_stricmp(a, "--dll-dir") == 0 && i + 1 < argc) {
            gxp_strlcpy(cfg->dll_dir, argv[++i], sizeof(cfg->dll_dir));
            cfg->use_custom_dll_dir = 1;
        } else if (gxp_stricmp(a, "--only") == 0 && i + 1 < argc) {
            const char *sel = argv[++i];
            run_gl = run_dd = run_d3d7_hal = run_d3d7_rgb = run_d3d8 = run_d3d9 = 0;
            if (gxp_stricmp(sel, "all") == 0) {
                run_gl = run_dd = run_d3d7_hal = run_d3d7_rgb = run_d3d8 = run_d3d9 = 1;
            } else if (gxp_stricmp(sel, "opengl11") == 0 || gxp_stricmp(sel, "gl") == 0) {
                run_gl = 1;
            } else if (gxp_stricmp(sel, "ddraw") == 0) {
                run_dd = 1;
            } else if (gxp_stricmp(sel, "d3d7") == 0) {
                run_d3d7_hal = 1;
                run_d3d7_rgb = 1;
            } else if (gxp_stricmp(sel, "d3d7_hal") == 0) {
                run_d3d7_hal = 1;
            } else if (gxp_stricmp(sel, "d3d7_rgb") == 0) {
                run_d3d7_rgb = 1;
            } else if (gxp_stricmp(sel, "d3d8") == 0) {
                run_d3d8 = 1;
            } else if (gxp_stricmp(sel, "d3d9") == 0) {
                run_d3d9 = 1;
            } else {
                static const char bad[] = "Unknown --only target\r\n";
                write_stdout(bad, sizeof(bad) - 1);
                ExitProcess(2);
            }
        } else {
            static const char bad[] = "Invalid command line option (use --help)\r\n";
            write_stdout(bad, sizeof(bad) - 1);
            ExitProcess(2);
        }
    }

    /* Gather deterministic host environment metadata */
    char exe_path[MAX_PATH];
    exe_path[0] = '\0';
    GetModuleFileNameA(NULL, exe_path, sizeof(exe_path));
    strip_filename(exe_path, cfg->exe_dir, sizeof(cfg->exe_dir));
    GetSystemDirectoryA(cfg->sys_dir, sizeof(cfg->sys_dir));

    char tool_sha256[65];
    DWORD tool_bytes = 0;
    gxp_sha256_file(exe_path, &tool_bytes, tool_sha256);

    OSVERSIONINFOA ver;
    memset(&ver, 0, sizeof(ver));
    ver.dwOSVersionInfoSize = sizeof(ver);
    GetVersionExA(&ver);
    char csd[128];
    gxp_sanitize_copy(csd, ver.szCSDVersion, sizeof(csd));

    HDC sdc = GetDC(NULL);
    cfg->desktop_w = (unsigned)GetSystemMetrics(SM_CXSCREEN);
    cfg->desktop_h = (unsigned)GetSystemMetrics(SM_CYSCREEN);
    cfg->desktop_bpp = sdc ? (unsigned)GetDeviceCaps(sdc, BITSPIXEL) : 0u;
    if (sdc)
        ReleaseDC(NULL, sdc);

    char disp_drv[128];
    query_display_driver(disp_drv, sizeof(disp_drv));

    /* Execute selected conformance backends in deterministic order */
    unsigned n_res = 0;
    if (run_gl)
        gxp_run_opengl11(cfg, &results[n_res++]);

    if (run_dd || run_d3d7_hal || run_d3d7_rgb) {
        GxpBackendResult *p_dd = run_dd ? &results[n_res++] : NULL;
        GxpBackendResult *p_hal = run_d3d7_hal ? &results[n_res++] : NULL;
        GxpBackendResult *p_rgb = run_d3d7_rgb ? &results[n_res++] : NULL;
        gxp_run_ddraw_suite(cfg, run_dd, p_dd, run_d3d7_hal, p_hal, run_d3d7_rgb, p_rgb);
    }

    if (run_d3d8)
        gxp_run_d3d8(cfg, &results[n_res++]);

    if (run_d3d9)
        gxp_run_d3d9(cfg, &results[n_res++]);

    /* Assemble canonical deterministic report */
    GxpBuf rep;
    gxp_buf_init(&rep, 16384);

    gxp_buf_kv_str(&rep, "schema", "gxpdraw-report-v1");
    gxp_buf_kv_str(&rep, "tool", "GXPDRAW");
    gxp_buf_kv_str(&rep, "tool_version", "1.0");
    gxp_buf_kv_u(&rep, "tool_bytes", tool_bytes);
    gxp_buf_kv_str(&rep, "tool_sha256", tool_sha256);
    gxp_buf_kv_u(&rep, "scene_width", GXP_SCENE_W);
    gxp_buf_kv_u(&rep, "scene_height", GXP_SCENE_H);

    gxp_buf_puts(&rep, "\r\n[environment]\r\n");
    gxp_buf_kv_str(&rep, "os_platform",
                   (ver.dwPlatformId == VER_PLATFORM_WIN32_NT) ? "NT" : "OTHER");
    gxp_buf_kv_u(&rep, "os_major", ver.dwMajorVersion);
    gxp_buf_kv_u(&rep, "os_minor", ver.dwMinorVersion);
    gxp_buf_kv_u(&rep, "os_build", ver.dwBuildNumber & 0xFFFFu);
    gxp_buf_kv_str(&rep, "os_csd", csd[0] ? csd : "none");
    gxp_buf_kv_str(&rep, "os_name",
                   os_short_name(ver.dwPlatformId, ver.dwMajorVersion, ver.dwMinorVersion));
    gxp_buf_kv_str(&rep, "arch", "x86");
    gxp_buf_kv_u(&rep, "desktop_width", cfg->desktop_w);
    gxp_buf_kv_u(&rep, "desktop_height", cfg->desktop_h);
    gxp_buf_kv_u(&rep, "desktop_bpp", cfg->desktop_bpp);
    gxp_buf_kv_str(&rep, "display_driver", disp_drv);

    unsigned c_accel = 0, c_conv_sw = 0, c_sw = 0, c_fail = 0, c_unavail = 0, c_err = 0;
    unsigned c_app_local = 0;
    for (unsigned i = 0; i < n_res; ++i) {
        emit_backend_section(&rep, &results[i]);
        if (results[i].mod.origin == GXP_ORIGIN_APP_LOCAL)
            ++c_app_local;
        switch (results[i].status) {
        case GXP_STATUS_PASS_ACCEL:        ++c_accel; break;
        case GXP_STATUS_PASS_CONVERTER_SW: ++c_conv_sw; break;
        case GXP_STATUS_PASS_SOFTWARE:     ++c_sw; break;
        case GXP_STATUS_FAIL_PIXELS:       ++c_fail; break;
        case GXP_STATUS_UNAVAILABLE:       ++c_unavail; break;
        case GXP_STATUS_ERROR:             ++c_err; break;
        }
    }

    const char *verdict;
    if (c_fail > 0 || c_err > 0)
        verdict = "fail";
    else if (c_accel > 0)
        verdict = "accel_pass";
    else if (c_conv_sw > 0)
        verdict = "converter_sw_pass";
    else if (c_sw > 0)
        verdict = "software_only";
    else
        verdict = "all_unavailable";

    gxp_buf_puts(&rep, "\r\n[summary]\r\n");
    gxp_buf_kv_u(&rep, "backends_run", n_res);
    gxp_buf_kv_u(&rep, "pass_accel", c_accel);
    gxp_buf_kv_u(&rep, "pass_converter_sw", c_conv_sw);
    gxp_buf_kv_u(&rep, "pass_software", c_sw);
    gxp_buf_kv_u(&rep, "fail_pixels", c_fail);
    gxp_buf_kv_u(&rep, "unavailable", c_unavail);
    gxp_buf_kv_u(&rep, "error", c_err);
    gxp_buf_kv_u(&rep, "app_local_modules", c_app_local);
    gxp_buf_kv_str(&rep, "overall_verdict", verdict);

    if (rep.oom)
        ExitProcess(2);

    /* Compute self-verifying SHA-256 over the exact canonical report body */
    GxpSha256 sha;
    uint8_t digest[32];
    char report_sha[65];
    gxp_sha256_init(&sha);
    gxp_sha256_update(&sha, rep.data, rep.len);
    gxp_sha256_final(&sha, digest);
    gxp_sha256_hex(digest, report_sha);

    gxp_buf_puts(&rep, "\r\n[integrity]\r\n");
    gxp_buf_kv_str(&rep, "report_sha256", report_sha);

    if (rep.oom)
        ExitProcess(2);

    int io_ok = write_stdout(rep.data, rep.len);
    if (out_path[0]) {
        if (!write_file_path(out_path, rep.data, rep.len))
            io_ok = 0;
    }

    gxp_buf_free(&rep);
    gxp_free(results);
    gxp_free(out_path);
    gxp_free(cmd_store);
    gxp_free(cfg);

    if (!io_ok)
        ExitProcess(2);

    if (c_fail > 0 || c_err > 0)
        ExitProcess(1);
    if (require_accel && c_accel == 0)
        ExitProcess(1);
    if ((c_accel + c_conv_sw + c_sw) == 0)
        ExitProcess(1);
    ExitProcess(0);
}
