/* SPDX-License-Identifier: MIT
 * Keep each translation until physical release, even across a change of
 * modifier or a reorder of the six HID slots. Only queue work from MTP.
 */
static int G9Steps;
extern unsigned g9_panel_rate (void);
VOID G9PanelKeys (UINT8 *Out, CONST UINT8 *Raw, BOOLEAN Fn) {
  STATIC UINT8 Held[6], Sent[6];
  for (UINTN i=0; i<6; ++i) {
    UINT8 code = Raw[i];
    Out[i] = code;
    if (!code) continue;
    UINTN j;
    for (j=0; j<6 && Held[j]!=code; ++j) {}
    if (j<6) {
      Out[i] = Sent[j];
      continue;
    }
    for (j=0; j<i && Raw[j]!=code; ++j) {}
    if (j<i) {
      Out[i] = Out[j];
      continue;
    }
    if (!Fn) continue;
    switch (code) {
    case 0x3a: case 0x3b:
      if (g9_panel_rate ()) {
        if (code==0x3a && G9Steps>-20) --G9Steps;
        if (code==0x3b && G9Steps<20) ++G9Steps;
        Out[i]=0;
      }
      break;
    case 0x2a: Out[i]=0x4c; break; // Backspace -> Delete
    case 0x50: Out[i]=0x4a; break; // Left -> Home
    case 0x4f: Out[i]=0x4d; break; // Right -> End
    case 0x52: Out[i]=0x4b; break; // Up -> Page Up
    case 0x51: Out[i]=0x4e; break; // Down -> Page Down
    }
  }
  CopyMem (Held,Raw,6);
  CopyMem (Sent,Out,6);
}
