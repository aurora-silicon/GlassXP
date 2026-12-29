/* Shared NT 5 x86 (Windows 2000 Pro SP4 and Windows XP Pro SP3) present-only
 * Plug and Play, resource, installed-driver, and status inventory.
 *
 * Accompanies the registry-based PCI scanner GXPBUS.EXE.
 *
 * Design invariants:
 * - Strictly NT 5.0-compatible ANSI Win32 / SetupAPI / CM / SCM APIs only.
 * - Strictly read-only: zero storage mutation, zero registry writes, zero
 *   CM_Free_Log_Conf / CM_Free_Res_Des deletion calls.
 * - Strictly privacy-safe: never queries or emits Device Instance IDs, PDO
 *   names, file/registry paths, serial numbers, MAC addresses, computer/user
 *   names, friendly names, device descriptions, or arbitrary third-party names.
 *   All output bytes come from compile-time constant tokens or strictly
 *   validated numeric fields.
 * - Never fabricates hardware or Apple devices.
 */

#define WINVER 0x0500
#define _WIN32_WINNT 0x0500
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <winsvc.h>
#include <regstr.h>
#include <setupapi.h>
#include <cfgmgr32.h>

/* ---------------- Output buffering (ExitProcess(2) on write error) ---------------- */

static HANDLE g_stdout = INVALID_HANDLE_VALUE;
static char g_out_buf[4096];
static DWORD g_out_len = 0;

static void out_flush(void) {
    DWORD pos = 0;
    if (g_out_len == 0)
        return;
    if (g_stdout == INVALID_HANDLE_VALUE || g_stdout == NULL)
        ExitProcess(2);
    while (pos < g_out_len) {
        DWORD written = 0;
        if (!WriteFile(g_stdout, g_out_buf + pos, g_out_len - pos, &written, NULL)
            || written == 0) {
            ExitProcess(2);
        }
        pos += written;
    }
    g_out_len = 0;
}

static void out_char(char c) {
    if (g_out_len >= sizeof(g_out_buf))
        out_flush();
    g_out_buf[g_out_len++] = c;
}

static void out_str(const char *s) {
    while (*s)
        out_char(*s++);
}

static void out_crlf(void) {
    out_char('\r');
    out_char('\n');
}

static void out_pad(const char *s, unsigned width) {
    unsigned n = 0;
    while (s[n]) {
        out_char(s[n]);
        ++n;
    }
    while (n < width) {
        out_char(' ');
        ++n;
    }
}

static void out_hex32(DWORD val, unsigned digits) {
    static const char hex[] = "0123456789ABCDEF";
    char tmp[8];
    unsigned i = digits;
    if (i > 8)
        i = 8;
    while (i > 0) {
        tmp[--i] = hex[val & 0xFU];
        val >>= 4;
    }
    for (i = 0; i < digits && i < 8; ++i)
        out_char(tmp[i]);
}

static void out_hex64(DWORDLONG val, unsigned min_digits) {
    DWORD hi = (DWORD)(val >> 32);
    DWORD lo = (DWORD)(val & 0xFFFFFFFFULL);
    if (hi != 0) {
        out_hex32(hi, 8);
        out_hex32(lo, 8);
    } else if (min_digits <= 4 && lo <= 0xFFFFU) {
        out_hex32(lo, 4);
    } else {
        out_hex32(lo, 8);
    }
}

static void out_dec32(DWORD val) {
    char tmp[12];
    unsigned n = 0;
    if (val == 0) {
        out_char('0');
        return;
    }
    while (val > 0 && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (val % 10U));
        val /= 10U;
    }
    while (n > 0)
        out_char(tmp[--n]);
}

static void out_dec32_pad(DWORD val, unsigned width) {
    char tmp[12];
    unsigned n = 0;
    if (val == 0) {
        tmp[n++] = '0';
    } else {
        while (val > 0 && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10U));
            val /= 10U;
        }
    }
    for (unsigned i = n; i > 0; --i)
        out_char(tmp[i - 1]);
    while (n < width) {
        out_char(' ');
        ++n;
    }
}

static void out_dec32_zpad(DWORD val, unsigned width) {
    char tmp[12];
    unsigned n = 0;
    if (val == 0) {
        tmp[n++] = '0';
    } else {
        while (val > 0 && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10U));
            val /= 10U;
        }
    }
    for (unsigned i = n; i < width; ++i)
        out_char('0');
    while (n > 0)
        out_char(tmp[--n]);
}

/* ---------------- Pure freestanding helpers (no CRT / locale-safe ASCII) ---------------- */

static void zero_mem(void *p, DWORD n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    for (DWORD i = 0; i < n; ++i)
        b[i] = 0;
}

static char ascii_upper(char c) {
    if (c >= 'a' && c <= 'z')
        return (char)(c - ('a' - 'A'));
    return c;
}

static int ascii_is_digit(char c) {
    return (c >= '0' && c <= '9');
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

static unsigned str_len(const char *s) {
    unsigned n = 0;
    while (s[n])
        ++n;
    return n;
}

static int str_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (ascii_upper(*a) != ascii_upper(*b))
            return 0;
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0');
}

static int str_starts_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (ascii_upper(*s) != ascii_upper(*prefix))
            return 0;
        ++s;
        ++prefix;
    }
    return 1;
}

static int str_ends_ci(const char *s, const char *suffix) {
    unsigned sl = str_len(s);
    unsigned fl = str_len(suffix);
    if (sl < fl)
        return 0;
    return str_eq_ci(s + (sl - fl), suffix);
}

