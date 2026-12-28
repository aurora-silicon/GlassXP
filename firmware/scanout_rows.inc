// SPDX-License-Identifier: MIT
// Called only for upscaling with a valid full shadow and scaling table.
// No per-frame allocation. The next guest instruction cannot run until
// the last worker has released its input pointers or parked.
STATIC BOOLEAN GxpPresentRows (UEFI_CSM_HOST_CTX *H, CONST UINT32 *Pixels,
    UINT32 W, UINT32 Rows, UINT32 Pitch, UINT32 DstH, UINT32 OffX, UINT32 OffY) {
  UINT64 Start = UefiNowNs (H);
  UINT32 N = 0;
  if (GxpDisplay && !H->PowerDelay && Rows >= 240 &&
      ((Pixels == (CONST UINT32 *)GxpDisplay->Vram &&
        (UINT64)Pitch * Rows <= CSM_GPA_LFB_SIZE / 4u) ||
       (Pixels == GxpDisplay->Vga.RenderBuf &&
        (UINT64)Pitch * Rows <= GxpDisplay->Vga.RenderCapPixels))) {
    N = GxpStarted;
  }
  for (UINT32 V = 0; V <= N; ++V) {
    GXP_SLICE *S = &GxpSlices[V];
    S->Pixels = Pixels;
    S->Shadow = H->LastFrame;
    S->Pitch = Pitch;
    S->W = W;
    S->Top = V * Rows / (N + 1);
    S->Bottom = (V + 1) * Rows / (N + 1);
    if (V) __atomic_store_n (&S->Command, GXP_DIFF, __ATOMIC_RELEASE);
  }
  if (N) __asm__ volatile ("dsb ish\n\tsev" : : : "memory");
  GxpDiff (&GxpSlices[0]);
  for (UINT32 V = 1; V <= N; ++V) {
    while (__atomic_load_n (&GxpSlices[V].Command, __ATOMIC_ACQUIRE) != GXP_IDLE) {
      if (UefiNowNs (H) - Start > 50000000ULL) {
        DEBUG ((DEBUG_ERROR, "[GXPSCAN] timeout, using serial scanout\r\n"));
        GxpPark (H);
        GxpSlices[0].Bottom = Rows;
        GxpDiff (&GxpSlices[0]);
        N = 0;
        break;
      }
      __asm__ volatile ("yield");
    }
  }

  BOOLEAN Changed = FALSE;
  for (UINT32 Y = 0; Y < Rows; ++Y) {
    UINT32 L = GxpSpans[Y].First, R = GxpSpans[Y].Limit;
    // Rotate a full reference row across the frame. Prove the skipped
    // prefix and suffix even when a worker says the whole row is clean.
    BOOLEAN Check = ((Y + GxpScans) & 63u) == 0;
    if (Check) {
      CONST UINT32 *A = Pixels + (UINTN)Y * Pitch;
      CONST UINT32 *B = H->LastFrame + (UINTN)Y * W;
      UINT32 First = 0, Limit = W;
      while (First < W && A[First] == B[First]) ++First;
      while (Limit > First && A[Limit - 1] == B[Limit - 1]) --Limit;
      GxpCheckedRows++;
      if (First != L || Limit != R) {
        GxpBadRows++;
        L = First;
        R = Limit;
      }
    }
    if (L == R) continue;
    UINT32 X0 = L ? H->ScaleXEnd[L - 1] : 0;
    UINT32 Width = H->ScaleXEnd[R - 1] - X0;
    UINT32 Y0 = Y * DstH / Rows, Y1 = (Y + 1) * DstH / Rows;
    CONST UINT32 *Src = Pixels + (UINTN)Y * Pitch + L;
    UINT32 *Prev = H->LastFrame + (UINTN)Y * W + L;
    CopyMem (Prev, Src, (R - L) * sizeof (*Prev));
    if (H->FbIs30Bit && H->ScaleXEnd[W - 1] == 2u * W) {
      PackRow30BitScale2Neon (Src, H->RowScratch, R - L);
    } else {
      if (H->FbIs30Bit) PackRow30BitScale1Neon (Src, H->SrcPackScratch, R - L);
      UINT32 X = 0;
      for (UINT32 I = L; I < R; ++I) {
        UINT32 P = H->FbIs30Bit ? H->SrcPackScratch[I - L] : PackPixel (H, Src[I - L]);
        UINT32 End = H->ScaleXEnd[I] - X0;
        while (X < End) H->RowScratch[X++] = P;
      }
    }
    if (Check) {
      UINT32 DstW = H->ScaleXEnd[W - 1];
      for (UINT32 X = 0; X < Width; ++X) {
        UINT32 I = ((X0 + X + 1) * W - 1) / DstW;
        UINT32 Ref = PackPixel (H, Pixels[(UINTN)Y * Pitch + I]);
        if (H->RowScratch[X] != Ref) {
          GxpBadRows++;
          H->RowScratch[X] = Ref;
        }
      }
    }
    for (UINT32 J = Y0; J < Y1; ++J) {
      UINT32 *D = H->FbBase + (UINTN)(OffY + J) * H->FbStride + OffX + X0;
      CopyMem (D, H->RowScratch, (UINTN)Width * sizeof (*D));
    }
    Changed = TRUE;
    GxpRowPixels += (UINT64)(Y1 - Y0) * H->ScaleXEnd[W - 1];
    GxpSpanPixels += (UINT64)(Y1 - Y0) * Width;
  }
  GxpScans++;
  GxpScanNs += UefiNowNs (H) - Start;
  return Changed;
}
