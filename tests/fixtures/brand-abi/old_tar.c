#include <stddef.h>
#include <leonos/tar.h>

_Static_assert(LEONOS_TAR_BLOCK_SIZE == 512U, "tar block changed");

static int (*volatile legacy_entry)(const char *, char *, uint32_t) =
    leonos_tar_list;

int main(void)
{
    return legacy_entry == NULL;
}
