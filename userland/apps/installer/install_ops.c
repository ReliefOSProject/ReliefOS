/* Installer disk/partition and payload operations shared by the FLTK and TTY
 * frontends.  The wizard state lives here; the frontends repaint through
 * refresh_ui() and drive the page machine via the model in model.h. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <reliefos/fs.h>
#include <reliefos/blockdev.h>
#include <reliefos/bootloader.h>
#include <reliefos/layout.h>
#include <reliefos/stdio.h>
#include <reliefos/syscall.h>
#include <reliefos/system.h>
#include "../locale_settings.h"
#include "installer_directory.h"
#include "installer_setup.h"
#include "installer_partitions.h"
#include "installer_plan.h"
#include "installer_capacity.h"
#include "installer_swap.h"
#include "../../auth/standard_accounts.h"
#include "installer_copy.h"
#include "install_ops.h"
#include "model.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <libintl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

unsigned long reliefos_uptime_ms(void);

#define T(s) gettext(s)

uint8_t page = INSTALLER_PAGE_LANGUAGE;
uint8_t install_mode = INSTALLER_MODE_FRESH;
struct reliefos_block_disk_info disks[RELIEFOS_BLOCK_MAX_DISKS];
uint32_t disk_count;
int32_t selected_disk = -1;
struct reliefos_block_partition partitions[RELIEFOS_BLOCK_MAX_PARTITIONS];
uint32_t partition_count;
int32_t selected_partition = -1;
int32_t installer_root_partition = -1;
int32_t installer_esp_partition = -1;
uint8_t installer_partition_auto = 1;
uint8_t installer_partition_table_replaced;
static struct installer_disk_plan partition_draft;
static int partition_draft_error;
char confirm_text[16];
struct installer_setup setup;
char status_text[128] = "Ready";
char detail_text[128] = "";
char progress_text[256] = "Ready";
uint32_t progress_value;
uint8_t install_success;
int reboot_error;
uint8_t install_running;
uint8_t installer_tty_mode;
static uint64_t copy_total;
static uint64_t copy_done;
static uint64_t copy_total_bytes;
static uint64_t copy_done_bytes;
static uint32_t tty_last_progress = 0xffffffffu;
static char tty_last_status[128];
static uint8_t copy_buf[COPY_BUF_SIZE];
static uint8_t copy_defer_sync;
static uint8_t copy_fresh_root;
static void show_progress(uint32_t value, const char *status, const char *detail);
static char installer_root_uuid[37], installer_esp_uuid[37];
static uint32_t installer_root_filesystem = RELIEFOS_BLOCK_FILESYSTEM_EXT4;

int installer_online_media(void)
{
    struct stat marker;
    return lstat("/etc/reliefos/online-installer", &marker) == 0 &&
           S_ISREG(marker.st_mode) && marker.st_uid == 0;
}

int installer_boot_entry_path(char *path, uint32_t capacity)
{
    if (!path || !capacity || !installer_root_uuid[0]) return -EINVAL;
    int n = snprintf(path, capacity, "/EFI/ReliefOS/%s/grubx64.efi", installer_root_uuid);
    return n < 0 || (uint32_t)n >= capacity ? -ENAMETOOLONG : 0;
}

static unsigned long boot_last_present;

/** @brief Limit GUI redraws during long file copies while keeping event processing live. */
static void installer_boot_progress(void *context)
{
    unsigned long *last = context;
    unsigned long now = reliefos_uptime_ms();
    if (now - *last >= COPY_PRESENT_INTERVAL_MS) { refresh_ui(); *last = now; }
}

/** @brief Borrow current wizard choices for the common boot-install transaction. */
static struct reliefos_boot_install_options installer_boot_options(void)
{
    boot_last_present = 0;
    return (struct reliefos_boot_install_options){
        .source = INSTALL_ESP_PAYLOAD, .boot_dir = INSTALL_ESP_MOUNT,
        .disk_path = selected_disk >= 0 && (uint32_t)selected_disk < disk_count
            ? disks[selected_disk].path : NULL,
        .install_bios = !setup.skip_bios, .install_uefi = !setup.skip_uefi,
        .preserve_rollback = 0, .progress = installer_boot_progress,
        .progress_context = &boot_last_present,
        .root_partuuid = installer_root_uuid,
    };
}

/** @brief Preflight a confirmed fresh plan, including replacement of an invalid GPT.
 * An invalid physical table is allowed only when the checked draft replaces it.
 * The shared validator already checked whole-disk ownership, media and read-only
 * state before rejecting that table. Inspect every possible partition node as
 * well: the invalid GPT cannot supply the usual media-device ownership list.
 */
static int installer_boot_disk_preflight(const struct reliefos_boot_install_options *boot)
{
    int result = reliefos_boot_validate_disk(boot, 0);
    if (result != -EINVAL || !partition_draft.loaded ||
        (!installer_partition_auto &&
         (!partition_draft.operation_count ||
          partition_draft.operations[0].kind != INSTALLER_PLAN_INITIALIZE)))
        return result;
    struct reliefos_block_partition current[RELIEFOS_BLOCK_MAX_PARTITIONS];
    uint32_t count = 0;
    int table_error = reliefos_block_list_partitions(boot->disk_path, current,
        RELIEFOS_BLOCK_MAX_PARTITIONS, &count);
    if (table_error != -EINVAL) return table_error ? table_error : result;
    result = installer_plan_check(&partition_draft);
    if (result) return result;
    struct stat source;
    if (stat(boot->source, &source) < 0) return -errno;
    for (uint32_t index = 0; index < RELIEFOS_BLOCK_MAX_PARTITIONS; ++index) {
        char path[RELIEFOS_BLOCK_PATH_LEN];
        result = reliefos_block_partition_path(boot->disk_path, index, path, sizeof(path));
        if (result) return result;
        struct stat partition;
        if (lstat(path, &partition) < 0) {
            if (errno == ENOENT) continue;
            return -errno;
        }
        if (!S_ISBLK(partition.st_mode)) return -ENOTBLK;
        if (source.st_dev == partition.st_rdev) return -EBUSY;
    }
    return 0;
}

static const char *fresh_root_payload(void)
{
    switch (setup.desktop) {
    case INSTALLER_DESKTOP_XFCE: return INSTALL_XFCE_ROOT_PAYLOAD;
    case INSTALLER_DESKTOP_CONSOLE: return INSTALL_CONSOLE_ROOT_PAYLOAD;
    default: return INSTALL_ROOT_PAYLOAD;
    }
}

int text_eq(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    while (*a && *b && *a == *b) {
        ++a;
        ++b;
    }
    return *a == 0 && *b == 0;
}

static int name_is_dot(const char *name)
{
    return text_eq(name, ".") || text_eq(name, "..");
}

void copy_text(char *dst, uint32_t cap, const char *src)
{
    uint32_t i = 0;
    if (!dst || cap == 0) {
        return;
    }
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int append_char(char *buf, uint32_t *pos, uint32_t cap, char ch)
{
    if (!buf || !pos || *pos + 1 >= cap) {
        return -1;
    }
    buf[(*pos)++] = ch;
    buf[*pos] = 0;
    return 0;
}

static int append_text(char *buf, uint32_t *pos, uint32_t cap, const char *text)
{
    for (uint32_t i = 0; text && text[i]; ++i) {
        if (append_char(buf, pos, cap, text[i]) < 0) {
            return -1;
        }
    }
    return 0;
}

static int append_u64(char *buf, uint32_t *pos, uint32_t cap, uint64_t value)
{
    char tmp[24];
    uint32_t n = 0;
    if (value == 0) {
        return append_char(buf, pos, cap, '0');
    }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (value % 10));
        value /= 10;
    }
    while (n) {
        if (append_char(buf, pos, cap, tmp[--n]) < 0) {
            return -1;
        }
    }
    return 0;
}

static int append_i32(char *buf, uint32_t *pos, uint32_t cap, int32_t value)
{
    uint32_t mag;
    if (value < 0) {
        if (append_char(buf, pos, cap, '-') < 0) {
            return -1;
        }
        mag = (uint32_t)(-value);
    } else {
        mag = (uint32_t)value;
    }
    return append_u64(buf, pos, cap, mag);
}

void set_status(const char *status, const char *detail)
{
    copy_text(status_text, sizeof(status_text), status);
    copy_text(detail_text, sizeof(detail_text), detail);
    /* The status line is the only account of why an install or update stopped,
     * and it lives in the GUI. Mirror it to the serial console so a failure can
     * be diagnosed from a log instead of a screenshot: without this, a reported
     * "mount failed ret=-22" gives no way to tell which check produced it. */
    printf("[installer.elf] status: %s%s%s\n",
           status ? status : "",
           (detail && detail[0]) ? " - " : "",
           (detail && detail[0]) ? detail : "");
}

static void set_progress_text(const char *status, const char *detail)
{
    uint32_t pos = 0;
    progress_text[0] = 0;
    (void)append_text(progress_text, &pos, sizeof(progress_text), status ? status : "");
    if (detail && detail[0]) {
        (void)append_text(progress_text, &pos, sizeof(progress_text), " - ");
        (void)append_text(progress_text, &pos, sizeof(progress_text), detail);
    }
}

void set_error_status(const char *prefix, int ret)
{
    uint32_t pos = 0;
    detail_text[0] = 0;
    append_text(detail_text, &pos, sizeof(detail_text), prefix);
    append_text(detail_text, &pos, sizeof(detail_text), " ret=");
    append_i32(detail_text, &pos, sizeof(detail_text), ret);
    copy_text(status_text, sizeof(status_text), T("Installation failed"));
}

static int path_join(char *dst, uint32_t cap, const char *base, const char *name)
{
    uint32_t pos = 0;
    if (!dst || cap == 0 || !base || !name) {
        return -1;
    }
    dst[0] = 0;
    if (append_text(dst, &pos, cap, base) < 0) {
        return -1;
    }
    if (pos > 0 && dst[pos - 1] != '/') {
        if (append_char(dst, &pos, cap, '/') < 0) {
            return -1;
        }
    }
    while (*name == '/') ++name;
    return append_text(dst, &pos, cap, name);
}

const char *mode_action_text(void)
{
    return install_mode == INSTALL_MODE_UPDATE ? T("Update") : T("Install");
}

