/*
 * Ring-3 user-mode client interface for the GlassXP GXP_IOCTL_WIFI bridge.
 * Never performs ring-3 port I/O or physical memory access.
 */
#ifndef GLASSXP_WIFI_BRIDGE_H
#define GLASSXP_WIFI_BRIDGE_H

#define BRIDGE_POLL_PENDING      0
#define BRIDGE_POLL_LIST         2
#define BRIDGE_POLL_STATUS       3
#define BRIDGE_POLL_ERR_IO      -1
#define BRIDGE_POLL_ERR_TIMEOUT -2

enum bridge_error_code {
    BRIDGE_ERR_NONE = 0,
    BRIDGE_ERR_NO_DRIVER,
    BRIDGE_ERR_IN_USE,
    BRIDGE_ERR_ACCESS_DENIED,
    BRIDGE_ERR_UNAVAILABLE,
    BRIDGE_ERR_IO
};

int bridge_open(void);
int bridge_send(int op, int x, int y, const char *text);
int bridge_poll(char *generation, char *status, char *networks);
void bridge_close(void);
int bridge_last_error(void);
const char *bridge_error_message(int err);

#endif /* GLASSXP_WIFI_BRIDGE_H */
