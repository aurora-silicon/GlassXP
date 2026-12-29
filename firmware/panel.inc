// SPDX-License-Identifier: MIT
// DXP1. Only a single admitted BSP on J516c can reach this interface.
// An I/O request queues a step. The normal DCP service loop owns swaps.
STATIC UINT32 GxpPanelNits, GxpPanelFault;
STATIC int GxpPanelPending;

STATIC VOID GxpPanelReport (CONST CHAR8 *Tag, UINT64 A, UINT64 B, UINT64 C) {
  if (AsciiStrCmp (Tag, "restore-level") == 0 && A >= 20 && A <= 2000 && B) {
    GxpPanelNits = (UINT32)A;
  } else if (AsciiStrCmp (Tag, "brightness") == 0) {
    // The sibling logs a request even on feedback timeout. Require a new
    // DCP report matching the target before acknowledging a change.
    if (A >= 20 && A <= 2000 && (C == A * 1000 || B == A)) {
      GxpPanelNits = (UINT32)A;
      GxpPanelFault = 0;
    } else {
      GxpPanelNits = 0;
      GxpPanelFault = 2;
    }
  }
}

unsigned GxpPanelRead (unsigned Port) {
  unsigned Rate = G9PanelReady ? g9_panel_rate () : 0;
  if (!Rate) return 0xffffffffu;
  switch (Port) {
    case 0x50d0: return 0x31505844u;
    case 0x50d4: return Rate;
    case 0x50d8: return GxpPanelNits;
    case 0x50dc: return (GxpPanelPending || G9Steps) ? 1u : GxpPanelFault;
    default: return 0xffffffffu;
  }
}

VOID GxpPanelWrite (unsigned Value) {
  if ((Value == 1 || Value == 2) && GxpPanelNits && GxpPanelRead (0x50dc) == 0)
    GxpPanelPending = Value == 1 ? 1 : -1;
}

STATIC VOID GxpPanelPoll (VOID) {
  if (GxpPanelPending)
    GxpPanelPending = g9_panel_service (GxpPanelPending);
  else
    G9Steps = g9_panel_service (G9Steps);
}