const char *mode_progress_title(void)
{
    return install_mode == INSTALL_MODE_UPDATE ? T("Updating ReliefOS")
                                               : T("Installing ReliefOS");
}

void set_disk_select_status(void)
{
    if (install_mode == INSTALL_MODE_UPDATE) {
        set_status(T("Select the disk to update"),
                   T("Setup will check for an existing ReliefOS system."));
    } else {
        set_status(T("Select the target disk"),
                   T("Automatic mode replaces its partition table; manual mode can preserve other partitions."));
    }
}

void format_disk_line(char *buf, uint32_t cap,
                      const struct reliefos_block_disk_info *disk)
{
    if (!disk) {
        copy_text(buf, cap, "");
        return;
    }
    installer_model_format_disk_line(buf, cap, disk->id, disk->name,
                                    disk->sector_count, disk->sector_size);
}

static int partition_at_selection(struct reliefos_block_partition **out)
{
    if (!out || selected_partition < 0 ||
        (uint32_t)selected_partition >= partition_count) return -EINVAL;
    *out = &partitions[selected_partition];
    return 0;
}

static void publish_partition_draft(void)
{
    int32_t previous_index = -1;
    if (selected_partition >= 0 && (uint32_t)selected_partition < partition_count)
        previous_index = (int32_t)partitions[selected_partition].index;
    partition_count = partition_draft.loaded ? partition_draft.count : 0;
    memcpy(partitions, partition_draft.parts, partition_count * sizeof(partitions[0]));
    selected_partition = -1;
    int root_seen = 0, esp_seen = 0;
    for (uint32_t i = 0; i < partition_count; ++i) {
        if ((int32_t)partitions[i].index == previous_index) selected_partition = (int32_t)i;
        if ((int32_t)partitions[i].index == installer_root_partition) root_seen = 1;
        if ((int32_t)partitions[i].index == installer_esp_partition) esp_seen = 1;
    }
    if (!root_seen) installer_root_partition = -1;
    if (!esp_seen) installer_esp_partition = -1;
}

void installer_partition_reset(void)
{
    installer_plan_dispose(&partition_draft);
    partition_draft_error = 0;
    partition_count = 0;
    selected_partition = installer_root_partition = installer_esp_partition = -1;
    installer_partition_auto = 1;
    installer_partition_table_replaced = 0;
    setup.format_esp = 0;
    reset_confirm();
    if (selected_disk < 0 || (uint32_t)selected_disk >= disk_count) return;
    struct reliefos_block_disk_info info = {0};
    partition_draft_error = reliefos_block_get_info(disks[selected_disk].path, &info);
    if (!partition_draft_error) {
        if (info.sector_size != disks[selected_disk].sector_size ||
            info.sector_count != disks[selected_disk].sector_count ||
            strcmp(info.name, disks[selected_disk].name)) partition_draft_error = -ESTALE;
        else partition_draft_error = installer_plan_load(&partition_draft, &disks[selected_disk]);
    }
    publish_partition_draft();
}

int installer_partition_select_disk(int32_t index)
{
    if (index < -1 || (index >= 0 && (uint32_t)index >= disk_count) || install_running) return -EINVAL;
    if (selected_disk == index && (index < 0 ||
        (partition_draft.loaded && !strcmp(partition_draft.disk.path, disks[index].path))))
        return partition_draft_error;
    selected_disk = index;
    installer_partition_reset();
    return partition_draft_error;
}

int installer_partition_select_mode(uint8_t mode)
{
    if (mode > INSTALL_MODE_UPDATE || install_running) return -EINVAL;
    if (mode != install_mode) {
        install_mode = mode;
        installer_partition_reset();
    }
    return partition_draft_error;
}

void refresh_partitions(void)
{
    if (selected_disk < 0 || (uint32_t)selected_disk >= disk_count) {
        installer_partition_reset(); return;
    }
    if (!partition_draft.loaded || strcmp(partition_draft.disk.path, disks[selected_disk].path)) {
        installer_partition_reset(); return;
    }
    partition_draft_error = installer_plan_check(&partition_draft);
    publish_partition_draft();
}

int installer_partition_error(void)
{
    if (partition_draft_error) return partition_draft_error;
    return !installer_partition_auto && partition_draft.loaded ? partition_draft.table_error : 0;
}

int installer_partition_disk_error(void)
{
    return partition_draft_error;
}

int installer_partition_changes(char *out, uint32_t capacity)
{
    if (!out || !capacity) return -EINVAL;
    out[0] = 0;
    if (selected_disk < 0 || (uint32_t)selected_disk >= disk_count) return -ENODEV;
    if (installer_partition_auto) {
        struct installer_partition_plan plan;
        int ret = installer_partition_plan_default(&disks[selected_disk], installer_boot_modes(), &plan);
        if (ret) return ret;
        int n = snprintf(out, capacity,
            plan.bios.sector_count
                ? T("Erase all partitions on %s.\nCreate BIOS Boot: 1 MiB, unformatted.\nCreate ESP: 512 MiB, format FAT32.\nCreate system root: %llu MiB, format ext4.")
                : T("Erase all partitions on %s.\nCreate ESP: 512 MiB, format FAT32.\nCreate system root: %llu MiB, format ext4."),
            disks[selected_disk].path, (unsigned long long)(plan.root.sector_count / 2048u));
        return n < 0 || (uint32_t)n >= capacity ? -ENOSPC : n;
    }
    int used = installer_plan_describe(&partition_draft, out, capacity);
    if (used < 0) return used;
    const char *root = NULL, *esp = NULL;
    uint32_t root_fs = RELIEFOS_BLOCK_FILESYSTEM_EXT4;
    for (uint32_t i = 0; i < partition_count; ++i) {
        if ((int32_t)partitions[i].index == installer_root_partition) {
            root = partitions[i].path;
            if (partitions[i].filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3) root_fs = partitions[i].filesystem;
        }
        if ((int32_t)partitions[i].index == installer_esp_partition) esp = partitions[i].path;
    }
    int format_esp = setup.format_esp || (esp && installer_plan_requires_format(&partition_draft, (unsigned)installer_esp_partition));
    int n = snprintf(out + used, capacity - (uint32_t)used,
        T("System root: %s; format %s.\nESP: %s; %s.\nOther partitions are preserved except for the changes listed above."),
        root ? root : T("Not selected"), reliefos_block_filesystem_name(root_fs),
        esp ? esp : T("Not selected"), format_esp ? T("format FAT32 and erase existing files") : T("preserve existing FAT32 files"));
    return n < 0 || (uint32_t)n >= capacity - (uint32_t)used ? -ENOSPC : used + n;
}

void format_partition_line(char *buf, uint32_t cap,
                           const struct reliefos_block_partition *partition)
{
    uint64_t size = 0;
    if (!buf || !cap) return;
    buf[0] = 0;
    if (!partition) return;
    if (disks[selected_disk].sector_size)
        size = (partition->sector_count * disks[selected_disk].sector_size) /
               (1024ULL * 1024ULL);
    snprintf(buf, cap, T("Partition %u  %s  %llu MiB  %s  %s%s"),
             partition->index + 1u,
             partition->name[0] ? partition->name : T("Unnamed"),
             (unsigned long long)size,
             reliefos_block_filesystem_name(partition->filesystem),
             reliefos_block_gpt_type_name(partition->gpt_type),
             (int32_t)partition->index == installer_root_partition ? "  [root]" :
             ((int32_t)partition->index == installer_esp_partition ? "  [ESP]" : ""));
}

uint32_t installer_boot_modes(void)
{
    return (setup.skip_bios ? 0u : RELIEFOS_BOOT_BIOS) |
           (setup.skip_uefi ? 0u : RELIEFOS_BOOT_UEFI);
}

int installer_partition_plan_valid(void)
{
    if (installer_partition_error()) return 0;
    int root_seen = 0, esp_seen = 0, bios_seen = 0;
    if (installer_partition_auto) {
        struct installer_partition_plan plan;
        return selected_disk >= 0 && (uint32_t)selected_disk < disk_count &&
            !installer_partition_plan_default(&disks[selected_disk], installer_boot_modes(), &plan);
    }
    if (selected_disk < 0 || (uint32_t)selected_disk >= disk_count ||
        disks[selected_disk].sector_count < 34u ||
        installer_root_partition < 0 || installer_esp_partition < 0 ||
        installer_root_partition == installer_esp_partition)
        return 0;
    for (uint32_t i = 0; i < partition_count; ++i) {
        if (partitions[i].gpt_type == RELIEFOS_BLOCK_GPT_BIOS_BOOT &&
            partitions[i].filesystem == RELIEFOS_BLOCK_FILESYSTEM_UNKNOWN &&
            partitions[i].sector_count >= 2048u &&
            partitions[i].first_lba >= 34u &&
            partitions[i].first_lba < disks[selected_disk].sector_count - 33u &&
            partitions[i].sector_count <= disks[selected_disk].sector_count - 33u - partitions[i].first_lba)
            bios_seen = 1;
        if ((int32_t)partitions[i].index == installer_root_partition)
            root_seen = partitions[i].gpt_type == RELIEFOS_BLOCK_GPT_LINUX &&
                        partitions[i].sector_count >= 128ULL * 2048ULL;
        if ((int32_t)partitions[i].index == installer_esp_partition)
            esp_seen = partitions[i].gpt_type == RELIEFOS_BLOCK_GPT_ESP &&
                       (setup.format_esp || partitions[i].filesystem == RELIEFOS_BLOCK_FILESYSTEM_FAT32) &&
                       partitions[i].sector_count >= 2048u;
    }
    /* Rechecked after navigating back to firmware selection. No disk writes
     * here: adding BIOS to an existing two-part layout needs explicit changes. */
    return root_seen && esp_seen && (setup.skip_bios || bios_seen);
}

static int installer_partition_disk(void)
{
    return selected_disk >= 0 && (uint32_t)selected_disk < disk_count ? 0 : -EINVAL;
}

static int installer_manual_partition_disk(void)
{
    int ret = installer_partition_disk();
    if (!ret && (install_mode != INSTALL_MODE_FRESH || install_running)) ret = -EPERM;
    if (!ret && !partition_draft.loaded) ret = partition_draft_error ? partition_draft_error : -ENODEV;
    if (!ret) ret = partition_draft_error;
    return ret;
}

