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
            printf("%u %u %u %u %u %s\n", state.phase,
                   installer_package_progress_value(&state), state.completed, state.total,
                   state.percent, state.name);
        }
        return 0;
    }
    assert(argc == 1);
    assert(installer_package_progress_parse(&state,
        "@reliefos-package 1 3 0 60\t-"));
    assert(installer_package_progress_value(&state) == 45);
    installer_package_progress_format(&state, &labels);
    assert(!strcmp(labels.pending, "Pending packages: 3"));
    assert(!strcmp(labels.completed, "Installed packages: 0"));
    assert(!strcmp(labels.current, "Verifying installation packages"));
    saved = state;
    const char *invalid[] = {
        "diagnostic only", "@reliefos-package 4 3 0 60\t-",
        "@reliefos-package 2 3 4 0\talpha",
        "@reliefos-package 2 3 0 101\talpha",
        "@reliefos-package 2 4294967297 0 0\talpha",
        "@reliefos-package 2 3 0 0\t",
        "@reliefos-package 2 3 0 0\talpha bad",
        "@reliefos-package 2 3 0 0\talpha\ttrailing",
    };
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        assert(!installer_package_progress_parse(&state, invalid[i]));
        assert(!memcmp(&state, &saved, sizeof(state)));
    }
    assert(installer_package_progress_parse(&state,
        "@reliefos-package 2 3 1 50\tbeta"));
    assert(installer_package_progress_value(&state) == 68);
    installer_package_progress_format(&state, &labels);
    assert(!strcmp(labels.pending, "Pending packages: 2"));
    assert(!strcmp(labels.completed, "Installed packages: 1"));
    assert(!strcmp(labels.current, "Installing: beta (50%)"));
    assert(installer_package_progress_parse(&state,
        "@reliefos-package 2 3 2 100\tbeta"));
    assert(installer_package_progress_value(&state) == 73); /* Do not count beta twice. */
    assert(installer_package_progress_parse(&state,
        "@reliefos-package 3 3 3 100\t-"));
    assert(installer_package_progress_value(&state) == 82);
    installer_package_progress_format(&state, &labels);
    assert(!strcmp(labels.current, "Package files extracted"));
    puts("PASS package progress: verification, counters, fractions and malformed records");
    return 0;
}
