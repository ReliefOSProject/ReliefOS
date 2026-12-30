#define _GNU_SOURCE
#include <assert.h>
/* Declare the system functions before redirecting the installer calls. */
#include <sys/mount.h>
int fake_umount2(const char *, int);
int fake_mount(const char *, const char *, const char *, unsigned long, const void *);
#define mkdir fake_mkdir
#define lstat fake_lstat
#define mount fake_mount
#define umount2 fake_umount2
#define posix_spawnp fake_posix_spawnp
#define waitpid fake_waitpid
#define stat(path, status) fake_stat(path, status)
#define statvfs(path, status) fake_statvfs(path, status)
#include "../../userland/apps/installer/install_ops.c"
#undef posix_spawnp
#undef waitpid
#include <sys/mman.h>
#include <stdarg.h>
int __real_open(const char *path, int flags, ...);

/** @brief Give the default planner an owned RAM file instead of any host disk. */
int __wrap_open(const char *path, int flags, ...)
{
    if (!strcmp(path, "/dev/sda")) {
        int fd = memfd_create("installer-mount-fixture", MFD_CLOEXEC);
        assert(fd >= 0 && ftruncate(fd, 4 * 1024 * 1024) == 0);
        return fd;
    }
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    return __real_open(path, flags, mode);
}

static int root_mounted, esp_mounted, esp_volume_mounted, busy_root, busy_esp, mutations;
static int manual_layout, manual_bad_role, manual_ext3, format_calls, type_calls, gpt_index;
static char formatted_esp[64];
static char root_type[16], root_options[32];
static uint64_t capacity_bytes, capacity_inodes;
int fake_stat(const char *path, struct stat *status)
{
    assert(!strcmp(path, INSTALL_ESP_PAYLOAD "/EFI/BOOT/BOOTX64.EFI"));
    memset(status, 0, sizeof(*status));
    status->st_mode = S_IFREG | 0644;
    status->st_size = 4096;
    return 0;
}
int fake_statvfs(const char *path, struct statvfs *status)
{
    assert(!strcmp(path, INSTALL_ESP_MOUNT));
    memset(status, 0, sizeof(*status));
    status->f_frsize = status->f_bsize = 4096;
    status->f_bavail = 65536;
    return 0;
}
/* The format step is the reason this test exists: capture the spelling of the
 * mkfs.ext4 invocation so a silently-degrading default (the mke2fs revision-0
 * fallback) cannot creep back in unnoticed. */
static char spawn_file[64];
static char spawn_args[16][128];
static int spawn_argc;
static int spawn_calls;
static int mkfs_status, mkfs_wait_error;

int fake_posix_spawnp(pid_t *pid, const char *file,
                      const posix_spawn_file_actions_t *actions,
                      const posix_spawnattr_t *attr,
                      char *const argv[], char *const envp[])
{
    (void)actions;
    (void)attr;
    (void)envp;
    assert(!root_mounted && !esp_mounted && !esp_volume_mounted);
    ++spawn_calls;
    snprintf(spawn_file, sizeof(spawn_file), "%s", file);
    spawn_argc = 0;
    for (int i = 0; argv[i] && spawn_argc < 16; ++i) {
        snprintf(spawn_args[spawn_argc], sizeof(spawn_args[0]), "%s", argv[i]);
        ++spawn_argc;
    }
    *pid = 1;
    return 0;
}

pid_t fake_waitpid(pid_t pid, int *status, int options)
{
    (void)options;
    if (mkfs_wait_error) {
        errno = mkfs_wait_error;
        return -1;
    }
    if (status) *status = mkfs_status;
    return pid;
}