int installer_partition_initialize(void)
{
    int ret = installer_manual_partition_disk();
    if (!ret) ret = installer_plan_initialize(&partition_draft);
    if (!ret) {
        installer_partition_auto = 0;
        installer_partition_table_replaced = 1;
        installer_root_partition = installer_esp_partition = -1;
        setup.format_esp = 0;
        publish_partition_draft(); reset_confirm();
    }
    return ret;
}

/** @brief Select the pending default plan without changing physical media. */
int installer_partition_auto_layout(void)
{
    int ret = installer_manual_partition_disk();
    if (ret) return ret;
    installer_partition_auto = 1;
    reset_confirm();
    return 0;
}

int installer_partition_create(uint32_t filesystem, uint32_t size_mib,
                               const char *name)
{
    unsigned index = 0;
    int ret = installer_manual_partition_disk();
    if (!ret) ret = installer_plan_create(&partition_draft, filesystem, size_mib, name, &index);
    if (!ret) {
        installer_partition_auto = 0;
        publish_partition_draft(); reset_confirm();
        for (uint32_t i = 0; i < partition_count; ++i)
            if (partitions[i].index == index) selected_partition = (int32_t)i;
    }
    return ret;
}

int installer_partition_resize(uint32_t size_mib)
{
    struct reliefos_block_partition *part;
    int ret = partition_at_selection(&part);
    if (!ret) ret = installer_manual_partition_disk();
    if (!ret) ret = installer_plan_resize(&partition_draft, part->index, size_mib);
    if (!ret) { installer_partition_auto = 0; publish_partition_draft(); reset_confirm(); }
    return ret;
}

int installer_partition_rename(const char *name)
{
    struct reliefos_block_partition *part;
    int ret = partition_at_selection(&part);
    if (!ret) ret = installer_manual_partition_disk();
    if (!ret) ret = installer_plan_rename(&partition_draft, part->index, name);
    if (!ret) { installer_partition_auto = 0; publish_partition_draft(); reset_confirm(); }
    return ret;
}

int installer_partition_set_type(uint32_t type)
{
    struct reliefos_block_partition *part;
    int ret = partition_at_selection(&part);
    if (!ret && type == RELIEFOS_BLOCK_GPT_BIOS_BOOT &&
        part->filesystem != RELIEFOS_BLOCK_FILESYSTEM_UNKNOWN) return -EINVAL;
    if (!ret) ret = installer_manual_partition_disk();
    int32_t index = !ret ? (int32_t)part->index : -1;
    if (!ret) ret = installer_plan_type(&partition_draft, (unsigned)index, type);
    if (!ret) {
        installer_partition_auto = 0;
        if (type == RELIEFOS_BLOCK_GPT_ESP) {
            if (installer_esp_partition != index)
                setup.format_esp = installer_plan_requires_format(&partition_draft, (unsigned)index);
            installer_esp_partition = index;
            if (installer_root_partition == index) installer_root_partition = -1;
        } else if (type == RELIEFOS_BLOCK_GPT_LINUX) {
            installer_root_partition = index;
            if (installer_esp_partition == index) installer_esp_partition = -1;
        } else {
            if (installer_root_partition == index) installer_root_partition = -1;
            if (installer_esp_partition == index) installer_esp_partition = -1;
        }
        publish_partition_draft(); reset_confirm();
    }
    return ret;
}

int installer_partition_delete(void)
{
    struct reliefos_block_partition *part;
    int ret = partition_at_selection(&part);
    if (!ret) ret = installer_manual_partition_disk();
    if (!ret) ret = installer_plan_delete(&partition_draft, part->index);
    if (!ret) { installer_partition_auto = 0; publish_partition_draft(); reset_confirm(); }
    return ret;
}

int installer_partition_format(uint32_t filesystem, const char *label)
{
    struct reliefos_block_partition *part;
    int ret = partition_at_selection(&part);
    if (!ret && part->gpt_type == RELIEFOS_BLOCK_GPT_BIOS_BOOT) return -EPERM;
    if (!ret) ret = installer_manual_partition_disk();
    if (!ret) ret = installer_plan_format(&partition_draft, part->index, filesystem, label);
    if (!ret) {
        installer_partition_auto = 0;
        if ((int32_t)part->index == installer_esp_partition) setup.format_esp = 1;
        publish_partition_draft(); reset_confirm();
    }
    return ret;
}

void reset_confirm(void)
{
    confirm_text[0] = 0;
}


/* The feature profile is stated explicitly instead of inheriting mke2fs
 * defaults: it must match the images built by tools/build/images.sh, and it
 * must stay inside the kernel's accepted mask (extents, 64bit, flex_bg,
 * filetype, csum_seed incompat; metadata_csum/extra_isize/dir_nlink/... ro). */
#define INSTALLER_MKFS_EXT4_FEATURES \
    "none,filetype,extents,dir_index,metadata_csum,64bit,flex_bg," \
    "has_journal,large_file,huge_file,extra_isize"

/** @brief Format an unmounted ext4 partition, optionally populating an offline payload. */
static int installer_populate_ext4(const char *device, const char *payload)
{
    char *argv[] = { (char *)"mkfs.ext4", (char *)"-F",
                           (char *)"-b", (char *)"4096",
                           (char *)"-I", (char *)"256",
                           (char *)"-i", (char *)"16384",
                           (char *)"-O", (char *)INSTALLER_MKFS_EXT4_FEATURES,
                           (char *)"-E", (char *)"no_copy_xattrs",
                           NULL, NULL, NULL, NULL };
    size_t arg = sizeof(argv) / sizeof(argv[0]) - 4;
    if (payload) {
        argv[arg++] = (char *)"-d";
        argv[arg++] = (char *)payload;
    }
    argv[arg] = (char *)device;
    uint32_t progress = payload ? 35 : 14;
    const char *message = payload ? T("Writing system files to disk") : T("Formatting root filesystem");
    pid_t child;
    int status;
    unsigned long start = reliefos_uptime_ms();
    show_progress(progress, message, device);
    int ret = posix_spawnp(&child, "mkfs.ext4", NULL, NULL, argv, environ);
    if (ret) return -ret;
    for (;;) {
        pid_t finished = waitpid(child, &status, WNOHANG);
        if (finished == child) break;
        if (finished < 0) {
            if (errno == EINTR) continue;
            return -errno;
        }
        char detail[96];
        snprintf(detail, sizeof(detail), T("Elapsed time: %lu s"),
                 (reliefos_uptime_ms() - start) / 1000);
        show_progress(progress, message, detail);
        nanosleep(&(struct timespec){.tv_sec = 1}, NULL);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "[installer.elf] mkfs.ext4 failed for %s (wait status %#x)\n",
                device, (unsigned)status);
        return -EIO;
    }
    fprintf(stderr, "[installer.elf] ext4 filesystem created device=%s elapsed_ms=%lu\n",
            device, reliefos_uptime_ms() - start);
    return 0;
}

/** @brief Wait for the live device filesystem to publish the reread GPT nodes. */
static int installer_wait_partition_nodes(const char *esp, const char *root)
{
    if (!installer_online_media()) return 0;
    for (unsigned attempt = 0; attempt < 50; ++attempt) {
        const char *paths[] = {esp, root};
        int present = 1;
        for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
            struct stat node;
            if (lstat(paths[i], &node) == 0) {
                if (!S_ISBLK(node.st_mode)) return -ENOTBLK;
            } else {
                if (errno != ENOENT) return -errno;
                present = 0;
            }
        }
        if (present) return 0;
        nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
    }
    fprintf(stderr, "[installer.elf] GPT device nodes did not appear: %s %s\n", esp, root);
    return -ENODEV;
}

