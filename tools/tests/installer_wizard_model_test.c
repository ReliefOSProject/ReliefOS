/* Exercise the offline installer route independently of the UI and storage. */
#include "../../userland/apps/installer/model.h"
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    const enum installer_page expected[] = {
        INSTALLER_PAGE_LANGUAGE, INSTALLER_PAGE_LICENSE, INSTALLER_PAGE_WELCOME,
        INSTALLER_PAGE_DISK, INSTALLER_PAGE_BOOTLOADERS, INSTALLER_PAGE_PARTITIONS,
        INSTALLER_PAGE_SYSTEM, INSTALLER_PAGE_ACCOUNTS, INSTALLER_PAGE_CONFIRM,
        INSTALLER_PAGE_PROGRESS, INSTALLER_PAGE_FINISH
    };
    int count = (int)(sizeof(expected) / sizeof(expected[0]));
    enum installer_page actual[INSTALLER_PAGE_COUNT];
    assert(installer_model_steps(actual, INSTALLER_PAGE_COUNT) == count);
    assert(installer_model_steps(NULL, 0) == count);
    assert(!memcmp(actual, expected, sizeof(expected)));
    for (int i = 0; i < count; ++i) {
        assert(installer_model_step_index(actual[i]) == i);
        assert(*installer_model_page_title(actual[i]));
        if (i + 1 < count && actual[i] != INSTALLER_PAGE_PROGRESS)
            assert(installer_model_next(actual[i]) == actual[i + 1]);
        if (i && actual[i] != INSTALLER_PAGE_PROGRESS && actual[i] != INSTALLER_PAGE_FINISH)
            assert(installer_model_prev(actual[i]) == actual[i - 1]);
        assert(!installer_model_can_visit(INSTALLER_PAGE_PROGRESS, actual[i], 0));
        assert(!installer_model_can_visit(INSTALLER_PAGE_FINISH, actual[i], 1));
    }
    assert(installer_model_action(INSTALLER_PAGE_CONFIRM, 0) == INSTALLER_ACTION_INSTALL);
    assert(installer_model_action(INSTALLER_PAGE_FINISH, 0) == INSTALLER_ACTION_RETRY);
    assert(installer_model_prev(INSTALLER_PAGE_FINISH) == INSTALLER_PAGE_DISK);
    assert(installer_model_can_visit(INSTALLER_PAGE_CONFIRM, INSTALLER_PAGE_DISK, 0));
    assert(!installer_model_can_visit(INSTALLER_PAGE_DISK, INSTALLER_PAGE_CONFIRM, 0));
    assert(!installer_model_can_go_back(INSTALLER_PAGE_LANGUAGE, 0));
    assert(!installer_model_can_cancel(INSTALLER_PAGE_PROGRESS, 0));
    assert(!installer_model_can_cancel(INSTALLER_PAGE_FINISH, 1));
    puts("PASS offline installer route and failed-attempt review");
    return 0;
}
