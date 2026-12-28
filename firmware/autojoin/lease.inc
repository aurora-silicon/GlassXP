/* Log a single fixed marker for a DHCPACK directed to this adapter.
 * Do not log any packet fields, including addresses or the lease itself. */
static VOID G9LeaseEvent(CONST UINT8 *p, UINT32 n) {
  static BOOLEAN reported;
  if (reported || n < 285 || !G9IsDhcp(p, n, 68) ||
      p[34] != 0 || p[35] != 67 || p[42] != 2 || p[43] != 1 || p[44] != 6 ||
      CompareMem(p+70, Radio.mac, 6) || !(p[58]|p[59]|p[60]|p[61]) ||
      p[278] != 99 || p[279] != 130 || p[280] != 83 || p[281] != 99) return;
  UINT32 end = 34u + ((UINT32)p[38]<<8) + p[39];
  if (end > n) return;
  for (UINT32 i = 282; i < end;) {
    UINT8 kind = p[i++];
    if (kind == 0) continue;
    if (kind == 255 || i >= end) break;
    UINT32 len = p[i++];
    if (len > end - i) break;
    if (kind == 53 && len == 1 && p[i] == 5) {
      reported = TRUE;
      DEBUG((DEBUG_ERROR, "[G9BOOT] DHCPACK for onboard adapter\r\n"));
      break;
    }
    i += len;
  }
}
