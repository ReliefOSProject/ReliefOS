#include <dirent.h>
#include <errno.h>
#include <libintl.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define T(text) gettext(text)

static int print_modules(int show_all)
{
    FILE *modules = fopen("/proc/modules", "r");
    char *line = NULL;
    size_t capacity = 0;
    unsigned int count = 0;

    if (!modules) {
        perror("/proc/modules");
        return -1;
    }
    puts(T("Loaded kernel modules:"));
    while (getline(&line, &capacity, modules) >= 0) {
        printf("  %s", line);
        ++count;
    }
    if (ferror(modules)) {
        perror("/proc/modules");
        free(line);
        fclose(modules);
        return -1;
    }
    free(line);
    fclose(modules);
    if (!count) puts(T("  (none)"));

    if (show_all) {
        DIR *directory = opendir("/sys/module");
        struct dirent *entry;
        if (!directory) {
            perror("/sys/module");
            return -1;
        }
        puts(T("Kernel module inventory:"));
        for (;;) {
            errno = 0;
            entry = readdir(directory);
            if (!entry) break;
            if (entry->d_name[0] != '.') printf("  %s\n", entry->d_name);
        }
        int error = errno;
        closedir(directory);
        if (error) {
            errno = error;
            perror("/sys/module");
            return -1;
        }
    }
    return 0;
}

static int read_attribute(const char *device, const char *attribute,
                          char *value, size_t capacity)
{
    char path[512];
    if (snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/%s",
                 device, attribute) >= (int)sizeof(path)) return -1;
    FILE *file = fopen(path, "r");
    if (!file) return -1;
    if (!fgets(value, capacity, file)) {
        fclose(file);
        return -1;
    }
    fclose(file);
    value[strcspn(value, "\r\n")] = '\0';
    return 0;
}

static int print_devices(void)
{
    const char *path = "/sys/bus/pci/devices";
    DIR *directory = opendir(path);
    struct dirent *entry;
    unsigned int count = 0;

    if (!directory) {
        perror(path);
        return -1;
    }
    puts(T("PCI devices:"));
    for (;;) {
        char vendor[32] = "?", device[32] = "?", class_code[32] = "?";
        char link[512], driver[512];
        ssize_t length;
        errno = 0;
        entry = readdir(directory);
        if (!entry) break;
        if (entry->d_name[0] == '.') continue;
        read_attribute(entry->d_name, "vendor", vendor, sizeof(vendor));
        read_attribute(entry->d_name, "device", device, sizeof(device));
        read_attribute(entry->d_name, "class", class_code, sizeof(class_code));
        printf("  %s  %s:%s  %s", entry->d_name, vendor, device, class_code);
        if (snprintf(link, sizeof(link), "%s/%s/driver", path, entry->d_name) < (int)sizeof(link)) {
            length = readlink(link, driver, sizeof(driver) - 1);
            if (length >= 0) {
                driver[length] = '\0';
                const char *name = strrchr(driver, '/');
                printf("  %s: %s", T("driver"), name ? name + 1 : driver);
            }
        }
        putchar('\n');
        ++count;
    }
    int error = errno;
    closedir(directory);
    if (error) {
        errno = error;
        perror(path);
        return -1;
    }
    if (!count) puts(T("  (none)"));
    return 0;
}

int main(int argc, char **argv)
{
    int show_all = 0;
    setlocale(LC_ALL, "");
    bindtextdomain("driverinfo", "/usr/share/locale");
    bind_textdomain_codeset("driverinfo", "UTF-8");
    textdomain("driverinfo");
    for (int index = 1; index < argc; ++index) {
        if (!strcmp(argv[index], "-a") || !strcmp(argv[index], "--all")) show_all = 1;
        else {
            fprintf(stderr, "%s\n", T("Usage: driverinfo [-a|--all]"));
            return 2;
        }
    }
    if (print_modules(show_all) < 0 || print_devices() < 0) return 1;
    return 0;
}
