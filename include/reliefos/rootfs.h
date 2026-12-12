/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RELIEFOS_ROOTFS_H
#define RELIEFOS_ROOTFS_H

/* Base directories and aliases used by the Arch merged-usr installation.
 * Ownership and installation of the base tree belong to the filesystem
 * package. Runtime mounts and their contents belong to the system manager.
 */
#define RELIEFOS_ROOTFS_DIRECTORIES(X) \
    X("/boot", 0755) \
    X("/dev", 0755) \
    X("/etc", 0755) \
    X("/home", 0755) \
    X("/mnt", 0755) \
    X("/opt", 0755) \
    X("/proc", 0555) \
    X("/root", 0750) \
    X("/run", 0755) \
    X("/srv", 0755) \
    X("/sys", 0555) \
    X("/tmp", 01777) \
    X("/usr", 0755) \
    X("/usr/bin", 0755) \
    X("/usr/include", 0755) \
    X("/usr/lib", 0755) \
    X("/usr/lib/modules", 0755) \
    X("/usr/local", 0755) \
    X("/usr/share", 0755) \
    X("/var", 0755) \
    X("/var/cache", 0755) \
    X("/var/lib", 0755) \
    X("/var/log", 0755) \
    X("/var/tmp", 01777)

#define RELIEFOS_ROOTFS_SYMLINKS(X) \
    X("/bin", "usr/bin") \
    X("/sbin", "usr/bin") \
    X("/usr/sbin", "bin") \
    X("/lib", "usr/lib") \
    X("/lib64", "usr/lib") \
    X("/usr/lib64", "lib") \
    X("/var/run", "../run") \
    X("/var/lock", "../run/lock") \
    X("/etc/mtab", "../proc/self/mounts")

#define RELIEFOS_DEFAULT_PATH "/usr/local/sbin:/usr/local/bin:/usr/bin"
#define RELIEFOS_X86_64_GLIBC_INTERPRETER "/lib64/ld-linux-x86-64.so.2"

#endif
