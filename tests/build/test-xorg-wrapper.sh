#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Exercise the real wrapper using only private fixture paths.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(mktemp -d)
scenario=setup
cleanup() {
    status=$?
    if [ "$status" -ne 0 ]; then
        printf 'FAIL Xorg wrapper: %s\n' "$scenario" >&2
        for output in argv fbset-argv expected trace var/log/reliefos-xorg-console.log; do
            path=$w/$output
            if [ -f "$path" ]; then
                printf '%s:\n' "$output" >&2
                cat "$path" >&2
            fi
        done
    fi
    rm -rf "$w"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
fail() { printf '%s\n' "$1" >&2; exit 1; }
mkdir -p "$w/dev/dri" "$w/sys/class/drm/card0/device" "$w/etc/X11" \
    "$w/usr/bin" "$w/usr/sbin" "$w/var/log"
printf 'tty1 input\n' > "$w/dev/tty1"
# The wrapper only probes the node type. A private alias to /dev/null gives
# an unprivileged test a real character device without using host DRM/mknod.
ln -s /dev/null "$w/dev/dri/card0"
cp "$src/system/xorg/xorg.conf" "$w/etc/X11/xorg.conf"
# Rebase absolute runtime paths without adding test-only environment inputs to
# the production launcher. Shell/system commands still execute normally.
sed -e "s@/dev/@$w/dev/@g" -e "s@/sys/@$w/sys/@g" \
    -e "s@/etc/@$w/etc/@g" -e "s@/run/@$w/run/@g" \
    -e "s@/usr/@$w/usr/@g" -e "s@/var/@$w/var/@g" \
    "$src/system/xorg/xorg-tty-wrapper" > "$w/wrapper"
cat > "$w/usr/bin/Xorg" <<'EOF'
#!/bin/sh
printf '%s\n' "$@" > "$XORG_CAPTURE"
printf 'Xorg\n' >> "$PLYMOUTH_TRACE"
cat
printf 'Xorg diagnostic\n' >&2
EOF
cat > "$w/usr/sbin/fbset" <<'EOF'
#!/bin/sh
printf '%s\n' "$@" > "$FBSET_CAPTURE"
exit "${FBSET_STATUS:-0}"
EOF
cat > "$w/usr/sbin/plymouth" <<'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$PLYMOUTH_TRACE"
case "$1" in
    --ping) exit "${PLYMOUTH_PING_STATUS:-1}" ;;
    update) exit "${PLYMOUTH_UPDATE_STATUS:-0}" ;;
esac
EOF
chmod +x "$w/usr/bin/Xorg" "$w/usr/sbin/fbset" "$w/usr/sbin/plymouth"
export PATH="$w/usr/sbin:/usr/bin:/bin"
export XORG_CAPTURE=$w/argv
export FBSET_CAPTURE=$w/fbset-argv
export PLYMOUTH_TRACE=$w/trace
pci=$w/sys/class/drm/card0/device
set_pci() {
    printf '%s\n' "$1" > "$pci/vendor"
    printf '%s\n' "$2" > "$pci/device"
}
run_wrapper() {
    scenario=$1
    shift
    rm -f "$w/argv" "$w/fbset-argv" "$w/expected" "$PLYMOUTH_TRACE"
    rm -rf "$w/run/X11"
    sh "$w/wrapper" "$@" > "$w/output" 2>&1 || fail 'wrapper exited unsuccessfully'
    [ ! -s "$w/output" ] || fail 'Xorg output escaped to the caller'
    cmp "$src/system/xorg/xorg.conf" "$w/etc/X11/xorg.conf" || fail 'system configuration changed'
}
expect_exact_argv() {
    printf '%s\n' "$@" > "$w/expected"
    cmp "$w/expected" "$w/argv" || fail 'Xorg arguments differ'
}
expect_argv() {
    expect_exact_argv -background none "$@"
}
expect_defaults() {
    expect_argv :0 vt1
    [ ! -d "$w/run/X11" ] || fail 'fallback generated a hardware configuration'
}

for backend in virtio svga; do
    case "$backend" in
        virtio) set_pci 0x1af4 0x1050; flip=true ;;
        svga) set_pci 0x15ad 0x0405; flip=false ;;
    esac
    run_wrapper "$backend hardware cursor configuration" :0 vt1
    config=$w/run/X11/xorg-$backend.conf
    expect_argv -config "$config" :0 vt1
    grep -Fq 'Option "SWcursor" "false"' "$config" || fail 'hardware cursor was not enabled'
    grep -Fq "Option \"PageFlip\" \"$flip\"" "$config" || fail 'unexpected page flip policy'
    [ ! -f "$w/fbset-argv" ] || fail 'DRM backend invoked fbset'
    for option in -config -configdir; do
        run_wrapper "$backend administrator $option override" :0 "$option" 'custom config path' vt1
        expect_argv :0 "$option" 'custom config path' vt1
        [ ! -d "$w/run/X11" ] || fail 'administrator override generated a hardware configuration'
    done
