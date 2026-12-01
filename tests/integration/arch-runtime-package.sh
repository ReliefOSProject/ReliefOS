#!/bin/bash
# Check the actual libreliefos package, not the linker's build directory.
set -euo pipefail

package=$(realpath -e -- "$1")
work=$(mktemp -d "$2/libreliefos-smoke.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

pacman -Qip -- "$package"
bsdtar -tf "$package" > "$work/files"
while IFS= read -r path; do
    case $path in
        .PKGINFO|.BUILDINFO|.MTREE|usr/|usr/lib/|usr/lib/libreliefos.so|usr/lib/libreliefos.so.2|\
        usr/include/|usr/include/reliefos/|usr/include/reliefos/*|\
        usr/share/|usr/share/licenses/|usr/share/licenses/libreliefos/|usr/share/licenses/libreliefos/*) ;;
        *) printf 'unexpected libreliefos package entry: %s\n' "$path" >&2; exit 1 ;;
    esac
done < "$work/files"
mkdir "$work/extracted"
bsdtar -xf "$package" -C "$work/extracted"
usr=$work/extracted/usr
lib=$usr/lib/libreliefos.so.2
[[ -f $lib && ! -L $lib && $(readlink -- "$usr/lib/libreliefos.so") == libreliefos.so.2 ]]
if [[ -e $usr/include/reliefos/api.h ]] || \
   nm -D --defined-only "$lib" | awk '{print $NF}' | grep -Eq '^(reliefos|leonos)_api_'; then
    echo 'retired application-format API is present in the runtime package' >&2
    exit 1
fi
readelf -d "$lib" > "$work/dynamic"
grep -Eq '\(SONAME\).*\[libreliefos\.so\.2\]' "$work/dynamic"
grep -Eq '\(NEEDED\).*\[libc\.so\.6\]' "$work/dynamic"
if grep -E 'RPATH|RUNPATH|\(NEEDED\).*(musl|mimalloc|\[libc\.so\])' "$work/dynamic"; then
    echo 'unexpected runtime loader dependency or search path' >&2
    exit 1
fi

# Compile against the installed SDK alongside the unmodified Arch headers.
cat > "$work/consumer.c" <<'C'
#include <gnu/libc-version.h>
#include <linux/input.h>
#include <signal.h>
#include <termios.h>
#include <reliefos/net_control.h>
#include <reliefos/pty_abi.h>
#include <reliefos/signal_abi.h>
#include <reliefos/syscall.h>
#include <reliefos/text.h>

_Static_assert(RELIEFOS_O_CLOEXEC == O_CLOEXEC, "open flags must agree");
_Static_assert(RELIEFOS_MAP_PRIVATE == MAP_PRIVATE, "mmap flags must agree");
_Static_assert(sizeof(struct reliefos_pty_termios) == 44, "termios2 size");
_Static_assert(sizeof(struct reliefos_linux_sigaction) == 32, "kernel sigaction size");

int main(void)
{
    struct reliefos_stat st;
    char utf8[4];
    uint32_t length, replacements;
    if (!*gnu_get_libc_version() || reliefos_stat_legacy(".", &st) ||
        st.type != RELIEFOS_FS_TYPE_DIR)
        return 1;
    return reliefos_text_decode("\xd6\xd0", 2, RELIEFOS_TEXT_ENCODING_GBK,
                                utf8, sizeof utf8, &length, &replacements) ||
           replacements != 0 || length != 3 || memcmp(utf8, "\xe4\xb8\xad", 3);
}
C
cc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -I"$usr/include" \
    "$work/consumer.c" -L"$usr/lib" -lreliefos -o "$work/consumer"
LD_LIBRARY_PATH="$usr/lib" "$work/consumer"
printf 'libreliefos: merged-usr archive, glibc ELF and installed-header consumer verified\n'
