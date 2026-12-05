#include "installer_package_progress.h"
#include <errno.h>
#include <libintl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define T(s) gettext(s)

static int field(const char **input, char *output, size_t capacity, int last)
{
    const char *end = last ? *input + strlen(*input) : strchr(*input, '\t');
    if (!end || end == *input || (size_t)(end - *input) >= capacity) return 0;
    for (const char *p = *input; p < end; ++p)
        if ((unsigned char)*p < 32 || (unsigned char)*p > 126) return 0;
    size_t count = (size_t)(end - *input);
    memcpy(output, *input, count);
    output[count] = 0;
    if (!strcmp(output, "-")) output[0] = 0;
    *input = end + !last;
    return 1;
}

int installer_package_progress_parse(struct installer_package_progress *state, const char *line)
{
    static const char prefix[] = "@reliefos-package ";
    if (!state || !line || strncmp(line, prefix, sizeof(prefix) - 1)) return 0;
    const char *p = line + sizeof(prefix) - 1;
    unsigned numbers[7];
    for (unsigned i = 0; i < 7; ++i) {
        if (*p < '0' || *p > '9') return 0;
        char *end;
        errno = 0;
        unsigned long value = strtoul(p, &end, 10);
        if (errno || value > 1000000 || *end != (i == 6 ? '\t' : ' ')) return 0;
        numbers[i] = (unsigned)value;
        p = end + 1;
    }
    struct installer_package_progress next = {
        .phase = numbers[0], .total = numbers[1], .completed = numbers[2],
        .download_total = numbers[3], .downloaded = numbers[4],
        .percent = numbers[5], .download_percent = numbers[6],
    };
    if (next.phase > INSTALLER_PACKAGES_HOOKS || next.completed > next.total ||
        next.downloaded > next.download_total || next.percent > 100 || next.download_percent > 100 ||
        !field(&p, next.name, sizeof(next.name), 0) ||
        !field(&p, next.transfer, sizeof(next.transfer), 0) ||
        !field(&p, next.total_transfer, sizeof(next.total_transfer), 1)) return 0;
    for (const char *n = next.name; *n; ++n)
        if (*n == ' ') return 0;
    *state = next;
    return 1;
}

unsigned installer_package_progress_value(const struct installer_package_progress *state)
{
    if (state->phase < INSTALLER_PACKAGES_VERIFY)
        return 32 + 22 * state->download_percent / 100;
    if (state->phase == INSTALLER_PACKAGES_VERIFY) return 54;
    if (!state->total) return 55;
    uint64_t done = (uint64_t)state->completed * 100;
    if (state->completed < state->total && state->percent < 100) done += state->percent;
    return 55 + (unsigned)(27 * done / ((uint64_t)state->total * 100));
}

void installer_package_progress_format(const struct installer_package_progress *state,
                                       struct installer_package_labels *labels)
{
    memset(labels, 0, sizeof(*labels));
    int downloading = state->phase == INSTALLER_PACKAGES_DOWNLOAD || state->phase == INSTALLER_PACKAGES_VERIFY;
    if (downloading && !state->download_total)
        snprintf(labels->pending, sizeof(labels->pending), "%s", T("Waiting for download list"));
    else if (!state->total)
        snprintf(labels->pending, sizeof(labels->pending), "%s", T("Waiting for package list"));
    else
        snprintf(labels->pending, sizeof(labels->pending), downloading ? T("Pending downloads: %u") : T("Pending packages: %u"),
                 downloading ? state->download_total - state->downloaded : state->total - state->completed);
    snprintf(labels->completed, sizeof(labels->completed), downloading ? T("Downloaded packages: %u") : T("Installed packages: %u"),
             downloading ? state->downloaded : state->completed);
    if (state->phase == INSTALLER_PACKAGES_VERIFY)
        snprintf(labels->current, sizeof(labels->current), "%s", T("Verifying downloaded packages"));
    else if (state->phase == INSTALLER_PACKAGES_HOOKS)
        snprintf(labels->current, sizeof(labels->current), "%s", T("Package installation complete"));
    else if (*state->name)
        snprintf(labels->current, sizeof(labels->current), downloading ? T("Downloading: %s (%u%%)") : T("Installing: %s (%u%%)"),
                 state->name, state->percent);
    else
        snprintf(labels->current, sizeof(labels->current), "%s", T("Waiting for package transaction"));
    if (downloading && *state->transfer)
        snprintf(labels->transfer, sizeof(labels->transfer), T("Current download: %s"), state->transfer);
    if (downloading && *state->total_transfer)
        snprintf(labels->total_transfer, sizeof(labels->total_transfer), T("Total download: %s"), state->total_transfer);
}
