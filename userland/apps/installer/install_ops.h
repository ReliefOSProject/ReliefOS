/* Fresh installation operations and wizard state shared by both frontends. */
#ifndef RELIEFOS_INSTALLER_OPS_H
#define RELIEFOS_INSTALLER_OPS_H

#ifdef __cplusplus
extern "C" {
#endif
#include <reliefos/blockdev.h>
#ifdef __cplusplus
}
#endif
#include <reliefos/layout.h>
#include <stdint.h>

#include "installer_setup.h"
#include "model.h"

/* The operations code drives the wizard state under the historical page and
 * mode names; the frontends use the model enums directly. */
#define PAGE_CONFIRM INSTALLER_PAGE_CONFIRM
#define PAGE_BOOTLOADERS INSTALLER_PAGE_BOOTLOADERS
#define PAGE_PROGRESS INSTALLER_PAGE_PROGRESS
#define PAGE_FINISH INSTALLER_PAGE_FINISH
#define INSTALL_MODE_FRESH INSTALLER_MODE_FRESH
#define INSTALL_MODE_UPDATE INSTALLER_MODE_UPDATE

#define COPY_BUF_SIZE (32U * 1024U)
#define COPY_ESP_WRITE_SLICE 4096U
#define COPY_PRESENT_INTERVAL_MS 50U
#define INSTALL_ROOT_PAYLOAD "/install/root"
#define INSTALL_CONSOLE_ROOT_PAYLOAD "/install/root-console"
#define INSTALL_XFCE_ROOT_PAYLOAD "/install/root-xfce"
#define INSTALL_ESP_PAYLOAD "/install/esp"
#define INSTALL_ROOT_MOUNT "/target"
#define INSTALL_ESP_MOUNT "/target/boot"
#define INSTALL_ESP_VOLUME "/target/efi"

/* Target-root path contract.  The installer payload uses the same relative
 * paths as the guest root, so each payload path is INSTALL_ROOT_PAYLOAD plus
 * the matching guest-relative name. */
#define TARGET_RELIEFOS_APPS INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_RELIEFOS_APPS
#define TARGET_RELIEFOS_LIB INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_RELIEFOS_LIB
#define TARGET_RELIEFOS_DOC INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_RELIEFOS_DOC
#define TARGET_ETC_RELIEFOS INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_ETC_RELIEFOS
#define TARGET_VAR_LIB_RELIEFOS INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_VAR_LIB_RELIEFOS
#define TARGET_VAR_LOG INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_VAR_LOG
#define TARGET_VAR_TMP INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_VAR_TMP
#define TARGET_FONTS INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_RELIEFOS_FONTS
#define TARGET_RESOURCES INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_RELIEFOS_RESOURCES
#define TARGET_CERTS INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_ETC_SSL_CERTS
#define TARGET_USR_BIN INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_USR_BIN
#define TARGET_USR_SBIN INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_USR_SBIN
#define TARGET_USR_LIB INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_USR_LIB
#define TARGET_USR_SHARE INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_USR_SHARE
#define TARGET_HOME INSTALL_ROOT_MOUNT "/home"
#define TARGET_OPT INSTALL_ROOT_MOUNT "/opt"
#define TARGET_RUN_RELIEFOS INSTALL_ROOT_MOUNT RELIEFOS_LAYOUT_RUN_RELIEFOS
#define TARGET_BOOT INSTALL_ROOT_MOUNT "/boot"
#define TARGET_ESP_KERNEL TARGET_BOOT "/reliefos/kernel.sys"
#define TARGET_ESP_KERNEL_LEGACY TARGET_BOOT "/leonos/kernel.sys"

/* Wizard state shared with the frontends. */
#ifdef __cplusplus
extern "C" {
#endif
extern uint8_t page;
extern uint8_t install_mode;
extern struct reliefos_block_disk_info disks[RELIEFOS_BLOCK_MAX_DISKS];
extern uint32_t disk_count;
extern int32_t selected_disk;
extern struct reliefos_block_partition partitions[RELIEFOS_BLOCK_MAX_PARTITIONS];
extern uint32_t partition_count;
extern int32_t selected_partition;
extern int32_t installer_root_partition;
extern int32_t installer_esp_partition;
extern uint8_t installer_partition_auto;
extern uint8_t installer_partition_table_replaced;
extern char confirm_text[16];
extern struct installer_setup setup;
extern char status_text[128];
extern char detail_text[128];
extern char progress_text[256];
extern uint32_t progress_value;
extern uint8_t install_success;
extern uint8_t install_running;
extern int reboot_error;
extern uint8_t installer_tty_mode;

/* Implemented by the frontend: repaint from the shared state.  Long-running
 * install operations call this between stages; the ncurses worker publishes
 * progress to its parent process without drawing on the terminal. */
void refresh_ui(void);

int text_eq(const char *a, const char *b);
void copy_text(char *dst, uint32_t cap, const char *src);
void set_status(const char *status, const char *detail);
void set_error_status(const char *prefix, int ret);
const char *mode_action_text(void);
const char *mode_progress_title(void);
void set_disk_select_status(void);
void format_disk_line(char *buf, uint32_t cap,
                      const struct reliefos_block_disk_info *disk);
void reset_confirm(void);
int confirmation_ok(void);
void refresh_disks(void);
void refresh_partitions(void);
/* Draft edits never write media. Reset explicitly discards the pending plan;
 * refresh preserves it and checks that disk metadata still matches. */
void installer_partition_reset(void);
int installer_partition_select_disk(int32_t index);
int installer_partition_select_mode(uint8_t mode);
int installer_partition_error(void);
/* Target I/O failures, excluding a partition table that can be replaced. */
int installer_partition_disk_error(void);
int installer_partition_changes(char *out, uint32_t capacity);
void format_partition_line(char *buf, uint32_t cap,
                           const struct reliefos_block_partition *partition);
int installer_partition_plan_valid(void);
uint32_t installer_boot_modes(void);
int installer_boot_entry_path(char *path, uint32_t capacity);
int installer_partition_initialize(void);
int installer_partition_auto_layout(void);
int installer_partition_create(uint32_t filesystem, uint32_t size_mib,
                               const char *name);
int installer_partition_resize(uint32_t size_mib);
int installer_partition_rename(const char *name);
int installer_partition_set_type(uint32_t type);
int installer_partition_delete(void);
int installer_partition_format(uint32_t filesystem, const char *label);

/** @brief Run the confirmed installation and update progress/completion state.
 * @return Zero on success, or the original negative errno on failure.
 */
int perform_install(void);
/** @brief Return true if the live medium selects the signed online installer. */
int installer_online_media(void);

#ifdef __cplusplus
}
#endif

#endif
