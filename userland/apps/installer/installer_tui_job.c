#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <libintl.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "installer_tui.h"
#include "installer_job.h"
#include "installer_log.h"
#include "install_ops.h"

#define T(s) gettext(s)

static struct installer_log_reader log_reader = {.fd = -1};

static int job_error(int error)
{
    copy_text(status_text, sizeof(status_text), T("Operation failed"));
    snprintf(detail_text, sizeof(detail_text), "%s (%d)", strerror(-error), error);
    return error;
}

void installer_tui_publish_progress(void)
{
    struct installer_job_packet packet = {0};
    packet.progress = progress_value;
    packet.packages = package_progress;
    snprintf(packet.message, sizeof(packet.message), "%s", status_text);
    snprintf(packet.detail, sizeof(packet.detail), "%s", detail_text);
    installer_job_publish(&packet);
}

static int execute(const struct installer_tty_context *context, struct tui_job *job)
{
    switch (job->kind) {
    case TUI_JOB_INSTALL:
        return context->perform_install();
    default:
        /* Draft partition edits belong to the UI process. A worker would
         * discard their memory when it exits, so refuse that misuse. */
        return -EINVAL;
    }
}

struct run_context {
    const struct installer_tty_context *context;
    struct tui_job *job;
};

static int run_job(void *opaque, struct installer_job_packet *packet)
{
    struct run_context *run = opaque;
    const struct installer_tty_context *context = run->context;
    struct tui_job *job = run->job;
    int result = execute(context, job);
    if (!result && job->kind == TUI_JOB_INSTALL && context->boot_entry_path)
        context->boot_entry_path(packet->boot_file, sizeof(packet->boot_file));
    packet->progress = progress_value;
    packet->packages = package_progress;
    packet->selected = *context->selected_partition;
    packet->root = *context->root_partition;
    packet->esp = *context->esp_partition;
    packet->automatic = *context->partition_auto;
    packet->replaced = installer_partition_table_replaced;
    packet->format_esp = context->setup->format_esp;
    packet->success = *context->install_success;
    snprintf(packet->message, sizeof(packet->message), "%s", status_text);
    snprintf(packet->detail, sizeof(packet->detail), "%s", detail_text);
    return result;
}

int tui_run_job(const struct installer_tty_context *context, struct tui_job *job)
{
    struct installer_job state;
    struct run_context run = {context, job};
    const char *log_path = "/var/log/installer.log";
    int result = installer_job_start(&state, run_job, &run, NULL);
    if (result) {
        if (job->kind == TUI_JOB_INSTALL) tui_report_install_result(result, 0);
        return job_error(result);
    }
    struct tui_view view = {.previous_focus = -1};
    int show_log = 0;
    installer_log_reader_step(&log_reader);
    log_reader.text[0] = 0;
    log_reader.refreshed = 0;
    while ((result = installer_job_step(&state)) > 0) {
        installer_log_reader_step(&log_reader);
        const struct installer_job_packet *packet = &state.latest;
        unsigned progress = packet->progress > 100 ? 100 : packet->progress;
        tui_begin(&view, installer_model_page_title(INSTALLER_PAGE_PROGRESS));
        char bar[96], fill[51];
        memset(fill, ' ', 50);
        memset(fill, '#', progress / 2);
        fill[50] = 0;
        snprintf(bar, sizeof(bar), "[%s] %3u%%", fill, progress);
        tui_text(&view, bar);
        tui_text(&view, *packet->message ? packet->message : T("Preparing operation"));
        tui_text(&view, packet->detail);
        struct installer_package_labels labels;
        installer_package_progress_format(&packet->packages, &labels);
        tui_text(&view, labels.pending);
        tui_text(&view, labels.current);
        unsigned package_percent = packet->packages.percent > 100 ? 100 : packet->packages.percent;
        memset(fill, ' ', 50);
        memset(fill, '#', package_percent / 2);
        snprintf(bar, sizeof(bar), "[%s] %3u%%", fill, package_percent);
        tui_text(&view, bar);
        tui_text(&view, labels.completed);
        if (*labels.transfer) tui_text(&view, labels.transfer);
        if (*labels.total_transfer) tui_text(&view, labels.total_transfer);
        tui_text(&view, T("Disk operations are running. Please wait for completion."));
        tui_text(&view, log_path);
        tui_button(&view, T("Show / hide log (F4)"), TUI_LOG);
        if (show_log) { installer_log_reader_start(&log_reader, log_path); tui_document(&view, log_reader.text); }
        if (installer_tui_signal) snprintf(view.status, sizeof(view.status), "%s", T("The terminal requested exit. Waiting for the disk operation to finish."));
        int action = tui_step(&view, NULL, 0, 0, 100);
        if (action == TUI_LOG) show_log = !show_log;
    }
    installer_log_reader_stop(&log_reader);
    if (result < 0) {
        if (job->kind == TUI_JOB_INSTALL) tui_report_install_result(result, 0);
        return job_error(result);
    }
    const struct installer_job_packet *final = &state.final;
    package_progress = final->packages;
    if (job->kind == TUI_JOB_INSTALL)
        tui_report_install_result(final->result, final->result == 0 && final->success);
    *context->selected_partition = final->selected;
    *context->root_partition = final->root;
    *context->esp_partition = final->esp;
    *context->partition_auto = final->automatic;
    installer_partition_table_replaced = final->replaced;
    context->setup->format_esp = final->format_esp;
    if (job->kind == TUI_JOB_INSTALL) *context->install_success = final->success;
    copy_text(job->boot_file, sizeof(job->boot_file), final->boot_file);
    copy_text(status_text, sizeof(status_text), final->message);
    copy_text(detail_text, sizeof(detail_text), final->detail);
    if (final->result) {
        snprintf(detail_text, sizeof(detail_text), "%s (%d)", strerror(-final->result), final->result);
        size_t position = strlen(detail_text);
        if (position + 1 < sizeof(detail_text)) {
            detail_text[position++] = '\n';
            copy_text(detail_text + position, sizeof(detail_text) - position, final->detail);
        }
    }
    return final->result;
}
