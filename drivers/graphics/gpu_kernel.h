/* Kernel interface for GlassXP G9R1 bounded whitelist GPU backend.
 *
 * Caller invokes GxpGpu synchronously at PASSIVE_LEVEL under a kernel mutex
 * for METHOD_BUFFERED GXP_IOCTL_GPU requests, enforcing a single GPU owner
 * file per active session, and calls GxpGpuClose on owner cleanup.
 */
#ifndef GLASSXP_GPU_KERNEL_H
#define GLASSXP_GPU_KERNEL_H

NTSTATUS GxpGpu(PVOID buffer, ULONG input, ULONG output, PULONG written);
VOID GxpGpuClose(VOID);

#endif /* GLASSXP_GPU_KERNEL_H */
