/* Include after g9_control.c in the J516c control translation unit.
 * Match raw bytes, never the escaped or truncated picker text. */
int g9_boot_target(const unsigned char *ssid, unsigned length,
                   unsigned *row, unsigned *generation)
{
    if (!ssid || !length || length > APPLE_BCM_WIFI_SSID_MAX_LEN ||
        !g_ctrl.scan_generation || !row || !generation)
        return 0;
    for (unsigned i = 0; i < g_ctrl.published_count; ++i) {
        const struct g9_scan_entry *entry = &g_ctrl.published[i];
        if (entry->sec == G9_SEC_WPA2 && entry->raw_ssid_len == length &&
            !memcmp(entry->raw_ssid, ssid, length)) {
            *row = i;
            *generation = g_ctrl.scan_generation;
            return 1;
        }
    }
    return 0;
}
