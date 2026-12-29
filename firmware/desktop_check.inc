// SPDX-License-Identifier: MIT
// Volatile lab only. The NT installer may leave COM1 unbound.
// Accept one fixed status per phase at the start of a written sector.
// No filename, disk data, guest pointer or guest string leaves the machine.
#ifndef GXP_PICKER_CHECK
// The benchmark clears the color target once per frame. Sample on the
// single firmware CPU, without serial writes inside the timed interval.
STATIC BOOLEAN GxpMeasuring;
STATIC UINT32 GxpFrameCount;
STATIC UINT64 GxpFrames[30];
STATIC UINT64 GxpReadStart[30], GxpReadEnd[30];

// First accepted read and last color word consumed. No pixel data is logged.
VOID GxpFrameRead (UINT32 Last) {
  if (!GxpMeasuring || !GxpFrameCount || GxpFrameCount > ARRAY_SIZE (GxpFrames)) return;
  UINT64 *Stamp = (Last ? GxpReadEnd : GxpReadStart) + GxpFrameCount - 1;
  if (!*Stamp) *Stamp = GetTimeInNanoSecond (GetPerformanceCounter ());
}

VOID GxpRecordFrame (VOID) {
  if (!GxpMeasuring) return;
  if (GxpFrameCount < ARRAY_SIZE (GxpFrames)) {
    GxpFrames[GxpFrameCount++] = GetTimeInNanoSecond (GetPerformanceCounter ());
  } else {
    GxpFrameCount = ARRAY_SIZE (GxpFrames) + 1;
    GxpMeasuring = FALSE;
  }
}
#endif

STATIC VOID GxpDesktopCheck (CONST VOID *Buffer, UINT32 Length) {
  STATIC CONST CHAR8 *CONST Names[] = {
#ifdef GXP_PICKER_CHECK
    "wifistart", "picker", "wifistop", "lease", "wifiend"
#else
    "begin", "bus", "pnp", "display", "network", "probe", "start", "smc",
    "input", "panel", "level", "gpu", "gl", "dd", "draw", "stop", "abort",
    "end", "repeat", "stock", "glframe", "ddframe", "d3dframe",
    "observer", "session1", "session2", "session3", "session4", "shell",
    "tray", "mode", "d8frame", "d9frame", "game", "resolution",
    "bench", "fpsbegin", "fpsend", "fpshi", "fpsmid", "fpslo", "touchready", "gestures",
    "motion", "secondary", "wheel", "tab",
    "qpchi", "qpcmid", "qpclo", "tickhi", "tickmid", "ticklo"
#endif
  };
  STATIC_ASSERT (ARRAY_SIZE (Names) <= 64, "desktop status mask overflow");
  STATIC UINT64 Reported;
  CONST UINT8 *Data = (CONST UINT8 *)Buffer;
  for (; Length >= 512; Length -= 512, Data += 512) {
    if (Data[0] != 'G' || CompareMem (Data, "GXPN5V1 ", 8)) continue;
    for (UINTN I=0; I<ARRAY_SIZE (Names); ++I) {
      if (Reported & (1ULL << I)) continue;
      UINTN N = AsciiStrLen (Names[I]);
      if (CompareMem (Data+8, Names[I], N) || Data[8+N] != '=') continue;
      CONST UINT8 *P = Data+9+N;
      if (*P < '0' || *P > '9') continue;
      UINT32 Code = *P++ - '0';
      if (*P >= '0' && *P <= '9') Code = Code * 10 + (*P++ - '0');
      if (P[0] != '\r' || P[1] != '\n') continue;
      Reported |= 1ULL << I;
#ifndef GXP_PICKER_CHECK
      // Check guest timing against an independent firmware interval.
      // Neither the timestamp nor its arithmetic comes from guest bytes.
      if (Code == 0 && (!AsciiStrCmp (Names[I], "fpsbegin") ||
                        !AsciiStrCmp (Names[I], "fpsend"))) {
        UINT64 Ns = GetTimeInNanoSecond (GetPerformanceCounter ());
        GxpMeasuring = !AsciiStrCmp (Names[I], "fpsbegin");
        DEBUG ((DEBUG_ERROR, "[GXPCLOCK] %a %Lu\r\n", Names[I], Ns));
        if (!GxpMeasuring && GxpFrameCount == ARRAY_SIZE (GxpFrames)) {
          for (UINT32 F = 0; F < GxpFrameCount; ++F) {
            DEBUG ((DEBUG_ERROR, "[GXPFRAME] %u %Lu\r\n", F, GxpFrames[F]));
            DEBUG ((DEBUG_ERROR, "[GXPREAD] %u %Lu %Lu\r\n", F, GxpReadStart[F], GxpReadEnd[F]));
          }
        }
      }
#endif
      DEBUG ((DEBUG_ERROR, "[GXPDESK] %a=%u\r\n", Names[I], Code));
    }
  }
}
