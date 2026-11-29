/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "tools/host/modules/stage.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

/** Write the identity and checksum inventory used to verify the published tree. */
static int arch_manifest(struct kernel_stage *stage, const struct kernel_bundle *bundle)
{
    struct kernel_stage_inventory files = {0};
    if (kernel_stage_inventory(stage->root_fd, &files)) {
        kernel_stage_inventory_free(&files);
        return -1;
    }
    char *text = NULL;
    size_t size = 0;
    FILE *stream = open_memstream(&text, &size);
    if (!stream) {
        kernel_stage_inventory_free(&files);
        return -1;
    }
    fprintf(stream, "{\"schema\":1,\"release\":\"%s\",\"module_abi\":\"%s\","
                    "\"kernel_sha256\":\"%s\",\"files\":",
            bundle->release, bundle->abi, kernel_bundle_find(bundle, "kernel.sys")->sha256);
    int result = kernel_stage_files_json(stream, &files);
    fputs("}\n", stream);
    if (ferror(stream)) result = -1;
    if (fclose(stream)) result = -1;
    if (!result) result = kernel_stage_write(stage->root_fd, "arch-kernel-stage.json", text, size, 0644);
    free(text);
    kernel_stage_inventory_free(&files);
    return result;
}

/** Copy verified products, optionally add kmod indexes, and publish the merged-usr tree. */
int kernel_arch_stage(int argc, char **argv)
{
    if (argc != 2 && argc != 4) return 2;
    struct kernel_bundle bundle = {.root_fd = -1};
    struct kernel_stage stage = {.root_fd = -1, .parent_fd = -1};
    int result = -1;
    if (kernel_bundle_open(&bundle, argv[0], 0, NULL)) {
        fprintf(stderr, "kernel-tools: %s\n", bundle.error);
        goto out;
    }
    char reserved[96];
    const char *images[] = {"kernel.sys", "kernel.debug"};
    for (size_t i = 0; i < sizeof(images) / sizeof(images[0]); ++i) {
        snprintf(reserved, sizeof(reserved), "%s%s", bundle.prefix, images[i]);
        if (kernel_bundle_find(&bundle, reserved)) {
            errno = EINVAL;
            goto out;
        }
    }
    if (kernel_stage_begin(&stage, argv[1])) goto out;
    for (size_t i = 0; i < bundle.file_count; ++i) {
        const struct kernel_bundle_file *file = &bundle.files[i];
        if (strncmp(file->name, bundle.prefix, strlen(bundle.prefix))) continue;
        size_t length = strlen(file->name) + sizeof("usr/");
        char *target = malloc(length);
        if (!target) goto out;
        snprintf(target, length, "usr/%s", file->name);
        int copied = kernel_stage_copy(bundle.root_fd, file->name, stage.root_fd, target, file->sha256, 0644);
        free(target);
        if (copied) goto out;
    }
    for (size_t i = 0; i < sizeof(images) / sizeof(images[0]); ++i) {
        char target[100];
        snprintf(target, sizeof(target), "usr/%s%s", bundle.prefix, images[i]);
        if (kernel_stage_copy(bundle.root_fd, images[i], stage.root_fd, target,
                              kernel_bundle_find(&bundle, images[i])->sha256, 0644)) goto out;
    }
    if (argc == 4 && kernel_arch_module_indexes(&bundle, &stage, argv[2], argv[3])) goto out;
    if (arch_manifest(&stage, &bundle) || kernel_stage_publish(&stage, "arch-kernel-stage.json")) goto out;
    result = 0;
out:
    if (result) fprintf(stderr, "kernel-tools: Arch kernel stage failed: %s\n", strerror(errno));
    kernel_stage_end(&stage);
    kernel_bundle_close(&bundle);
    return result ? 1 : 0;
}
