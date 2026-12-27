/* ncursesw frontend over the shared FLTK wizard model and disk operations. */
#include <errno.h>
#include <libintl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <reliefos/system.h>
#include "installer_tui.h"
#include "installer_partitions.h"
#include "installer_capacity.h"
#include "installer_swap.h"
#include "installer_timezone.h"
#include "install_ops.h"
#include "../locale_settings.h"

#define T(s) gettext(s)
extern const char installer_license_text[];
enum page_action {
    REFRESH = 10, AUTO_NOW, INIT_GPT, CREATE, RESIZE, RENAME, FORMAT, DELETE_PART,
    SET_ROLE, REBOOT, SHUTDOWN, DISCARD_PLAN, SELECT_TIMEZONE
};

static void error_message(int error, const char *detail)
{
    char message[1024];
    snprintf(message, sizeof(message), "%s\n%s (%d)", detail && *detail ? detail : T("Operation failed"),
        strerror(error < 0 ? -error : error), error);
    tui_message(T("Operation failed"), message);
}

static int ask_size(const char *title, uint32_t *size)
{
    char text[32];
    snprintf(text, sizeof(text), "%u", *size ? *size : 1024);
    while (tui_edit(title, T("Size in MiB"), text, sizeof(text))) {
        char *end;
        errno = 0;
        unsigned long value = strtoul(text, &end, 10);
        if (*text >= '0' && *text <= '9' && !errno && !*end && value && value <= UINT32_MAX) {
            *size = (uint32_t)value;
            return 1;
        }
        tui_message(T("Invalid size"), T("Enter a positive whole number of MiB."));
    }
    return 0;
}

static void partition_action(const struct installer_tty_context *context, int action)
{
    struct tui_job job = {0};
    if (action == REFRESH) { context->refresh_partitions(); return; }
    if (action == DISCARD_PLAN) {
        if (tui_confirm(T("Discard partition changes"),
            T("Discard the pending partition changes and read the current disk layout again?"), NULL)) {
            int automatic = *context->partition_auto;
            installer_partition_reset();
            *context->partition_auto = automatic;
        }
        return;
    }
    int needs_partition = action != AUTO_NOW && action != INIT_GPT && action != CREATE;
    if (needs_partition && (*context->selected_partition < 0 ||
        (uint32_t)*context->selected_partition >= *context->partition_count)) {
        tui_message(T("Configure partitions"), T("Select a partition first."));
        return;
    }
    if (action == AUTO_NOW) { job.kind = TUI_JOB_AUTO; }
    else if (action == INIT_GPT) { job.kind = TUI_JOB_INIT; }
    else if (action == DELETE_PART) { job.kind = TUI_JOB_DELETE; }
    else if (action == CREATE || action == FORMAT) {
        static const char *const filesystems[] = {"ext4", "ext3", "ext2", "FAT32", "exFAT", "raw"};
        static const unsigned values[] = {RELIEFOS_BLOCK_FILESYSTEM_EXT4, RELIEFOS_BLOCK_FILESYSTEM_EXT3, RELIEFOS_BLOCK_FILESYSTEM_EXT2,
            RELIEFOS_BLOCK_FILESYSTEM_FAT32, RELIEFOS_BLOCK_FILESYSTEM_EXFAT, RELIEFOS_BLOCK_FILESYSTEM_UNKNOWN};
        if (action == CREATE && !ask_size(T("Create partition"), &job.size)) return;
        int chosen = tui_pick(T("Filesystem"), filesystems, action == CREATE ? 6 : 5, 0);
        if (chosen < 0) return;
        job.filesystem = values[chosen];
        snprintf(job.name, sizeof(job.name), "%s", action == CREATE ? "ReliefOS Data" : "RELIEFOS_DATA");
        if (!tui_edit(action == CREATE ? T("Create partition") : T("Format partition"),
            action == CREATE ? T("Partition name") : T("Filesystem label"), job.name, sizeof(job.name))) return;
        job.kind = action == CREATE ? TUI_JOB_CREATE : TUI_JOB_FORMAT;
    } else if (action == RESIZE) {
        job.kind = TUI_JOB_RESIZE;
        if (!ask_size(T("Resize partition"), &job.size)) return;
    } else if (action == RENAME) {
        job.kind = TUI_JOB_RENAME;
        snprintf(job.name, sizeof(job.name), "%s", context->partitions[*context->selected_partition].name);
        if (!tui_edit(T("Rename partition"), T("Partition name"), job.name, sizeof(job.name))) return;
    } else if (action == SET_ROLE) {
        const char *roles[] = {T("System root"), "ESP", "BIOS Boot", T("Data partition")};
        const unsigned values[] = {RELIEFOS_BLOCK_GPT_LINUX, RELIEFOS_BLOCK_GPT_ESP,
            RELIEFOS_BLOCK_GPT_BIOS_BOOT, RELIEFOS_BLOCK_GPT_BASIC_DATA};
        int chosen = tui_pick(T("Partition role"), roles, 4, 0);
        if (chosen < 0) return;
        job.kind = TUI_JOB_ROLE;
        job.role = values[chosen];
    } else return;
    /* Partition editing changes only the parent-owned draft. Forking here
     * would lose the draft when the worker exits. Only installation writes it. */
    int result;
    switch (job.kind) {
    case TUI_JOB_AUTO: result = context->partition_auto_layout(); break;
    case TUI_JOB_INIT: result = context->partition_initialize(); break;
    case TUI_JOB_CREATE: result = context->partition_create(job.filesystem, job.size, job.name); break;
    case TUI_JOB_RESIZE: result = context->partition_resize(job.size); break;
    case TUI_JOB_RENAME: result = context->partition_rename(job.name); break;
    case TUI_JOB_FORMAT: result = context->partition_format(job.filesystem, job.name); break;
    case TUI_JOB_DELETE: result = context->partition_delete(); break;
    case TUI_JOB_ROLE: result = context->partition_set_type(job.role); break;
    default: result = -EINVAL; break;
    }
    context->refresh_partitions();
    if (result) error_message(result, T("Partition operation failed"));
}

