/*
 * Kernel Wi-Fi backend interface invoked by the central GlassXP bridge driver.
 * Both functions execute synchronously under the bridge's PASSIVE_LEVEL mutex
 * for the single active Wi-Fi owner handle.
 */
#ifndef GLASSXP_WIFI_KERNEL_H
#define GLASSXP_WIFI_KERNEL_H

NTSTATUS GxpWifi(PVOID buffer, ULONG input, ULONG output, PULONG written);
VOID GxpWifiClose(VOID);

#endif /* GLASSXP_WIFI_KERNEL_H */