/** @brief Apply the confirmed partition plan and initialize the selected filesystems. */
static int installer_fresh_partitions(const char *disk_path,
                                      char *esp_path, uint32_t esp_cap,
                                      char *root_path, uint32_t root_cap,
                                      uint32_t *root_filesystem,
                                      const struct installer_capacity *capacity)
{
    struct reliefos_block_partition parts[RELIEFOS_BLOCK_MAX_PARTITIONS];
    uint32_t count = 0, esp = UINT32_MAX, root = UINT32_MAX;
    const char *payload = installer_online_media() ? NULL : fresh_root_payload();
    int ret;
    if (!disk_path || !esp_path || !root_path || !root_filesystem) return -EINVAL;
    *root_filesystem = RELIEFOS_BLOCK_FILESYSTEM_UNKNOWN;
    if (installer_partition_auto) {
        struct reliefos_block_disk_info info;
        struct installer_partition_plan plan;
        ret = reliefos_block_get_info(disk_path, &info);
        if (!ret) ret = installer_partition_plan_default(&info, installer_boot_modes(), &plan);
        if (!ret) ret = installer_capacity_check(capacity, plan.root.sector_count, plan.esp.sector_count);
        if (!ret && partition_draft.loaded) ret = installer_plan_check(&partition_draft);
        if (!ret) ret = installer_partition_apply_default(disk_path, &plan);
        if (ret < 0) return ret;
        esp = plan.esp.index;
        root = plan.root.index;
        /* Format through the partition nodes after the GPT reread. */
        ret = reliefos_block_partition_path(disk_path, esp, esp_path, esp_cap);
        if (ret < 0) return ret;
        ret = reliefos_block_partition_path(disk_path, root, root_path, root_cap);
        if (ret < 0) return ret;
        ret = installer_wait_partition_nodes(esp_path, root_path);
        if (ret) return ret;
        ret = reliefos_block_format(esp_path, RELIEFOS_BLOCK_FILESYSTEM_FAT32, "RELIEFOS");
        if (ret < 0) return ret;
        *root_filesystem = RELIEFOS_BLOCK_FILESYSTEM_EXT4;
        ret = installer_populate_ext4(root_path, payload);
        if (!ret) ret = reliefos_block_partition_uuid(disk_path, root, installer_root_uuid);
        if (!ret) ret = reliefos_block_partition_uuid(disk_path, esp, installer_esp_uuid);
        return ret;
    }
    uint32_t planned_root_filesystem = RELIEFOS_BLOCK_FILESYSTEM_UNKNOWN;
    if (partition_draft.loaded) {
        const struct reliefos_block_partition *planned_root = NULL, *planned_esp = NULL;
        for (unsigned i = 0; i < partition_draft.count; ++i) {
            const struct reliefos_block_partition *part = &partition_draft.parts[i];
            if ((int32_t)part->index == installer_root_partition) planned_root = part;
            if ((int32_t)part->index == installer_esp_partition) planned_esp = part;
        }
        if (!planned_root || !planned_esp || !installer_partition_plan_valid()) return -EINVAL;
        ret = installer_capacity_check(capacity, planned_root->sector_count, planned_esp->sector_count);
        if (ret) return ret;
        planned_root_filesystem = planned_root->filesystem;
        if (installer_plan_requires_format(&partition_draft, (unsigned)installer_esp_partition)) setup.format_esp = 1;
        ret = installer_plan_apply(&partition_draft, installer_root_partition, installer_esp_partition);
        if (ret) return ret;
    }
    ret = reliefos_block_list_partitions(disk_path, parts, RELIEFOS_BLOCK_MAX_PARTITIONS, &count);
    printf("[installer.elf] block list partitions ret=%d count=%u disk=%s\n",
           ret, count, disk_path ? disk_path : "?");
    if (ret < 0) return ret;
    if (partition_draft.loaded) {
        if (count != partition_draft.count) return -ESTALE;
        for (unsigned i = 0; i < partition_draft.count; ++i) {
            const struct reliefos_block_partition *planned = &partition_draft.parts[i];
            unsigned j;
            for (j = 0; j < count; ++j) if (parts[j].index == planned->index) break;
            if (j == count || parts[j].first_lba != planned->first_lba ||
                parts[j].sector_count != planned->sector_count ||
                parts[j].gpt_type != planned->gpt_type || strcmp(parts[j].name, planned->name)) return -ESTALE;
        }
    }
    if (installer_root_partition < 0 || installer_esp_partition < 0) return -EINVAL;
    for (uint32_t i = 0; i < count && i < RELIEFOS_BLOCK_MAX_PARTITIONS; ++i) {
        if ((int32_t)parts[i].index == installer_esp_partition) esp = i;
        if ((int32_t)parts[i].index == installer_root_partition) root = i;
    }
    if (esp == UINT32_MAX || root == UINT32_MAX || esp == root) return -ENOENT;
    if (parts[esp].gpt_type != RELIEFOS_BLOCK_GPT_ESP ||
        parts[root].gpt_type != RELIEFOS_BLOCK_GPT_LINUX) return -EINVAL;
    if (parts[esp].sector_count < 2048u ||
        parts[root].sector_count < 128ULL * 2048ULL) return -ENOSPC;
    ret = installer_capacity_check(capacity, parts[root].sector_count, parts[esp].sector_count);
    if (ret) return ret;
    copy_text(esp_path, esp_cap, parts[esp].path);
    copy_text(root_path, root_cap, parts[root].path);
    ret = installer_wait_partition_nodes(esp_path, root_path);
    if (ret) return ret;
    if (setup.format_esp) {
        ret = reliefos_block_format(esp_path, RELIEFOS_BLOCK_FILESYSTEM_FAT32, "RELIEFOS");
        if (ret < 0) return ret;
    } else if (parts[esp].filesystem != RELIEFOS_BLOCK_FILESYSTEM_FAT32) return -EINVAL;
    *root_filesystem = (partition_draft.loaded ? planned_root_filesystem : parts[root].filesystem)
                         == RELIEFOS_BLOCK_FILESYSTEM_EXT3
                     ? RELIEFOS_BLOCK_FILESYSTEM_EXT3 : RELIEFOS_BLOCK_FILESYSTEM_EXT4;
    ret = *root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3
        ? reliefos_block_format(root_path, RELIEFOS_BLOCK_FILESYSTEM_EXT3, "RELIEFOS")
        : installer_populate_ext4(root_path, payload);
    if (!ret) ret = reliefos_block_partition_uuid(disk_path, parts[root].index,
                                                   installer_root_uuid);
    if (!ret) ret = reliefos_block_partition_uuid(disk_path, parts[esp].index,
                                                   installer_esp_uuid);
    return ret;
}

