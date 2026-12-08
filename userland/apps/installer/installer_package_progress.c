#include "installer_package_progress.h"
#include <errno.h>
#include <libintl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define T(s) gettext(s)

int installer_package_progress_parse(struct installer_package_progress *state, const char *line)
{
    static const char prefix[] = "@reliefos-package ";
    if (!state || !line || strncmp(line, prefix, sizeof(prefix) - 1)) return 0;
    const char *p = line + sizeof(prefix) - 1;
    unsigned numbers[4];
    for (unsigned i = 0; i < 4; ++i) {
        if (*p < '0' || *p > '9') return 0;
        char *end;
        errno = 0;
        unsigned long value = strtoul(p, &end, 10);
        if (errno || value > 1000000 || *end != (i == 3 ? '\t' : ' ')) return 0;
        numbers[i] = (unsigned)value;
        p = end + 1;
    }
    struct installer_package_progress next = {
        .phase = numbers[0], .total = numbers[1], .completed = numbers[2], .percent = numbers[3],
    };
    size_t length = strlen(p);
    if (next.phase > INSTALLER_PACKAGES_HOOKS || next.completed > next.total ||
        next.percent > 100 || !length || length >= sizeof(next.name)) return 0;
    for (const unsigned char *n = (const unsigned char *)p; *n; ++n)
        if (*n < 33 || *n > 126) return 0;
    if (strcmp(p, "-")) memcpy(next.name, p, length + 1);
    *state = next;
    return 1;
}

unsigned installer_package_progress_value(const struct installer_package_progress *state)
{
    if (state->phase <= INSTALLER_PACKAGES_VERIFY)
        return 32 + 22 * state->percent / 100;
    if (!state->total) return 55;
    uint64_t done = (uint64_t)state->completed * 100;
    if (state->completed < state->total && state->percent < 100) done += state->percent;
    return 55 + (unsigned)(27 * done / ((uint64_t)state->total * 100));
}

void installer_package_progress_format(const struct installer_package_progress *state,
                                       struct installer_package_labels *labels)
{
    memset(labels, 0, sizeof(*labels));
    if (!state->total)
        snprintf(labels->pending, sizeof(labels->pending), "%s", T("Waiting for package list"));
    else
        snprintf(labels->pending, sizeof(labels->pending), T("Pending packages: %u"),
                 state->total - state->completed);
    snprintf(labels->completed, sizeof(labels->completed), T("Installed packages: %u"), state->completed);
    if (state->phase == INSTALLER_PACKAGES_VERIFY)
        snprintf(labels->current, sizeof(labels->current), "%s", T("Verifying installation packages"));
    else if (state->phase == INSTALLER_PACKAGES_HOOKS)
        snprintf(labels->current, sizeof(labels->current), "%s", T("Package installation complete"));
    else if (*state->name)
        snprintf(labels->current, sizeof(labels->current), T("Installing: %s (%u%%)"),
                 state->name, state->percent);
    else
        snprintf(labels->current, sizeof(labels->current), "%s", T("Waiting for package transaction"));
}
