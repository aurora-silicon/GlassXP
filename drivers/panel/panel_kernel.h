/*
 * Kernel DCP panel backend interface invoked by the central GlassXP bridge.
 * All entry points execute synchronously at PASSIVE_LEVEL under the bridge's
 * central mutex; GxpPanelStep additionally enforces a single exclusive owner.
 */
#ifndef GLASSXP_PANEL_KERNEL_H
#define GLASSXP_PANEL_KERNEL_H

NTSTATUS GxpPanelStatus(PVOID buffer, ULONG output, PULONG written);
NTSTATUS GxpPanelStep(PVOID buffer, ULONG input, ULONG output, PULONG written);
VOID GxpPanelClose(VOID);

#endif /* GLASSXP_PANEL_KERNEL_H */