/** @brief Assemble the visual partition workspace over the shared disk operations.
 * @param view Caller-owned ncurses page. @param context Borrowed installer state.
 * @param table Persistent read-only snapshot and keyboard viewport.
 * @param scheme Automatic/manual choice. @param chosen Actual partition-array selection.
 * @param format_esp Explicit destructive ESP-format preference.
 */
static void partition_page(struct tui_view *view, const struct installer_tty_context *context,
                           struct tui_partition_table *table, int *scheme, int *chosen, int *format_esp)
{
    tui_compact_radio(view, T("Automatic layout"), scheme, 0);
    tui_compact_radio(view, T("Manual partitioning"), scheme, 1);
    int result = tui_partition_table_update(table, context, !*scheme, chosen);
    tui_partitions(view, table);
    if (result) tui_text(view, !*scheme
        ? T("The automatic layout does not fit this disk. Select another disk or configure partitions manually.")
        : T("Cannot display this partition layout."));
    tui_text(view, T("Changes remain pending until you confirm the installation. Going back keeps your choices."));
    if (*scheme) {
        const char *labels[] = {T("Refresh"), T("Discard changes"), T("Initialize GPT"),
            T("Create"), T("Resize"), T("Rename"), T("Format"), T("Delete"), T("Partition role")};
        const int actions[] = {REFRESH, DISCARD_PLAN, INIT_GPT, CREATE, RESIZE, RENAME, FORMAT, DELETE_PART, SET_ROLE};
        for (unsigned i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i)
            tui_compact_button(view, labels[i], actions[i]);
        tui_text(view, T("Create uses the first suitable free range."));
    }
    if (*scheme) tui_check(view, T("Format selected ESP (erase all EFI boot files on it)"), format_esp);
}

