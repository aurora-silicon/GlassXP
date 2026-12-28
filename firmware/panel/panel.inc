/* SPDX-License-Identifier: MIT
 * Private AuroraCsm overlay. Use the same native address space and boot
 * admission checks as the J516c graphics engine. Never expose MMIO to x86.
 */
static BOOLEAN G9PanelReady;
static EFI_MEMORY_DESCRIPTOR *G9PanelMap;
static UINTN G9PanelStride, G9PanelBytes;
extern int g9_panel_start (UINT64, unsigned);
extern int g9_panel_service (int);
extern void g9_panel_step (int);
extern unsigned g9_panel_rate (void);

void g9_panel_log (const char *tag, UINT64 a, UINT64 b, UINT64 c) {
  DEBUG ((DEBUG_ERROR, "[G9PANEL] %a %ld %ld %ld\r\n", tag, a, b, c));
}

int g9_panel_overlap (void *unused, UINT64 pa, UINT64 n) {
  (void)unused;
  if (!G9PanelMap || !n || pa < (1ULL << 40) || pa >= (1ULL << 42) || n > (1ULL << 42)-pa)
    return 1;
  for (UINTN i=0; i<G9PanelBytes; i+=G9PanelStride) {
    EFI_MEMORY_DESCRIPTOR *d=(EFI_MEMORY_DESCRIPTOR *)((UINT8 *)G9PanelMap+i);
    if (d->Type!=EfiReservedMemoryType && d->Type!=EfiMemoryMappedIO &&
        pa < d->PhysicalStart + (d->NumberOfPages << EFI_PAGE_SHIFT) && d->PhysicalStart < pa+n)
      return 1;
  }
  return 0;
}

static VOID G9PanelStart (UEFI_CSM_HOST_CTX *H) {
  UINTN key = 0;
  UINT32 version = 0;
  UINT64 chip = 0, board = 0;
  if (!G9GpuAdmitted || H->NumVcpus!=1 || !H->RamDiskHdd || H->UsbHddBlk ||
      !H->Gop || !H->FbBase || H->GopW!=3456 || H->GopH!=2234 || H->FbStride!=3456 ||
      H->FbIsRgb || H->FbIs30Bit || H->Gop->Mode->FrameBufferSize < 13824ULL * 2234 ||
      !G9GpuProp ("/chosen", "chip-id", &chip, 4) || chip!=0x6031 ||
      !G9GpuProp ("/chosen", "board-id", &board, 4) || board!=0x46 ||
      !dt_get ("/arm-io/dcp") || !dt_get ("/arm-io/dart-dcp") || !dt_get ("/arm-io/dart-disp0")) {
    g9_panel_log ("profile-refused", H->GopW, H->GopH, H->FbStride);
    return;
  }
  if (gBS->GetMemoryMap (&G9PanelBytes,NULL,&key,&G9PanelStride,&version)!=EFI_BUFFER_TOO_SMALL ||
      G9PanelStride<sizeof (EFI_MEMORY_DESCRIPTOR) || G9PanelBytes>0x400000) return;
  G9PanelBytes+=8*G9PanelStride;
  G9PanelMap=AllocatePool (G9PanelBytes);
  if (!G9PanelMap) return;
  if (!EFI_ERROR (gBS->GetMemoryMap (&G9PanelBytes,G9PanelMap,&key,&G9PanelStride,&version)) &&
      G9PanelStride>=sizeof (EFI_MEMORY_DESCRIPTOR) && !(G9PanelBytes%G9PanelStride))
    G9PanelReady=(g9_panel_start ((UINTN)H->FbBase, H->FbStride)==0);
  FreePool (G9PanelMap);
  G9PanelMap=NULL;
  g9_panel_log ("active", G9PanelReady, g9_panel_rate (), 0);
}