static void str_copy_bounded(char *dst, unsigned cap, const char *src) {
    unsigned i = 0;
    if (cap == 0)
        return;
    while (src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static int parse_hex_exact(const char *s, unsigned digits, DWORD *out) {
    DWORD v = 0;
    for (unsigned i = 0; i < digits; ++i) {
        int d = hex_val(s[i]);
        if (d < 0)
            return 0;
        v = (v << 4) | (DWORD)d;
    }
    *out = v;
    return 1;
}

static int is_token_sep(char c) {
    return (c == '\0' || c == '&' || c == '\\' || c == '/' || c == '_' || c == ' ');
}

static int guid_eq(const GUID *a, const GUID *b) {
    if (a->Data1 != b->Data1 || a->Data2 != b->Data2 || a->Data3 != b->Data3)
        return 0;
    for (unsigned i = 0; i < 8; ++i) {
        if (a->Data4[i] != b->Data4[i])
            return 0;
    }
    return 1;
}

/* ---------------- Closed-vocabulary tables ---------------- */

enum {
    BUS_NONE = 0,
    BUS_PCI,
    BUS_ACPI,
    BUS_ACPI_HAL,
    BUS_PCIIDE,
    BUS_IDE,
    BUS_SCSI,
    BUS_USB,
    BUS_USBSTOR,
    BUS_HID,
    BUS_ISAPNP,
    BUS_ROOT,
    BUS_SW,
    BUS_STORAGE,
    BUS_DISPLAY,
    BUS_FDC,
    BUS_LPTENUM,
    BUS_SERENUM,
    BUS_MF,
    BUS_PCMCIA,
    BUS_HTREE,
    BUS_1394,
    BUS_SBP2,
    BUS_OTHER
};

static const char *const k_bus_names[] = {
    "-",        "PCI",      "ACPI",     "ACPI_HAL",
    "PCIIDE",   "IDE",      "SCSI",     "USB",
    "USBSTOR",  "HID",      "ISAPNP",   "ROOT",
    "SW",       "STORAGE",  "DISPLAY",  "FDC",
    "LPTENUM",  "SERENUM",  "MF",       "PCMCIA",
    "HTREE",    "1394",     "SBP2",     "OTHER"
};

static BYTE classify_bus_enum(const char *s) {
    if (!s || !s[0])
        return BUS_NONE;
    for (BYTE i = 1; i < BUS_OTHER; ++i) {
        if (str_eq_ci(s, k_bus_names[i]))
            return i;
    }
    return BUS_OTHER;
}

static const char *legacy_bus_name(DWORD iface_type, BOOL valid) {
    if (!valid)
        return "-";
    switch (iface_type) {
    case 0:  return "INT";
    case 1:  return "ISA";
    case 2:  return "EISA";
    case 5:  return "PCI";
    case 8:  return "PCMCIA";
    case 14: return "PNPISA";
    case 15: return "PNPBUS";
    case 0xFFFFFFFFU: return "-";
    default: return "OTHER";
    }
}

enum {
    CLS_NONE = 0,
    CLS_HDC,
    CLS_DISK,
    CLS_CDROM,
    CLS_SCSI,
    CLS_DISPLAY,
    CLS_MONITOR,
    CLS_NET,
    CLS_USB,
    CLS_KEYBOARD,
    CLS_MOUSE,
    CLS_HID,
    CLS_BATTERY,
    CLS_SYSTEM,
    CLS_COMPUTER,
    CLS_PROCESSOR,
    CLS_MEDIA,
    CLS_SOUND,
    CLS_PORTS,
    CLS_FDC,
    CLS_FLOPPY,
    CLS_VOLUME,
    CLS_LEGACY,
    CLS_MODEM,
    CLS_PRINTER,
    CLS_PCMCIA,
    CLS_1394,
    CLS_UNKNOWN,
    CLS_OTHER
};

typedef struct {
    BYTE id;
    const char *name;
    GUID guid;
} ClassMapEntry;

static const ClassMapEntry k_class_map[] = {
    { CLS_HDC,       "HDC",       { 0x4d36e96aU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_DISK,      "DISK",      { 0x4d36e967U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_CDROM,     "CDROM",     { 0x4d36e965U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_SCSI,      "SCSI",      { 0x4d36e97bU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_DISPLAY,   "DISPLAY",   { 0x4d36e968U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_MONITOR,   "MONITOR",   { 0x4d36e96eU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_NET,       "NET",       { 0x4d36e972U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_USB,       "USB",       { 0x36fc9e60U, 0xc465, 0x11cf, { 0x80,0x56,0x44,0x45,0x53,0x54,0x00,0x00 } } },
    { CLS_KEYBOARD,  "KEYBOARD",  { 0x4d36e96bU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_MOUSE,     "MOUSE",     { 0x4d36e96fU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_HID,       "HID",       { 0x745a17a0U, 0x74d3, 0x11d0, { 0xb6,0xfe,0x00,0xa0,0xc9,0x0f,0x57,0xda } } },
    { CLS_BATTERY,   "BATTERY",   { 0x72631e54U, 0x78a4, 0x11d0, { 0xbc,0xf7,0x00,0xaa,0x00,0xb7,0xb3,0x2a } } },
    { CLS_SYSTEM,    "SYSTEM",    { 0x4d36e97dU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_COMPUTER,  "COMPUTER",  { 0x4d36e966U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_PROCESSOR, "PROC",      { 0x50127dc3U, 0x0f36, 0x415e, { 0xa6,0xcc,0x4c,0xb3,0xbe,0x91,0x0b,0x65 } } },
    { CLS_MEDIA,     "MEDIA",     { 0x4d36e96cU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_SOUND,     "SOUND",     { 0x4d36e97cU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_PORTS,     "PORTS",     { 0x4d36e978U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_FDC,       "FDC",       { 0x4d36e969U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_FLOPPY,    "FLOPPY",    { 0x4d36e980U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_VOLUME,    "VOLUME",    { 0x71a27cddU, 0x812a, 0x11d0, { 0xbe,0xc7,0x08,0x00,0x2b,0xe2,0x09,0x2f } } },
    { CLS_LEGACY,    "LEGACY",    { 0x8ecc055dU, 0x047f, 0x11d1, { 0xa5,0x37,0x00,0x00,0xf8,0x75,0x3e,0xd1 } } },
    { CLS_MODEM,     "MODEM",     { 0x4d36e96dU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_PRINTER,   "PRINTER",   { 0x4d36e979U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_PCMCIA,    "PCMCIA",    { 0x4d36e977U, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
    { CLS_1394,      "1394",      { 0x6bdd1fc1U, 0x810f, 0x11d0, { 0xbe,0xc7,0x08,0x00,0x2b,0xe2,0x09,0x2f } } },
    { CLS_UNKNOWN,   "UNKNOWN",   { 0x4d36e97eU, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } }
};

static const GUID k_guid_null = { 0, 0, 0, { 0,0,0,0,0,0,0,0 } };

static BYTE classify_class_guid(const GUID *g) {
    if (guid_eq(g, &k_guid_null))
        return CLS_NONE;
    for (unsigned i = 0; i < sizeof(k_class_map) / sizeof(k_class_map[0]); ++i) {
        if (guid_eq(g, &k_class_map[i].guid))
            return k_class_map[i].id;
    }
    return CLS_OTHER;
}

static const char *class_name(BYTE cls_id) {
    if (cls_id == CLS_NONE)
        return "NONE";
    if (cls_id == CLS_OTHER)
        return "OTHER";
    for (unsigned i = 0; i < sizeof(k_class_map) / sizeof(k_class_map[0]); ++i) {
        if (k_class_map[i].id == cls_id)
            return k_class_map[i].name;
    }
    return "OTHER";
}

/* Closed allowlist of standard Microsoft Windows 2000 SP4 / Windows XP SP3
 * inbox kernel driver service names. Any non-allowlisted service is emitted
 * as "custom" so arbitrary third-party/user service names never leak.
 */
enum {
    SVC_NONE = 0,
    SVC_CUSTOM = 1,
    SVC_FIRST_KNOWN = 2
};

static const char *const k_known_services[] = {
    /* Core / Bus / ACPI / HAL / Storage stack */
    "acpi", "pci", "isapnp", "swenum", "update", "rdpdr", "termdd",
    "dmio", "ftdisk", "volsnap", "mountmgr", "partmgr", "processor",
    "intelppm", "processr", "amdk6", "amdk7", "crusoe", "p3",
    /* Boot IDE / Storage / SCSI / Floppy */
    "pciide", "intelide", "viaide", "aliide", "cmdide", "toside",
    "atapi", "disk", "cdrom", "sfloppy", "fdc", "flpydisk", "redbook",
    "imapi", "symc810", "sym_hi", "lsi_scsi", "mraid35x", "buslogic",
    "aic78xx", "sparrow", "aha154x",
    /* Video / Display */
    "vga", "vgapnp", "vgasave", "framebuf", "s3", "s3legacy", "cirrus",
    "monitor",
    /* NIC (standard inbox + NT5 virtual miniports) */
    "ne2000", "rtl8139", "rtl8029", "e100b", "e1000", "e1000325",
    "pcntpci5", "pcntn5m", "dc21x4", "el90xbc5", "el90xnd5", "eepro",
    "amdpcn", "ndiswan", "rasl2tp", "raspppoe", "raspptp", "ptilink",
    "psched", "msloop", "asyncmac", "ndisuio", "ipsec", "tcpip",
    /* USB (Win2000 uhcd/openhci/usbhub20 + XP usbuhci/usbohci/usbehci) */
    "uhcd", "openhci", "usbuhci", "usbohci", "usbehci", "usbhub",
    "usbhub20", "usbccgp", "hidusb", "usbstor", "usbprint", "usbscan",
    "usbaudio",
    /* Keyboard / Mouse / HID */
    "i8042prt", "kbdclass", "mouclass", "kbdhid", "mouhid", "sermouse",
    "hidclass", "hidparse", "hidir",
    /* Battery / Power / EC */
    "cmbatt", "compbatt", "acpiec", "battc", "hidbatt", "ups",
    /* Serial / Parallel / Audio inbox */
    "serial", "serenum", "parport", "parallel", "audstub", "wdmaud",
    "sysaudio", "kmixer", "es1371", "es1370", "ac97intc", "sb16", "sndblst"
};

#define KNOWN_SVC_COUNT (sizeof(k_known_services) / sizeof(k_known_services[0]))

static WORD classify_service(const char *raw_svc) {
    if (!raw_svc || !raw_svc[0])
        return SVC_NONE;
    for (unsigned i = 0; i < KNOWN_SVC_COUNT; ++i) {
        if (str_eq_ci(raw_svc, k_known_services[i]))
            return (WORD)(SVC_FIRST_KNOWN + i);
    }
    return SVC_CUSTOM;
}

static const char *service_token(WORD svc_id) {
    if (svc_id == SVC_NONE)
        return "-";
    if (svc_id == SVC_CUSTOM)
        return "custom";
    unsigned idx = (unsigned)(svc_id - SVC_FIRST_KNOWN);
    if (idx < KNOWN_SVC_COUNT)
        return k_known_services[idx];
    return "custom";
}

static int svc_is_token(WORD svc_id, const char *name) {
    if (svc_id < SVC_FIRST_KNOWN)
        return 0;
    return str_eq_ci(service_token(svc_id), name);
}

static const char *problem_token(DWORD prob) {
    switch (prob) {
    case 0x00: return "OK";
    case 0x01: return "NOT_CONFIGURED";
    case 0x02: return "DEVLOADER_FAILED";
    case 0x03: return "OUT_OF_MEMORY";
    case 0x04: return "WRONG_TYPE";
    case 0x05: return "NO_ARBITRATOR";
    case 0x06: return "BOOT_CONFLICT";
    case 0x07: return "FAILED_FILTER";
    case 0x08: return "NO_DEVLOADER";
    case 0x09: return "INVALID_DATA";
    case 0x0A: return "FAILED_START";
    case 0x0B: return "LIAR";
    case 0x0C: return "CONFLICT";
    case 0x0D: return "NOT_VERIFIED";
    case 0x0E: return "NEED_RESTART";
    case 0x0F: return "REENUM";
    case 0x10: return "PARTIAL_LOG_CONF";
    case 0x11: return "UNKNOWN_RESOURCE";
    case 0x12: return "REINSTALL";
    case 0x13: return "REGISTRY";
    case 0x15: return "WILL_BE_REMOVED";
    case 0x16: return "DISABLED";
    case 0x17: return "DEVLOADER_NOT_READY";
    case 0x18: return "NOT_THERE";
    case 0x19: return "MOVED";
    case 0x1A: return "TOO_EARLY";
    case 0x1B: return "NO_VALID_LOG_CONF";
    case 0x1C: return "FAILED_INSTALL";
    case 0x1D: return "HW_DISABLED";
    case 0x1E: return "CANT_SHARE_IRQ";
    case 0x1F: return "FAILED_ADD";
    case 0x20: return "DISABLED_SERVICE";
    case 0x21: return "TRANSLATION_FAILED";
    case 0x22: return "NO_SOFTCONFIG";
    case 0x23: return "BIOS_TABLE";
    case 0x24: return "IRQ_TRANSLATION_FAILED";
    case 0x25: return "FAILED_DRIVER_ENTRY";
    case 0x26: return "PRIOR_UNLOAD";
    case 0x27: return "DRIVER_LOAD_FAILED";
    case 0x28: return "SERVICE_KEY_INVALID";
    case 0x29: return "LEGACY_NO_DEV";
    case 0x2A: return "DUPLICATE_DEV";
    case 0x2B: return "FAILED_POST_START";
    case 0x2C: return "HALTED";
    case 0x2D: return "PHANTOM";
    case 0x2E: return "SHUTDOWN";
    case 0x2F: return "HELD_FOR_EJECT";
    case 0x30: return "DRIVER_BLOCKED";
    case 0x31: return "REG_TOO_LARGE";
    default:   return "OTHER";
    }
}

enum {
    START_NONE = 0,
    START_BOOT,
    START_SYSTEM,
    START_AUTO,
    START_DEMAND,
    START_DISABLED,
    START_OTHER
};

static const char *start_token(BYTE st) {
    switch (st) {
    case START_BOOT:     return "BOOT";
    case START_SYSTEM:   return "SYS";
    case START_AUTO:     return "AUTO";
    case START_DEMAND:   return "DEMAND";
    case START_DISABLED: return "DIS";
    case START_OTHER:    return "OTHER";
    default:             return "-";
    }
}

enum {
    SSTATE_NONE = 0,
    SSTATE_STOPPED,
    SSTATE_START_PENDING,
    SSTATE_STOP_PENDING,
    SSTATE_RUNNING,
    SSTATE_PAUSED,
    SSTATE_ABSENT,
    SSTATE_DENIED,
    SSTATE_UNKNOWN
};

static const char *sstate_token(BYTE ss) {
    switch (ss) {
    case SSTATE_STOPPED:       return "STOP";
    case SSTATE_START_PENDING: return "SPEND";
    case SSTATE_STOP_PENDING:  return "EPEND";
    case SSTATE_RUNNING:       return "RUN";
    case SSTATE_PAUSED:        return "PAUSE";
    case SSTATE_ABSENT:        return "ABSENT";
    case SSTATE_DENIED:        return "DENIED";
    case SSTATE_UNKNOWN:       return "?";
    default:                   return "-";
    }
}

enum {
    INF_NONE = 0,
    INF_INBOX,
    INF_OEM,
    INF_OTHER
};

static const char *inf_token(BYTE inf) {
    switch (inf) {
    case INF_INBOX: return "INBOX";
    case INF_OEM:   return "OEM";
    case INF_OTHER: return "OTHER";
    default:        return "-";
    }
}

enum {
    PROV_NONE = 0,
    PROV_MS,
    PROV_3P
};

static const char *prov_token(BYTE prov) {
    switch (prov) {
    case PROV_MS: return "MS";
    case PROV_3P: return "3P";
    default:      return "-";
    }
}

enum {
    RES_KIND_NONE = 0,
    RES_KIND_ALLOC,
    RES_KIND_BOOT,
    RES_KIND_FORCED
};

static const char *res_kind_token(BYTE rk) {
    switch (rk) {
    case RES_KIND_ALLOC:  return "ALLOC";
    case RES_KIND_BOOT:   return "BOOT";
    case RES_KIND_FORCED: return "FORCED";
    default:              return "NONE";
    }
}

enum {
    FOCUS_IDE = 0,
    FOCUS_VIDEO,
    FOCUS_NIC,
    FOCUS_USB,
    FOCUS_KBD,
    FOCUS_MOUSE,
    FOCUS_BATTERY,
    FOCUS_NIC_VIRT,
    FOCUS_NONE
};

static const char *focus_token(BYTE f) {
    switch (f) {
    case FOCUS_IDE:      return "IDE";
    case FOCUS_VIDEO:    return "VIDEO";
    case FOCUS_NIC:      return "NIC";
    case FOCUS_USB:      return "USB";
    case FOCUS_KBD:      return "KBD";
    case FOCUS_MOUSE:    return "MOUSE";
    case FOCUS_BATTERY:  return "BATTERY";
    case FOCUS_NIC_VIRT: return "NIC_VIRT";
    default:             return "-";
    }
}

enum {
    ROLE_NONE = 0,
    ROLE_IDE_CTRL,
    ROLE_IDE_CHAN,
    ROLE_IDE_DISK,
    ROLE_IDE_CDROM,
    ROLE_IDE_DEV,
    ROLE_VIDEO_DISP,
    ROLE_VIDEO_VGASAVE,
    ROLE_NIC_HW,
    ROLE_NIC_VIRT,
    ROLE_USB_HC,
    ROLE_USB_HUB,
    ROLE_USB_DEV,
    ROLE_KBD_PS2,
    ROLE_KBD_HID,
    ROLE_KBD_OTHER,
    ROLE_MOUSE_PS2,
    ROLE_MOUSE_HID,
    ROLE_MOUSE_SER,
    ROLE_MOUSE_OTHER,
    ROLE_BATT_CMBATT,
    ROLE_BATT_AC,
    ROLE_BATT_COMP,
    ROLE_BATT_OTHER
};

enum {
    USB_KIND_NONE = 0,
    USB_KIND_ROOT_HUB,
    USB_KIND_ROOT_HUB20,
    USB_KIND_COMPOSITE
};

enum {
    HID_SYS_NONE = 0,
    HID_SYS_KBD,
    HID_SYS_MOUSE,
    HID_SYS_CTRL,
    HID_SYS_CONS
};

enum {
    SPECIAL_ID_NONE = 0,
    SPECIAL_ID_FIXEDBTN,
    SPECIAL_ID_THERMAL,
    SPECIAL_ID_IDECHAN,
    SPECIAL_ID_GENDISK,
    SPECIAL_ID_GENCDROM,
    SPECIAL_ID_COMPBATT,
    SPECIAL_ID_VGASAVE,
    SPECIAL_ID_VOLUME
};

/* ---------------- Per-device collected record ---------------- */

typedef struct {
    DWORD orig_idx;
    DEVINST devinst;

    DWORD status;
    DWORD problem;
    DWORD cfgflags;
    DWORD caps;
    DWORD dev_addr;
    DWORD legacy_bus;

    WORD svc_id;
    WORD res_count;
    WORD irq_count;
    WORD io_count;
    WORD mem_count;
    WORD dma_count;

    WORD pci_ven;
    WORD pci_dev;
    DWORD pci_subsys;
    DWORD pci_cc;

    WORD usb_vid;
    WORD usb_pid;
    WORD usb_rev;
    WORD hid_up;
    WORD hid_u;

    BYTE pci_rev;
    BYTE pci_cc_digits;
    BYTE pci_bus;
    BYTE pci_slot;
    BYTE pci_fn;

    BYTE usb_cls;
    BYTE usb_sub;
    BYTE usb_prot;
    BYTE usb_mi;
    BYTE usb_kind;
    BYTE hid_sys;
    BYTE special_id;

    BYTE bus_enum;
    BYTE cls_id;
    BYTE focus_id;
    BYTE sub_role;
    BYTE svc_start;
    BYTE svc_state;
    BYTE inf_origin;
    BYTE prov_origin;
    BYTE upper_flt;
    BYTE lower_flt;
    BYTE res_kind;

    BYTE status_ok;
    BYTE cfg_ok;
    BYTE cap_ok;
    BYTE lbus_ok;
    BYTE has_addr;
    BYTE has_pci_id;
    BYTE has_pci_subsys;
    BYTE has_pci_rev;
    BYTE has_pci_bdf;
    BYTE has_usb_id;
    BYTE has_usb_rev;
    BYTE has_usb_cls;
    BYTE has_usb_mi;
    BYTE has_hid_usage;
    BYTE has_svc;
    BYTE drv_key;
    BYTE is_acpi_ec;

    char pnp_id[10];     /* Strictly validated "PNPxxxx" or "ACPIxxxx" */
    char drv_ver[28];    /* Strictly validated dotted decimal version */
    char drv_date[12];   /* Strictly validated "YYYY-MM-DD" */
} DeviceRec;

/* ---------------- Static scratch buffers (kept out of stack) ---------------- */

static BYTE g_prop_buf[8194];
static BYTE g_res_buf[16384];
static char g_svc_buf[260];
static char g_reg_buf[516];

static SC_HANDLE g_scm = NULL;
static DWORD g_query_errors = 0;

/* ---------------- SetupAPI & Registry safe read-only helpers ---------------- */

static BOOL get_prop_dword(HDEVINFO set, SP_DEVINFO_DATA *dev, DWORD prop, DWORD *out) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (!SetupDiGetDeviceRegistryPropertyA(set, dev, prop, &type,
            (PBYTE)out, sizeof(*out), &bytes)) {
        return FALSE;
    }
    return (type == REG_DWORD && bytes == sizeof(*out));
}

static BOOL get_prop_bytes(HDEVINFO set, SP_DEVINFO_DATA *dev, DWORD prop,
                           BYTE *buf, DWORD cap, DWORD *out_type, DWORD *out_bytes) {
    DWORD type = 0;
    DWORD req = 0;
    if (cap < 2)
        return FALSE;
    if (!SetupDiGetDeviceRegistryPropertyA(set, dev, prop, &type,
            buf, cap - 2, &req)) {
        DWORD err = GetLastError();
        if (err == ERROR_INSUFFICIENT_BUFFER) {
            /* Large property truncated cleanly without failing inventory. */
            buf[0] = 0;
            buf[1] = 0;
            return FALSE;
        }
        return FALSE;
    }
    if (req > cap - 2)
        req = cap - 2;
    buf[req] = 0;
    buf[req + 1] = 0;
    if (out_type)
        *out_type = type;
    if (out_bytes)
        *out_bytes = req;
    return TRUE;
}

static BYTE count_multi_sz(HDEVINFO set, SP_DEVINFO_DATA *dev, DWORD prop) {
    DWORD type = 0, bytes = 0;
    if (!get_prop_bytes(set, dev, prop, g_prop_buf, sizeof(g_prop_buf), &type, &bytes))
        return 0;
    if (type != REG_MULTI_SZ && type != REG_SZ)
        return 0;
    const char *p = (const char *)g_prop_buf;
    DWORD count = 0;
    while (*p) {
        ++count;
        if (count >= 255)
            return 255;
        if (type == REG_SZ)
            break;
        while (*p)
            ++p;
        ++p;
    }
    return (BYTE)count;
}

/* ---------------- Strict privacy-safe hardware ID parsers ---------------- */

static void parse_pci_tokens(const char *s, DeviceRec *r) {
    BOOL found_ven = FALSE, found_dev = FALSE;
    WORD ven = 0, dev = 0;

    for (const char *p = s; *p; ++p) {
        if (p != s && !is_token_sep(p[-1]))
            continue;
        DWORD v = 0;
        if (!r->has_pci_id && str_starts_ci(p, "VEN_") && parse_hex_exact(p + 4, 4, &v)
            && is_token_sep(p[8])) {
            ven = (WORD)v;
            found_ven = TRUE;
        } else if (!r->has_pci_id && str_starts_ci(p, "DEV_") && parse_hex_exact(p + 4, 4, &v)
                   && is_token_sep(p[8])) {
            dev = (WORD)v;
            found_dev = TRUE;
        } else if (!r->has_pci_subsys && str_starts_ci(p, "SUBSYS_")
                   && parse_hex_exact(p + 7, 8, &v) && is_token_sep(p[15])) {
            r->pci_subsys = v;
            r->has_pci_subsys = 1;
        } else if (!r->has_pci_rev && str_starts_ci(p, "REV_")
                   && parse_hex_exact(p + 4, 2, &v) && is_token_sep(p[6])) {
            r->pci_rev = (BYTE)v;
            r->has_pci_rev = 1;
        } else if (str_starts_ci(p, "CC_")) {
            if (r->pci_cc_digits < 6 && parse_hex_exact(p + 3, 6, &v) && is_token_sep(p[9])) {
                r->pci_cc = v;
                r->pci_cc_digits = 6;
            } else if (r->pci_cc_digits == 0 && parse_hex_exact(p + 3, 4, &v)
                       && is_token_sep(p[7])) {
                r->pci_cc = v;
                r->pci_cc_digits = 4;
            }
        }
    }
    if (!r->has_pci_id && found_ven && found_dev) {
        r->pci_ven = ven;
        r->pci_dev = dev;
        r->has_pci_id = 1;
    }
}

static void parse_usb_hid_tokens(const char *s, DeviceRec *r) {
    if (str_starts_ci(s, "USB\\ROOT_HUB20") && is_token_sep(s[14])) {
        r->usb_kind = USB_KIND_ROOT_HUB20;
    } else if (str_starts_ci(s, "USB\\ROOT_HUB") && is_token_sep(s[12])) {
        if (r->usb_kind == USB_KIND_NONE)
            r->usb_kind = USB_KIND_ROOT_HUB;
    } else if (str_eq_ci(s, "USB\\COMPOSITE")) {
        if (r->usb_kind == USB_KIND_NONE)
            r->usb_kind = USB_KIND_COMPOSITE;
    }

    if (str_eq_ci(s, "HID_DEVICE_SYSTEM_KEYBOARD"))
        r->hid_sys = HID_SYS_KBD;
    else if (str_eq_ci(s, "HID_DEVICE_SYSTEM_MOUSE"))
        r->hid_sys = HID_SYS_MOUSE;
    else if (str_eq_ci(s, "HID_DEVICE_SYSTEM_CONTROL") && r->hid_sys == HID_SYS_NONE)
        r->hid_sys = HID_SYS_CTRL;
    else if (str_eq_ci(s, "HID_DEVICE_SYSTEM_CONSUMER") && r->hid_sys == HID_SYS_NONE)
        r->hid_sys = HID_SYS_CONS;

    if (!r->has_hid_usage && str_starts_ci(s, "HID_DEVICE_UP:")) {
        DWORD up = 0, u = 0;
        if (parse_hex_exact(s + 14, 4, &up) && str_starts_ci(s + 18, "_U:")
            && parse_hex_exact(s + 21, 4, &u) && s[25] == '\0') {
            r->hid_up = (WORD)up;
            r->hid_u = (WORD)u;
            r->has_hid_usage = 1;
        }
    }

    BOOL found_vid = FALSE, found_pid = FALSE;
    WORD vid = 0, pid = 0;
    BOOL found_cls = FALSE, found_sub = FALSE, found_prot = FALSE;
    BYTE ucls = 0, usub = 0, uprot = 0;

    for (const char *p = s; *p; ++p) {
        DWORD v = 0;
        if (p != s && !is_token_sep(p[-1]))
            continue;
        if (str_starts_ci(p, "VID_") && parse_hex_exact(p + 4, 4, &v) && is_token_sep(p[8])) {
            vid = (WORD)v;
            found_vid = TRUE;
        } else if (str_starts_ci(p, "PID_") && parse_hex_exact(p + 4, 4, &v)
                   && is_token_sep(p[8])) {
            pid = (WORD)v;
            found_pid = TRUE;
        } else if (!r->has_usb_rev && str_starts_ci(p, "REV_")
                   && parse_hex_exact(p + 4, 4, &v) && is_token_sep(p[8])) {
            r->usb_rev = (WORD)v;
            r->has_usb_rev = 1;
        } else if (!r->has_usb_mi && str_starts_ci(p, "MI_")
                   && parse_hex_exact(p + 3, 2, &v) && is_token_sep(p[5])) {
            r->usb_mi = (BYTE)v;
            r->has_usb_mi = 1;
        } else if (str_starts_ci(p, "Class_") && parse_hex_exact(p + 6, 2, &v)
                   && is_token_sep(p[8])) {
            ucls = (BYTE)v;
            found_cls = TRUE;
        } else if (str_starts_ci(p, "SubClass_") && parse_hex_exact(p + 9, 2, &v)
                   && is_token_sep(p[11])) {
            usub = (BYTE)v;
            found_sub = TRUE;
        } else if (str_starts_ci(p, "Prot_") && parse_hex_exact(p + 5, 2, &v)
                   && is_token_sep(p[7])) {
            uprot = (BYTE)v;
            found_prot = TRUE;
        }
    }

    if (!r->has_usb_id && found_vid && found_pid) {
        r->usb_vid = vid;
        r->usb_pid = pid;
        r->has_usb_id = 1;
    }
    if (!r->has_usb_cls && found_cls) {
        r->usb_cls = ucls;
        r->usb_sub = found_sub ? usub : 0;
        r->usb_prot = found_prot ? uprot : 0;
        r->has_usb_cls = 1;
    }
}

static void parse_pnp_and_special(const char *s, DeviceRec *r) {
    /* Strip known safe prefixes before checking PNPxxxx / ACPIxxxx */
    const char *p = s;
    if (str_starts_ci(p, "ACPI\\"))
        p += 5;
    else if (str_starts_ci(p, "ACPI_HAL\\"))
        p += 9;
    else if (str_starts_ci(p, "ISAPNP\\"))
        p += 7;
    else if (str_starts_ci(p, "ROOT\\"))
        p += 5;
    else if (str_starts_ci(p, "DISPLAY\\"))
        p += 8;
    if (*p == '*')
        ++p;

    if (r->pnp_id[0] == '\0') {
        DWORD v = 0;
        if (str_starts_ci(p, "PNP") && parse_hex_exact(p + 3, 4, &v) && p[7] == '\0') {
            r->pnp_id[0] = 'P';
            r->pnp_id[1] = 'N';
            r->pnp_id[2] = 'P';
            for (int i = 0; i < 4; ++i)
                r->pnp_id[3 + i] = ascii_upper(p[3 + i]);
            r->pnp_id[7] = '\0';
        } else if (str_starts_ci(p, "ACPI") && parse_hex_exact(p + 4, 4, &v) && p[8] == '\0') {
            r->pnp_id[0] = 'A';
            r->pnp_id[1] = 'C';
            r->pnp_id[2] = 'P';
            r->pnp_id[3] = 'I';
            for (int i = 0; i < 4; ++i)
                r->pnp_id[4 + i] = ascii_upper(p[4 + i]);
            r->pnp_id[8] = '\0';
        }
    }

    /* Closed special tokens (never echoing arbitrary strings) */
    if (str_eq_ci(s, "ACPI\\FixedButton"))
        r->special_id = SPECIAL_ID_FIXEDBTN;
    else if (str_eq_ci(s, "ACPI\\ThermalZone"))
        r->special_id = SPECIAL_ID_THERMAL;
    else if (str_eq_ci(s, "PCIIDE\\IDEChannel")
             || str_eq_ci(s, "Primary_IDE_Channel")
             || str_eq_ci(s, "Secondary_IDE_Channel"))
        r->special_id = SPECIAL_ID_IDECHAN;
    else if (str_eq_ci(s, "GenDisk"))
        r->special_id = SPECIAL_ID_GENDISK;
    else if (str_eq_ci(s, "GenCdRom"))
        r->special_id = SPECIAL_ID_GENCDROM;
    else if (str_eq_ci(s, "ROOT\\COMPOSITE_BATTERY") || str_eq_ci(s, "COMPOSITE_BATTERY"))
        r->special_id = SPECIAL_ID_COMPBATT;
    else if (str_eq_ci(s, "ROOT\\LEGACY_VGASAVE"))
        r->special_id = SPECIAL_ID_VGASAVE;
    else if (str_eq_ci(s, "STORAGE\\Volume"))
        r->special_id = SPECIAL_ID_VOLUME;
}

static void parse_id_list_prop(HDEVINFO set, SP_DEVINFO_DATA *dev, DWORD prop, DeviceRec *r) {
    DWORD type = 0, bytes = 0;
    if (!get_prop_bytes(set, dev, prop, g_prop_buf, sizeof(g_prop_buf), &type, &bytes))
        return;
    if (type != REG_MULTI_SZ && type != REG_SZ)
        return;
    const char *p = (const char *)g_prop_buf;
    while (*p) {
        if (str_starts_ci(p, "PCI\\") || r->bus_enum == BUS_PCI)
            parse_pci_tokens(p, r);
        if (str_starts_ci(p, "USB\\") || str_starts_ci(p, "HID\\")
            || str_starts_ci(p, "HID_DEVICE")
            || r->bus_enum == BUS_USB || r->bus_enum == BUS_HID)
            parse_usb_hid_tokens(p, r);
        parse_pnp_and_special(p, r);
        if (type == REG_SZ)
            break;
        while (*p)
            ++p;
        ++p;
    }
}

/* ---------------- Strict driver version / date / origin validators ---------------- */

static void validate_driver_version(const char *src, char *dst, unsigned cap) {
    unsigned parts = 0, digits_in_part = 0, i = 0;
    dst[0] = '\0';
    if (!src || !src[0])
        return;
    while (src[i]) {
        char c = src[i];
        if (ascii_is_digit(c)) {
            ++digits_in_part;
            if (digits_in_part > 5)
                return;
        } else if (c == '.') {
            if (digits_in_part == 0)
                return;
            ++parts;
            if (parts >= 4)
                return;
            digits_in_part = 0;
        } else {
            return;
        }
        ++i;
        if (i + 1 >= cap)
            return;
    }
    if (digits_in_part == 0)
        return;
    str_copy_bounded(dst, cap, src);
}

static void format_iso_date(WORD y, WORD m, WORD d, char *dst) {
    if (y < 1980 || y > 2099 || m < 1 || m > 12 || d < 1 || d > 31) {
        dst[0] = '\0';
        return;
    }
    dst[0] = (char)('0' + (y / 1000) % 10);
    dst[1] = (char)('0' + (y / 100) % 10);
    dst[2] = (char)('0' + (y / 10) % 10);
    dst[3] = (char)('0' + (y % 10));
    dst[4] = '-';
    dst[5] = (char)('0' + (m / 10) % 10);
    dst[6] = (char)('0' + (m % 10));
    dst[7] = '-';
    dst[8] = (char)('0' + (d / 10) % 10);
    dst[9] = (char)('0' + (d % 10));
    dst[10] = '\0';
}

static void parse_driver_date_str(const char *src, char *dst) {
    DWORD vals[3] = { 0, 0, 0 };
    unsigned idx = 0, digits = 0;
    dst[0] = '\0';
    if (!src || !src[0])
        return;
    for (const char *p = src; *p; ++p) {
        if (ascii_is_digit(*p)) {
            if (digits >= 4)
                return;
            vals[idx] = vals[idx] * 10U + (DWORD)(*p - '0');
            ++digits;
        } else if (*p == '-' || *p == '/') {
            if (digits == 0 || idx >= 2)
                return;
            ++idx;
            digits = 0;
        } else {
            return;
        }
    }
    if (idx != 2 || digits == 0)
        return;
    /* Standard NT5 INF DriverDate is MM-DD-YYYY */
    if (vals[2] >= 1980 && vals[2] <= 2099)
        format_iso_date((WORD)vals[2], (WORD)vals[0], (WORD)vals[1], dst);
    else if (vals[0] >= 1980 && vals[0] <= 2099)
        format_iso_date((WORD)vals[0], (WORD)vals[1], (WORD)vals[2], dst);
}

static BYTE classify_inf_path(const char *s) {
    if (!s || !s[0])
        return INF_NONE;
    /* Inspect basename only, never emit the string */
    const char *base = s;
    for (const char *p = s; *p; ++p) {
        if (*p == '\\' || *p == '/')
            base = p + 1;
    }
    if (!base[0])
        return INF_NONE;
    if (str_starts_ci(base, "oem")) {
        const char *q = base + 3;
        unsigned digits = 0;
        while (ascii_is_digit(*q)) {
            ++q;
            ++digits;
        }
        if (digits > 0 && str_eq_ci(q, ".inf"))
            return INF_OEM;
    }
    if (str_ends_ci(base, ".inf"))
        return INF_INBOX;
    return INF_OTHER;
}

static BYTE classify_provider(const char *s) {
    if (!s || !s[0])
        return PROV_NONE;
    if (str_eq_ci(s, "Microsoft") || str_eq_ci(s, "Microsoft Corporation"))
        return PROV_MS;
    return PROV_3P;
}

static BOOL reg_query_str(HKEY hk, const char *val_name, char *buf, DWORD cap) {
    DWORD type = 0;
    DWORD cb = cap - 1;
    if (cap < 2)
        return FALSE;
    if (RegQueryValueExA(hk, val_name, NULL, &type, (LPBYTE)buf, &cb) != ERROR_SUCCESS)
        return FALSE;
    if (type != REG_SZ && type != REG_EXPAND_SZ)
        return FALSE;
    if (cb >= cap)
        cb = cap - 1;
    buf[cb] = '\0';
    return TRUE;
}

static void query_driver_key(HDEVINFO set, SP_DEVINFO_DATA *dev, DeviceRec *r) {
    HKEY hdrv = SetupDiOpenDevRegKey(set, dev, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_QUERY_VALUE);
    if (hdrv == INVALID_HANDLE_VALUE) {
        r->drv_key = 0;
        return;
    }
    r->drv_key = 1;

    if (reg_query_str(hdrv, "DriverVersion", g_reg_buf, sizeof(g_reg_buf)))
        validate_driver_version(g_reg_buf, r->drv_ver, sizeof(r->drv_ver));

    /* Prefer locale-independent binary FILETIME DriverDateData */
    {
        DWORD type = 0;
        FILETIME ft;
        DWORD cb = sizeof(ft);
        if (RegQueryValueExA(hdrv, "DriverDateData", NULL, &type, (LPBYTE)&ft, &cb) == ERROR_SUCCESS
            && type == REG_BINARY && cb == sizeof(FILETIME)
            && (ft.dwLowDateTime != 0 || ft.dwHighDateTime != 0)) {
            SYSTEMTIME st;
            if (FileTimeToSystemTime(&ft, &st))
                format_iso_date(st.wYear, st.wMonth, st.wDay, r->drv_date);
        }
    }
    if (r->drv_date[0] == '\0' && reg_query_str(hdrv, "DriverDate", g_reg_buf, sizeof(g_reg_buf)))
        parse_driver_date_str(g_reg_buf, r->drv_date);

    if (reg_query_str(hdrv, "InfPath", g_reg_buf, sizeof(g_reg_buf)))
        r->inf_origin = classify_inf_path(g_reg_buf);

    if (reg_query_str(hdrv, "ProviderName", g_reg_buf, sizeof(g_reg_buf)))
        r->prov_origin = classify_provider(g_reg_buf);

    RegCloseKey(hdrv);
}

static int valid_service_key_name(const char *s) {
    if (!s || !s[0])
        return 0;
    unsigned n = 0;
    for (const char *p = s; *p; ++p) {
        if (*p == '\\' || *p == '/' || *p == '\r' || *p == '\n')
            return 0;
        ++n;
        if (n > 200)
            return 0;
    }
    return 1;
}

static void query_service_meta(const char *raw_svc, BYTE *out_start, BYTE *out_state) {
    *out_start = START_NONE;
    *out_state = SSTATE_NONE;
    if (!valid_service_key_name(raw_svc))
        return;

    /* Read service Start DWORD from HKLM\SYSTEM\CurrentControlSet\Services\<svc> */
    {
        static const char prefix[] = "SYSTEM\\CurrentControlSet\\Services\\";
        unsigned pi = 0, si = 0;
        while (prefix[pi] && pi + 1 < sizeof(g_reg_buf)) {
            g_reg_buf[pi] = prefix[pi];
            ++pi;
        }
        while (raw_svc[si] && pi + 1 < sizeof(g_reg_buf)) {
            g_reg_buf[pi++] = raw_svc[si++];
        }
        g_reg_buf[pi] = '\0';

        HKEY hsvc = NULL;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, g_reg_buf, 0, KEY_QUERY_VALUE, &hsvc)
            == ERROR_SUCCESS) {
            DWORD type = 0, start_val = 0, cb = sizeof(start_val);
            if (RegQueryValueExA(hsvc, "Start", NULL, &type, (LPBYTE)&start_val, &cb)
                == ERROR_SUCCESS && type == REG_DWORD && cb == sizeof(start_val)) {
                switch (start_val) {
                case 0: *out_start = START_BOOT; break;
                case 1: *out_start = START_SYSTEM; break;
                case 2: *out_start = START_AUTO; break;
                case 3: *out_start = START_DEMAND; break;
                case 4: *out_start = START_DISABLED; break;
                default: *out_start = START_OTHER; break;
                }
            }
            RegCloseKey(hsvc);
        }
    }

    /* Read live kernel service state via read-only SCM handle */
    if (!g_scm) {
        *out_state = SSTATE_UNKNOWN;
        return;
    }
    SC_HANDLE hsc = OpenServiceA(g_scm, raw_svc, SERVICE_QUERY_STATUS);
    if (!hsc) {
        DWORD err = GetLastError();
        if (err == ERROR_SERVICE_DOES_NOT_EXIST)
            *out_state = SSTATE_ABSENT;
        else if (err == ERROR_ACCESS_DENIED)
            *out_state = SSTATE_DENIED;
        else
            *out_state = SSTATE_UNKNOWN;
        return;
    }
    SERVICE_STATUS ss;
    zero_mem(&ss, sizeof(ss));
    if (QueryServiceStatus(hsc, &ss)) {
        switch (ss.dwCurrentState) {
        case SERVICE_STOPPED:       *out_state = SSTATE_STOPPED; break;
        case SERVICE_START_PENDING: *out_state = SSTATE_START_PENDING; break;
        case SERVICE_STOP_PENDING:  *out_state = SSTATE_STOP_PENDING; break;
        case SERVICE_RUNNING:       *out_state = SSTATE_RUNNING; break;
        case SERVICE_PAUSED:
        case SERVICE_PAUSE_PENDING:
        case SERVICE_CONTINUE_PENDING:
            *out_state = SSTATE_PAUSED;
            break;
        default:
            *out_state = SSTATE_UNKNOWN;
            break;
        }
    } else {
        *out_state = SSTATE_UNKNOWN;
    }
    CloseServiceHandle(hsc);
}

/* ---------------- Resource enumeration (strictly read-only handles) ---------------- */

enum {
    RES_EMIT_NONE = 0,
    RES_EMIT_INLINE,   /* Comma-separated on current line (for [PCI_PRESENT]) */
    RES_EMIT_LINES     /* Wrapped "  RES <KIND> ..." continuation lines */
};

static ULONG log_conf_flag_for_kind(BYTE rk) {
    switch (rk) {
    case RES_KIND_ALLOC:  return ALLOC_LOG_CONF;
    case RES_KIND_BOOT:   return BOOT_LOG_CONF;
    case RES_KIND_FORCED: return FORCED_LOG_CONF;
    default:              return ALLOC_LOG_CONF;
    }
}

static void emit_res_prefix(BYTE emit_mode, BYTE rk, unsigned *emitted_in_line,
                            unsigned *total_emitted) {
    if (emit_mode == RES_EMIT_INLINE) {
        if (*total_emitted > 0)
            out_char(',');
    } else if (emit_mode == RES_EMIT_LINES) {
        if (*emitted_in_line == 0) {
            out_str("  RES ");
            out_str(res_kind_token(rk));
            out_char(' ');
        } else if (*emitted_in_line >= 6) {
            out_crlf();
            out_str("  RES ");
            out_str(res_kind_token(rk));
            out_char(' ');
            *emitted_in_line = 0;
        } else {
            out_char(' ');
        }
        ++(*emitted_in_line);
    }
    ++(*total_emitted);
}

static void walk_resources_for_kind(DEVINST devinst, BYTE chosen_kind,
                                    DeviceRec *rec_out, BYTE emit_mode) {
    LOG_CONF lc = 0;
    if (chosen_kind == RES_KIND_NONE)
        return;
    CONFIGRET cr = CM_Get_First_Log_Conf(&lc, devinst, log_conf_flag_for_kind(chosen_kind));
    if (cr != CR_SUCCESS) {
        if (rec_out && cr != CR_NO_MORE_LOG_CONF && cr != CR_INVALID_LOG_CONF)
            ++g_query_errors;
        if (emit_mode == RES_EMIT_INLINE)
            out_char('-');
        return;
    }

    RES_DES cur = (RES_DES)lc;
    BOOL cur_is_resdes = FALSE;
    unsigned emitted_in_line = 0;
    unsigned total_emitted = 0;

    for (unsigned iter = 0; iter < 512; ++iter) {
        RES_DES next = 0;
        RESOURCEID rid = 0;
        cr = CM_Get_Next_Res_Des(&next, cur, ResType_All, &rid, 0);
        if (cur_is_resdes) {
            CM_Free_Res_Des_Handle(cur);
            cur_is_resdes = FALSE;
        }
        if (cr == CR_NO_MORE_RES_DES)
            break;
        if (cr != CR_SUCCESS) {
            if (rec_out)
                ++g_query_errors;
            break;
        }
        cur = next;
        cur_is_resdes = TRUE;

        /* Skip DevicePrivate and ignored-bit descriptors without emitting private bytes */
        if (rid & ResType_Ignored_Bit)
            continue;
        if (rid != ResType_Mem && rid != ResType_MemLarge && rid != ResType_IO
            && rid != ResType_IRQ && rid != ResType_DMA && rid != ResType_BusNumber)
            continue;

        ULONG sz = 0;
        cr = CM_Get_Res_Des_Data_Size(&sz, cur, 0);
        if (cr != CR_SUCCESS || sz == 0)
            continue;

        BYTE *buf = g_res_buf;
        BOOL heap_used = FALSE;
        if (sz > sizeof(g_res_buf)) {
            if (sz > 1048576U)
                continue;
            buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, sz);
            if (!buf) {
                if (rec_out)
                    ++g_query_errors;
                continue;
            }
            heap_used = TRUE;
        }

        cr = CM_Get_Res_Des_Data(cur, buf, sz, 0);
        if (cr == CR_SUCCESS) {
            if (rid == ResType_IRQ && sz >= sizeof(IRQ_DES_32)) {
                const IRQ_DES_32 *d = (const IRQ_DES_32 *)buf;
                if (rec_out) {
                    ++rec_out->res_count;
                    ++rec_out->irq_count;
                }
                if (emit_mode != RES_EMIT_NONE) {
                    emit_res_prefix(emit_mode, chosen_kind, &emitted_in_line, &total_emitted);
                    out_str("IRQ:");
                    if (d->IRQD_Alloc_Num == 0xFFFFFFFFU) {
                        out_char('?');
                    } else {
                        out_dec32(d->IRQD_Alloc_Num);
                    }
                    out_char('/');
                    out_char((d->IRQD_Flags & fIRQD_Edge) ? 'E' : 'L');
                    out_char((d->IRQD_Flags & fIRQD_Share) ? 'S' : 'X');
                }
            } else if (rid == ResType_IO && sz >= sizeof(IO_DES)) {
                const IO_DES *d = (const IO_DES *)buf;
                if (rec_out) {
                    ++rec_out->res_count;
                    ++rec_out->io_count;
                }
                if (emit_mode != RES_EMIT_NONE) {
                    emit_res_prefix(emit_mode, chosen_kind, &emitted_in_line, &total_emitted);
                    out_str((d->IOD_DesFlags & fIOD_PortType) ? "IO:" : "IOMEM:");
                    unsigned min_w = (d->IOD_Alloc_End <= 0xFFFFULL) ? 4U : 8U;
                    out_hex64(d->IOD_Alloc_Base, min_w);
                    out_char('-');
                    out_hex64(d->IOD_Alloc_End, min_w);
                }
            } else if (rid == ResType_Mem && sz >= sizeof(MEM_DES)) {
                const MEM_DES *d = (const MEM_DES *)buf;
                if (rec_out) {
                    ++rec_out->res_count;
                    ++rec_out->mem_count;
                }
                if (emit_mode != RES_EMIT_NONE) {
                    emit_res_prefix(emit_mode, chosen_kind, &emitted_in_line, &total_emitted);
                    out_str("MEM:");
                    out_hex64(d->MD_Alloc_Base, 8);
                    out_char('-');
                    out_hex64(d->MD_Alloc_End, 8);
                }
            } else if (rid == ResType_MemLarge && sz >= sizeof(MEM_LARGE_DES)) {
                const MEM_LARGE_DES *d = (const MEM_LARGE_DES *)buf;
                if (rec_out) {
                    ++rec_out->res_count;
                    ++rec_out->mem_count;
                }
                if (emit_mode != RES_EMIT_NONE) {
                    emit_res_prefix(emit_mode, chosen_kind, &emitted_in_line, &total_emitted);
                    out_str("MEM64:");
                    out_hex64(d->MLD_Alloc_Base, 8);
                    out_char('-');
                    out_hex64(d->MLD_Alloc_End, 8);
                }
            } else if (rid == ResType_DMA && sz >= sizeof(DMA_DES)) {
                const DMA_DES *d = (const DMA_DES *)buf;
                if (rec_out) {
                    ++rec_out->res_count;
                    ++rec_out->dma_count;
                }
                if (emit_mode != RES_EMIT_NONE) {
                    emit_res_prefix(emit_mode, chosen_kind, &emitted_in_line, &total_emitted);
                    out_str("DMA:");
                    out_dec32(d->DD_Alloc_Chan);
                }
            } else if (rid == ResType_BusNumber && sz >= sizeof(BUSNUMBER_DES)) {
                const BUSNUMBER_DES *d = (const BUSNUMBER_DES *)buf;
                if (rec_out)
                    ++rec_out->res_count;
                if (emit_mode != RES_EMIT_NONE) {
                    emit_res_prefix(emit_mode, chosen_kind, &emitted_in_line, &total_emitted);
                    out_str("BUS:");
                    out_hex32(d->BUSD_Alloc_Base, 2);
                    out_char('-');
                    out_hex32(d->BUSD_Alloc_End, 2);
                }
            }
        }

        if (heap_used)
            HeapFree(GetProcessHeap(), 0, buf);
    }

    if (cur_is_resdes)
        CM_Free_Res_Des_Handle(cur);
    CM_Free_Log_Conf_Handle(lc);

    if (emit_mode == RES_EMIT_LINES && total_emitted > 0)
        out_crlf();
    if (emit_mode == RES_EMIT_INLINE && total_emitted == 0)
        out_char('-');
}

static void collect_resources(DEVINST devinst, DeviceRec *r) {
    static const BYTE k_order[3] = { RES_KIND_ALLOC, RES_KIND_BOOT, RES_KIND_FORCED };
    BYTE first_present_kind = RES_KIND_NONE;

    for (unsigned i = 0; i < 3; ++i) {
        LOG_CONF lc = 0;
        CONFIGRET cr = CM_Get_First_Log_Conf(&lc, devinst, log_conf_flag_for_kind(k_order[i]));
        if (cr == CR_SUCCESS) {
            CM_Free_Log_Conf_Handle(lc);
            if (first_present_kind == RES_KIND_NONE)
                first_present_kind = k_order[i];
            r->res_count = 0;
            r->irq_count = 0;
            r->io_count = 0;
            r->mem_count = 0;
            r->dma_count = 0;
            walk_resources_for_kind(devinst, k_order[i], r, RES_EMIT_NONE);
            r->res_kind = k_order[i];
            /* If a started device owns ALLOC_LOG_CONF, or this config has real hw resources, stop */
            if (r->res_count > 0 || (k_order[i] == RES_KIND_ALLOC && r->status_ok
                                     && (r->status & DN_STARTED))) {
                return;
            }
        } else if (cr != CR_NO_MORE_LOG_CONF && cr != CR_INVALID_LOG_CONF) {
            ++g_query_errors;
            break;
        }
    }
    r->res_kind = first_present_kind;
}

/* ---------------- Focus subsystem classification ---------------- */

static DWORD pci_cc_base_sub(const DeviceRec *r) {
    if (r->pci_cc_digits == 6)
        return (r->pci_cc >> 8) & 0xFFFFU;
    if (r->pci_cc_digits == 4)
        return r->pci_cc & 0xFFFFU;
    return 0xFFFFFFFFU;
}

static DWORD pci_cc_base(const DeviceRec *r) {
    DWORD bs = pci_cc_base_sub(r);
    if (bs == 0xFFFFFFFFU)
        return 0xFFFFFFFFU;
    return (bs >> 8) & 0xFFU;
}

static int pnp_id_range(const DeviceRec *r, const char *prefix, DWORD lo, DWORD hi) {
    unsigned plen = str_len(prefix);
    DWORD v = 0;
    if (!str_starts_ci(r->pnp_id, prefix))
        return 0;
    if (!parse_hex_exact(r->pnp_id + plen, 4, &v) || r->pnp_id[plen + 4] != '\0')
        return 0;
    return (v >= lo && v <= hi);
}

static void classify_focus(DeviceRec *r) {
    DWORD cc_bs = pci_cc_base_sub(r);
    DWORD cc_b = pci_cc_base(r);

    r->focus_id = FOCUS_NONE;
    r->sub_role = ROLE_NONE;
    if (str_eq_ci(r->pnp_id, "PNP0C09") || svc_is_token(r->svc_id, "acpiec"))
        r->is_acpi_ec = 1;

    /* 1. Boot IDE (controllers, channels, IDE disks/CD-ROMs) */
    if (r->cls_id == CLS_HDC || cc_bs == 0x0101U || r->bus_enum == BUS_PCIIDE
        || r->bus_enum == BUS_IDE || str_eq_ci(r->pnp_id, "PNP0600")
        || r->special_id == SPECIAL_ID_IDECHAN) {
        r->focus_id = FOCUS_IDE;
        if (r->bus_enum == BUS_PCIIDE || r->special_id == SPECIAL_ID_IDECHAN) {
            r->sub_role = ROLE_IDE_CHAN;
        } else if (r->bus_enum == BUS_PCI || cc_bs == 0x0101U || str_eq_ci(r->pnp_id, "PNP0600")) {
            r->sub_role = ROLE_IDE_CTRL;
        } else if (r->cls_id == CLS_HDC) {
            r->sub_role = ROLE_IDE_CHAN;
        } else if (r->cls_id == CLS_DISK || r->special_id == SPECIAL_ID_GENDISK) {
            r->sub_role = ROLE_IDE_DISK;
        } else if (r->cls_id == CLS_CDROM || r->special_id == SPECIAL_ID_GENCDROM) {
            r->sub_role = ROLE_IDE_CDROM;
        } else {
            r->sub_role = ROLE_IDE_DEV;
        }
        return;
    }

    /* 2. Video (Display adapters + VgaSave fallback node) */
    if (r->cls_id == CLS_DISPLAY || cc_b == 0x03U) {
        r->focus_id = FOCUS_VIDEO;
        r->sub_role = ROLE_VIDEO_DISP;
        return;
    }
    if (r->special_id == SPECIAL_ID_VGASAVE || svc_is_token(r->svc_id, "vgasave")) {
        r->focus_id = FOCUS_VIDEO;
        r->sub_role = ROLE_VIDEO_VGASAVE;
        return;
    }

    /* 3. NIC (hardware vs ROOT/SW virtual WAN/RAS/PSched miniports) */
    if (cc_b == 0x02U || r->cls_id == CLS_NET) {
        if (cc_b == 0x02U || (r->bus_enum != BUS_ROOT && r->bus_enum != BUS_SW)) {
            r->focus_id = FOCUS_NIC;
            r->sub_role = ROLE_NIC_HW;
        } else {
            r->focus_id = FOCUS_NIC_VIRT;
            r->sub_role = ROLE_NIC_VIRT;
        }
        return;
    }

    /* 4. Keyboard (evaluated before generic USB so USB HID keyboards map here) */
    if (r->cls_id == CLS_KEYBOARD || pnp_id_range(r, "PNP", 0x0300U, 0x0320U)
        || (r->bus_enum == BUS_HID
            && (r->hid_sys == HID_SYS_KBD
                || (r->has_hid_usage && r->hid_up == 0x0001U && r->hid_u == 0x0006U)))) {
        r->focus_id = FOCUS_KBD;
        if (r->bus_enum == BUS_HID || svc_is_token(r->svc_id, "kbdhid"))
            r->sub_role = ROLE_KBD_HID;
        else if (r->bus_enum == BUS_ACPI || r->bus_enum == BUS_ISAPNP
                 || svc_is_token(r->svc_id, "i8042prt")
                 || pnp_id_range(r, "PNP", 0x0300U, 0x0320U))
            r->sub_role = ROLE_KBD_PS2;
        else
            r->sub_role = ROLE_KBD_OTHER;
        return;
    }

    /* 5. Mouse (evaluated before generic USB so USB HID mice map here) */
    if (r->cls_id == CLS_MOUSE || pnp_id_range(r, "PNP", 0x0F00U, 0x0F23U)
        || (r->bus_enum == BUS_HID
            && (r->hid_sys == HID_SYS_MOUSE
                || (r->has_hid_usage && r->hid_up == 0x0001U && r->hid_u == 0x0002U)))) {
        r->focus_id = FOCUS_MOUSE;
        if (r->bus_enum == BUS_HID || svc_is_token(r->svc_id, "mouhid"))
            r->sub_role = ROLE_MOUSE_HID;
        else if (svc_is_token(r->svc_id, "sermouse") || str_eq_ci(r->pnp_id, "PNP0F0C"))
            r->sub_role = ROLE_MOUSE_SER;
        else if (r->bus_enum == BUS_ACPI || r->bus_enum == BUS_ISAPNP
                 || svc_is_token(r->svc_id, "i8042prt")
                 || pnp_id_range(r, "PNP", 0x0F00U, 0x0F23U))
            r->sub_role = ROLE_MOUSE_PS2;
        else
            r->sub_role = ROLE_MOUSE_OTHER;
        return;
    }

    /* 6. USB (host controllers, root/external hubs, composite/attached USB devices) */
    if (cc_bs == 0x0C03U || r->cls_id == CLS_USB
        || r->bus_enum == BUS_USB || r->bus_enum == BUS_USBSTOR) {
        r->focus_id = FOCUS_USB;
        if (cc_bs == 0x0C03U || r->bus_enum == BUS_PCI) {
            r->sub_role = ROLE_USB_HC;
        } else if (r->usb_kind == USB_KIND_ROOT_HUB || r->usb_kind == USB_KIND_ROOT_HUB20
                   || svc_is_token(r->svc_id, "usbhub") || svc_is_token(r->svc_id, "usbhub20")
                   || (r->has_usb_cls && r->usb_cls == 0x09U)) {
            r->sub_role = ROLE_USB_HUB;
        } else {
            r->sub_role = ROLE_USB_DEV;
        }
        return;
    }

    /* 7. Battery / AC Adapter */
    if (r->cls_id == CLS_BATTERY || str_eq_ci(r->pnp_id, "PNP0C0A")
        || str_eq_ci(r->pnp_id, "ACPI0003") || str_eq_ci(r->pnp_id, "ACPI0002")
        || r->special_id == SPECIAL_ID_COMPBATT) {
        r->focus_id = FOCUS_BATTERY;
        if (str_eq_ci(r->pnp_id, "PNP0C0A") || str_eq_ci(r->pnp_id, "ACPI0002"))
            r->sub_role = ROLE_BATT_CMBATT;
        else if (str_eq_ci(r->pnp_id, "ACPI0003"))
            r->sub_role = ROLE_BATT_AC;
        else if (r->bus_enum == BUS_ROOT || r->special_id == SPECIAL_ID_COMPBATT
                 || svc_is_token(r->svc_id, "compbatt"))
            r->sub_role = ROLE_BATT_COMP;
        else
            r->sub_role = ROLE_BATT_OTHER;
        return;
    }
}

/* ---------------- Device record collection ---------------- */

static BOOL device_is_no_driver(const DeviceRec *r) {
    if (!r->drv_key && !r->has_svc)
        return TRUE;
    if (r->status_ok && (r->status & DN_HAS_PROBLEM)) {
        if (r->problem == CM_PROB_FAILED_INSTALL || r->problem == CM_PROB_NOT_CONFIGURED
            || r->problem == CM_PROB_REINSTALL)
            return TRUE;
    }
    return FALSE;
}

static BOOL device_is_problem_row(const DeviceRec *r) {
    if (!r->status_ok)
        return TRUE;
    if (r->status & (DN_HAS_PROBLEM | DN_NEED_RESTART))
        return TRUE;
    if (r->cfg_ok && (r->cfgflags & (CONFIGFLAG_FAILEDINSTALL | CONFIGFLAG_REINSTALL
                                     | CONFIGFLAG_DISABLED)))
        return TRUE;
    if (r->focus_id < FOCUS_NIC_VIRT && r->sub_role != ROLE_VIDEO_VGASAVE
        && r->sub_role != ROLE_BATT_COMP && !(r->status & DN_STARTED))
        return TRUE;
    return FALSE;
}

static void collect_device(HDEVINFO set, SP_DEVINFO_DATA *dev, DWORD orig_idx, DeviceRec *r) {
    zero_mem(r, sizeof(*r));
    r->orig_idx = orig_idx;
    r->devinst = dev->DevInst;
    r->cls_id = classify_class_guid(&dev->ClassGuid);

    /* Status and problem code */
    {
        ULONG st = 0, pr = 0;
        if (CM_Get_DevNode_Status(&st, &pr, dev->DevInst, 0) == CR_SUCCESS) {
            r->status_ok = 1;
            r->status = st;
            r->problem = (st & DN_HAS_PROBLEM) ? pr : 0;
        } else {
            r->status_ok = 0;
            ++g_query_errors;
        }
    }

    /* Bus enumerator (closed allowlist) */
    {
        DWORD type = 0, bytes = 0;
        if (get_prop_bytes(set, dev, SPDRP_ENUMERATOR_NAME, g_prop_buf, sizeof(g_prop_buf),
                           &type, &bytes) && type == REG_SZ) {
            r->bus_enum = classify_bus_enum((const char *)g_prop_buf);
        }
    }

    /* Numeric properties supported on both Windows 2000 Pro SP4 and XP Pro SP3 */
    if (get_prop_dword(set, dev, SPDRP_CONFIGFLAGS, &r->cfgflags))
        r->cfg_ok = 1;
    if (get_prop_dword(set, dev, SPDRP_CAPABILITIES, &r->caps))
        r->cap_ok = 1;
    if (get_prop_dword(set, dev, SPDRP_LEGACYBUSTYPE, &r->legacy_bus))
        r->lbus_ok = 1;
    if (get_prop_dword(set, dev, SPDRP_ADDRESS, &r->dev_addr))
        r->has_addr = 1;

    /* PCI bus:dev.fn */
    if (r->bus_enum == BUS_PCI) {
        DWORD bus = 0;
        if (get_prop_dword(set, dev, SPDRP_BUSNUMBER, &bus) && bus <= 0xFFU && r->has_addr) {
            DWORD slot = HIWORD(r->dev_addr);
            DWORD fn = LOWORD(r->dev_addr);
            if (slot <= 31U && fn <= 7U) {
                r->pci_bus = (BYTE)bus;
                r->pci_slot = (BYTE)slot;
                r->pci_fn = (BYTE)fn;
                r->has_pci_bdf = 1;
            }
        }
    }

    /* Strict privacy-safe parsing of HardwareIDs & CompatibleIDs (never echoed raw) */
    parse_id_list_prop(set, dev, SPDRP_HARDWAREID, r);
    parse_id_list_prop(set, dev, SPDRP_COMPATIBLEIDS, r);

    /* Service (allowlist token + read-only registry Start & SCM live state) */
    {
        DWORD type = 0, bytes = 0;
        g_svc_buf[0] = '\0';
        if (get_prop_bytes(set, dev, SPDRP_SERVICE, (BYTE *)g_svc_buf, sizeof(g_svc_buf),
                           &type, &bytes) && type == REG_SZ && g_svc_buf[0]) {
            r->has_svc = 1;
            r->svc_id = classify_service(g_svc_buf);
            query_service_meta(g_svc_buf, &r->svc_start, &r->svc_state);
        }
    }

    /* Filter counts (counts only; filter names are never emitted) */
    r->upper_flt = count_multi_sz(set, dev, SPDRP_UPPERFILTERS);
    r->lower_flt = count_multi_sz(set, dev, SPDRP_LOWERFILTERS);

    /* Installed driver software key metadata (strictly read-only) */
    query_driver_key(set, dev, r);

    /* Assigned / boot / forced hardware resource summary */
    collect_resources(dev->DevInst, r);

    /* Focus subsystem classification */
    classify_focus(r);
}

/* ---------------- Deterministic index sorting ---------------- */

static int cmp_pci_rec(const DeviceRec *a, const DeviceRec *b) {
    if (a->has_pci_bdf != b->has_pci_bdf)
        return a->has_pci_bdf ? -1 : 1;
    if (a->has_pci_bdf) {
        if (a->pci_bus != b->pci_bus)
            return (int)a->pci_bus - (int)b->pci_bus;
        if (a->pci_slot != b->pci_slot)
            return (int)a->pci_slot - (int)b->pci_slot;
        if (a->pci_fn != b->pci_fn)
            return (int)a->pci_fn - (int)b->pci_fn;
    }
    if (a->pci_ven != b->pci_ven)
        return (int)a->pci_ven - (int)b->pci_ven;
    if (a->pci_dev != b->pci_dev)
        return (int)a->pci_dev - (int)b->pci_dev;
    return (a->orig_idx < b->orig_idx) ? -1 : 1;
}

static int cmp_pnp_rec(const DeviceRec *a, const DeviceRec *b) {
    if (a->focus_id != b->focus_id)
        return (int)a->focus_id - (int)b->focus_id;
    if (a->sub_role != b->sub_role)
        return (int)a->sub_role - (int)b->sub_role;
    if (a->bus_enum != b->bus_enum)
        return (int)a->bus_enum - (int)b->bus_enum;
    if (a->bus_enum == BUS_PCI)
        return cmp_pci_rec(a, b);
    if (a->cls_id != b->cls_id)
        return (int)a->cls_id - (int)b->cls_id;
    if (a->has_addr != b->has_addr)
        return a->has_addr ? -1 : 1;
    if (a->has_addr && a->dev_addr != b->dev_addr)
        return (a->dev_addr < b->dev_addr) ? -1 : 1;
    return (a->orig_idx < b->orig_idx) ? -1 : 1;
}

static void sort_indices(const DeviceRec *recs, DWORD *order, DWORD count, int pci_mode) {
    for (DWORD i = 1; i < count; ++i) {
        DWORD key = order[i];
        DWORD j = i;
        while (j > 0) {
            int c = pci_mode
                ? cmp_pci_rec(&recs[order[j - 1]], &recs[key])
                : cmp_pnp_rec(&recs[order[j - 1]], &recs[key]);
            if (c <= 0)
                break;
            order[j] = order[j - 1];
            --j;
        }
        order[j] = key;
    }
}

/* ---------------- Privacy-safe formatting helpers ---------------- */

static void emit_loc(const DeviceRec *r) {
    if (r->bus_enum == BUS_PCI) {
        if (r->has_pci_bdf) {
            out_hex32(r->pci_bus, 2);
            out_char(':');
            out_hex32(r->pci_slot, 2);
            out_char('.');
            out_hex32(r->pci_fn, 1);
        } else {
            out_str("??:??.?");
        }
    } else if (r->bus_enum == BUS_PCIIDE && r->has_addr && r->dev_addr <= 15U) {
        out_str("ch");
        out_dec32(r->dev_addr);
    } else if (r->bus_enum == BUS_USB && r->has_addr && r->dev_addr <= 255U) {
        out_str("port");
        out_dec32(r->dev_addr);
    } else if (r->bus_enum == BUS_IDE && r->has_addr && r->dev_addr <= 255U) {
        out_str("dev");
        out_dec32(r->dev_addr);
    } else {
        out_char('-');
    }
}

static void emit_safe_id(const DeviceRec *r) {
    if (r->has_pci_id) {
        out_str("PCI:");
        out_hex32(r->pci_ven, 4);
        out_char(':');
        out_hex32(r->pci_dev, 4);
        return;
    }
    if (r->bus_enum == BUS_USB || r->usb_kind != USB_KIND_NONE) {
        if (r->usb_kind == USB_KIND_ROOT_HUB20) {
            out_str("USB:ROOT_HUB20");
            return;
        }
        if (r->usb_kind == USB_KIND_ROOT_HUB) {
            out_str("USB:ROOT_HUB");
            return;
        }
        if (r->has_usb_id) {
            out_str("USB:");
            out_hex32(r->usb_vid, 4);
            out_char(':');
            out_hex32(r->usb_pid, 4);
            if (r->has_usb_mi) {
                out_str(":MI");
                out_hex32(r->usb_mi, 2);
            }
            if (r->has_usb_cls) {
                out_str("/C");
                out_hex32(r->usb_cls, 2);
                out_hex32(r->usb_sub, 2);
                out_hex32(r->usb_prot, 2);
            }
            return;
        }
        if (r->has_usb_cls) {
            out_str("USB:CLS_");
            out_hex32(r->usb_cls, 2);
            out_hex32(r->usb_sub, 2);
            out_hex32(r->usb_prot, 2);
            return;
        }
        out_str("USB:OTHER");
        return;
    }
    if (r->bus_enum == BUS_HID) {
        out_str("HID:");
        if (r->hid_sys == HID_SYS_KBD)
            out_str("KBD");
        else if (r->hid_sys == HID_SYS_MOUSE)
            out_str("MOUSE");
        else if (r->hid_sys == HID_SYS_CTRL)
            out_str("CTRL");
        else if (r->hid_sys == HID_SYS_CONS)
            out_str("CONS");
        else if (r->has_hid_usage) {
            out_str("UP");
            out_hex32(r->hid_up, 4);
            out_str("_U");
            out_hex32(r->hid_u, 4);
        } else {
            out_str("DEV");
        }
        if (r->has_usb_id) {
            out_char(':');
            out_hex32(r->usb_vid, 4);
            out_char(':');
            out_hex32(r->usb_pid, 4);
        }
        return;
    }
    if (r->bus_enum == BUS_PCIIDE || r->special_id == SPECIAL_ID_IDECHAN) {
        out_str("IDE:CHAN");
        if (r->has_addr && r->dev_addr <= 15U)
            out_dec32(r->dev_addr);
        return;
    }
    if (r->bus_enum == BUS_IDE) {
        if (r->cls_id == CLS_DISK || r->special_id == SPECIAL_ID_GENDISK)
            out_str("IDE:DISK");
        else if (r->cls_id == CLS_CDROM || r->special_id == SPECIAL_ID_GENCDROM)
            out_str("IDE:CDROM");
        else
            out_str("IDE:DEV");
        return;
    }
    if (r->bus_enum == BUS_USBSTOR) {
        if (r->cls_id == CLS_DISK || r->special_id == SPECIAL_ID_GENDISK)
            out_str("USBSTOR:DISK");
        else if (r->cls_id == CLS_CDROM || r->special_id == SPECIAL_ID_GENCDROM)
            out_str("USBSTOR:CDROM");
        else
            out_str("USBSTOR:DEV");
        return;
    }
    if (r->bus_enum == BUS_SCSI) {
        if (r->cls_id == CLS_DISK || r->special_id == SPECIAL_ID_GENDISK)
            out_str("SCSI:DISK");
        else if (r->cls_id == CLS_CDROM || r->special_id == SPECIAL_ID_GENCDROM)
            out_str("SCSI:CDROM");
        else
            out_str("SCSI:DEV");
        return;
    }
    if (r->pnp_id[0]) {
        if (r->bus_enum == BUS_ACPI)
            out_str("ACPI:");
        else if (r->bus_enum == BUS_ISAPNP)
            out_str("ISAPNP:");
        else
            out_str("PNP:");
        out_str(r->pnp_id);
        return;
    }
    switch (r->special_id) {
    case SPECIAL_ID_FIXEDBTN: out_str("ACPI:FIXEDBTN"); return;
    case SPECIAL_ID_THERMAL:  out_str("ACPI:THERMAL"); return;
    case SPECIAL_ID_COMPBATT: out_str("ROOT:COMPBATT"); return;
    case SPECIAL_ID_VGASAVE:  out_str("ROOT:VGASAVE"); return;
    case SPECIAL_ID_VOLUME:   out_str("STOR:VOL"); return;
    case SPECIAL_ID_GENDISK:  out_str("STOR:DISK"); return;
    case SPECIAL_ID_GENCDROM: out_str("STOR:CDROM"); return;
    default: break;
    }
    if (r->bus_enum == BUS_ACPI)
        out_str("ACPI:OTHER");
    else if (r->bus_enum == BUS_ROOT)
        out_str("ROOT:DEV");
    else if (r->bus_enum == BUS_SW)
        out_str("SW:DEV");
    else if (r->bus_enum == BUS_STORAGE)
        out_str("STOR:DEV");
    else
        out_str("DEV:OTHER");
}

static void emit_status_flags(const DeviceRec *r) {
    if (!r->status_ok) {
        out_char('?');
        return;
    }
    unsigned n = 0;
    if (r->status & DN_STARTED)         { out_char('S'); ++n; }
    if (r->status & DN_DRIVER_LOADED)   { out_char('L'); ++n; }
    if (r->status & DN_HAS_PROBLEM)     { out_char('P'); ++n; }
    if (r->status & DN_NEED_RESTART)    { out_char('R'); ++n; }
    if (r->status & DN_REMOVABLE)       { out_char('M'); ++n; }
    if (r->status & DN_DISABLEABLE)     { out_char('D'); ++n; }
    if (r->status & DN_NO_SHOW_IN_DM)   { out_char('H'); ++n; }
    if (r->status & DN_WILL_BE_REMOVED) { out_char('W'); ++n; }
    if (n == 0)
        out_char('-');
}

/* ---------------- Report section emitters ---------------- */

typedef struct {
    DWORD present;
    DWORD started;
    DWORD problem;
    DWORD no_drv;
    DWORD res_alloc;
} FocusBucket;

static void tally_bucket(FocusBucket *b, const DeviceRec *r) {
    ++b->present;
    if (r->status_ok && (r->status & DN_STARTED))
        ++b->started;
    if (!r->status_ok || (r->status & DN_HAS_PROBLEM))
        ++b->problem;
    if (device_is_no_driver(r))
        ++b->no_drv;
    if (r->res_kind == RES_KIND_ALLOC && r->res_count > 0)
        ++b->res_alloc;
}

static void emit_focus_row_head(const char *name, const FocusBucket *b) {
    out_pad(name, 9);
    out_dec32_pad(b->present, 8);
    out_dec32_pad(b->started, 8);
    out_dec32_pad(b->problem, 8);
    out_dec32_pad(b->no_drv, 7);
    out_dec32_pad(b->res_alloc, 10);
}

static void emit_focus_summary(const DeviceRec *recs, DWORD count, BYTE vgasave_state) {
    FocusBucket bk[7];
    zero_mem(bk, sizeof(bk));

    DWORD ide_ctrl = 0, ide_chan = 0, ide_disk = 0, ide_cdrom = 0;
    DWORD vid_disp = 0, vid_vgasave_node = 0;
    DWORD nic_hw = 0, nic_virt = 0;
    DWORD usb_hc = 0, usb_hub = 0, usb_dev = 0;
    DWORD kbd_ps2 = 0, kbd_hid = 0, kbd_other = 0;
    DWORD mou_ps2 = 0, mou_hid = 0, mou_ser = 0, mou_other = 0;
    DWORD batt_cm = 0, batt_ac = 0, batt_comp = 0, batt_other = 0, acpi_ec = 0;

    for (DWORD i = 0; i < count; ++i) {
        const DeviceRec *r = &recs[i];
        if (r->is_acpi_ec)
            ++acpi_ec;

        switch (r->focus_id) {
        case FOCUS_IDE:
            tally_bucket(&bk[FOCUS_IDE], r);
            if (r->sub_role == ROLE_IDE_CTRL) ++ide_ctrl;
            else if (r->sub_role == ROLE_IDE_CHAN) ++ide_chan;
            else if (r->sub_role == ROLE_IDE_DISK) ++ide_disk;
            else if (r->sub_role == ROLE_IDE_CDROM) ++ide_cdrom;
            break;
        case FOCUS_VIDEO:
            if (r->sub_role == ROLE_VIDEO_DISP) {
                tally_bucket(&bk[FOCUS_VIDEO], r);
                ++vid_disp;
            } else if (r->sub_role == ROLE_VIDEO_VGASAVE) {
                ++vid_vgasave_node;
            }
            break;
        case FOCUS_NIC:
            tally_bucket(&bk[FOCUS_NIC], r);
            ++nic_hw;
            break;
        case FOCUS_NIC_VIRT:
            ++nic_virt;
            break;
        case FOCUS_USB:
            tally_bucket(&bk[FOCUS_USB], r);
            if (r->sub_role == ROLE_USB_HC) ++usb_hc;
            else if (r->sub_role == ROLE_USB_HUB) ++usb_hub;
            else ++usb_dev;
            break;
        case FOCUS_KBD:
            tally_bucket(&bk[FOCUS_KBD], r);
            if (r->sub_role == ROLE_KBD_PS2) ++kbd_ps2;
            else if (r->sub_role == ROLE_KBD_HID) ++kbd_hid;
            else ++kbd_other;
            break;
        case FOCUS_MOUSE:
            tally_bucket(&bk[FOCUS_MOUSE], r);
            if (r->sub_role == ROLE_MOUSE_PS2) ++mou_ps2;
            else if (r->sub_role == ROLE_MOUSE_HID) ++mou_hid;
            else if (r->sub_role == ROLE_MOUSE_SER) ++mou_ser;
            else ++mou_other;
            break;
        case FOCUS_BATTERY:
            if (r->sub_role == ROLE_BATT_COMP) {
                ++batt_comp;
            } else {
                tally_bucket(&bk[FOCUS_BATTERY], r);
                if (r->sub_role == ROLE_BATT_CMBATT) ++batt_cm;
                else if (r->sub_role == ROLE_BATT_AC) ++batt_ac;
                else ++batt_other;
            }
            break;
        default:
            break;
        }
    }

    out_str("[FOCUS_SUMMARY]");
    out_crlf();
    out_str("SUBSYS   PRESENT STARTED PROBLEM NO_DRV RES_ALLOC DETAIL");
    out_crlf();

    emit_focus_row_head("IDE", &bk[FOCUS_IDE]);
    out_str("ctrl="); out_dec32(ide_ctrl);
    out_str(" chan="); out_dec32(ide_chan);
    out_str(" disk="); out_dec32(ide_disk);
    out_str(" cdrom="); out_dec32(ide_cdrom);
    out_crlf();

    emit_focus_row_head("VIDEO", &bk[FOCUS_VIDEO]);
    out_str("disp="); out_dec32(vid_disp);
    out_str(" vgasave_svc="); out_str(sstate_token(vgasave_state));
    out_str(" vgasave_node="); out_dec32(vid_vgasave_node);
    out_crlf();

    emit_focus_row_head("NIC", &bk[FOCUS_NIC]);
    out_str("hw="); out_dec32(nic_hw);
    out_str(" virt="); out_dec32(nic_virt);
    out_crlf();

    emit_focus_row_head("USB", &bk[FOCUS_USB]);
    out_str("hc="); out_dec32(usb_hc);
    out_str(" hub="); out_dec32(usb_hub);
    out_str(" dev="); out_dec32(usb_dev);
    out_crlf();

    emit_focus_row_head("KBD", &bk[FOCUS_KBD]);
    out_str("ps2="); out_dec32(kbd_ps2);
    out_str(" hid="); out_dec32(kbd_hid);
    out_str(" other="); out_dec32(kbd_other);
    out_crlf();

    emit_focus_row_head("MOUSE", &bk[FOCUS_MOUSE]);
    out_str("ps2="); out_dec32(mou_ps2);
    out_str(" hid="); out_dec32(mou_hid);
    out_str(" ser="); out_dec32(mou_ser);
    out_str(" other="); out_dec32(mou_other);
    out_crlf();

    emit_focus_row_head("BATTERY", &bk[FOCUS_BATTERY]);
    out_str("cmbatt="); out_dec32(batt_cm);
    out_str(" ac="); out_dec32(batt_ac);
    out_str(" comp="); out_dec32(batt_comp);
    out_str(" other="); out_dec32(batt_other);
    out_str(" ec="); out_dec32(acpi_ec);
    out_crlf();
}

static void emit_pci_section(const DeviceRec *recs, DWORD count, DWORD *order) {
    DWORD pci_n = 0;
    for (DWORD i = 0; i < count; ++i) {
        if (recs[i].bus_enum == BUS_PCI || recs[i].has_pci_id)
            order[pci_n++] = i;
    }
    sort_indices(recs, order, pci_n, 1);

    out_crlf();
    out_str("[PCI_PRESENT]");
    out_crlf();
    out_str("BDF      VEN:DEV   SUBSYS   REV CC     CLASS    FOCUS   STATUS   PROB     SVC        DRV_VER          RES");
    out_crlf();

    if (pci_n == 0) {
        out_str("NONE");
        out_crlf();
        return;
    }

    for (DWORD k = 0; k < pci_n; ++k) {
        const DeviceRec *r = &recs[order[k]];
        if (r->has_pci_bdf) {
            out_hex32(r->pci_bus, 2);
            out_char(':');
            out_hex32(r->pci_slot, 2);
            out_char('.');
            out_hex32(r->pci_fn, 1);
        } else {
            out_str("??:??.?");
        }
        out_str("  ");

        if (r->has_pci_id) {
            out_hex32(r->pci_ven, 4);
            out_char(':');
            out_hex32(r->pci_dev, 4);
        } else {
            out_str("????:????");
        }
        out_char(' ');

        if (r->has_pci_subsys)
            out_hex32(r->pci_subsys, 8);
        else
            out_str("--------");
        out_char(' ');

        if (r->has_pci_rev)
            out_hex32(r->pci_rev, 2);
        else
            out_str("--");
        out_str("  ");

        if (r->pci_cc_digits == 6) {
            out_hex32(r->pci_cc, 6);
        } else if (r->pci_cc_digits == 4) {
            out_hex32(r->pci_cc, 4);
            out_str("??");
        } else {
            out_str("------");
        }
        out_char(' ');

        out_pad(class_name(r->cls_id), 9);
        out_pad(focus_token(r->focus_id), 8);

        if (r->status_ok) {
            out_hex32(r->status, 8);
            out_char(' ');
            out_hex32(r->problem, 8);
        } else {
            out_str("???????? ????????");
        }
        out_char(' ');

        out_pad(service_token(r->svc_id), 11);
        out_pad(r->drv_ver[0] ? r->drv_ver : "-", 17);

        if (r->res_kind == RES_KIND_NONE || r->res_count == 0) {
            out_char('-');
        } else {
            out_str(res_kind_token(r->res_kind));
            out_char('[');
            walk_resources_for_kind(r->devinst, r->res_kind, NULL, RES_EMIT_INLINE);
            out_char(']');
        }
        out_crlf();
    }
}

static void emit_pnp_section(const DeviceRec *recs, DWORD count, DWORD *order) {
    for (DWORD i = 0; i < count; ++i)
        order[i] = i;
    sort_indices(recs, order, count, 0);

    out_crlf();
    out_str("[PNP_PRESENT]");
    out_crlf();

    for (DWORD k = 0; k < count; ++k) {
        const DeviceRec *r = &recs[order[k]];
        out_str("DEV #");
        out_dec32_zpad(k + 1, 3);
        out_str(" focus="); out_str(focus_token(r->focus_id));
        out_str(" bus="); out_str(k_bus_names[r->bus_enum]);
        out_str(" lbus="); out_str(legacy_bus_name(r->legacy_bus, r->lbus_ok));
        out_str(" loc="); emit_loc(r);
        out_str(" cls="); out_str(class_name(r->cls_id));
        out_str(" id="); emit_safe_id(r);

        if (r->has_pci_id) {
            if (r->has_pci_subsys) {
                out_str(" sub=");
                out_hex32(r->pci_subsys, 8);
            }
            if (r->has_pci_rev) {
                out_str(" rev=");
                out_hex32(r->pci_rev, 2);
            }
            if (r->pci_cc_digits == 6) {
                out_str(" cc=");
                out_hex32(r->pci_cc, 6);
            } else if (r->pci_cc_digits == 4) {
                out_str(" cc=");
                out_hex32(r->pci_cc, 4);
                out_str("??");
            }
        }

        out_str(" st=");
        if (r->status_ok)
            out_hex32(r->status, 8);
        else
            out_str("????????");

        out_str(" flags=");
        emit_status_flags(r);

        out_str(" prob=");
        if (r->status_ok) {
            out_hex32(r->problem, 8);
            out_char('(');
            out_str(problem_token(r->problem));
            out_char(')');
        } else {
            out_str("????????" "(QUERY_ERR)");
        }

        out_str(" cfg=");
        if (r->cfg_ok)
            out_hex32(r->cfgflags, 8);
        else
            out_char('-');

        out_str(" cap=");
        if (r->cap_ok)
            out_hex32(r->caps, 8);
        else
            out_char('-');

        out_str(" svc="); out_str(service_token(r->svc_id));
        out_str(" start="); out_str(start_token(r->svc_start));
        out_str(" sstate="); out_str(sstate_token(r->svc_state));
        out_str(" drv="); out_char(r->drv_key ? 'Y' : 'N');
        out_str(" ver="); out_str(r->drv_ver[0] ? r->drv_ver : "-");
        out_str(" date="); out_str(r->drv_date[0] ? r->drv_date : "-");
        out_str(" inf="); out_str(inf_token(r->inf_origin));
        out_str(" prov="); out_str(prov_token(r->prov_origin));
        out_str(" flt="); out_dec32(r->upper_flt); out_char('/'); out_dec32(r->lower_flt);
        out_str(" rsrc="); out_str(res_kind_token(r->res_kind));
        out_char('('); out_dec32(r->res_count); out_char(')');
        out_crlf();

        if (r->res_kind != RES_KIND_NONE && r->res_count > 0)
            walk_resources_for_kind(r->devinst, r->res_kind, NULL, RES_EMIT_LINES);
    }

    /* Problem / attention list using the exact same deterministic ordering */
    out_crlf();
    out_str("[PROBLEMS]");
    out_crlf();
    DWORD prob_rows = 0;
    for (DWORD k = 0; k < count; ++k) {
        const DeviceRec *r = &recs[order[k]];
        if (!device_is_problem_row(r))
            continue;
        ++prob_rows;
        out_str("PROB #");
        out_dec32_zpad(k + 1, 3);
        out_str(" focus="); out_str(focus_token(r->focus_id));
        out_str(" bus="); out_str(k_bus_names[r->bus_enum]);
        out_str(" loc="); emit_loc(r);
        out_str(" cls="); out_str(class_name(r->cls_id));
        out_str(" id="); emit_safe_id(r);
        out_str(" st=");
        if (r->status_ok)
            out_hex32(r->status, 8);
        else
            out_str("????????");
        out_str(" prob=");
        if (r->status_ok) {
            out_hex32(r->problem, 8);
            out_char('(');
            out_str(problem_token(r->problem));
            out_char(')');
        } else {
            out_str("????????" "(QUERY_ERR)");
        }
        out_str(" svc="); out_str(service_token(r->svc_id));
        out_str(" drv="); out_char(r->drv_key ? 'Y' : 'N');
        out_str(" rsrc="); out_str(res_kind_token(r->res_kind));
        out_char('('); out_dec32(r->res_count); out_char(')');
        out_crlf();
    }
    if (prob_rows == 0) {
        out_str("NONE");
        out_crlf();
    }
}

static void emit_header(BYTE *out_vgasave_state) {
    OSVERSIONINFOEXA viex;
    OSVERSIONINFOA vi;
    BOOL has_ex = FALSE;
    DWORD major = 0, minor = 0, build = 0, plat = 0;

    zero_mem(&viex, sizeof(viex));
    viex.dwOSVersionInfoSize = sizeof(viex);
    if (GetVersionExA((OSVERSIONINFOA *)&viex)) {
        has_ex = TRUE;
        major = viex.dwMajorVersion;
        minor = viex.dwMinorVersion;
        build = viex.dwBuildNumber;
        plat = viex.dwPlatformId;
    } else {
        zero_mem(&vi, sizeof(vi));
        vi.dwOSVersionInfoSize = sizeof(vi);
        if (!GetVersionExA(&vi)) {
            out_str("Cannot query OS version");
            out_crlf();
            out_flush();
            ExitProcess(1);
        }
        major = vi.dwMajorVersion;
        minor = vi.dwMinorVersion;
        build = vi.dwBuildNumber;
        plat = vi.dwPlatformId;
    }

    if (plat != VER_PLATFORM_WIN32_NT || major < 5) {
        out_str("Requires Windows 2000 or Windows XP (NT 5.x)");
        out_crlf();
        out_flush();
        ExitProcess(1);
    }

    out_str("GXPPNP v1 NT5-x86 present-only PnP inventory");
    out_crlf();

    out_str("OS major="); out_dec32(major);
    out_str(" minor="); out_dec32(minor);
    out_str(" build="); out_dec32(build);
    if (has_ex) {
        out_str(" sp="); out_dec32(viex.wServicePackMajor);
        out_char('.'); out_dec32(viex.wServicePackMinor);
        out_str(" prod=");
        if (viex.wProductType == VER_NT_WORKSTATION)
            out_str("WORKSTATION");
        else if (viex.wProductType == VER_NT_DOMAIN_CONTROLLER)
            out_str("DC");
        else if (viex.wProductType == VER_NT_SERVER)
            out_str("SERVER");
        else
            out_str("OTHER");
        out_str(" suite=0x"); out_hex32(viex.wSuiteMask, 4);
    } else {
        out_str(" sp=? prod=? suite=?");
    }
    out_str(" nt5="); out_str((major == 5) ? "YES" : "NO");
    out_crlf();

    /* CPU architecture & RAM (strictly numeric; use dynamic GetNativeSystemInfo for WOW64) */
    SYSTEM_INFO si;
    zero_mem(&si, sizeof(si));
    {
        typedef VOID (WINAPI *PFN_GET_NATIVE_SYSTEM_INFO)(LPSYSTEM_INFO);
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        PFN_GET_NATIVE_SYSTEM_INFO pNative = NULL;
        if (k32 != NULL)
            pNative = (PFN_GET_NATIVE_SYSTEM_INFO)(void (*)(void))GetProcAddress(k32, "GetNativeSystemInfo");
        if (pNative != NULL)
            pNative(&si);
        else
            GetSystemInfo(&si);
    }

    out_str("SYS arch=");
    if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL)
        out_str("x86");
    else if (si.wProcessorArchitecture == 9)
        out_str("x64");
    else if (si.wProcessorArchitecture == 6)
        out_str("ia64");
    else
        out_str("other");
    out_str(" cpus="); out_dec32(si.dwNumberOfProcessors);
    out_str(" page="); out_dec32(si.dwPageSize);

    MEMORYSTATUSEX msex;
    zero_mem(&msex, sizeof(msex));
    msex.dwLength = sizeof(msex);
    if (GlobalMemoryStatusEx(&msex)) {
        DWORDLONG kb64 = msex.ullTotalPhys >> 10;
        DWORDLONG mb64 = (msex.ullTotalPhys + (1ULL << 19)) >> 20;
        DWORD kb = (kb64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (DWORD)kb64;
        DWORD mb = (mb64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (DWORD)mb64;
        out_str(" ram_kb="); out_dec32(kb);
        out_str(" ram_mb="); out_dec32(mb);
    } else {
        out_str(" ram_kb=? ram_mb=?");
    }
    out_crlf();

    /* Live system power / battery state (honest OS-reported values only) */
    SYSTEM_POWER_STATUS sps;
    zero_mem(&sps, sizeof(sps));
    if (GetSystemPowerStatus(&sps)) {
        out_str("PWR ac=");
        if (sps.ACLineStatus == 0) out_str("OFFLINE");
        else if (sps.ACLineStatus == 1) out_str("ONLINE");
        else out_str("UNK");
        out_str(" batt_flag=0x"); out_hex32(sps.BatteryFlag, 2);
        out_str(" batt_pct=");
        if (sps.BatteryLifePercent <= 100)
            out_dec32(sps.BatteryLifePercent);
        else
            out_str("UNK");
        out_str(" no_batt=");
        if (sps.BatteryFlag == 255)
            out_str("UNK");
        else
            out_char((sps.BatteryFlag & 128) ? '1' : '0');
    } else {
        out_str("PWR status=UNAVAILABLE");
    }
    out_crlf();

    /* Video legacy fallback service status (VgaSave) */
    BYTE vga_start = START_NONE, vga_state = SSTATE_NONE;
    query_service_meta("VgaSave", &vga_start, &vga_state);
    *out_vgasave_state = vga_state;
    out_str("VGASAVE start="); out_str(start_token(vga_start));
    out_str(" state="); out_str(sstate_token(vga_state));
    out_crlf();
    out_crlf();
}

/* ---------------- Entry point ---------------- */

void entry(void) {
    g_stdout = GetStdHandle(STD_OUTPUT_HANDLE);

    /* Open read-only SCM connection once; degrade gracefully if restricted */
    g_scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);

    BYTE vgasave_state = SSTATE_NONE;
    emit_header(&vgasave_state);

    /* Enumerate ONLY currently present PnP devices across all setup classes */
    HDEVINFO set = SetupDiGetClassDevsA(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) {
        if (g_scm)
            CloseServiceHandle(g_scm);
        out_str("Cannot enumerate present PnP devices");
        out_crlf();
        out_flush();
        ExitProcess(1);
    }

    /* Count present devices in the captured snapshot */
    DWORD count = 0;
    SP_DEVINFO_DATA dev;
    for (;;) {
        zero_mem(&dev, sizeof(dev));
        dev.cbSize = sizeof(dev);
        if (!SetupDiEnumDeviceInfo(set, count, &dev)) {
            if (GetLastError() != ERROR_NO_MORE_ITEMS)
                ++g_query_errors;
            break;
        }
        ++count;
    }

    if (count == 0) {
        SetupDiDestroyDeviceInfoList(set);
        if (g_scm)
            CloseServiceHandle(g_scm);
        out_str("No present PnP devices found");
        out_crlf();
        out_str("Inventory incomplete");
        out_crlf();
        out_flush();
        ExitProcess(1);
    }

    HANDLE heap = GetProcessHeap();
    DeviceRec *recs = (DeviceRec *)HeapAlloc(heap, HEAP_ZERO_MEMORY, count * sizeof(DeviceRec));
    DWORD *order = (DWORD *)HeapAlloc(heap, 0, count * sizeof(DWORD));
    if (!recs || !order) {
        if (recs) HeapFree(heap, 0, recs);
        if (order) HeapFree(heap, 0, order);
        SetupDiDestroyDeviceInfoList(set);
        if (g_scm)
            CloseServiceHandle(g_scm);
        out_str("Out of memory");
        out_crlf();
        out_flush();
        ExitProcess(1);
    }

    /* Collect all present device metadata once */
    DWORD collected = 0;
    for (DWORD i = 0; i < count; ++i) {
        zero_mem(&dev, sizeof(dev));
        dev.cbSize = sizeof(dev);
        if (!SetupDiEnumDeviceInfo(set, i, &dev)) {
            ++g_query_errors;
            break;
        }
        collect_device(set, &dev, i, &recs[collected]);
        ++collected;
    }

    /* Emit structured report sections */
    emit_focus_summary(recs, collected, vgasave_state);
    emit_pci_section(recs, collected, order);
    emit_pnp_section(recs, collected, order);

    /* Aggregate summary totals */
    DWORD started = 0, problems = 0, disabled = 0, restart = 0, no_drv = 0, with_res = 0;
    for (DWORD i = 0; i < collected; ++i) {
        const DeviceRec *r = &recs[i];
        if (r->status_ok && (r->status & DN_STARTED))
            ++started;
        if (!r->status_ok || (r->status & DN_HAS_PROBLEM))
            ++problems;
        if ((r->status_ok && (r->status & DN_HAS_PROBLEM) && r->problem == CM_PROB_DISABLED)
            || (r->cfg_ok && (r->cfgflags & CONFIGFLAG_DISABLED)))
            ++disabled;
        if (r->status_ok && ((r->status & DN_NEED_RESTART)
            || ((r->status & DN_HAS_PROBLEM) && r->problem == CM_PROB_NEED_RESTART)))
            ++restart;
        if (device_is_no_driver(r))
            ++no_drv;
        if (r->res_kind != RES_KIND_NONE && r->res_count > 0)
            ++with_res;
    }

    out_crlf();
    out_str("[SUMMARY]");
    out_crlf();
    out_str("TOTAL present="); out_dec32(collected);
    out_str(" started="); out_dec32(started);
    out_str(" problem="); out_dec32(problems);
    out_str(" disabled="); out_dec32(disabled);
    out_str(" restart="); out_dec32(restart);
    out_str(" no_driver="); out_dec32(no_drv);
    out_str(" with_res="); out_dec32(with_res);
    out_str(" query_errors="); out_dec32(g_query_errors);
    out_crlf();
    out_str((g_query_errors == 0 && collected == count)
            ? "Enumeration complete" : "Inventory incomplete");
    out_crlf();
    out_flush();

    HeapFree(heap, 0, order);
    HeapFree(heap, 0, recs);
    SetupDiDestroyDeviceInfoList(set);
    if (g_scm)
        CloseServiceHandle(g_scm);

    ExitProcess((g_query_errors == 0 && collected == count) ? 0 : 1);
}
