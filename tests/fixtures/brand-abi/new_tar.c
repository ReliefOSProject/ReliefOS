#include <stddef.h>
#include <reliefos/tar.h>

_Static_assert(RELIEFOS_TAR_BLOCK_SIZE == 512U, "tar block changed");

static int (*volatile canonical_entry)(const char *, char *, uint32_t) =
    reliefos_tar_list;

int main(void)
{
    return canonical_entry == NULL;
}