int fake_mkdir(const char *path, mode_t mode) { return 0; }
int fake_lstat(const char *path, struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_mode = !strncmp(path, "/dev/", 5) ? S_IFBLK | 0600 : S_IFDIR | 0755;
    return 0;
}
int fake_umount2(const char *path, int flags)
{
    int esp = !strcmp(path, INSTALL_ESP_MOUNT);
    int volume = !strcmp(path, INSTALL_ESP_VOLUME);
    int *mounted = esp ? &esp_mounted : volume ? &esp_volume_mounted : &root_mounted;
    if ((esp && busy_esp) || (!esp && !volume && (busy_root || esp_mounted || esp_volume_mounted))) {
        errno = EBUSY;
        return -1;
    }
    if (!*mounted) { errno = EINVAL; return -1; }
    *mounted = 0;
    return 0;
}
int fake_mount(const char *source, const char *target, const char *type,
               unsigned long flags, const void *data)
{
    int *mounted = !strcmp(target, INSTALL_ESP_MOUNT) ? &esp_mounted :
        !strcmp(target, INSTALL_ESP_VOLUME) ? &esp_volume_mounted : &root_mounted;
    assert(!*mounted);
    if (!strcmp(target, INSTALL_ROOT_MOUNT)) {
        snprintf(root_type,sizeof(root_type),"%s",type);
        snprintf(root_options,sizeof(root_options),"%s",data ? (const char *)data : "");
    }
    *mounted = 1;
    return 0;
}
int reliefos_boot_prepare_instance(const char *esp, const char *uuid, char *path, unsigned capacity)
{
    assert(!strcmp(esp, INSTALL_ESP_VOLUME) && uuid && *uuid);
    int length = snprintf(path, capacity, "%s/reliefos/instances/%s", esp, uuid);
    return length < 0 || (unsigned)length >= capacity ? -ENAMETOOLONG : 0;
}
int reliefos_block_get_info(const char *path, struct reliefos_block_disk_info *out)
{
    out->sector_size = 512;
    out->sector_count = 8 * 1024 * 1024;
    return 0;
}
int reliefos_block_gpt_initialize(const char *path, int force)
{
    ++mutations;
    gpt_index = 0;
    /* GPT rereads and filesystem formatting require all target mounts gone. */
    return root_mounted || esp_mounted ? -EBUSY : 0;
}
int reliefos_block_gpt_create(const char *path, uint32_t fs, uint32_t size,
                            const char *name, uint32_t *index)
{ *index = gpt_index++; return 0; }
int reliefos_block_gpt_set_type(const char *path, uint32_t index, uint32_t type) { ++type_calls; return 0; }
int reliefos_block_gpt_resize(const char *path, uint32_t index, uint32_t size) { ++mutations; return 0; }
int reliefos_block_gpt_set_name(const char *path, uint32_t index, const char *name) { ++mutations; return 0; }
int reliefos_block_gpt_delete(const char *path, uint32_t index) { ++mutations; return 0; }
int reliefos_block_partition_path(const char *path, uint32_t index, char *out, uint32_t cap)
{ snprintf(out, cap, "%sp%u", path, index + 1); return 0; }
int reliefos_block_format(const char *path, uint32_t fs, const char *label)
{ assert(!root_mounted && !esp_mounted); ++format_calls;
  snprintf(formatted_esp, sizeof(formatted_esp), "%s", path); return 0; }
int reliefos_block_partition_uuid(const char *path, uint32_t index, char uuid[37])
{ strcpy(uuid, "00000000-0000-0000-0000-000000000001"); return 0; }
int reliefos_block_list_partitions(const char *path, struct reliefos_block_partition *parts,
                                 uint32_t cap, uint32_t *count)
{
    if (manual_layout) {
        assert(cap >= 3);
        memset(parts, 0, 3 * sizeof(*parts));
        parts[0].index = 5; parts[0].gpt_type = RELIEFOS_BLOCK_GPT_BIOS_BOOT;
        parts[0].sector_count = 2048;
        parts[1].index = 3; parts[1].gpt_type = RELIEFOS_BLOCK_GPT_ESP;
        if (manual_bad_role) parts[1].gpt_type = RELIEFOS_BLOCK_GPT_BIOS_BOOT;
        parts[2].index = 8; parts[2].gpt_type = RELIEFOS_BLOCK_GPT_LINUX;
        parts[1].sector_count = parts[2].sector_count = 128 * 2048;
        strcpy(parts[0].path, "/dev/sda6");
        strcpy(parts[1].path, "/dev/sda4");
        parts[1].filesystem = RELIEFOS_BLOCK_FILESYSTEM_FAT32;
        if (manual_ext3) parts[2].filesystem = RELIEFOS_BLOCK_FILESYSTEM_EXT3;
        strcpy(parts[2].path, "/dev/sda9");
        *count = 3;
        return 0;
    }
    assert(cap >= 2);
    memset(parts, 0, 2 * sizeof(*parts));
    parts[0].filesystem = RELIEFOS_BLOCK_FILESYSTEM_FAT32;
    parts[0].gpt_type = RELIEFOS_BLOCK_GPT_ESP;
    parts[1].gpt_type = RELIEFOS_BLOCK_GPT_LINUX;
    parts[1].filesystem = RELIEFOS_BLOCK_FILESYSTEM_EXT4;
    strcpy(parts[0].path, "/dev/sda1");
    strcpy(parts[1].path, "/dev/sda2");
    *count = 2;
    return 0;
}

