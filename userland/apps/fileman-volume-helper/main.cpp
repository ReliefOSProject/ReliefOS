#include "../fileman/volumes.h"

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    char operation[] = "--volume-action";
    char *arguments[] = {argv[0], operation, argv[1], argv[2], argv[3], nullptr};
    return fm::volume_command(5, arguments);
}
