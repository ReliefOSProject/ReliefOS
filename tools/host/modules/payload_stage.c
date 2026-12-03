/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "tools/host/modules/stage.h"
#include "userland/runtime/include/reliefos/kernel_bundle.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct boot_pair {
    json_value document;
    const char *release, *abi, *kernel_hash, *archive_hash;
    int archive, kernel;
};

/** Close the verified pair descriptors and release its identity. */
static void pair_close(struct boot_pair *pair)
{
    if (pair->archive >= 0) close(pair->archive);
    if (pair->kernel >= 0) close(pair->kernel);
    json_free(&pair->document);
}

/**
 * @brief Convert a canonical generation-one dracut identity to pair metadata.
 * @param path Regular boot.env input, opened without following its final symlink.
 * @param document Caller-owned JSON document, safe to free after either outcome.
 * @return Zero on success, or -1 for an unreadable or invalid identity.
 */
static int pair_environment(const char *path, json_value *document)
{
    int fd = kernel_stage_input(path);
    if (fd < 0) return -1;
    unsigned char record[RELIEFOS_KERNEL_SLOT_SIZE + 1];
    size_t used = 0;
    while (used < sizeof(record)) {
        ssize_t count = read(fd, record + used, sizeof(record) - used);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) { close(fd); return -1; }
        if (!count) break;
        used += (size_t)count;
    }
    if (close(fd)) return -1;
    struct reliefos_kernel_slot identity;
    if (reliefos_kernel_slot_decode(record, used, &identity) || identity.generation != 1) {
        errno = EINVAL;
        return -1;
    }
    char metadata[512], error[256];
    int length = snprintf(metadata, sizeof(metadata),
        "{\"schema\":1,\"release\":\"%s\",\"module_abi\":\"%s\","
        "\"kernel_sha256\":\"%s\",\"initramfs_sha256\":\"%s\"}",
        identity.release, identity.module_abi, identity.kernel_sha256, identity.initramfs_sha256);
    if (length < 0 || (size_t)length >= sizeof(metadata)) { errno = EINVAL; return -1; }
    return json_parse(metadata, (size_t)length, document, error, sizeof(error));
}

/**
 * @brief Open and hash the kernel and initramfs against an explicit boot.env.
 * @param pair Caller-owned pair with descriptors initialized to -1.
 * @param kernel Versioned kernel image path.
 * @param archive Versioned dracut archive path.
 * @param environment Canonical dracut boot.env path.
 * @return Zero on success, or -1 with the pair still safe to close.
 */
static int pair_open(struct boot_pair *pair, const char *kernel, const char *archive,
                     const char *environment)
{
    int result = pair_environment(environment, &pair->document);
    long schema;
    if (result || kernel_stage_identity(&pair->document, &pair->release, &pair->abi, &pair->kernel_hash) ||
        json_int(json_member(&pair->document, "schema"), &schema) || schema != 1) {
        fputs("kernel-tools: kernel/modules/initramfs identity mismatch\n", stderr); return -1;
    }
    pair->archive_hash = json_text(json_member(&pair->document, "initramfs_sha256"));
    if (!kernel_tools_digest_text(pair->archive_hash)) { errno = EINVAL; return -1; }
    pair->archive = kernel_stage_input(archive);
    char actual[65];
    if (pair->archive < 0 || kernel_tools_sha256_fd(pair->archive, actual) || strcmp(actual, pair->archive_hash) ||
        lseek(pair->archive, 0, SEEK_SET) < 0) {
        fputs("kernel-tools: initramfs checksum mismatch\n", stderr); return -1;
    }
    pair->kernel = kernel_stage_input(kernel);
    if (pair->kernel < 0 || kernel_tools_sha256_fd(pair->kernel, actual) || strcmp(actual, pair->kernel_hash) ||
        lseek(pair->kernel, 0, SEEK_SET) < 0) {
        fputs("kernel-tools: kernel checksum mismatch\n", stderr); return -1;
    }
    return 0;
}

/**
 * @brief Stage a checked boot pair and initialize fresh GRUB slots.
 * @param argc Argument count for BOOT_ENV KERNEL INITRAMFS TARGET.
 * @param argv Borrowed paths, with TARGET naming a private boot staging tree.
 * @return Zero on success, one on failure, or two for invalid arguments.
 */
int kernel_boot_stage(int argc, char **argv)
{
    if (argc != 4) return 2;
    struct boot_pair pair = {.archive = -1, .kernel = -1};
    int root = -1, result = -1;
    if (pair_open(&pair, argv[1], argv[2], argv[0])) goto out;
    root = open(argv[3], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat target, filesystem_root;
    if (root < 0 || fstat(root, &target) || stat("/", &filesystem_root) ||
        (target.st_ino == filesystem_root.st_ino && target.st_dev == filesystem_root.st_dev)) goto out;
    struct reliefos_kernel_slot identity = {.generation = 1};
    snprintf(identity.release, sizeof(identity.release), "%s", pair.release);
    snprintf(identity.module_abi, sizeof(identity.module_abi), "%s", pair.abi);
    snprintf(identity.kernel_sha256, sizeof(identity.kernel_sha256), "%s", pair.kernel_hash);
    snprintf(identity.initramfs_sha256, sizeof(identity.initramfs_sha256), "%s", pair.archive_hash);
    char version[160];
    if (reliefos_kernel_boot_directory(&identity, version, sizeof(version))) goto out;
    char member[192], sums[300], template_hash[65];
    snprintf(member, sizeof(member), "%s/kernel.sys", version);
    if (kernel_stage_copy_fd(pair.kernel, root, member, pair.kernel_hash, 0644)) goto out;
    snprintf(member, sizeof(member), "%s/initramfs.cpio", version);
    if (kernel_stage_copy_fd(pair.archive, root, member, pair.archive_hash, 0644)) goto out;
    snprintf(member, sizeof(member), "%s/boot.env", version);
    if (kernel_slot_template(root, member, pair.release, pair.abi, pair.kernel_hash, pair.archive_hash)) goto out;
    int template = kernel_bundle_open_member(root, member);
    int bad_template = template < 0 || kernel_tools_sha256_fd(template, template_hash);
    if (template >= 0) close(template);
    if (bad_template) goto out;
    int size = snprintf(sums, sizeof(sums), "%s  kernel.sys\n%s  initramfs.cpio\n%s  boot.env\n",
                        pair.kernel_hash, pair.archive_hash, template_hash);
    snprintf(member, sizeof(member), "%s/SHA256SUMS", version);
    if (kernel_stage_write(root, member, sums, (size_t)size, 0644)) goto out;
    char *text = NULL; size_t length = 0;
    FILE *stream = open_memstream(&text, &length);
    if (!stream) goto out;
    int failed = kernel_stage_json(stream, &pair.document);
    fputc('\n', stream);
    if (ferror(stream)) failed = -1;
    if (fclose(stream)) failed = -1;
    snprintf(member, sizeof(member), "%s/boot.json", version);
    if (!failed) failed = kernel_stage_write(root, member, text, length, 0644);
    free(text);
    if (failed || kernel_slots_initialize(root, pair.release, pair.abi, pair.kernel_hash, pair.archive_hash) || fsync(root)) goto out;
    result = 0;
out:
    if (result) fprintf(stderr, "kernel-tools: boot pair stage failed: %s\n", strerror(errno));
    if (root >= 0) close(root);
    pair_close(&pair);
    return result ? 1 : 0;
}