/* The fresh path must hand mkfs.ext4 an explicit ext4 profile: an inherited
 * default can degrade to revision 0 (ext2) whenever uname() reports a release
 * the tool considers pre-2.2, which is exactly the mount EINVAL this guards. */
static void assert_format_args(void)
{
    assert(!strcmp(spawn_file, "mkfs.ext4"));
    int seen_f = 0, seen_b = 0, seen_i = 0, seen_o = 0, seen_d = 0;
    for (int i = 1; i < spawn_argc; ++i) {
        if (!strcmp(spawn_args[i], "-F")) seen_f = 1;
        else if (!strcmp(spawn_args[i], "-b")) { seen_b = 1; assert(!strcmp(spawn_args[i + 1], "4096")); }
        else if (!strcmp(spawn_args[i], "-I")) { seen_i = 1; assert(!strcmp(spawn_args[i + 1], "256")); }
        else if (!strcmp(spawn_args[i], "-d")) seen_d = 1;
        else if (!strcmp(spawn_args[i], "-O")) {
            seen_o = 1;
            const char *features = spawn_args[i + 1];
            assert(strstr(features, "extents"));
            assert(strstr(features, "64bit"));
            assert(strstr(features, "metadata_csum"));
            assert(strstr(features, "has_journal"));
            assert(strstr(features, "sparse_super"));
        } else if (!strcmp(spawn_args[i], "-E")) {
            const char *options = spawn_args[i + 1];
            assert(strstr(options, "nodiscard"));
            assert(strstr(options, "lazy_itable_init=1"));
            assert(strstr(options, "lazy_journal_init=0"));
        }
    }
    assert(seen_f && seen_b && seen_i && seen_o && !seen_d);
    /* The device is the last argument. Check it is a partition of the target
     * disk rather than pinning this test to the stub's naming scheme. */
    assert(!strncmp(spawn_args[spawn_argc - 1], "/dev/sda", 8));
}

/* Preflight happens in perform_install before the first destructive operation. */
static int prepare_target(void)
{
    struct installer_capacity need = {.root_bytes = capacity_bytes, .root_inodes = capacity_inodes};
    if (setup.swap_enabled) assert(!installer_capacity_add_swap(&need, setup.swap_size_mib));
    return installer_mount_targets("/dev/sda", &need);
}

void refresh_ui(void) {}
unsigned long reliefos_uptime_ms(void) { return 0; }

