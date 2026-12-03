/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RELIEFOS_LAYOUT_H
#define RELIEFOS_LAYOUT_H

#include <reliefos/rootfs.h>

/* Installed x86_64 filesystem paths. /bin, /sbin and /usr/sbin link to
 * /usr/bin; /lib and /lib64 link to /usr/lib. All packaged files use the
 * canonical merged-usr directories, except for the ELF interpreter name
 * which is part of the x86_64 glibc ABI. */
#define RELIEFOS_LAYOUT_USR_BIN "/usr/bin"
#define RELIEFOS_LAYOUT_USR_LIB "/usr/lib"
#define RELIEFOS_LAYOUT_ETC_RELIEFOS "/etc/reliefos"
#define RELIEFOS_LAYOUT_RELIEFOS_APPS "/usr/lib/reliefos/apps"
#define RELIEFOS_LAYOUT_RELIEFOS_RESOURCES "/usr/share/reliefos/resources"
#define RELIEFOS_LAYOUT_LOCALE "/usr/share/locale"

#define RELIEFOS_PATH_DISPLAY_CONF RELIEFOS_LAYOUT_ETC_RELIEFOS "/display.conf"
#define RELIEFOS_PATH_LOCALE_CONF "/etc/locale.conf"
#define RELIEFOS_PATH_CACERT "/etc/ssl/certs/ca-certificates.crt"
#define RELIEFOS_PATH_LOGO_PNG RELIEFOS_LAYOUT_RELIEFOS_RESOURCES "/logo.png"
#define RELIEFOS_PATH_MINESWEEPER_MINE_BMP RELIEFOS_LAYOUT_RELIEFOS_RESOURCES "/minesweeper-mine.bmp"
#define RELIEFOS_PATH_MINESWEEPER_FLAG_BMP RELIEFOS_LAYOUT_RELIEFOS_RESOURCES "/minesweeper-flag.bmp"
#define RELIEFOS_PATH_GLIBC_INTERP "/lib64/ld-linux-x86-64.so.2"
#define RELIEFOS_PATH_LIBRELIEFOS RELIEFOS_LAYOUT_USR_LIB "/libreliefos.so.2"

#endif /* RELIEFOS_LAYOUT_H */
