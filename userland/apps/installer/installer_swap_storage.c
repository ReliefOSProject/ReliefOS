/* Resolve standard sysfs hierarchy from the selected disk's real dev_t. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "installer_swap.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

/** @brief Append one bounded path component.
 * @param out Writable destination. @param size Destination capacity in bytes.
 * @param base Existing path. @param suffix Component suffix.
 * @return Zero or negative ENAMETOOLONG.
 */
static int path_join(char *out,size_t size,const char *base,const char *suffix)
{
    int n=snprintf(out,size,"%s/%s",base,suffix);
    return n<0 || (size_t)n>=size ? -ENAMETOOLONG : 0;
}

/** @brief Resolve a dev_t to a swap-capable PCI block transport under sysfs.
 * @param sysroot Absolute sysfs root. @param major_number Block major.
 * @param minor_number Block minor. @return Zero for AHCI, NVMe or VirtIO-Block.
 */
int installer_swap_storage_supported_at(const char *sysroot,unsigned major_number,unsigned minor_number)
{
    if (!sysroot) return -EINVAL;
    char root[PATH_MAX],devices[PATH_MAX],pci[PATH_MAX],link[PATH_MAX],current[PATH_MAX];
    if (!realpath(sysroot,root)) return -errno;
    int rc=path_join(devices,sizeof(devices),root,"devices");
    if (!rc) rc=path_join(pci,sizeof(pci),root,"bus/pci");
    char devname[64];
    int n=snprintf(devname,sizeof(devname),"dev/block/%u:%u",major_number,minor_number);
    if (n<0 || (size_t)n>=sizeof(devname)) return -EOVERFLOW;
    if (!rc) rc=path_join(link,sizeof(link),root,devname);
    if (rc) return rc;
    if (!realpath(link,current)) return -errno;
    size_t prefix=strlen(devices);
    if (strncmp(current,devices,prefix) || current[prefix]!='/') return -EOPNOTSUPP;
    for (;;) {
        char subsystem[PATH_MAX],resolved[PATH_MAX];
        rc=path_join(subsystem,sizeof(subsystem),current,"subsystem");
        if (rc) return rc;
        if (realpath(subsystem,resolved) && !strcmp(resolved,pci)) {
            char class_path[PATH_MAX],line[64];
            rc=path_join(class_path,sizeof(class_path),current,"class");
            if (rc) return rc;
            FILE *file=fopen(class_path,"r");
            if (!file) return -errno;
            int good=fgets(line,sizeof(line),file)!=NULL &&
                (!strcmp(line,"0x010601\n") || !strcmp(line,"0x010802\n"));
            if (fclose(file)) return -errno;
            if (good) return 0;

            /* VirtIO-Block has vendor-specific PCI programming interfaces.
             * Admit only the two device IDs this kernel's driver implements. */
            char vendor_path[PATH_MAX],device_path[PATH_MAX];
            rc=path_join(vendor_path,sizeof(vendor_path),current,"vendor");
            if (!rc) rc=path_join(device_path,sizeof(device_path),current,"device");
            if (rc) return rc;
            FILE *vendor_file=fopen(vendor_path,"r");
            if (!vendor_file) return -errno;
            char vendor[32],device[32];
            int vendor_ok=fgets(vendor,sizeof(vendor),vendor_file)!=NULL;
            int vendor_error=fclose(vendor_file);
            if (!vendor_ok || vendor_error) return -EIO;
            FILE *device_file=fopen(device_path,"r");
            if (!device_file) return -errno;
            int device_ok=fgets(device,sizeof(device),device_file)!=NULL;
            int device_error=fclose(device_file);
            if (!device_ok || device_error) return -EIO;
            return !strcmp(vendor,"0x1af4\n") &&
                (!strcmp(device,"0x1001\n") || !strcmp(device,"0x1042\n")) ?
                0 : -EOPNOTSUPP;
        }
        char *slash=strrchr(current,'/');
        if (!slash || (size_t)(slash-current)<prefix) return -EOPNOTSUPP;
        *slash=0;
        if (!strcmp(current,devices)) return -EOPNOTSUPP;
    }
}

/** @brief Check the selected block device against the running sysfs topology.
 * @param disk_path Selected device path. @return Zero for a supported transport.
 */
int installer_swap_storage_supported(const char *disk_path)
{
    struct stat st;
    if (!disk_path) return -EINVAL;
    if (stat(disk_path,&st)<0) return -errno;
    if (!S_ISBLK(st.st_mode)) return -ENOTBLK;
    return installer_swap_storage_supported_at("/sys",major(st.st_rdev),minor(st.st_rdev));
}

/** @brief Identify USB storage by its bus ancestry, including fixed-media USB SSDs.
 * @param sysroot Sysfs root. @param major_number Block major.
 * @param minor_number Block minor. @return One for USB, zero for another bus,
 * or negative errno when the device identity cannot be resolved.
 */
int installer_storage_is_usb_at(const char *sysroot, unsigned major_number, unsigned minor_number)
{
    if (!sysroot) return -EINVAL;
    char root[PATH_MAX], devices[PATH_MAX], usb[PATH_MAX], link[PATH_MAX], current[PATH_MAX];
    if (!realpath(sysroot, root)) return -errno;
    char devname[64];
    int n = snprintf(devname, sizeof(devname), "dev/block/%u:%u", major_number, minor_number);
    if (n < 0 || (size_t)n >= sizeof(devname)) return -EOVERFLOW;
    int result = path_join(devices, sizeof(devices), root, "devices");
    if (!result) result = path_join(usb, sizeof(usb), root, "bus/usb");
    if (!result) result = path_join(link, sizeof(link), root, devname);
    if (result) return result;
    if (!realpath(link, current)) return -errno;
    size_t prefix = strlen(devices);
    if (strncmp(current, devices, prefix) || current[prefix] != '/') return -EOPNOTSUPP;
    while (strlen(current) > prefix) {
        char subsystem[PATH_MAX], resolved[PATH_MAX];
        result = path_join(subsystem, sizeof(subsystem), current, "subsystem");
        if (result) return result;
        if (realpath(subsystem, resolved)) {
            if (!strcmp(resolved, usb)) return 1;
        } else if (errno != ENOENT && errno != ENOTDIR) return -errno;
        char *slash = strrchr(current, '/');
        if (!slash || (size_t)(slash - current) < prefix) return -EOPNOTSUPP;
        *slash = 0;
    }
    return 0;
}

/** @brief Inspect the selected disk's Linux dev_t without opening it for writes.
 * @param disk_path Block device path. @return One for USB, zero for another
 * transport, or negative errno when the device cannot be identified.
 */
int installer_storage_is_usb(const char *disk_path)
{
    struct stat info;
    if (!disk_path) return -EINVAL;
    if (stat(disk_path, &info) < 0) return -errno;
    if (!S_ISBLK(info.st_mode)) return -ENOTBLK;
    return installer_storage_is_usb_at("/sys", major(info.st_rdev), minor(info.st_rdev));
}