done

set_pci 0x8086 0x1916
run_wrapper 'HD 520 software rendering and DRM damage updates' :0 vt1
config=$w/run/X11/xorg-intel-hd520.conf
expect_argv -config "$config" :0 vt1
grep -Fq 'Driver "modesetting"' "$config" || fail 'HD 520 did not select modesetting'
grep -Fq 'Option "AccelMethod" "none"' "$config" || fail 'HD 520 attempted glamor'
grep -Fq 'Option "SWcursor" "true"' "$config" || fail 'HD 520 disabled its software cursor'
grep -Fq 'Option "PageFlip" "false"' "$config" || fail 'HD 520 enabled Xorg Present flips'
run_wrapper 'HD 520 administrator config' :0 -config '/etc/X11/custom.conf' vt1
expect_argv :0 -config '/etc/X11/custom.conf' vt1
[ ! -d "$w/run/X11" ] || fail 'administrator override generated a hardware configuration'

set_pci 0x1af4 0xffff
run_wrapper 'unknown PCI device' :0 vt1
expect_defaults
set_pci 0xffff 0x1050
run_wrapper 'unknown PCI vendor' :0 vt1
expect_defaults
for field in vendor device; do
    set_pci 0x1af4 0x1050
    rm "$pci/$field"
    run_wrapper "missing PCI $field" :0 vt1
    expect_defaults
done
set_pci 0x1af4 0x1050
rm "$w/dev/dri/card0"
touch "$w/dev/dri/card0"
run_wrapper 'regular file is not a DRM node' :0 vt1
expect_defaults
rm "$w/dev/dri/card0"
run_wrapper 'missing DRM node' :0 vt1
expect_defaults
[ ! -f "$w/fbset-argv" ] || fail 'missing framebuffer invoked fbset'
ln -s /dev/null "$w/dev/fb0"
ln -s /dev/null "$w/dev/dri/card0"
run_wrapper 'DRM takes precedence over framebuffer' :0 vt1
expect_argv -config "$w/run/X11/xorg-virtio.conf" :0 vt1
[ ! -f "$w/fbset-argv" ] || fail 'DRM backend invoked fbset with a framebuffer present'
rm "$w/dev/dri/card0"
for result in 0 1; do
    export FBSET_STATUS=$result
    run_wrapper "fbdev fallback with fbset exit $result" :0 vt1
    expect_defaults
    printf '%s\n' -fb "$w/dev/fb0" -depth 32 > "$w/expected"
    cmp "$w/expected" "$w/fbset-argv" || fail 'fbdev depth setup arguments differ'
done

export PLYMOUTH_PING_STATUS=0 PLYMOUTH_UPDATE_STATUS=1
run_wrapper 'Plymouth hands the VT to Xorg' :0 vt1 -background black
expect_exact_argv :0 vt1 -background black
printf '%s\n' 'tty1 input' 'Xorg diagnostic' > "$w/expected"
log=$w/var/log/reliefos-xorg-console.log
cmp "$w/expected" "$log" || fail 'Xorg did not use the VT input and console log'
[ "$(stat -c '%a' "$log")" = 640 ] || fail 'wrong Xorg console log permissions'

sh "$src/system/plymouth/plymouth-ready" || fail 'graphical session callback failed'
printf '%s\n' --ping 'update --status=reliefos-graphical-session' deactivate Xorg \
    --ping 'update --status=reliefos-graphical-session' 'quit --retain-splash' > "$w/expected"
cmp "$w/expected" "$PLYMOUTH_TRACE" || fail 'unexpected Plymouth handoff sequence'

scenario='graphical session without Plymouth'
rm -f "$PLYMOUTH_TRACE"
PLYMOUTH_PING_STATUS=1 sh "$src/system/plymouth/plymouth-ready" || fail 'callback requires a daemon'
printf '%s\n' --ping > "$w/expected"
cmp "$w/expected" "$PLYMOUTH_TRACE" || fail 'callback tried to update Plymouth without a daemon'
printf 'PASS Xorg wrapper: display backends, administrator overrides, and Plymouth handoff\n'