int main(void)
{
    assert(prepare_target() == 0);
    assert(root_mounted && esp_mounted && mutations == 1);
    assert(spawn_calls == 1);
    assert_format_args();
    busy_esp = 1;
    assert(prepare_target() == -EBUSY);
    assert(root_mounted && esp_mounted && mutations == 1);
    busy_esp = 0;
    busy_root = 1;
    assert(prepare_target() == -EBUSY);
    assert(root_mounted && !esp_mounted && mutations == 1);
    busy_root = 0;
    assert(prepare_target() == 0);
    assert(root_mounted && esp_mounted && mutations == 2);
    manual_layout = 1;
    installer_partition_auto = 0;
    installer_root_partition = 8;
    installer_esp_partition = 3;
    setup.desktop = INSTALLER_DESKTOP_XFCE;
    assert(prepare_target() == 0);
    assert_format_args();
    assert(!strcmp(spawn_args[spawn_argc - 1], "/dev/sda9"));
    assert(mutations == 2); /* A manual install never replaces the GPT. */
    manual_ext3 = 1;
    int saved_spawns = spawn_calls, saved_format_count = format_calls;
    assert(prepare_target() == 0);
    assert(spawn_calls == saved_spawns && format_calls == saved_format_count + 1);
    assert(!strcmp(formatted_esp,"/dev/sda9"));
    assert(!strcmp(root_type,"ext3") && !strcmp(root_options,"data=ordered"));
    assert(installer_root_filesystem == RELIEFOS_BLOCK_FILESYSTEM_EXT3);
    manual_ext3 = 0;
    manual_bad_role = 1;
    int unchanged_formats = format_calls;
    assert(prepare_target() == -EINVAL);
    assert(format_calls == unchanged_formats && mutations == 2);
    selected_partition = 0;
    partition_count = 1;
    partitions[0].gpt_type = RELIEFOS_BLOCK_GPT_BIOS_BOOT;
    int previous_formats = format_calls;
    assert(installer_partition_format(RELIEFOS_BLOCK_FILESYSTEM_EXT4, "bad") == -EPERM);
    assert(format_calls == previous_formats);
    selected_disk = 0; disk_count = 1;
    strcpy(disks[0].path, "/dev/sda");
    partitions[0].filesystem = RELIEFOS_BLOCK_FILESYSTEM_EXT4;
    int previous_types = type_calls;
    assert(installer_partition_set_type(RELIEFOS_BLOCK_GPT_BIOS_BOOT) == -EINVAL);
    assert(type_calls == previous_types);
    manual_bad_role = 0;
    capacity_bytes = 256ULL * 1024 * 1024;
    assert(prepare_target() == -ENOSPC);
    assert(format_calls == previous_formats && mutations == 2);
    installer_partition_auto = 1;
    capacity_bytes = UINT64_MAX;
    assert(prepare_target() < 0);
    assert(format_calls == previous_formats && mutations == 2);
    capacity_bytes = 0; capacity_inodes = 10000000;
    assert(prepare_target() == -ENOSPC);
    assert(format_calls == previous_formats && mutations == 2);
    capacity_inodes = 0;setup.swap_enabled = true;setup.swap_size_mib = 4096;
    assert(prepare_target() == -ENOSPC);
    assert(format_calls == previous_formats && mutations == 2);
    installer_partition_auto = 0;setup.swap_size_mib = 512;
    assert(prepare_target() == -ENOSPC);
    assert(format_calls == previous_formats && mutations == 2);
    setup.swap_enabled = false;
    installer_partition_auto = 1;
    for (unsigned modes = 0; modes < 4; ++modes) {
        setup.skip_bios = !(modes & RELIEFOS_BOOT_BIOS);
        setup.skip_uefi = !(modes & RELIEFOS_BOOT_UEFI);
        assert(installer_boot_modes() == modes);
        assert(prepare_target() == 0);
        assert(!strcmp(formatted_esp, (modes & RELIEFOS_BOOT_BIOS) ? "/dev/sdap2" : "/dev/sdap1"));
        assert(!strcmp(spawn_args[spawn_argc - 1], (modes & RELIEFOS_BOOT_BIOS) ? "/dev/sdap3" : "/dev/sdap2"));
    }
    /* A failed fill must not be mounted as a usable root or ESP. */
    mkfs_status = 1 << 8;
    assert(prepare_target() == -EIO);
    assert(!root_mounted && !esp_mounted && !esp_volume_mounted);
    mkfs_status = 0;
    mkfs_wait_error = ECHILD;
    assert(prepare_target() == -ECHILD);
    assert(!root_mounted && !esp_mounted && !esp_volume_mounted);
    mkfs_wait_error = 0;
    /* Navigating back to firmware selection changes validation, never GPT or
     * formatting. A two-part UEFI layout cannot silently become BIOS-ready. */
    int saved_mutations = mutations, saved_formats = format_calls;
    reliefos_block_get_info("/dev/sda", &disks[0]);
    manual_layout = 1;
    reliefos_block_list_partitions("/dev/sda", partitions, RELIEFOS_BLOCK_MAX_PARTITIONS, &partition_count);
    partitions[0].first_lba = 2048;
    installer_partition_auto = 0;
    installer_root_partition = 8; installer_esp_partition = 3;
    setup.skip_bios = 0;
    assert(installer_partition_plan_valid());
    partitions[0].gpt_type = RELIEFOS_BLOCK_GPT_BASIC_DATA;
    assert(!installer_partition_plan_valid());
    setup.skip_bios = 1;
    assert(installer_partition_plan_valid());
    setup.skip_bios = 0;
    partitions[0].gpt_type = RELIEFOS_BLOCK_GPT_BIOS_BOOT;
    partitions[0].filesystem = RELIEFOS_BLOCK_FILESYSTEM_FAT32;
    assert(!installer_partition_plan_valid());
    partitions[0].filesystem = RELIEFOS_BLOCK_FILESYSTEM_UNKNOWN;
    partitions[0].sector_count = 1024;
    assert(!installer_partition_plan_valid());
    partitions[0].sector_count = 2048;
    partitions[0].first_lba = disks[0].sector_count - 1024;
    assert(!installer_partition_plan_valid());
    partitions[0].first_lba = 2048;
    assert(installer_partition_plan_valid());
    assert(mutations == saved_mutations && format_calls == saved_formats);
    puts("PASS installer mount transition, raw BIOS role and capacity refusal before formatting");
    return 0;
}
