#ifndef RELIEFOS_INSTALLER_SETUP_H
#define RELIEFOS_INSTALLER_SETUP_H
#include <reliefos/auth_user.h>
#include <stdbool.h>
#include <stdint.h>

enum installer_desktop {
    INSTALLER_DESKTOP_ICEWM = 0,
    INSTALLER_DESKTOP_XFCE,
    INSTALLER_DESKTOP_CONSOLE,
};

struct installer_setup {
    char username[RELIEFOS_AUTH_USERNAME_LEN];
    char password[RELIEFOS_AUTH_PASSWORD_LEN];
    char password_confirm[RELIEFOS_AUTH_PASSWORD_LEN];
    char root_password[RELIEFOS_AUTH_PASSWORD_LEN];
    char root_password_confirm[RELIEFOS_AUTH_PASSWORD_LEN];
    uint8_t desktop;
    uint8_t skip_bios;
    uint8_t skip_uefi;
    uint8_t format_esp;
    bool swap_enabled;
    uint8_t install_xj380layer;
    uint64_t swap_size_mib;
    bool geo_mirror;
    char timezone[64];
};

#ifdef __cplusplus
extern "C" {
#endif
int installer_setup_valid(const struct installer_setup *setup);
int installer_setup_write(const struct installer_setup *setup, const char *target);
#ifdef __cplusplus
}
#endif
#endif