static int review_page(struct tui_view *view, const struct installer_tty_context *context,
                       int *bios, int *uefi, const char *swap_size)
{
    char text[768];
    {
        context->format_disk_line(text, sizeof(text), &context->disks[*context->selected_disk]);
        tui_text(view, text);
        if (*context->partition_auto) {
            struct installer_partition_plan plan;
            if (!installer_partition_plan_default(&context->disks[*context->selected_disk],
                (*bios ? 1u : 0) | (*uefi ? 2u : 0), &plan)) {
                snprintf(text, sizeof(text), T("Erase disk: BIOS Boot %llu MiB, ESP %llu MiB, ext4 root %llu MiB"),
                    (unsigned long long)(plan.bios.sector_count * context->disks[*context->selected_disk].sector_size / (1024u * 1024u)),
                    (unsigned long long)(plan.esp.sector_count * context->disks[*context->selected_disk].sector_size / (1024u * 1024u)),
                    (unsigned long long)(plan.root.sector_count * context->disks[*context->selected_disk].sector_size / (1024u * 1024u)));
                tui_text(view, text);
            }
        } else {
            for (uint32_t i = 0; i < *context->partition_count; ++i) {
                const struct reliefos_block_partition *part = &context->partitions[i];
                if ((int32_t)part->index == *context->root_partition || (int32_t)part->index == *context->esp_partition) {
                    context->format_partition_line(text, sizeof(text), part);
                    tui_text(view, text);
                }
            }
            tui_text(view, T("The system partition will be formatted. Review every pending change below."));
            tui_text(view, context->setup->format_esp ? T("The selected ESP will also be formatted.")
                : T("Existing ESP files are preserved unless formatting is listed below."));
        }
        snprintf(text, sizeof(text), "%s: %s\nBIOS: %s   UEFI: %s\n%s: %s\n%s: %s",
            T("Username"), context->setup->username, *bios ? T("Yes") : T("No"), *uefi ? T("Yes") : T("No"),
            T("Desktop"), context->setup->desktop == INSTALLER_DESKTOP_CONSOLE ? T("Console only") :
                context->setup->desktop == INSTALLER_DESKTOP_XFCE ? T("XFCE (experimental)") : T("IceWM (default)"),
            T("Swap size in MiB"), context->setup->swap_enabled ? swap_size : T("Disabled"));
        tui_text(view, text);
        snprintf(text, sizeof(text), "%s: %s", T("Time zone"), context->setup->timezone);
        tui_text(view, text);
        snprintf(text, sizeof(text), "XJ380Layer: %s", context->setup->install_xj380layer ? T("Yes") : T("No"));
        tui_text(view, text);
        /* The plan supports 256 bounded operation lines. Keep its complete
         * description alive through rendering, and refuse incomplete review. */
        static char changes[128u * 1024u];
        int summary_result = installer_partition_changes(changes, sizeof(changes));
        if (summary_result < 0) {
            tui_text(view, T("The disk plan could not be read. Return to Disk layout and review the target."));
            return summary_result;
        }
        if (*changes) tui_document(view, changes);
        tui_text(view, T("Go back to edit any option. Nothing is written until you choose Install."));
        tui_input(view, T("Type INSTALL to confirm installation"), confirm_text, sizeof(confirm_text), 0);
    }
    if (!*bios && !*uefi) tui_text(view, T("No bootloader selected. A new installation will need a separately configured bootloader."));
    return 0;
}

