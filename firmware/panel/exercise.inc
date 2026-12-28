/* SPDX-License-Identifier: MIT
 * Pre-boot exercise only. Never inject these reports into the guest.
 */
static VOID G9PanelExercise (VOID) {
  AURORA_MTP_KB_STATE kb = {0};
  AURORA_MTP_INPUT_EVENTS ev = {0};
  UINT8 r[10]={1};
  UINT32 keys=0, chords=0, nav=0;
  CONST UINT8 from[]={0x2a,0x50,0x4f,0x52,0x51};
  CONST UINT8 to[]={0x4c,0x4a,0x4d,0x4b,0x4e};
  ev.LegacyInput=TRUE;
#define REPLAY(k,fn) do { r[3]=(k); r[9]=(fn)?2:0; \
  AuroraMtpDecodeKeyboardReport (&kb,r,sizeof r,TRUE,0,&ev); } while (0)
  for (UINT8 i=0; i<12; ++i) {
    REPLAY (0x3a+i,0);
    BOOLEAN ok=ev.HasKeyReport && kb.PrevKeys[0]==0x3a+i &&
      mHidToPs2Set1[kb.PrevKeys[0]]==(i<10?0x3b+i:0x57+i-10);
    REPLAY (0,0);
    if (ok && !kb.PrevKeys[0]) keys++;
  }
  for (UINT8 i=0; i<5; ++i) {
    REPLAY (from[i],1);
    REPLAY (from[i],0);
    if (kb.PrevKeys[0]==to[i]) nav++;
    REPLAY (0,0);
  }
  if (g9_panel_rate ()) {
    for (UINT8 i=0; i<2; ++i) {
      r[4]=4;
      REPLAY (0x3a+i,1);
      REPLAY (0x3a+i,1);
      REPLAY (0x3a+i,0);
      if (!kb.PrevKeys[0] && kb.PrevKeys[1]==4 && G9Steps==(i?1:-1)) chords++;
      G9Steps=0;
      r[4]=0;
      REPLAY (0,0);
    }
  }
#undef REPLAY
  g9_panel_log ("keys",keys,chords,nav);
}