/** @brief Mount the fresh root, physical ESP and the per-installation boot directory. */
static int installer_mount_targets(const char *disk_path,
                                    const struct installer_capacity *capacity)
{
    char esp_path[RELIEFOS_BLOCK_PATH_LEN], root_path[RELIEFOS_BLOCK_PATH_LEN];
    uint32_t root_filesystem = RELIEFOS_BLOCK_FILESYSTEM_UNKNOWN;
    const char *root_fs_name = NULL;
    struct stat mountpoint;
    int ret;
    /* /target belongs to the installer runtime, not the installed rootfs. */
    if (mkdir(INSTALL_ROOT_MOUNT, 0755) < 0 && errno != EEXIST) {
        ret = -errno;
        printf("[installer.elf] mountpoint mkdir failed path=%s ret=%d\n", INSTALL_ROOT_MOUNT, ret);
        return ret;
    }
    if (lstat(INSTALL_ROOT_MOUNT, &mountpoint) < 0) {
        ret = -errno;
        printf("[installer.elf] mountpoint lstat failed path=%s ret=%d\n", INSTALL_ROOT_MOUNT, ret);
        return ret;
    }
    if (!S_ISDIR(mountpoint.st_mode)) {
        printf("[installer.elf] mountpoint is not a directory path=%s\n", INSTALL_ROOT_MOUNT);
        return -ENOTDIR;
    }
    /* Release mounts from a previous installation attempt before rewriting
     * the GPT or formatting either selected filesystem. */
    const char *targets[] = {INSTALL_ESP_MOUNT, INSTALL_ESP_VOLUME, INSTALL_ROOT_MOUNT};
    for (uint32_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {
        if (umount2(targets[i], 0) < 0 && errno != ENOENT && errno != EINVAL) {
            ret = -errno;
            printf("[installer.elf] unmount target failed path=%s ret=%d\n", targets[i], ret);
            return ret;
        }
    }
    ret = installer_fresh_partitions(disk_path, esp_path, sizeof(esp_path),
                                          root_path, sizeof(root_path),
                                          &root_filesystem, capacity);
    if (ret < 0) {
        printf("[installer.elf] mount target partitions failed ret=%d disk=%s\n",
               ret, disk_path ? disk_path : "?");
        return ret;
    }
    show_progress(root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT4 && !installer_online_media() ? 89 : 22,
                  T("Mounting target filesystems"), T("Root and boot partitions"));
    printf("[installer.elf] mount targets disk=%s root=%s esp=%s root_fs=%u\n",
           disk_path ? disk_path : "?", root_path, esp_path, root_filesystem);
    if (root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT4) {
        root_fs_name = "ext4";
    } else if (root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3) {
        root_fs_name = "ext3";
    } else {
        /* An unknown root filesystem must not reach mount() with a null type. */
        printf("[installer.elf] unsupported root filesystem fs=%u\n", root_filesystem);
        return -ENODEV;
    }
    if (mount(root_path, INSTALL_ROOT_MOUNT, root_fs_name, 0,
              root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3 ? "data=ordered" : NULL) < 0) {
        printf("[installer.elf] mount root failed path=%s errno=%d\n", root_path, errno);
        return -errno;
    }
    installer_root_filesystem = root_filesystem;
    if ((mkdir(INSTALL_ESP_MOUNT, 0755) < 0 && errno != EEXIST) ||
        (mkdir(INSTALL_ESP_VOLUME, 0755) < 0 && errno != EEXIST)) {
        ret = -errno;
        printf("[installer.elf] mount esp mkdir failed path=%s errno=%d\n",
               INSTALL_ESP_MOUNT, errno);
        (void)umount2(INSTALL_ROOT_MOUNT, 0);
        return ret;
    }
    if (mount(esp_path, INSTALL_ESP_VOLUME, "vfat", 0, NULL) < 0) {
        ret = -errno;
        printf("[installer.elf] mount esp failed path=%s errno=%d\n", esp_path, errno);
        (void)umount2(INSTALL_ROOT_MOUNT, 0);
        return ret;
    }
    char instance[512];
    ret = reliefos_boot_prepare_instance(INSTALL_ESP_VOLUME, installer_root_uuid, instance, sizeof(instance));
    if (!ret && mount(instance, INSTALL_ESP_MOUNT, NULL, MS_BIND, NULL) < 0) ret = -errno;
    if (ret) {
        (void)umount2(INSTALL_ESP_VOLUME, 0);
        (void)umount2(INSTALL_ROOT_MOUNT, 0);
        return ret;
    }
    struct statvfs available;
    if (statvfs(INSTALL_ESP_MOUNT, &available) < 0) ret = -errno;
    if (!ret) {
        uint64_t extra = 8u * 1024u * 1024u;
        if (!setup.skip_uefi) {
            struct stat loader;
            if (stat(INSTALL_ESP_PAYLOAD "/EFI/BOOT/BOOTX64.EFI", &loader) < 0) ret = -errno;
            else extra += (uint64_t)loader.st_size * 3u;
        }
        uint64_t unit = available.f_frsize ? available.f_frsize : available.f_bsize;
        if (!ret && (!unit || (uint64_t)available.f_bavail > UINT64_MAX / unit)) ret = -EOVERFLOW;
        if (!ret && (uint64_t)available.f_bavail * unit < capacity->boot_bytes + extra) ret = -ENOSPC;
    }
    if (ret) return ret;
    return 0;
}

int confirmation_ok(void)
{
    return install_mode == INSTALL_MODE_UPDATE || text_eq(confirm_text, "INSTALL");
}

void refresh_disks(void)
{
    struct reliefos_block_disk_info previous = {0};
    int had_selection = selected_disk >= 0 && (uint32_t)selected_disk < disk_count;
    if (had_selection) previous = disks[selected_disk];
    uint32_t count = 0;
    int ret = reliefos_block_list_disks(disks, RELIEFOS_BLOCK_MAX_DISKS, &count);
    if (ret < 0) {
        disk_count = 0; selected_disk = -1;
        installer_partition_reset();
        set_error_status(T("Could not list disks"), ret);
        refresh_ui(); return;
    }
    disk_count = count > RELIEFOS_BLOCK_MAX_DISKS ? RELIEFOS_BLOCK_MAX_DISKS : count;
    selected_disk = -1;
    if (had_selection) {
        for (uint32_t i = 0; i < disk_count; ++i)
            if (!strcmp(previous.path, disks[i].path) && !strcmp(previous.name, disks[i].name) &&
                previous.sector_size == disks[i].sector_size && previous.sector_count == disks[i].sector_count) {
                selected_disk = (int32_t)i; break;
            }
    }
    if (!disk_count) set_status(T("No disks were found"), T("Attach a disk and click Refresh."));
    else if (had_selection && selected_disk < 0)
        set_status(T("The selected disk is no longer available"), T("Select a target disk and review its layout again."));
    else set_disk_select_status();
    /* Never silently select another device. The disk page requires an explicit
     * choice, including after a disconnect or changed disk identity. */
    if (selected_disk < 0) installer_partition_reset();
    else refresh_partitions();
    refresh_ui();
}

static void show_progress(uint32_t value, const char *status,
                          const char *detail)
{
    if (value > 100) {
        value = 100;
    }
    progress_value = value;
    copy_text(status_text, sizeof(status_text), status);
    copy_text(detail_text, sizeof(detail_text), detail);
    set_progress_text(status, detail);
    if (installer_tty_mode) {
        /* File copying calls this for every file. Keep the CLI readable by
         * emitting only stage changes and new percentage values. Retain the
         * latest pathname above even when no terminal line is emitted. */
        if (value != tty_last_progress || !text_eq(status_text, tty_last_status)) {
            set_status(status, detail);
            printf("[%3u%%] %s\n", value, progress_text);
            tty_last_progress = value;
            copy_text(tty_last_status, sizeof(tty_last_status), status_text);
        }
        refresh_ui();
        return;
    }
    set_status(status, detail);
    refresh_ui();
}

static uint32_t copy_progress_percent(void)
{
    /* A tree of small files and links can spend much of its time on metadata.
     * Weight that work alongside bytes so either kind of progress is visible. */
    double entries = copy_total ? (double)copy_done / copy_total : 0;
    double bytes = copy_total_bytes ? (double)copy_done_bytes / copy_total_bytes : entries;
    if (entries > 1) entries = 1;
    if (bytes > 1) bytes = 1;
    return 35 + (uint32_t)(20 * entries + 35 * bytes);
}

/** @brief Coalesce copy presentation for both GUI and TTY, leaving I/O unchanged. */
static void show_copy_progress(const char *path)
{
    static unsigned long last_present_ms;
    unsigned long now = reliefos_uptime_ms();
    if (now - last_present_ms < COPY_PRESENT_INTERVAL_MS) return;
    last_present_ms = now;
    char detail[sizeof(detail_text)];
    snprintf(detail, sizeof(detail), "%llu/%llu  %s", (unsigned long long)copy_done,
             (unsigned long long)copy_total, path);
    show_progress(copy_progress_percent(), T("Copying system files"), detail);
}

/* mkdir(3) follows the POSIX convention and returns -1 on failure, while
 * installer traversal needs the native negative errno values (in particular
 * -17 for an already-existing directory).  Keep this narrow compatibility
 * helper local to the installer instead of changing libc semantics for every
 * application. */
static int installer_mkdir(const char *path)
{
    long ret;
    struct stat status;
    if (!path) {
        return -22;
    }
    /* Existing mount roots need no creation, and links must not redirect
     * installation writes outside the selected target tree. */
    if (lstat(path, &status) == 0)
        return S_ISDIR(status.st_mode) ? -EEXIST : -ENOTDIR;
    if (errno != ENOENT) return -errno;
    ret = syscall2(SYS_mkdir, (long)path, 0755);
    if (ret == -EEXIST) {
        if (lstat(path, &status) < 0) return -errno;
        if (!S_ISDIR(status.st_mode)) return -ENOTDIR;
    }
    return ret < 0 ? (int)ret : 0;
}

static int path_has_type(const char *path, uint32_t type)
{
    struct reliefos_stat st;
    int ret = reliefos_stat_legacy(path, &st);
    if (ret < 0) {
        return ret;
    }
    return st.type == type ? 0 : -20;
}

/* Defined below: final-symlink-aware helpers used by traversal. */
static int copy_symlink_path(const char *src, const char *dst);
static int remove_path_recursive(const char *path)
{
    struct stat lst;
    struct reliefos_dir_entry *entries;
    /* lstat is essential here: unlinking "/target/bin" must remove the
     * usr-merge symlink itself, never recurse into /usr/bin. */
    if (lstat(path, &lst) < 0) {
        return errno == ENOENT ? 0 : -errno;
    }
    if (S_ISLNK(lst.st_mode) || !S_ISDIR(lst.st_mode)) {
        return unlink(path);
    }
    entries = NULL;
    int ret;
    for (;;) {
        uint32_t count = 0;
        uint32_t removed = 0;
        free(entries);
        ret = installer_list_dir(path, &entries, &count);
        if (ret < 0) {
            goto out;
        }
        if (count == 0) {
            break;
        }
        for (uint32_t i = 0; i < count; ++i) {
            char child[RELIEFOS_FS_PATH_LEN];
            if (name_is_dot(entries[i].name)) {
                continue;
            }
            if (path_join(child, sizeof(child), path, entries[i].name) < 0) {
                ret = -1;
                goto out;
            }
            ret = remove_path_recursive(child);
            if (ret < 0) {
                goto out;
            }
            removed = 1;
        }
        if (!removed) {
            break;
        }
    }
    ret = rmdir(path);
out:
    free(entries);
    return ret;
}

static int copy_dir_recursive(const char *src, const char *dst);
static int copy_file_path(const char *src, const char *dst)
{
    int in_fd = open(src, RELIEFOS_O_RDONLY, 0);
    int out_fd = -1;
    int error = 0;
    char temporary[RELIEFOS_FS_PATH_LEN];
    struct stat source;
    long got = 0;
    uint32_t write_slice = sizeof(copy_buf);
    /* FAT32 extends the ESP chain synchronously under the kernel lock.
     * Bound each transaction so input and painting can run between writes. */
    if (strncmp(dst, INSTALL_ESP_MOUNT "/", sizeof(INSTALL_ESP_MOUNT)) == 0)
        write_slice = COPY_ESP_WRITE_SLICE;
    if (in_fd < 0) {
        return -errno;
    }
    if (fstat(in_fd, &source) < 0) { error = errno; goto done; }
    if (!S_ISREG(source.st_mode)) { error = EINVAL; goto done; }
    const char *slash = strrchr(dst, '/');
    if (!slash) { error = EINVAL; goto done; }
    int n = snprintf(temporary, sizeof(temporary), "%.*s.reliefos-copy-XXXXXX",
                     (int)(slash - dst + 1), dst);
    if (n < 0 || (size_t)n >= sizeof(temporary)) { error = ENAMETOOLONG; goto done; }
    /* Publish only a complete file. In particular, native open may create an
     * inode before a later fd-allocation failure, so never create the final
     * filename directly. Existing files and hard-link aliases stay intact. */
    out_fd = mkstemp(temporary);
    if (out_fd < 0) {
        error = errno;
        goto done;
    }
    show_copy_progress(dst);
    for (;;) {
        got = installer_read_chunk(in_fd, copy_buf, sizeof(copy_buf));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        long written = 0;
        while (written < got) {
            uint32_t chunk = (uint32_t)(got - written);
            if (chunk > write_slice) chunk = write_slice;
            long ret = write(out_fd, copy_buf + written, chunk);
            if (ret < 0 && errno == EINTR) continue;
            if (ret <= 0) {
                error = ret < 0 ? errno : EIO;
                goto done;
            }
            written += ret;
            copy_done_bytes += (uint64_t)ret;
            show_copy_progress(dst);
            if (written < got) (void)sched_yield();
        }
        /* read(2) may return a single 4 KiB slice. Sleeping after every short
         * read turns each slice into a full PIT tick. Yield without a timed
         * delay; progress painting remains throttled independently. */
        (void)sched_yield();
    }
    if (got < 0) { error = errno; goto done; }
    /* The newly created inode may already have the required ownership.
     * Avoid journaling an unchanged owner; always apply the final mode after
     * a possible chown, which can clear the source set-ID bits. */
    struct stat destination;
    if (fstat(out_fd, &destination) < 0 ||
        ((destination.st_uid != source.st_uid || destination.st_gid != source.st_gid) &&
         fchown(out_fd, source.st_uid, source.st_gid) < 0) ||
        fchmod(out_fd, source.st_mode & 07777) < 0 ||
        (!copy_defer_sync && fsync(out_fd) < 0)) {
        error = errno;
        goto done;
    }
    if (close(out_fd) < 0) error = errno;
    out_fd = -1;
    if (!error && rename(temporary, dst) < 0) error = errno;
    if (error) unlink(temporary);
done:
    if (out_fd >= 0) {
        close(out_fd);
        unlink(temporary);
    }
    close(in_fd);
    if (error) printf("[installer.elf] copy %s -> %s failed errno=%d\n", src, dst, error);
    return -error;
}

/* Recreate a symlink with the same literal target.  The Alpine root
 * layout depends on symlinks staying symlinks across installation; copying
 * the target bytes as a directory or regular file is not equivalent. */
static int copy_symlink_path(const char *src, const char *dst)
{
    char target[RELIEFOS_FS_PATH_LEN];
    char temporary[RELIEFOS_FS_PATH_LEN];
    struct stat status;
    ssize_t length;
    if (!src || !dst) return -22;
    length = readlink(src, target, sizeof(target) - 1U);
    if (length < 0) return -errno;
    if (length >= (ssize_t)sizeof(target) - 1U) return -36;
    target[length] = 0;
    if (lstat(src, &status) < 0) return -errno;
    const char *slash = strrchr(dst, '/');
    if (!slash) return -EINVAL;
    int n = snprintf(temporary, sizeof(temporary), "%.*s.reliefos-link-XXXXXX",
                     (int)(slash - dst + 1), dst);
    if (n < 0 || (size_t)n >= sizeof(temporary)) return -ENAMETOOLONG;
    int fd = mkstemp(temporary);
    if (fd < 0) return -errno;
    int error = close(fd) < 0 ? errno : 0;
    if (unlink(temporary) < 0 && !error) error = errno;
    if (error) return -error;
    if (symlink(target, temporary) < 0) return -errno;
    if (lchown(temporary, status.st_uid, status.st_gid) < 0 ||
        rename(temporary, dst) < 0) {
        int error = errno;
        unlink(temporary);
        return -error;
    }
    return 0;
}

static int copy_dir_recursive(const char *src, const char *dst)
{
    struct reliefos_dir_entry *entries = NULL;
    uint32_t count = 0;
    int ret;
    ret = installer_list_dir(src, &entries, &count);
    if (ret < 0) {
        printf("[installer.elf] list source dir %s ret=%d\n", src, ret);
        goto out;
    }
    for (uint32_t i = 0; i < count; ++i) {
        char src_child[RELIEFOS_FS_PATH_LEN];
        char dst_child[RELIEFOS_FS_PATH_LEN];
        if (name_is_dot(entries[i].name)) {
            continue;
        }
        if (path_join(src_child, sizeof(src_child), src, entries[i].name) < 0 ||
            path_join(dst_child, sizeof(dst_child), dst, entries[i].name) < 0) {
            set_status(T("Installation failed"), T("Copy path is too long"));
            printf("[installer.elf] copy path too long src=%s dst=%s\n", src, dst);
            ret = -1;
            goto out;
        }
        if (entries[i].type == RELIEFOS_FS_TYPE_DIR) {
            ret = installer_mkdir(dst_child);
            if (ret == -17) {
                struct reliefos_stat dst_st;
                ret = reliefos_stat_legacy(dst_child, &dst_st);
                if (ret == 0 && dst_st.type == RELIEFOS_FS_TYPE_DIR) {
                    ret = 0;
                } else if (ret == 0) {
                    ret = -20;
                } else {
                    printf("[installer.elf] stat existing dir %s ret=%d\n", dst_child, ret);
                }
            }
            if (ret < 0) {
                printf("[installer.elf] mkdir %s ret=%d\n", dst_child, ret);
                goto out;
            }
            ret = copy_dir_recursive(src_child, dst_child);
            if (ret < 0) {
                printf("[installer.elf] recurse copy %s -> %s ret=%d\n",
                       src_child, dst_child, ret);
                goto out;
            }
        } else if (entries[i].type == RELIEFOS_FS_TYPE_FILE) {
            ret = copy_file_path(src_child, dst_child);
            if (ret < 0) {
                printf("[installer.elf] copy %s -> %s ret=%d\n", src_child, dst_child, ret);
                goto out;
            }
        } else if (entries[i].type == RELIEFOS_FS_TYPE_SYMLINK) {
            ret = copy_symlink_path(src_child, dst_child);
            if (ret < 0) {
                printf("[installer.elf] symlink %s -> %s ret=%d\n", src_child, dst_child, ret);
                goto out;
            }
        }
        if (entries[i].type != RELIEFOS_FS_TYPE_DIR) {
            ++copy_done;
            show_copy_progress(dst_child);
        }
    }
    struct stat directory_mode;
    if (stat(src, &directory_mode) < 0) { ret = -errno; goto out; }
    int set_owner = 1, set_mode = 1;
    if (copy_fresh_root) {
        struct stat destination;
        if (lstat(dst, &destination) < 0) { ret = -errno; goto out; }
        if (!S_ISDIR(destination.st_mode)) { ret = -ENOTDIR; goto out; }
        set_owner = destination.st_uid != directory_mode.st_uid ||
                    destination.st_gid != directory_mode.st_gid;
        /* An ownership change can clear set-ID bits even if the old mode
         * matched. Restore the requested mode after every actual chown. */
        set_mode = set_owner ||
                   (destination.st_mode & 07777) != (directory_mode.st_mode & 07777);
    }
    if ((set_owner && chown(dst, directory_mode.st_uid, directory_mode.st_gid) < 0) ||
        (set_mode && chmod(dst, directory_mode.st_mode & 07777) < 0)) {
        ret = -errno;
    } else {
        ++copy_done;
        show_copy_progress(dst);
        ret = 0;
    }
out:
    free(entries);
    return ret;
}
/** @brief Scope batching to one exclusively owned newly formatted root copy. */
static int copy_root_payload(const char *source, const char *target, int fresh)
{
    uint8_t saved_defer = copy_defer_sync;
    uint8_t saved_fresh = copy_fresh_root;
    copy_defer_sync = fresh != 0;
    copy_fresh_root = fresh != 0;
    int result = copy_dir_recursive(source, target);
    copy_fresh_root = saved_fresh;
    copy_defer_sync = saved_defer;
    return result;
}
/**
 * @brief Complete the Linux filesystem durability barrier on an owned root fd.
 * The borrowed path is the already-mounted fresh target. syncfs flushes all
 * files, unlike fsync of a directory, and reports storage errors before boot
 * publication. The descriptor is always closed; no process-global sync call.
 */
static int sync_target_root(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -errno;
    int result = syncfs(fd) < 0 ? -errno : 0;
    if (close(fd) < 0 && !result) result = -errno;
    return result;
}

/** @brief Publish loaders only after the newly copied root is durably synchronized. */
static int install_boot_after_root_sync(const char *root,
                                       const struct reliefos_boot_install_options *boot)
{
    show_progress(95, T("Synchronizing target filesystem"), root);
    int result = sync_target_root(root);
    if (result) return result;
    fprintf(stderr, "[installer.elf] root filesystem synchronized before boot publication\n");
    show_progress(96, T("Installing bootloaders"), INSTALL_ESP_MOUNT);
    return reliefos_boot_install_instance_at_root(boot, root, INSTALL_ESP_VOLUME);
}

/** @brief Keep the existing worker responsive while allocating the swapfile.
 * @param done Bytes written. @param total Nonzero requested byte count.
 * @param context Borrowed last-presentation timestamp.
 */
static void installer_swap_progress(uint64_t done,uint64_t total,void *context)
{
    unsigned long *last=context,now=reliefos_uptime_ms();
    if (now-*last<COPY_PRESENT_INTERVAL_MS && done<total) return;
    *last=now;
    show_progress(91 + (uint32_t)(done * 3u / total), T("Creating swapfile"), T("Writing allocated space"));
}

/** @brief Complete the new root, synchronize it, then publish selected loaders. */
static int finish_payload_ordered(void)
{
    const char *root = fresh_root_payload();
    int ret = 0;
    /* The formatter has already populated ext4. The native ext3 formatter
     * creates an empty filesystem and still needs the mounted copy. */
    if (installer_root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3) {
        show_progress(35, T("Copying system files"), INSTALL_ROOT_MOUNT);
        ret = copy_root_payload(root, INSTALL_ROOT_MOUNT, 1);
    }
    if (!ret) {
        show_progress(90, T("Configuring installed system"), INSTALL_ROOT_MOUNT);
        if (installer_setup_write(&setup, INSTALL_ROOT_MOUNT) < 0) {
            ret = -errno;
            set_status(T("Account setup failed"), strerror(errno));
        }
    }
    if (!ret) {
        unsigned long last = 0;
        if (setup.swap_enabled) show_progress(91, T("Creating swapfile"), INSTALL_ROOT_MOUNT);
        ret = installer_swap_prepare_fs(INSTALL_ROOT_MOUNT,installer_root_uuid,installer_esp_uuid,
                                      installer_root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3 ? "ext3" : "ext4",
                                      setup.swap_enabled ? setup.swap_size_mib : 0,
                                      installer_swap_progress,&last);
    }
    if (ret < 0) {
        printf("[installer.elf] root payload copy failed src=%s dst=%s ret=%d\n",
               root, INSTALL_ROOT_MOUNT, ret);
        return ret;
    }
    struct reliefos_boot_install_options boot = installer_boot_options();
    ret = install_boot_after_root_sync(INSTALL_ROOT_MOUNT, &boot);
    if (ret < 0) {
        printf("[installer.elf] ESP payload copy failed src=%s dst=%s ret=%d\n",
               INSTALL_ESP_PAYLOAD, INSTALL_ESP_MOUNT, ret);
        return ret;
    }

    /* The root payload normally creates this empty directory.  Verify it
     * explicitly and make the operation idempotent for filesystems that keep
     * an end-marker or directory cache across the preceding copy. */
    {
        const char *state_path = TARGET_VAR_LIB_RELIEFOS;
        struct reliefos_stat state_st;
        ret = reliefos_stat_legacy(state_path, &state_st);
        if (ret == 0) {
            if (state_st.type == RELIEFOS_FS_TYPE_DIR) {
                return 0;
            }
            printf("[installer.elf] target state has wrong type=%u path=%s\n",
                   state_st.type, state_path);
            ret = remove_path_recursive(state_path);
            if (ret < 0) {
                printf("[installer.elf] remove wrong target state %s ret=%d\n",
                       state_path, ret);
                return ret;
            }
        } else if (ret != -2) {
            printf("[installer.elf] stat target state %s ret=%d\n", state_path, ret);
            return ret;
        }
        ret = installer_mkdir(state_path);
        if (ret == -17) {
            ret = reliefos_stat_legacy(state_path, &state_st);
            if (ret == 0 && state_st.type == RELIEFOS_FS_TYPE_DIR) {
                return 0;
            }
            printf("[installer.elf] verify existing target state %s ret=%d type=%u\n",
                   state_path, ret, ret == 0 ? state_st.type : 0u);
            return ret < 0 ? ret : -20;
        }
        if (ret < 0) {
            printf("[installer.elf] mkdir target state %s ret=%d\n", state_path, ret);
        }
        return ret;
    }
}

/* Return the exact installed profile; the marker is data, never shell code. */
static int desktop_profile(const char *root)
{
    char path[RELIEFOS_FS_PATH_LEN], text[16];
    if (path_join(path, sizeof(path), root, "/etc/reliefos/desktop-backend") < 0)
        return -ENAMETOOLONG;
    FILE *stream = fopen(path, "r");
    if (!stream) return -errno;
    size_t length = fread(text, 1, sizeof(text) - 1, stream);
    int error = ferror(stream);
    fclose(stream);
    if (error) return -EIO;
    text[length] = 0;
    if ((length == 5 && !memcmp(text, "xorg\n", 5)) ||
        (length == 4 && !memcmp(text, "xorg", 4))) return 0;
    if ((length == 8 && !memcmp(text, "console\n", 8)) ||
        (length == 7 && !memcmp(text, "console", 7))) return 1;
    return -EINVAL;
}

static int check_payload_paths(const char *root, const char *const *paths,
                               uint32_t count, int type)
{
    for (uint32_t i = 0; i < count; ++i) {
        char path[RELIEFOS_FS_PATH_LEN];
        int ret = path_join(path, sizeof(path), root, paths[i]);
        if (ret >= 0) ret = path_has_type(path, type);
        if (ret < 0) {
            set_status(T("Installation media is incomplete"), ret == -ENAMETOOLONG ? root : path);
            return ret;
        }
    }
    return 0;
}

static int check_payload_required(const char *root)
{
    static const char *const root_dirs[] = {
        RELIEFOS_LAYOUT_ETC_RELIEFOS, RELIEFOS_LAYOUT_VAR_LIB_RELIEFOS,
        RELIEFOS_LAYOUT_USR_LIB, RELIEFOS_LAYOUT_RELIEFOS_LIB,
        RELIEFOS_LAYOUT_RELIEFOS_APPS, RELIEFOS_LAYOUT_RELIEFOS_DOC,
        RELIEFOS_LAYOUT_RELIEFOS_FONTS, RELIEFOS_LAYOUT_RELIEFOS_RESOURCES,
        RELIEFOS_LAYOUT_LICENSES, RELIEFOS_LAYOUT_ETC_SSL_CERTS,
    };
    static const char *const root_files[] = {
        RELIEFOS_LAYOUT_LIB "/ld-musl-x86_64.so.1",
        RELIEFOS_LAYOUT_LIB "/libc.so", RELIEFOS_LAYOUT_LIB "/libmimalloc.so.3",
        RELIEFOS_PATH_LIBRELIEFOS, "/usr/lib/leonos/libleonos.so.2",
    };
    static const char *const boot_dirs[] = {"/grub", "/reliefos", "/leonos"};
    static const char *const boot_files[] = {
        "/reliefos/kernel.sys", "/leonos/kernel.sys", "/grub/grub.cfg",
    };
    int ret = check_payload_paths(root, root_dirs,
        sizeof(root_dirs) / sizeof(root_dirs[0]), RELIEFOS_FS_TYPE_DIR);
    if (!ret) ret = check_payload_paths(root, root_files,
        sizeof(root_files) / sizeof(root_files[0]), RELIEFOS_FS_TYPE_FILE);
    if (!ret) ret = check_payload_paths(INSTALL_ESP_PAYLOAD, boot_dirs,
        sizeof(boot_dirs) / sizeof(boot_dirs[0]), RELIEFOS_FS_TYPE_DIR);
    if (!ret) ret = check_payload_paths(INSTALL_ESP_PAYLOAD, boot_files,
        sizeof(boot_files) / sizeof(boot_files[0]), RELIEFOS_FS_TYPE_FILE);
    if (!ret && !setup.skip_uefi) {
        const char *const efi[] = {"/EFI/BOOT/BOOTX64.EFI"};
        ret = check_payload_paths(INSTALL_ESP_PAYLOAD, efi, 1, RELIEFOS_FS_TYPE_FILE);
    }
    return ret;
}

static int check_profile_payload_required(const char *root, int console)
{
    static const char *const package_files[] = {
        "/lib/apk/db/installed", "/etc/apk/world",
        "/usr/share/reliefos/apk/repository/packages.adb",
    };
    int ret = check_payload_required(root);
    if (!ret) ret = check_payload_paths(root, package_files,
        sizeof(package_files) / sizeof(package_files[0]), RELIEFOS_FS_TYPE_FILE);
    if (!ret && desktop_profile(root) != (console ? 1 : 0)) {
        set_status(T("Installation media is incomplete"), root);
        ret = -EINVAL;
    }
    return ret;
}

static int check_install_payload_required(void)
{
    const char *root = fresh_root_payload();
    int ret = check_profile_payload_required(root, setup.desktop == INSTALLER_DESKTOP_CONSOLE);
    if (!ret && setup.desktop == INSTALLER_DESKTOP_XFCE) {
        static const char *const files[] = {
            "/usr/bin/startxfce4", "/usr/bin/xfce4-session", "/usr/bin/xfce4-terminal",
            "/usr/bin/dbus-run-session", "/etc/X11/Xsession",
        };
        ret = check_payload_paths(root, files, sizeof(files) / sizeof(files[0]), RELIEFOS_FS_TYPE_FILE);
    }
    return ret;
}
static int write_target_locale(void)
{
    return write_locale_setting(TARGET_ETC_RELIEFOS "/locale.conf", language_selection()) == 0
        ? 0 : -errno;
}

/* Console colors come from the boot payload; setup selects only the locale. */
static int write_target_preferences(void)
{
    if (install_mode == INSTALL_MODE_FRESH) {
        return write_target_locale();
    }
    return 0;
}

static void finish_install(int ret,
                           const char *prefix)
{
    install_running = 0;
    page = PAGE_FINISH;
    if (ret < 0) {
        printf("[installer.elf] %s ret=%d\n", prefix ? prefix : "install failed", ret);
        install_success = 0;
        set_error_status(prefix, ret);
        progress_value = 0;
    } else {
        fprintf(stderr, "[installer.elf] %s completed successfully\n",
               install_mode == INSTALL_MODE_UPDATE ? "update" : "installation");
        printf("[installer.elf] %s completed successfully\n",
               install_mode == INSTALL_MODE_UPDATE ? "update" : "installation");
        fflush(stdout);
        install_success = 1;
        progress_value = 100;
        set_status(install_mode == INSTALL_MODE_UPDATE
                       ? T("Update completed successfully")
                       : T("Installation completed successfully"),
                   T("Press Restart to boot from the installed disk."));
    }
    if (installer_tty_mode) {
        if (ret < 0) {
            printf(T("\n%s (error %d)\n"), prefix ? prefix : T("Install failed"), ret);
        } else {
            puts(T("\nInstallation completed successfully."));
            puts(T("Remove the installation media before rebooting."));
        }
    }
    refresh_ui();
}

/**
 * @brief Check the private marker that pacman has downloaded and verified all packages.
 * @param work Borrowed installer state directory, unique to this invocation.
 * @return Nonzero if the package download phase has completed.
 */
static int installer_online_downloaded(const char *work)
{
    char marker[RELIEFOS_FS_PATH_LEN];
    int n = snprintf(marker, sizeof(marker), "%s/packages-downloaded", work);
    return n >= 0 && (size_t)n < sizeof(marker) && access(marker, F_OK) == 0;
}

/**
 * @brief Run an online helper and publish the current phase to both frontends.
 * @param operation Fixed helper subcommand; install reports the download milestone.
 * @param work Borrowed installer state directory.
 * @param progress Initial progress value.
 * @param message Initial localized display label.
 * @return Zero for a completed stage, or negative errno on failure.
 */
static int installer_online_run(const char *operation, const char *work,
                                uint32_t progress, const char *message)
{
    static const char helper[] = "/usr/libexec/reliefos/arch-online-install";
    const char *desktop = setup.desktop == INSTALLER_DESKTOP_CONSOLE ? "console"
        : setup.desktop == INSTALLER_DESKTOP_XFCE ? "xfce" : "icewm";
    const char *locale = language_options[language_selection()].locale;
    char *const argv[] = {(char *)helper, (char *)operation, (char *)work, (char *)desktop,
                          setup.geo_mirror ? (char *)"geo" : (char *)"automatic",
                          (char *)INSTALL_ROOT_MOUNT, (char *)locale,
                          setup.timezone[0] ? setup.timezone : (char *)"Etc/UTC", NULL};
    pid_t child;
    int status;
    unsigned long start = reliefos_uptime_ms();
    int downloading = text_eq(operation, "install");
    show_progress(progress, message, "");
    int result = posix_spawn(&child, helper, NULL, NULL, argv, environ);
    if (result) return -result;
    for (;;) {
        pid_t pid = waitpid(child, &status, WNOHANG);
        if (pid == child) break;
        if (pid < 0 && errno == EINTR) continue;
        if (pid < 0) return -errno;
        if (downloading && installer_online_downloaded(work)) {
            downloading = 0;
            progress = 55;
            message = T("Installing packages");
            start = reliefos_uptime_ms();
        }
        char detail[96];
        snprintf(detail, sizeof(detail), T("Elapsed time: %lu s"), (reliefos_uptime_ms() - start) / 1000);
        show_progress(progress, message, detail);
        nanosleep(&(struct timespec){.tv_sec = 1}, NULL);
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
    fprintf(stderr, "[installer.elf] online stage %s failed (wait status %#x)\n", operation, (unsigned)status);
    return -EIO;
}

/** @brief Load the package capacity estimate created by the signed preflight. */
static int installer_online_capacity(const char *work, struct installer_capacity *capacity)
{
    char path[128], trailing;
    snprintf(path, sizeof(path), "%s/root-bytes", work);
    FILE *file = fopen(path, "r");
    if (!file) return -errno;
    uint64_t bytes;
    int result = fscanf(file, "%" SCNu64 " %c", &bytes, &trailing) == 1 && bytes ? 0 : -EINVAL;
    if (fclose(file) < 0 && !result) result = -errno;
    if (!result) {
        /* Leave room for the new kernel pair, GRUB and future kernel updates. */
        *capacity = (struct installer_capacity){.root_bytes = bytes, .boot_bytes = 256ULL * 1024 * 1024};
    }
    if (!result && setup.swap_enabled) result = installer_capacity_add_swap(capacity, setup.swap_size_mib);
    return result;
}

/** @brief Read the verified bundle selected by the installer on the target filesystem. */
static int installer_online_bundle(const char *work, char release[32], char path[256])
{
    char record[128], digest[65], trailing;
    snprintf(record, sizeof(record), "%s/kernel", work);
    FILE *file = fopen(record, "r");
    if (!file) return -errno;
    int fields = fscanf(file, "%31s %64s %c", release, digest, &trailing);
    if (fclose(file) < 0) return -errno;
    if (fields != 2 || strlen(digest) != 64 || strspn(digest, "0123456789abcdef") != 64 ||
        strspn(release, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._+-") != strlen(release) ||
        release[0] == '.') return -EINVAL;
    snprintf(path, 256, INSTALL_ROOT_MOUNT "/.reliefos/kernel-bundles/%s/%s", release, digest);
    return 0;
}

/** @brief Install packages, configure the new root and publish its own checked kernel bundle. */
static int installer_online_transaction(const char *work, const char **failure)
{
    struct reliefos_boot_install_options boot = installer_boot_options();
    struct reliefos_boot_install_options medium = boot;
    medium.source = "/run/reliefosmedia";
    struct stat live, media;
    *failure = T("Could not identify the installation medium");
    if (stat("/", &live) < 0 || stat(medium.source, &media) < 0) return -errno;
    if (live.st_dev == media.st_dev) return -EXDEV;
    *failure = T("Boot installation checks failed");
    int result = reliefos_boot_validate_assets(&boot);
    if (!result) result = installer_boot_disk_preflight(&medium);
    if (result) return result;

    *failure = T("Account setup failed");
    if (reliefos_account_seed_check("/", setup.username) < 0) return -errno;
    if (setup.swap_enabled) {
        *failure = T("Invalid swap size");
        if (!installer_swap_size_valid(setup.swap_size_mib)) return -EINVAL;
        *failure = T("Swap requires an AHCI disk");
        result = installer_swap_storage_supported(boot.disk_path);
        if (result) return result;
    }

    *failure = T("Could not verify online repositories or installation settings");
    result = installer_online_run("prepare", work, 3, T("Checking signed package repositories"));
    struct installer_capacity capacity;
    if (!result) result = installer_online_capacity(work, &capacity);
    if (result) return result;
    *failure = T("Could not prepare target filesystems");
    show_progress(10, T("Preparing target disk"), boot.disk_path);
    result = installer_mount_targets(boot.disk_path, &capacity);
    if (result) return result;
    *failure = T("Boot installation checks failed");
    result = reliefos_boot_validate_target(&boot);
    if (result) return result;

    result = installer_online_run("install", work, 32, T("Downloading packages"));
    if (result) {
        *failure = installer_online_downloaded(work) ? T("Package installation failed")
                                                     : T("Package download failed");
        return result;
    }
    *failure = T("Could not configure installed system");
    result = installer_online_run("configure", work, 83, T("Configuring installed system"));
    char bundle[256], release[32];
    if (!result) result = installer_online_bundle(work, release, bundle);
    if (result) return result;

    *failure = T("Account setup failed");
    if (installer_setup_write(&setup, INSTALL_ROOT_MOUNT) < 0) return -errno;
    *failure = T("Could not save installed preferences");
    result = write_target_preferences();
    if (result) return result;
    if (setup.swap_enabled) {
        *failure = T("Selected system does not support swap");
        result = installer_swap_bundle_supported(bundle);
        if (result) return result;
    }
    *failure = T("Could not configure target filesystems");
    unsigned long last = 0;
    result = installer_swap_prepare_fs(INSTALL_ROOT_MOUNT, installer_root_uuid, installer_esp_uuid,
        installer_root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3 ? "ext3" : "ext4",
        setup.swap_enabled ? setup.swap_size_mib : 0, installer_swap_progress, &last);
    if (result) return result;

    *failure = T("Could not synchronize target filesystem");
    show_progress(95, T("Synchronizing target filesystem"), INSTALL_ROOT_MOUNT);
    result = sync_target_root(INSTALL_ROOT_MOUNT);
    if (result) return result;
    *failure = T("Boot installation checks failed");
    show_progress(96, T("Installing bootloaders"), INSTALL_ESP_MOUNT);
    return reliefos_boot_install_instance_release(&boot, bundle, INSTALL_ESP_VOLUME, release);
}

/** @brief Hold the live-media install lock for all checks and disk changes. */
static int perform_online_install(const char **failure)
{
    *failure = T("Could not create installer state");
    int lock = open("/run/reliefos-online.lock", O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return -errno;
    struct flock exclusive = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    int result;
    if (fcntl(lock, F_SETLK, &exclusive) < 0) {
        result = -errno;
        if (result == -EACCES || result == -EAGAIN) {
            *failure = T("Another installation is already running");
            result = -EBUSY;
        }
    } else {
        char work[] = "/run/reliefos-online.XXXXXXXX";
        if (!mkdtemp(work)) result = -errno;
        else {
            result = installer_online_transaction(work, failure);
            char *const args[] = {(char *)"rm", (char *)"-rf", (char *)"--", work, NULL};
            pid_t pid;
            if (posix_spawn(&pid, "/usr/bin/rm", NULL, NULL, args, environ) == 0)
                while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        }
    }
    close(lock);
    return result;
}

/** @brief Run the confirmed installation and update progress/completion state.
 * @return Zero on success, or the original negative errno on failure.
 */
int perform_install(void)
{
    int ret;
    if (install_mode != INSTALL_MODE_FRESH || !confirmation_ok()) {
        finish_install(-EPERM, T("Installation has not been confirmed"));
        return -EPERM;
    }
    if (!partition_draft.loaded || (ret = installer_plan_check(&partition_draft)) != 0) {
        if (!partition_draft.loaded) ret = partition_draft_error ? partition_draft_error : -ENODEV;
        finish_install(ret, T("Target disk changed; review the installation plan again"));
        return ret;
    }
    if (!installer_partition_plan_valid()) {
        finish_install(-EINVAL, T("Invalid partition plan"));
        return -EINVAL;
    }
    if (!installer_setup_valid(&setup)) {
        finish_install(-EINVAL, T("Invalid installation settings"));
        return -EINVAL;
    }
    if (selected_disk < 0 || (uint32_t)selected_disk >= disk_count) {
        finish_install(-ENODEV, T("Invalid installation settings"));
        return -ENODEV;
    }
    install_running = 1;
    install_success = 0;
    page = PAGE_PROGRESS;
    copy_total = 0;
    copy_done = 0;
    copy_total_bytes = 0;
    copy_done_bytes = 0;

    if (installer_online_media()) {
        const char *failure;
        ret = perform_online_install(&failure);
        explicit_bzero(setup.password, sizeof(setup.password));
        explicit_bzero(setup.password_confirm, sizeof(setup.password_confirm));
        explicit_bzero(setup.root_password, sizeof(setup.root_password));
        explicit_bzero(setup.root_password_confirm, sizeof(setup.root_password_confirm));
        finish_install(ret, failure);
        return ret;
    }

    /* Validate the chosen root before mounting/formatting the destination. A
     * missing optional payload must never erase a disk or silently install Xorg. */
    ret = check_install_payload_required();
    if (ret < 0) {
        finish_install(ret, T("Payload check failed"));
        return ret;
    }
    if (reliefos_account_seed_check(fresh_root_payload(), setup.username) < 0) {
        ret = -errno;
        finish_install(ret, ret == -EEXIST ? T("User name or ID conflicts with a system account")
                                         : T("Account setup failed"));
        return ret;
    }

    if (setup.swap_enabled) {
        if (!installer_swap_size_valid(setup.swap_size_mib)) {
            finish_install(-EINVAL,T("Invalid swap size"));return -EINVAL;
        }
        ret=installer_swap_bundle_supported(fresh_root_payload());
        if (ret) {finish_install(ret,T("Selected system does not support swap"));return ret;}
        ret=installer_swap_storage_supported(disks[selected_disk].path);
        if (ret) {finish_install(ret,T("Swap requires an AHCI disk"));return ret;}
    }

    struct reliefos_boot_install_options boot = installer_boot_options();
    ret = reliefos_boot_validate_payload(&boot);
    if (!ret) ret = installer_boot_disk_preflight(&boot);
    if (ret < 0) { finish_install(ret, T("Boot installation checks failed")); return ret; }

    show_progress(2, T("Scanning installation payload"), T("Root and boot partitions"));
    struct installer_capacity capacity;
    ret = installer_capacity_measure(fresh_root_payload(), INSTALL_ESP_PAYLOAD,
                                     !setup.skip_bios, !setup.skip_uefi, &capacity);
    if (ret < 0) {
        finish_install(ret, T("Payload scan failed"));
        return ret;
    }
    copy_total = capacity.root_inodes;
    copy_total_bytes = capacity.root_data_bytes;
    if (setup.swap_enabled) ret = installer_capacity_add_swap(&capacity, setup.swap_size_mib);
    if (ret < 0) {
        finish_install(ret, T("Invalid swap size"));
        return ret;
    }

    show_progress(10, T("Preparing target disk"), disks[selected_disk].path);
    ret = installer_mount_targets(disks[selected_disk].path, &capacity);
    if (ret < 0) {
        finish_install(ret, T("Could not prepare target filesystems"));
        return ret;
    }

    ret = reliefos_boot_validate_target(&boot);
    if (ret < 0) { finish_install(ret, T("Boot installation checks failed")); return ret; }

    ret = finish_payload_ordered();
    if (ret < 0) {
        finish_install(ret, T("Copy failed"));
        return ret;
    }

    explicit_bzero(setup.password, sizeof(setup.password));
    explicit_bzero(setup.password_confirm, sizeof(setup.password_confirm));
    explicit_bzero(setup.root_password, sizeof(setup.root_password));
    explicit_bzero(setup.root_password_confirm, sizeof(setup.root_password_confirm));
    show_progress(98, T("Saving installed preferences"), INSTALL_ROOT_MOUNT);
    ret = write_target_preferences();
    if (!ret) {
        show_progress(99, T("Synchronizing target filesystem"), INSTALL_ROOT_MOUNT);
        ret = sync_target_root(INSTALL_ROOT_MOUNT);
    }
    if (ret < 0) {
        finish_install(ret, T("Could not save installed preferences"));
        return ret;
    }

    show_progress(100, T("Installation completed successfully"), T("Target disk is ready."));
    finish_install(0, "");
    return 0;
}
