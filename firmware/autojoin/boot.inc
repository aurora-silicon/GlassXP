/* Include after the one-boot J516c G9Radio.inc. No guest profile command.
 * This runs before CsmMachineInit, while only the firmware can reach Xfer. */
extern int g9_boot_target(const unsigned char *, unsigned, unsigned *, unsigned *);

static void G9Wipe(VOID *p, UINTN n) {
  volatile UINT8 *b = (volatile UINT8 *)p;
  while (n--) *b++ = 0;
  MemoryFence();
}

static VOID G9BootJoin(UEFI_CSM_HOST_CTX *H) {
  UEFI_ISO_BACKING file;
  UINT8 profile[80] = {0};
  CHAR8 hex[65] = {0};
  static CHAR8 gen[2048], msg[256], rows[4096];
  static CONST CHAR8 digits[] = "0123456789abcdef";
  UINT32 row = 0, generation = 0;
  UINT64 deadline;
  INT32 result;
  BOOLEAN valid = FALSE;

  G9Private = TRUE;
  G9AutoDone = TRUE;
  if (!G9Ready) return;
  ZeroMem(&file, sizeof(file));
  if (!XferOpenBlk(&file, H->AuraXferBase, "g9join.buf")) goto done;
  if (file.SizeBytes == sizeof(profile) && file.XferWinSize >= sizeof(profile)) {
    valid = XferPreadRaw(&file, 0, sizeof(profile), profile);
    G9Wipe((VOID *)(UINTN)file.XferWin, sizeof(profile));
    WriteBackDataCacheRange((VOID *)(UINTN)file.XferWin, sizeof(profile));
  }
  MmioWrite32(file.XferBase + AURORA_XFER_REG_TAG, file.XferStreamTag);
  MmioWrite32(file.XferBase + AURORA_XFER_REG_CMD, AURORA_XFER_CMD_CLOSE);
  if (!valid || CompareMem(profile, "G9W1", 4) ||
      CompareMem(profile + 72, "G9W1-END", 8) ||
      !profile[4] || profile[4] > 32 || profile[5] || profile[6] || profile[7]) goto done;

  deadline = g9_time_us() + 13000000ULL;
  do {
    G9Service();
    if (!G9Ready || g9_time_us() >= deadline) goto done;
    result = g9_request(4, 0, 0, "", gen, msg, rows);
    if (!result) MicroSecondDelay(2000);
  } while (!result);
  if (result != 2 || !g9_boot_target(profile + 8, profile[4], &row, &generation))
    goto done;

  for (UINTN i = 0; i < 32; ++i) {
    hex[2*i] = digits[profile[40+i] >> 4];
    hex[2*i+1] = digits[profile[40+i] & 15];
  }
  G9Wipe(profile, sizeof(profile));
  result = g9_request(5, row, generation, hex, gen, msg, rows);
  G9Wipe(hex, sizeof(hex));
  deadline = g9_time_us() + 17000000ULL;
  while (!result && G9Ready && g9_time_us() < deadline) {
    MicroSecondDelay(2000);
    G9Service();
    if (G9Ready) result = g9_request(5, row, generation, "", gen, msg, rows);
  }
  if (G9Ready && !result) g9_request(7, 0, 0, "", gen, msg, rows);
  if (G9Ready) g9_tick();

done:
  G9Wipe(profile, sizeof(profile));
  G9Wipe(hex, sizeof(hex));
  G9Wipe(gen, sizeof(gen));
  G9Wipe(msg, sizeof(msg));
  G9Wipe(rows, sizeof(rows));
  DEBUG((DEBUG_ERROR, "[G9BOOT] link=%u before guest\r\n", G9Ready && g9_link() ? 1u : 0u));
}
