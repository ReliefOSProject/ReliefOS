#include "../../userland/apps/installer/installer_package_progress.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    struct installer_package_progress state = {0}, saved;
    struct installer_package_labels labels;
    if (argc == 2 && !strcmp(argv[1], "--records")) {
        char line[2048];
        while (fgets(line, sizeof(line), stdin)) {
            line[strcspn(line, "\n")] = 0;
            if (!installer_package_progress_parse(&state, line)) continue;
            printf("%u %u %u %u %u %u %u %s\n", state.phase,
                   installer_package_progress_value(&state), state.completed, state.total,
                   state.downloaded, state.download_total, state.percent, state.name);
        }
        return 0;
    }
    assert(argc == 1);
    assert(installer_package_progress_parse(&state,
        "@reliefos-package 1 3 0 2 1 25 60\talpha\t2.0 MiB 1.0 MiB/s 00:02\t6.0 MiB 2.0 MiB/s 00:02"));
    assert(installer_package_progress_value(&state) == 45);
    installer_package_progress_format(&state, &labels);
    assert(!strcmp(labels.pending, "Pending downloads: 1"));
    assert(!strcmp(labels.completed, "Downloaded packages: 1"));
    assert(strstr(labels.current, "alpha (25%)"));
    assert(strstr(labels.transfer, "1.0 MiB/s"));
    saved = state;
    const char *invalid[] = {
        "diagnostic only", "@reliefos-package 1 3 0 2 3 0 60\talpha\t-\t-",
        "@reliefos-package 3 3 4 2 2 0 100\talpha\t-\t-",
        "@reliefos-package 3 3 0 2 2 101 100\talpha\t-\t-",
        "@reliefos-package 3 4294967297 0 0 0 0 0\talpha\t-\t-",
        "@reliefos-package 3 3 0 0 0 0 0\talpha\t-",
        "@reliefos-package 3 3 0 0 0 0 0\talpha bad\t-\t-",
        "@reliefos-package 3 3 0 0 0 0 0\talpha\t-\t-\ttrailing",
    };
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        assert(!installer_package_progress_parse(&state, invalid[i]));
        assert(!memcmp(&state, &saved, sizeof(state)));
    }
    assert(installer_package_progress_parse(&state,
        "@reliefos-package 3 3 1 2 2 50 100\tbeta\t-\t-"));
    assert(installer_package_progress_value(&state) == 68);
    installer_package_progress_format(&state, &labels);
    assert(!strcmp(labels.pending, "Pending packages: 2"));
    assert(!strcmp(labels.completed, "Installed packages: 1"));
    assert(!strcmp(labels.current, "Installing: beta (50%)"));
    assert(!*labels.transfer && !*labels.total_transfer);
    assert(installer_package_progress_parse(&state,
        "@reliefos-package 3 3 2 2 2 100 100\tbeta\t-\t-"));
    assert(installer_package_progress_value(&state) == 73); /* Do not count beta twice. */
    assert(installer_package_progress_parse(&state,
        "@reliefos-package 4 3 3 2 2 100 100\t-\t-\t-"));
    assert(installer_package_progress_value(&state) == 82);
    puts("PASS package progress: counters, fractions, download details and malformed records");
    return 0;
}
