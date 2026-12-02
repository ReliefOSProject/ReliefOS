/* SPDX-License-Identifier: Apache-2.0 */
#include "associations.h"
#include <cassert>
#include <cerrno>

int main(int argc, char **argv)
{
    assert(argc == 3);
    assert(fileman_mime_application(argv[1], "sh -c true", true) == -EINVAL);
    assert(fileman_mime_application(argv[1], argv[2], true) == 0);
    assert(fileman_mime_open(argv[1]) == 0);
}
