#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-fileman.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
if [ ! -f "$src/userland/apps/fileman/boundary.c" ]; then
    printf 'FAIL - file manager has no checked path and X11 handler boundary\n' >&2
    exit 1
fi
${HOSTCC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -I"$src/userland/apps/fileman" "$src/tests/host/test_fileman_boundary.c" \
    "$src/userland/apps/fileman/boundary.c" -o "$work/test"
"$work/test"

# Register a single XDG application in an isolated data/config home and
# exercise the real launcher, not a static list of document extensions.
export XDG_DATA_HOME="$work/data" XDG_CONFIG_HOME="$work/config"
mkdir -p "$XDG_DATA_HOME/applications" "$XDG_CONFIG_HOME"
cat > "$work/viewer" <<'SCRIPT'
#!/bin/sh
printf '%s\n' "$1" > "$FILEMAN_MARKER"
SCRIPT
chmod +x "$work/viewer"
cat > "$XDG_DATA_HOME/applications/test-viewer.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=ReliefOS test viewer
Exec=$work/viewer %f
MimeType=text/plain;
DESKTOP
export FILEMAN_MARKER="$work/result"
printf 'XDG MIME fixture\n' > "$work/a document.txt"
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror \
    -I"$src/userland/apps/fileman" $(pkg-config --cflags gio-unix-2.0) \
    "$src/tests/host/test_fileman_associations.cpp" "$src/userland/apps/fileman/associations.cpp" \
    $(pkg-config --libs gio-unix-2.0) -o "$work/association"
"$work/association" "$work/a document.txt" "$XDG_DATA_HOME/applications/test-viewer.desktop"
for n in 1 2 3 4 5 6 7 8 9 10; do
    [ ! -s "$FILEMAN_MARKER" ] || break
    sleep .05
done
test "$(cat "$FILEMAN_MARKER")" = "$work/a document.txt"
