#ifndef RELIEFOS_INSTALLER_PACKAGE_PROGRESS_H
#define RELIEFOS_INSTALLER_PACKAGE_PROGRESS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum installer_package_phase {
    INSTALLER_PACKAGES_WAITING,
    INSTALLER_PACKAGES_DOWNLOAD,
    INSTALLER_PACKAGES_VERIFY,
    INSTALLER_PACKAGES_INSTALL,
    INSTALLER_PACKAGES_HOOKS,
};

struct installer_package_progress {
    unsigned phase, total, completed, download_total, downloaded;
    unsigned percent, download_percent;
    char name[256], transfer[128], total_transfer[128];
};

struct installer_package_labels {
    char pending[128], completed[128], current[384];
    char transfer[192], total_transfer[192];
};

/* Parse one complete helper record. Reject malformed records without changing
 * the last usable snapshot; no package output is ever interpreted as a command. */
int installer_package_progress_parse(struct installer_package_progress *, const char *);
unsigned installer_package_progress_value(const struct installer_package_progress *);
void installer_package_progress_format(const struct installer_package_progress *, struct installer_package_labels *);

#ifdef __cplusplus
}
#endif
#endif
