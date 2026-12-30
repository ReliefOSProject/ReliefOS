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
#include "installer_setup.h"
#include "installer_partitions.h"
#include "installer_plan.h"
#include "installer_capacity.h"
#include "installer_swap.h"
#include "../../auth/standard_accounts.h"
#include "install_ops.h"
#include "model.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <libintl.h>
#include <poll.h>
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
struct installer_package_progress package_progress;
uint8_t install_success;
int reboot_error;
uint8_t install_running;
uint8_t installer_tty_mode;
static uint32_t tty_last_progress = 0xffffffffu;
static char tty_last_status[128];
static void show_progress(uint32_t value, const char *status, const char *detail);
static char installer_root_uuid[37], installer_esp_uuid[37];
static uint32_t installer_root_filesystem = RELIEFOS_BLOCK_FILESYSTEM_EXT4;

int installer_boot_entry_path(char *path, uint32_t capacity)
{
    if (!path || !capacity || !installer_root_uuid[0]) return -EINVAL;
    int n = snprintf(path, capacity, "/EFI/ReliefOS/%s/grubx64.efi", installer_root_uuid);
    return n < 0 || (uint32_t)n >= capacity ? -ENAMETOOLONG : 0;
}

static unsigned long boot_last_present;

/** @brief Limit GUI redraws during boot installation while keeping event processing live. */
static void installer_boot_progress(void *context)
{
    unsigned long *last = context;
    unsigned long now = reliefos_uptime_ms();
    if (now - *last >= INSTALLER_PRESENT_INTERVAL_MS) { refresh_ui(); *last = now; }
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
    /* The status line is the only account of why an install stopped,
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

void set_disk_select_status(void)
{
    set_status(T("Select the target disk"),
               T("Automatic mode replaces its partition table; manual mode can preserve other partitions."));
}

void format_disk_line(char *buf, uint32_t cap,
                      const struct reliefos_block_disk_info *disk)
{
    if (!disk) {
        copy_text(buf, cap, "");
        return;
    }
    char description[128];
    installer_model_format_disk_line(description, sizeof(description), disk->id, disk->name,
                                    disk->sector_count, disk->sector_size);
    snprintf(buf, cap, "%s  %s%s", disk->path,
        installer_storage_is_usb(disk->path) > 0 ? "[USB]  " : "", description);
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

void installer_partition_discard(void)
{
    installer_plan_dispose(&partition_draft);
    partition_draft_error = -ESTALE;
    partition_count = 0;
    selected_partition = installer_root_partition = installer_esp_partition = -1;
    installer_partition_table_replaced = 0;
    setup.format_esp = 0;
    reset_confirm();
}

void installer_partition_reset(void)
{
    installer_partition_discard();
    partition_draft_error = 0;
    installer_partition_auto = 1;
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
    if (index >= 0 && installer_swap_storage_supported(disks[index].path) != 0)
        setup.swap_enabled = false;
    installer_partition_reset();
    return partition_draft_error;
}

void refresh_partitions(void)
{
    if (selected_disk < 0 || (uint32_t)selected_disk >= disk_count) {
        installer_partition_reset(); return;
    }
    if (!partition_draft.loaded || strcmp(partition_draft.disk.path, disks[selected_disk].path)) {
        uint8_t automatic = installer_partition_auto;
        installer_partition_reset();
        installer_partition_auto = automatic;
        return;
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
                        partitions[i].filesystem != RELIEFOS_BLOCK_FILESYSTEM_NTFS &&
                        partitions[i].sector_count >= 128ULL * 2048ULL;
        if ((int32_t)partitions[i].index == installer_esp_partition)
            esp_seen = partitions[i].gpt_type == RELIEFOS_BLOCK_GPT_ESP &&
                       partitions[i].filesystem != RELIEFOS_BLOCK_FILESYSTEM_NTFS &&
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
    if (!ret && install_running) ret = -EPERM;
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
    "none,filetype,extents,dir_index,sparse_super,metadata_csum,64bit,flex_bg," \
    "has_journal,large_file,huge_file,extra_isize"

/** @brief Format an unmounted ext4 partition for the package transaction. */
static int installer_format_ext4(const char *device)
{
    char *argv[] = { (char *)"mkfs.ext4", (char *)"-F",
                           (char *)"-b", (char *)"4096",
                           (char *)"-I", (char *)"256",
                           (char *)"-i", (char *)"16384",
                           (char *)"-O", (char *)INSTALLER_MKFS_EXT4_FEATURES,
                           (char *)"-E", (char *)"no_copy_xattrs,nodiscard,lazy_itable_init=1,lazy_journal_init=0",
                           (char *)device, NULL };
    uint32_t progress = 14;
    const char *message = T("Formatting root filesystem");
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

static int installer_target_error(const char *stage, const char *path, int result)
{
    if (result < 0)
        fprintf(stderr, "[installer.elf] target preparation stage=%s path=%s ret=%d (%s)\n",
                stage, path, result, strerror(-result));
    return result;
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
    int ret;
    if (!disk_path || !esp_path || !root_path || !root_filesystem) return -EINVAL;
    *root_filesystem = RELIEFOS_BLOCK_FILESYSTEM_UNKNOWN;
    if (installer_partition_auto) {
        struct reliefos_block_disk_info info;
        struct installer_partition_plan plan;
        ret = reliefos_block_get_info(disk_path, &info);
        if (ret) return installer_target_error("read-disk-geometry", disk_path, ret);
        ret = installer_partition_plan_default(&info, installer_boot_modes(), &plan);
        if (ret) return installer_target_error("plan-default-layout", disk_path, ret);
        ret = installer_capacity_check(capacity, plan.root.sector_count, plan.esp.sector_count);
        if (ret) return installer_target_error("check-capacity", disk_path, ret);
        if (partition_draft.loaded) {
            ret = installer_plan_check(&partition_draft);
            if (ret) return installer_target_error("revalidate-disk", disk_path, ret);
        }
        ret = installer_partition_apply_default(disk_path, &plan);
        if (ret) return installer_target_error("apply-default-layout", disk_path, ret);
        esp = plan.esp.index;
        root = plan.root.index;
        /* Format through the partition nodes after the GPT reread. */
        ret = reliefos_block_partition_path(disk_path, esp, esp_path, esp_cap);
        if (ret) return installer_target_error("resolve-esp-path", disk_path, ret);
        ret = reliefos_block_partition_path(disk_path, root, root_path, root_cap);
        if (ret) return installer_target_error("resolve-root-path", disk_path, ret);
        ret = installer_wait_partition_nodes(esp_path, root_path);
        if (ret) return installer_target_error("wait-for-partitions", disk_path, ret);
        ret = reliefos_block_format(esp_path, RELIEFOS_BLOCK_FILESYSTEM_FAT32, "RELIEFOS");
        if (ret) return installer_target_error("format-esp", esp_path, ret);
        *root_filesystem = RELIEFOS_BLOCK_FILESYSTEM_EXT4;
        ret = installer_format_ext4(root_path);
        if (ret) return installer_target_error("format-root", root_path, ret);
        ret = reliefos_block_partition_uuid(disk_path, root, installer_root_uuid);
        if (ret) return installer_target_error("read-root-partuuid", root_path, ret);
        ret = reliefos_block_partition_uuid(disk_path, esp, installer_esp_uuid);
        return installer_target_error("read-esp-partuuid", esp_path, ret);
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
        if (ret) return installer_target_error("apply-custom-layout", disk_path, ret);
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
    if (esp == UINT32_MAX || root == UINT32_MAX || esp == root)
        return installer_target_error("find-selected-partitions", disk_path, -ENOENT);
    if (parts[esp].gpt_type != RELIEFOS_BLOCK_GPT_ESP ||
        parts[root].gpt_type != RELIEFOS_BLOCK_GPT_LINUX) return -EINVAL;
    if (parts[esp].filesystem == RELIEFOS_BLOCK_FILESYSTEM_NTFS ||
        parts[root].filesystem == RELIEFOS_BLOCK_FILESYSTEM_NTFS) return -EPERM;
    if (parts[esp].sector_count < 2048u ||
        parts[root].sector_count < 128ULL * 2048ULL) return -ENOSPC;
    ret = installer_capacity_check(capacity, parts[root].sector_count, parts[esp].sector_count);
    if (ret) return ret;
    copy_text(esp_path, esp_cap, parts[esp].path);
    copy_text(root_path, root_cap, parts[root].path);
    ret = installer_wait_partition_nodes(esp_path, root_path);
    if (ret) return installer_target_error("wait-for-partitions", disk_path, ret);
    if (setup.format_esp) {
        ret = reliefos_block_format(esp_path, RELIEFOS_BLOCK_FILESYSTEM_FAT32, "RELIEFOS");
        if (ret) return installer_target_error("format-esp", esp_path, ret);
    } else if (parts[esp].filesystem != RELIEFOS_BLOCK_FILESYSTEM_FAT32) return -EINVAL;
    *root_filesystem = (partition_draft.loaded ? planned_root_filesystem : parts[root].filesystem)
                         == RELIEFOS_BLOCK_FILESYSTEM_EXT3
                     ? RELIEFOS_BLOCK_FILESYSTEM_EXT3 : RELIEFOS_BLOCK_FILESYSTEM_EXT4;
    ret = *root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3
        ? reliefos_block_format(root_path, RELIEFOS_BLOCK_FILESYSTEM_EXT3, "RELIEFOS")
        : installer_format_ext4(root_path);
    if (ret) return installer_target_error("format-root", root_path, ret);
    ret = reliefos_block_partition_uuid(disk_path, parts[root].index, installer_root_uuid);
    if (ret) return installer_target_error("read-root-partuuid", root_path, ret);
    ret = reliefos_block_partition_uuid(disk_path, parts[esp].index, installer_esp_uuid);
    return installer_target_error("read-esp-partuuid", esp_path, ret);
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
        fprintf(stderr, "[installer.elf] prepare target partitions failed ret=%d disk=%s mode=%s\n",
                ret, disk_path ? disk_path : "?", installer_partition_auto ? "auto" : "custom");
        return ret;
    }
    show_progress(22, T("Mounting target filesystems"), T("Root and boot partitions"));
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
    return text_eq(confirm_text, "INSTALL");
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
        /* Emit stage changes and new percentage values while retaining
         * the latest detail for the frontend. */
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

/** @brief Synchronize the installed root before publishing boot files. */
static int install_boot_after_root_sync(const char *root,
    const struct reliefos_boot_install_options *boot, const char *bundle,
    const char *release, const char **failure)
{
    *failure = T("Could not synchronize target filesystem");
    show_progress(95, T("Synchronizing target filesystem"), root);
    int result = sync_target_root(root);
    if (result) return result;
    *failure = T("Boot installation checks failed");
    show_progress(96, T("Installing bootloaders"), INSTALL_ESP_MOUNT);
    return reliefos_boot_install_instance_release(boot, bundle, INSTALL_ESP_VOLUME, release);
}

/** @brief Keep the existing worker responsive while allocating the swapfile.
 * @param done Bytes written. @param total Nonzero requested byte count.
 * @param context Borrowed last-presentation timestamp.
 */
static void installer_swap_progress(uint64_t done,uint64_t total,void *context)
{
    unsigned long *last=context,now=reliefos_uptime_ms();
    if (now-*last<INSTALLER_PRESENT_INTERVAL_MS && done<total) return;
    *last=now;
    show_progress(91 + (uint32_t)(done * 3u / total), T("Creating swapfile"), T("Writing allocated space"));
}

static int install_failed(int ret, const char *prefix)
{
    printf("[installer.elf] %s ret=%d\n", prefix, ret);
    set_error_status(prefix, ret);
    return ret;
}

/* Drain bounded helper output without blocking the worker or waiting for a
 * newline. A partial record survives until the next read. Long diagnostics are
 * logged in chunks and never treated as progress records. */
struct installer_offline_output {
    char line[2048];
    size_t used;
    int fragmented, eof;
};

static void installer_offline_line(struct installer_offline_output *output)
{
    output->line[output->used] = 0;
    if (output->fragmented || !installer_package_progress_parse(&package_progress, output->line)) {
        fwrite(output->line, 1, output->used, stdout);
        putchar('\n');
        fflush(stdout);
    }
    output->used = 0;
    output->fragmented = 0;
}

static int installer_offline_output_read(int fd, struct installer_offline_output *output)
{
    char buffer[4096];
    size_t budget = 32768;
    while (budget) {
        size_t length = budget < sizeof(buffer) ? budget : sizeof(buffer);
        ssize_t count = read(fd, buffer, length);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { if (!count) output->eof = 1; return 0; }
        budget -= (size_t)count;
        for (ssize_t i = 0; i < count; ++i) {
            if (buffer[i] == '\n') { installer_offline_line(output); continue; }
            if (output->used == sizeof(output->line) - 1) {
                fwrite(output->line, 1, output->used, stdout);
                output->used = 0;
                output->fragmented = 1;
            }
            output->line[output->used++] = buffer[i];
        }
    }
    return 1;
}

/**
 * @brief Run the offline package helper and publish live package telemetry to both frontends.
 * @param operation Fixed helper subcommand.
 * @param work Borrowed installer state directory.
 * @param progress Initial progress value.
 * @param message Initial localized display label.
 * @return Zero for a completed stage, or negative errno on failure.
 */
static int installer_offline_run(const char *operation, const char *work,
                                uint32_t progress, const char *message)
{
    static const char helper[] = "/usr/libexec/reliefos/arch-offline-install";
    const char *desktop = setup.desktop == INSTALLER_DESKTOP_CONSOLE ? "console"
        : setup.desktop == INSTALLER_DESKTOP_XFCE ? "xfce" : "icewm";
    const char *locale = language_options[language_selection()].locale;
    char *const argv[] = {(char *)helper, (char *)operation, (char *)work, (char *)desktop,
                          (char *)INSTALL_ROOT_MOUNT, (char *)locale,
                          setup.timezone[0] ? setup.timezone : (char *)"Etc/UTC",
                          setup.install_xj380layer ? (char *)"1" : (char *)"0", NULL};
    pid_t child;
    int status;
    unsigned long start = reliefos_uptime_ms();
    int installing = text_eq(operation, "install");
    show_progress(progress, message, "");
    int descriptors[2];
    if (pipe(descriptors) < 0) return -errno;
    int result = 0;
    if (fcntl(descriptors[0], F_SETFL, O_NONBLOCK) < 0 ||
        fcntl(descriptors[0], F_SETFD, FD_CLOEXEC) < 0 ||
        fcntl(descriptors[1], F_SETFD, FD_CLOEXEC) < 0) result = errno;
    posix_spawn_file_actions_t actions;
    int initialized = 0;
    if (!result) { result = posix_spawn_file_actions_init(&actions); initialized = !result; }
    if (!result) result = posix_spawn_file_actions_addclose(&actions, descriptors[0]);
    if (!result) result = posix_spawn_file_actions_adddup2(&actions, descriptors[1], STDOUT_FILENO);
    if (!result) result = posix_spawn_file_actions_adddup2(&actions, descriptors[1], STDERR_FILENO);
    if (!result) result = posix_spawn_file_actions_addclose(&actions, descriptors[1]);
    if (!result) result = posix_spawn(&child, helper, &actions, NULL, argv, environ);
    if (initialized) posix_spawn_file_actions_destroy(&actions);
    close(descriptors[1]);
    if (result) { close(descriptors[0]); return -result; }
    struct installer_offline_output output = {0};
    for (;;) {
        installer_offline_output_read(descriptors[0], &output);
        pid_t pid = waitpid(child, &status, WNOHANG);
        if (pid == child) {
            /* The child is reaped; consume its remaining records before final
             * publication, without waiting on inherited daemon descriptors. */
            while (installer_offline_output_read(descriptors[0], &output)) {}
            if (output.used) installer_offline_line(&output);
            break;
        }
        if (pid < 0 && errno == EINTR) continue;
        if (pid < 0) { int error = errno; close(descriptors[0]); return -error; }
        if (installing) {
            if (package_progress.phase >= INSTALLER_PACKAGES_INSTALL) {
                if (progress < 55) progress = 55;
                message = package_progress.phase == INSTALLER_PACKAGES_HOOKS
                    ? T("Running package hooks") : T("Installing packages");
            }
            unsigned value = installer_package_progress_value(&package_progress);
            if (value > progress) progress = value;
        }
        char detail[96];
        snprintf(detail, sizeof(detail), T("Elapsed time: %lu s"), (reliefos_uptime_ms() - start) / 1000);
        show_progress(progress, message, detail);
        struct pollfd descriptor = {.fd = output.eof ? -1 : descriptors[0], .events = POLLIN};
        (void)poll(&descriptor, 1, 100);
    }
    close(descriptors[0]);
    if (installing) {
        unsigned value = installer_package_progress_value(&package_progress);
        show_progress(value > progress ? value : progress, message, "");
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
    fprintf(stderr, "[installer.elf] offline stage %s failed (wait status %#x)\n", operation, (unsigned)status);
    return -EIO;
}

/** @brief Load the package capacity estimate created by the signed preflight. */
static int installer_offline_capacity(const char *work, struct installer_capacity *capacity)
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
static int installer_offline_bundle(const char *work, char release[32], char path[256])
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
static int installer_offline_transaction(const char *work, const char **failure)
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
        *failure = T("Swap requires a supported AHCI, NVMe, or VirtIO-Block disk");
        result = installer_swap_storage_supported(boot.disk_path);
        if (result) return result;
    }

    *failure = T("Could not verify the installation media or settings");
    result = installer_offline_run("prepare", work, 3, T("Checking signed packages on the installation media"));
    struct installer_capacity capacity;
    if (!result) result = installer_offline_capacity(work, &capacity);
    if (result) return result;
    *failure = T("Could not prepare target filesystems");
    show_progress(10, T("Preparing target disk"), boot.disk_path);
    result = installer_mount_targets(boot.disk_path, &capacity);
    if (result) return result;
    *failure = T("Boot installation checks failed");
    result = reliefos_boot_validate_target(&boot);
    if (result) return result;

    result = installer_offline_run("install", work, 32, T("Verifying installation packages"));
    if (result) {
        *failure = T("Package installation failed");
        return result;
    }
    *failure = T("Could not configure installed system");
    result = installer_offline_run("configure", work, 83, T("Configuring installed system"));
    char bundle[256], release[32];
    if (!result) result = installer_offline_bundle(work, release, bundle);
    if (result) return result;

    *failure = T("Account setup failed");
    if (installer_setup_write(&setup, INSTALL_ROOT_MOUNT) < 0) return -errno;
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

    return install_boot_after_root_sync(INSTALL_ROOT_MOUNT, &boot, bundle, release, failure);
}

/** @brief Hold the live-media install lock for all checks and disk changes. */
static int perform_offline_install(const char **failure)
{
    *failure = T("Could not create installer state");
    int lock = open("/run/reliefos-install.lock", O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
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
        char work[] = "/run/reliefos-install.XXXXXXXX";
        if (!mkdtemp(work)) result = -errno;
        else {
            result = installer_offline_transaction(work, failure);
            char *const args[] = {(char *)"rm", (char *)"-rf", (char *)"--", work, NULL};
            pid_t pid;
            if (posix_spawn(&pid, "/usr/bin/rm", NULL, NULL, args, environ) == 0)
                while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        }
    }
    close(lock);
    return result;
}

/** @brief Run the confirmed installation and return its outcome to the frontend.
 * @return Zero on success, or the original negative errno on failure.
 */
int perform_install(void)
{
    int ret;
    memset(&package_progress, 0, sizeof(package_progress));
    if (!confirmation_ok())
        return install_failed(-EPERM, T("Installation has not been confirmed"));
    if (!partition_draft.loaded || (ret = installer_plan_check(&partition_draft)) != 0) {
        if (!partition_draft.loaded) ret = partition_draft_error ? partition_draft_error : -ENODEV;
        return install_failed(ret, T("Target disk changed; review the installation plan again"));
    }
    if (!installer_partition_plan_valid())
        return install_failed(-EINVAL, T("Invalid partition plan"));
    if (!installer_setup_valid(&setup))
        return install_failed(-EINVAL, T("Invalid installation settings"));
    if (selected_disk < 0 || (uint32_t)selected_disk >= disk_count)
        return install_failed(-ENODEV, T("Invalid installation settings"));
    install_running = 1;
    const char *failure;
    ret = perform_offline_install(&failure);
    explicit_bzero(setup.password, sizeof(setup.password));
    explicit_bzero(setup.password_confirm, sizeof(setup.password_confirm));
    explicit_bzero(setup.root_password, sizeof(setup.root_password));
    explicit_bzero(setup.root_password_confirm, sizeof(setup.root_password_confirm));
    install_running = 0;
    return ret < 0 ? install_failed(ret, failure) : ret;
}