int installer_tty_main(const struct installer_tty_context *context)
{
    if (!context || !context->setup || !context->selected_disk || !context->disk_count ||
        !context->partitions || !context->partition_count || !context->perform_install) return 1;
    if (tui_open() < 0) {
        fprintf(stderr, "installer: %s: %s\n", T("Cannot initialize the terminal or installer log"), strerror(errno));
        return 1;
    }
    struct tui_view view = {.previous_focus = -1};
    const struct installer_timezone *zones = NULL;
    const char *timezone_choices[INSTALLER_TIMEZONE_MAX];
    int timezone_count = 0, selected_timezone = 0;
    unsigned current = INSTALLER_PAGE_LANGUAGE;
    int language = language_selection();
    int bios = !context->setup->skip_bios, uefi = !context->setup->skip_uefi;
    int desktop = context->setup->desktop, swap = context->setup->swap_enabled;
    int xj380layer = context->setup->install_xj380layer;
    int scheme = !*context->partition_auto, chosen = *context->selected_partition;
    struct tui_partition_table partition_table = {0};
    int format_esp = context->setup->format_esp, previous_disk = -1;
    int disk_choice = *context->selected_disk;
    char boot_file[128] = "", swap_text[32];
    snprintf(swap_text, sizeof(swap_text), "%llu", (unsigned long long)(context->setup->swap_size_mib
        ? context->setup->swap_size_mib : installer_swap_recommend_system()));
    int exit_code = 1, finished = 0, review_error = 0;
    int install_result = 0, report_result = 0;
    context->refresh_disks();
    disk_choice = *context->selected_disk;
    while (!finished) {
        if (installer_tui_signal && !report_result) break;
        *context->page = current;
        tui_begin(&view, installer_model_page_title(current));
        char text[768];
        int step = installer_model_step_index(current);
        snprintf(text, sizeof(text), T("Step %d of %d"), step + 1,
            installer_model_steps(NULL, 0));
        tui_text(&view, text);
        switch (current) {
        case INSTALLER_PAGE_LANGUAGE:
            tui_text(&view, T("Choose a language, then configure your installation. You can return to earlier steps before installing."));
            tui_text(&view, T("Use Tab and the arrow keys to select controls. F3 continues and F2 returns to the previous step."));
            for (unsigned i = 0; i < sizeof(language_options) / sizeof(language_options[0]); ++i)
                tui_radio(&view, language_options[i].name, &language, i);
            break;
        case INSTALLER_PAGE_LICENSE:
            tui_document(&view, installer_license_text);
            break;
        case INSTALLER_PAGE_WELCOME:
            tui_text(&view, T("Install ReliefOS using signed packages on this installation medium."));
            tui_text(&view, T("Review the disk model, size and partitions before applying changes."));
            tui_text(&view, T("Use Tab and the arrow keys to select controls. F3 continues and F2 returns to the previous step."));
            break;
        case INSTALLER_PAGE_DISK:
            tui_text(&view, T("Select an internal disk or a separate USB drive. The next steps configure its partitions."));
            if (!*context->disk_count) tui_text(&view, T("No disks were found"));
            for (uint32_t i = 0; i < *context->disk_count; ++i) {
                context->format_disk_line(text, sizeof(text), &context->disks[i]);
                tui_radio(&view, text, &disk_choice, i);
            }
            tui_button(&view, T("Refresh"), REFRESH);
            break;
        case INSTALLER_PAGE_BOOTLOADERS:
            tui_text(&view, T("Choose how this disk will start. Selecting BIOS and UEFI supports both firmware types; the partition plan follows this choice."));
            tui_check(&view, T("Install or update BIOS bootloader"), &bios);
            tui_check(&view, T("Install or update UEFI bootloader"), &uefi);
            if (!bios && !uefi) tui_text(&view, T("No bootloader selected. A new installation will need a separately configured bootloader."));
            break;
        case INSTALLER_PAGE_PARTITIONS:
            partition_page(&view, context, &partition_table, &scheme, &chosen, &format_esp);
            break;
        case INSTALLER_PAGE_ACCOUNTS:
            tui_input(&view, T("Username"), context->setup->username, sizeof(context->setup->username), 0);
            tui_input(&view, T("Password"), context->setup->password, sizeof(context->setup->password), 1);
            tui_input(&view, T("Confirm password"), context->setup->password_confirm, sizeof(context->setup->password_confirm), 1);
            tui_input(&view, T("root password"), context->setup->root_password, sizeof(context->setup->root_password), 1);
            tui_input(&view, T("Confirm root password"), context->setup->root_password_confirm, sizeof(context->setup->root_password_confirm), 1);
            break;
        case INSTALLER_PAGE_SYSTEM:
            if (!zones) {
                zones = installer_timezones(&timezone_count);
                for (int i = 0; i < timezone_count; ++i)
                    timezone_choices[i] = zones[i].label;
                selected_timezone = installer_timezone_find(zones, timezone_count,
                                                             context->setup->timezone);
                if (selected_timezone < 0)
                    selected_timezone = installer_timezone_find(zones, timezone_count,
                                                                 INSTALLER_TIMEZONE_DEFAULT);
            }
            tui_text(&view, T("Choose the desktop and optional components."));
            tui_text(&view, T("Desktop environment"));
            tui_compact_radio(&view, T("IceWM (default)"), &desktop, INSTALLER_DESKTOP_ICEWM);
            tui_compact_radio(&view, T("XFCE (experimental)"), &desktop, INSTALLER_DESKTOP_XFCE);
            tui_compact_radio(&view, T("Console only"), &desktop, INSTALLER_DESKTOP_CONSOLE);
            if (*context->selected_disk >= 0 &&
                (uint32_t)*context->selected_disk < *context->disk_count &&
                installer_storage_is_usb(context->disks[*context->selected_disk].path) > 0) {
                swap = 0;
                context->setup->swap_enabled = false;
                tui_text(&view, T("USB installation supports BIOS and UEFI. Swapfiles require AHCI, NVMe, or VirtIO-Block storage."));
            } else tui_check(&view, T("Create a swapfile"), &swap);
            tui_check(&view, T("Install XJ380Layer"), &xj380layer);
            if (swap) tui_input(&view, T("Swap size in MiB"), swap_text, sizeof(swap_text), 0);
            snprintf(text, sizeof(text), "%s: %s", T("Time zone"), zones[selected_timezone].label);
            tui_text(&view, text);
            tui_button(&view, T("Choose time zone"), SELECT_TIMEZONE);
            break;
        case INSTALLER_PAGE_CONFIRM:
            review_error = review_page(&view, context, &bios, &uefi, swap_text);
            break;
        case INSTALLER_PAGE_FINISH:
            tui_text(&view, *context->install_success ? T("Installation completed successfully.") : T("Operation failed"));
            if (!*context->install_success) {
                tui_text(&view, T("Review the configuration before trying again. Changes already written to disk may remain."));
                tui_text(&view, status_text);
                tui_text(&view, detail_text);
            }
            tui_text(&view, "/var/log/installer.log");
            tui_button(&view, T("View log"), TUI_LOG);
            if (*context->install_success) {
                tui_text(&view, T("Remove the installation media before rebooting."));
                if (!context->setup->skip_uefi && *boot_file) tui_text(&view, boot_file);
                tui_button(&view, T("Restart"), REBOOT);
                tui_button(&view, T("Shut down"), SHUTDOWN);
            }
            break;
        default:
            finished = 1;
            continue;
        }
        const char *primary = current == INSTALLER_PAGE_CONFIRM ? T("Install")
            : current == INSTALLER_PAGE_FINISH ? (*context->install_success ? T("Exit") : T("Review settings"))
            : current == INSTALLER_PAGE_LICENSE ? T("Accept and continue") : T("Next");
        int action = tui_step(&view, primary, installer_model_can_go_back(current, *context->install_success),
            installer_model_can_cancel(current, *context->install_success), 200);
        if (report_result) {
            tui_report_install_result(install_result);
            report_result = 0;
            if (installer_tui_signal) break;
        }
        context->setup->skip_bios = !bios;
        context->setup->skip_uefi = !uefi;
        context->setup->desktop = desktop;
        context->setup->swap_enabled = swap;
        context->setup->install_xj380layer = xj380layer;
        context->setup->format_esp = format_esp;
        *context->partition_auto = !scheme;
        *context->selected_partition = chosen;
        if (current == INSTALLER_PAGE_LANGUAGE && language != (int)language_selection()) {
            if (!setlocale(LC_ALL, language_options[language].locale)) tui_message(T("Language"), T("Cannot select the requested locale."));
        }
        if (current == INSTALLER_PAGE_DISK && disk_choice != previous_disk && disk_choice >= 0 && (uint32_t)disk_choice < *context->disk_count) {
            int selection_error = installer_partition_select_disk(disk_choice);
            if (selection_error < 0)
                snprintf(view.status, sizeof(view.status), "%s (%d)", strerror(-selection_error), selection_error);
            previous_disk = disk_choice;
            context->refresh_partitions();
            chosen = *context->selected_partition;
            scheme = !*context->partition_auto;
            format_esp = context->setup->format_esp;
        }
        if (action == TUI_NONE) continue;
        if (action == TUI_LOG) {
            char log[16384];
            tui_read_log("/var/log/installer.log", log, sizeof(log));
            tui_message(T("Installer log"), log);
            continue;
        }
        if (current == INSTALLER_PAGE_SYSTEM && action == SELECT_TIMEZONE) {
            int selected = tui_pick(T("Choose time zone"), timezone_choices,
                                    timezone_count, selected_timezone);
            if (selected >= 0) {
                selected_timezone = selected;
                snprintf(context->setup->timezone, sizeof(context->setup->timezone),
                         "%s", zones[selected].name);
            }
            continue;
        }
        if (action == TUI_CANCEL) {
            if (installer_tui_signal || tui_confirm(T("Cancel installation"), T("Exit the installer?"), NULL)) finished = 1;
            continue;
        }
        if (action == REBOOT || action == SHUTDOWN) {
            if (!tui_confirm(action == REBOOT ? T("Restart") : T("Shut down"), T("Remove the installation media before continuing."), NULL)) continue;
            int result = action == REBOOT ? reliefos_system_reboot() : reliefos_system_shutdown();
            if (result < 0) error_message(errno ? -errno : result, T("Power operation failed"));
            continue;
        }
        if (current == INSTALLER_PAGE_DISK && action == REFRESH) {
            context->refresh_disks();
            disk_choice = *context->selected_disk;
            previous_disk = -1;
            continue;
        }
        if (current == INSTALLER_PAGE_PARTITIONS && ((action >= REFRESH && action <= SET_ROLE) || action == DISCARD_PLAN)) {
            partition_action(context, action);
            scheme = !*context->partition_auto;
            chosen = *context->selected_partition;
            format_esp = context->setup->format_esp;
            if (!installer_partition_error())
                snprintf(view.status, sizeof(view.status), "%s", T("Changes remain pending until installation is confirmed."));
            continue;
        }
        if (action == TUI_BACK) {
            int failed_attempt = current == INSTALLER_PAGE_FINISH;
            current = installer_model_prev(current);
            if (failed_attempt) {
                context->refresh_disks();
                disk_choice = *context->selected_disk;
                previous_disk = -1;
            }
            reset_confirm();
            view.focus = view.scroll = 0;
            view.previous_focus = -1;
            view.status[0] = 0;
            continue;
        }
        if (action != TUI_NEXT) continue;
        view.status[0] = 0;
        if (current == INSTALLER_PAGE_DISK) {
            if (disk_choice < 0 || (uint32_t)disk_choice >= *context->disk_count) {
                snprintf(view.status, sizeof(view.status), "%s", T("Select a disk first."));
                continue;
            }
            int disk_error = installer_partition_disk_error();
            if (disk_error) {
                snprintf(view.status, sizeof(view.status), "%s (%d)", strerror(-disk_error), disk_error);
                continue;
            }
        }
        if (current == INSTALLER_PAGE_PARTITIONS && !context->partition_plan_valid()) {
            snprintf(view.status, sizeof(view.status), "%s", T("Review the required BIOS Boot, ESP and root partitions."));
            continue;
        }
        if (current == INSTALLER_PAGE_ACCOUNTS && !installer_setup_valid(context->setup)) {
            snprintf(view.status, sizeof(view.status), "%s", T("Check username and matching passwords (1-32 characters, no spaces)."));
            continue;
        }
        if (current == INSTALLER_PAGE_SYSTEM) {
            if (swap && installer_swap_parse_mib(swap_text, &context->setup->swap_size_mib)) {
                snprintf(view.status, sizeof(view.status), "%s", T("Enter a valid swap size in MiB."));
                continue;
            }
        }
        if (current == INSTALLER_PAGE_CONFIRM) {
            if (review_error < 0) {
                snprintf(view.status, sizeof(view.status), "%s (%d)", strerror(-review_error), review_error);
                continue;
            }
            if (!confirmation_ok()) {
                snprintf(view.status, sizeof(view.status), "%s", T("The confirmation word does not match."));
                continue;
            }
            if (!context->partition_plan_valid() || !installer_setup_valid(context->setup)) {
                snprintf(view.status, sizeof(view.status), "%s", T("Review the disk layout and account settings before installing."));
                continue;
            }
            *context->page = INSTALLER_PAGE_PROGRESS;
            struct tui_job job = {.kind = TUI_JOB_INSTALL};
            install_result = tui_run_job(context, &job);
            report_result = 1;
            copy_text(boot_file, sizeof(boot_file), job.boot_file);
            installer_partition_discard();
            chosen = *context->selected_partition;
            format_esp = context->setup->format_esp;
            *context->install_success = install_result == 0;
            if (install_result && !*status_text)
                snprintf(status_text, sizeof(status_text), "%s", strerror(-install_result));
            current = INSTALLER_PAGE_FINISH;
        } else if (current == INSTALLER_PAGE_FINISH) {
            if (*context->install_success) { exit_code = 0; finished = 1; }
            else {
                current = INSTALLER_PAGE_DISK;
                context->refresh_disks();
                disk_choice = *context->selected_disk;
                previous_disk = -1;
            }
        } else current = installer_model_next(current);
        reset_confirm();
        view.focus = view.scroll = 0;
        view.previous_focus = -1;
    }
    explicit_bzero(context->setup->password, sizeof(context->setup->password));
    explicit_bzero(context->setup->password_confirm, sizeof(context->setup->password_confirm));
    explicit_bzero(context->setup->root_password, sizeof(context->setup->root_password));
    explicit_bzero(context->setup->root_password_confirm, sizeof(context->setup->root_password_confirm));
    tui_close();
    return installer_tui_signal ? 128 + installer_tui_signal : exit_code;
}
