#include <stdio.h>
#include <string.h>

extern int installer_swap_storage_supported_at(const char *,unsigned,unsigned) __attribute__((weak));

extern int installer_storage_is_usb_at(const char *, unsigned, unsigned);

int main(int argc,char **argv)
{
    if (argc!=5) return 2;
    if (!installer_swap_storage_supported_at) {
        fputs("FAIL: selected-disk sysfs preflight is absent\n",stderr);return 1;
    }
    int usb = installer_storage_is_usb_at(argv[1], 8, 0);
    if ((!strcmp(argv[4], "yes") && usb != 1) ||
        (!strcmp(argv[4], "no") && usb > 0)) {
        fprintf(stderr, "FAIL: %s USB detection result=%d\n", argv[3], usb);
        return 1;
    }
    int rc=installer_swap_storage_supported_at(argv[1],8,0);
    if ((!strcmp(argv[2],"yes") && !rc) || (!strcmp(argv[2],"no") && rc<0)) return 0;
    fprintf(stderr,"FAIL: %s expected %s result=%d\n",argv[3],argv[2],rc);
    return 1;
}
