#!/bin/bash
# Run as namespace root inside a private mount/PID namespace with real pacman.
set -Eeuo pipefail
export LC_ALL=C

bundle=$(realpath -e -- "$1")
prune=$(realpath -e -- "$2")
[[ $(id -u) == 0 && $$ == 1 ]] || { echo 'requires root in a private mount/PID namespace' >&2; exit 2; }
mount --make-rprivate /
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-prune.XXXXXXXX")
root=$work/root
cleanup() {
    local result=$? path
    set +e
    if (( result )); then
        pacman --sysroot "$root" -Ql > "$work/package-inventory.log" 2>&1
        pacman --sysroot "$root" --debug -Qo /usr/lib/reliefos/kernel/current-release > "$work/pointer-owner.log" 2>&1
        for log in "$work"/*.log; do
            [[ -f $log ]] || continue
            printf '\nreliefos-kernel-prune test log %s\n' "${log##*/}" >&2
            cat -- "$log" >&2
        done
    fi
    for path in "$root/proc" "$root/boot" "$root/dev/null" "$root/dev/urandom"; do
        if mountpoint -q "$path" && ! umount "$path"; then
            exit "$result"
        fi
    done
    rm -rf -- "$work"
    exit "$result"
}
trap cleanup EXIT
trap 'printf "failed at line %s\n" "$LINENO" >&2' ERR
mkdir -p "$root"/{usr/bin,usr/lib,etc,boot,proc,dev,run,var/lib/pacman,var/cache/pacman/pkg} "$work/bin" "$work/packages"
ln -s usr/bin "$root/bin"
ln -s usr/bin "$root/sbin"
ln -s usr/lib "$root/lib"
ln -s usr/lib "$root/lib64"
ln -s bin "$root/usr/sbin"
ln -s lib "$root/usr/lib64"

copy_executable() {
    local source=$1 destination=${2-$1} library
    install -Dm755 "$source" "$root$destination"
    while IFS= read -r library; do
        install -Dm755 "$library" "$root$library"
    done < <(ldd "$source" | awk '/=> \// {print $3} /^[[:space:]]*\// {print $1}')
}
for command in bash pacman pacman-conf realpath wc findmnt flock mkdir mktemp cp rm cat; do
    copy_executable "$(command -v "$command")"
done
copy_executable "$bundle" /usr/bin/reliefos-kernel-bundle
install -m755 "$prune" "$root/usr/bin/reliefos-kernel-prune"
ln -s "$bundle" "$work/bin/reliefos-kernel-bundle"
export PATH=$work/bin:/usr/bin:/bin
mount --bind "$root/boot" "$root/boot"
for device in null urandom; do
    touch "$root/dev/$device"
    mount --bind "/dev/$device" "$root/dev/$device"
done
mount -t proc proc "$root/proc"
cat > "$root/etc/pacman.conf" <<'CONF'
[options]
Architecture = x86_64
SigLevel = Never
HookDir = /etc/pacman.d/hooks
HookDir = /etc/pacman.d/extra-hooks
CONF
pacman=(pacman --sysroot "$root" --noconfirm)

declare -A releases packages
make_kernel() {
    local key=$1 version=$2 digit=$3 abi release name stage
    printf -v abi '%064d' 0
    abi=${abi//0/$digit}
    release=$version-ko1-${abi:0:12}
    name=reliefos-kernel-$release-$abi
    releases[$key]=$release
    packages[$key]=$name
    stage=$work/$key
    mkdir -p "$stage/usr/lib/modules/$release/kernel"
    printf 'kernel %s\n' "$release" > "$stage/usr/lib/modules/$release/kernel.sys"
    printf 'CONFIG_MODULES=y\n' > "$stage/usr/lib/modules/$release/config"
    printf '%s\n' "$abi" > "$stage/usr/lib/modules/$release/module.abi"
    printf 'module %s\n' "$release" > "$stage/usr/lib/modules/$release/kernel/example.ko"
    cat > "$stage/.PKGINFO" <<PKG
pkgname = $name
pkgbase = $name
pkgver = 1-1
arch = x86_64
size = 0
PKG
    tar --owner=0 --group=0 --numeric-owner -czf "$work/packages/$name.pkg.tar.gz" -C "$stage" .PKGINFO usr
    mkdir -p "$root/.reliefos/kernel-bundles/$release/persistent"
    printf 'retained payload %s\n' "$release" > "$root/.reliefos/kernel-bundles/$release/persistent/payload"
}
make_kernel running 5.3.0 1
make_kernel installed 5.3.1 2
make_kernel confirmed 5.3.2 3
make_kernel slot 5.3.3 4
make_kernel dependency 5.3.4 5
make_kernel obsolete 5.2.0 a
make_kernel older 5.2.1 b
make_kernel partial 5.2.2 c
export RELIEFOS_TEST_UNAME_RELEASE=${releases[running]}
mkdir -p "$work/meta/usr/lib/reliefos/kernel"
printf '%s\n' "${releases[installed]}" > "$work/meta/usr/lib/reliefos/kernel/current-release"
cat > "$work/meta/.PKGINFO" <<PKG
pkgname = reliefos-kernel
pkgbase = reliefos-kernel
pkgver = 1-1
arch = x86_64
size = 0
depend = ${packages[dependency]}=1-1
PKG
tar --owner=0 --group=0 --numeric-owner -czf "$work/packages/reliefos-kernel.pkg.tar.gz" -C "$work/meta" .PKGINFO usr
"${pacman[@]}" -U "$work/packages/"*.pkg.tar.gz > "$work/install.log" 2>&1

make_slot() {
    local name=$1 key=$2 generation=$3 confirmed=$4 modules abi kernel_hash initramfs_hash directory record health padding
    modules=$root/usr/lib/modules/${releases[$key]}
    abi=$(<"$modules/module.abi")
    kernel_hash=$(sha256sum "$modules/kernel.sys")
    printf 'fixture initramfs %s\n' "$key" > "$work/initramfs"
    initramfs_hash=$(sha256sum "$work/initramfs")
    directory=$root/boot/reliefos/versions/${releases[$key]}/${initramfs_hash%% *}
    mkdir -p "$directory" "$root/boot/reliefos/state"
    cp "$modules/kernel.sys" "$directory/kernel.sys"
    cp "$work/initramfs" "$directory/initramfs.cpio"
    "$bundle" --encode-slot "${releases[$key]}" "$abi" "${kernel_hash%% *}" "${initramfs_hash%% *}" > "$directory/boot.env"
    (cd "$directory" && sha256sum kernel.sys initramfs.cpio boot.env) > "$directory/SHA256SUMS"
    record=$(<"$directory/boot.env")
    record=${record/reliefos_generation=1/reliefos_generation=$generation}
    printf '%s' "$record" > "$root/boot/reliefos/state/kernel-$name.env"
    (cd "$root/boot/reliefos/state" && sha256sum "kernel-$name.env") > "$root/boot/reliefos/state/kernel-$name.sha256"
    printf -v health '# GRUB Environment Block\nreliefos_boot_generation=%s\nreliefos_boot_confirmed=%s\nreliefos_boot_remaining=0\n' "$generation" "$confirmed"
    printf -v padding '%1024s' ''
    padding=${padding// /#}
    printf '%s%s' "$health" "${padding:${#health}}" > "$root/boot/reliefos/state/kernel-$name.health"
    printf 'ReliefOS boot health v1\n' > "$root/boot/reliefos/state/boot-health-v1"
}
make_slot A confirmed 8 1
make_slot B slot 7 0
printf 'user module\n' > "$root/usr/lib/modules/${releases[obsolete]}/user.ko"
printf 'user GRUB configuration\n' > "$root/boot/grub.cfg"
find "$root/boot" "$root/.reliefos" -type f -exec sha256sum {} + | sort > "$work/retained.before"

prune_command=(bash "$prune")
"${prune_command[@]}" --dry-run "$root" "$root/boot" > "$work/preview.log" 2>&1
for key in obsolete older partial; do
    grep -Fxq "${packages[$key]}" "$work/preview.log"
    "${pacman[@]}" -Q "${packages[$key]}" > /dev/null
done
for key in running installed confirmed slot dependency; do
    if grep -Fxq "${packages[$key]}" "$work/preview.log"; then
        echo "preview proposed a protected or required package: $key" >&2
        exit 1
    fi
done
printf 'PASS dry-run protects running, installed, confirmed, older valid slot and metapackage dependency\n'

touch "$root/var/lib/pacman/db.lck"
if "${prune_command[@]}" --noconfirm "$root" "$root/boot" > "$work/database-lock.log" 2>&1; then
    echo 'cleanup ignored the pacman lock' >&2
    exit 1
fi
grep -Fq 'unable to lock database' "$work/database-lock.log"
[[ -f $root/var/lib/pacman/db.lck ]]
flock -n "$root/var/lib/reliefos/boot-update/lock" true
rm "$root/var/lib/pacman/db.lck"
printf 'PASS pacman database lock failure releases updater lock\n'

exec {updater_lock}>> "$root/var/lib/reliefos/boot-update/lock"
flock -x "$updater_lock"
if timeout --kill-after=2 1 "${prune_command[@]}" --dry-run "$root" "$root/boot" > "$work/updater-lock.log" 2>&1; then
    echo 'cleanup ignored the boot updater lock' >&2
    exit 1
else
    [[ $? == 124 ]]
fi
flock -u "$updater_lock"
exec {updater_lock}>&-
"${prune_command[@]}" --dry-run "$root" "$root/boot" > "$work/lock-retry.log" 2>&1
printf 'PASS updater serialization and retry\n'

mkdir -p "$root/etc/pacman.d/hooks" "$root/etc/pacman.d/extra-hooks" "$root/usr/share/libalpm/hooks"
cat > "$root/etc/pacman.d/hooks/10-reliefos-prune-test.hook" <<'HOOK'
[Trigger]
Operation = Remove
Type = Package
Target = reliefos-kernel-*

[Action]
When = PreTransaction
Exec = /usr/bin/bash /run/prune-pre
NeedsTargets
AbortOnFail
HOOK
cat > "$root/run/prune-pre" <<'SCRIPT'
#!/usr/bin/bash
set -eu
[[ -f /var/lib/pacman/db.lck ]]
cat > /run/prune-targets
printf 'pre\n' >> /run/prune-hook-order
if [[ -f /run/prune-race-release ]]; then
    cat /run/prune-race-release > /usr/lib/reliefos/kernel/current-release
fi
SCRIPT
cat > "$root/etc/pacman.d/extra-hooks/90-reliefos-prune-test.hook" <<'HOOK'
[Trigger]
Operation = Remove
Type = Package
Target = reliefos-kernel-*

[Action]
When = PostTransaction
Exec = /usr/bin/bash -c "printf 'post\n' >> /run/prune-hook-order"
HOOK
cat > "$root/usr/share/libalpm/hooks/80-reliefos-prune-test.hook" <<'HOOK'
[Trigger]
Operation = Remove
Type = Package
Target = reliefos-kernel-*

[Action]
When = PostTransaction
Exec = /usr/bin/bash -c "printf 'system\n' >> /run/prune-hook-order"
HOOK
printf '%s\n' "${releases[obsolete]}" > "$root/run/prune-race-release"
if "${prune_command[@]}" --noconfirm "$root" "$root/boot" > "$work/guard-abort.log" 2>&1; then
    echo 'transaction removed a newly protected release' >&2
    exit 1
fi
grep -Fq 'transaction targets a protected release' "$work/guard-abort.log"
[[ $(cat "$root/run/prune-hook-order") == pre ]]
for key in obsolete older partial; do
    "${pacman[@]}" -Q "${packages[$key]}" > /dev/null
    [[ -f $root/usr/lib/modules/${releases[$key]}/kernel.sys ]]
done
printf '%s\n' "${releases[installed]}" > "$root/usr/lib/reliefos/kernel/current-release"
rm "$root/run/prune-race-release"
printf 'PASS AbortOnFail rechecks protection inside the real pacman lock before any removal\n'

cp "$root/usr/lib/modules/${releases[slot]}/module.abi" "$work/slot.abi"
printf '%064d\n' 0 > "$root/usr/lib/modules/${releases[slot]}/module.abi"
if "${prune_command[@]}" --dry-run "$root" "$root/boot" > "$work/abi-failure.log" 2>&1; then
    echo 'cleanup accepted a mismatched protected ABI' >&2
    exit 1
fi
cp "$work/slot.abi" "$root/usr/lib/modules/${releases[slot]}/module.abi"

# A prior partial unlink must not prevent the later standard removal transaction.
rm "$root/usr/lib/modules/${releases[partial]}/kernel.sys"
"${prune_command[@]}" --noconfirm "$root" "$root/boot" > "$work/removal.log" 2>&1
for key in obsolete older partial; do
    if "${pacman[@]}" -Q "${packages[$key]}" > /dev/null 2>&1; then
        echo "obsolete package survived cleanup: $key" >&2
        exit 1
    fi
    [[ ! -e $root/usr/lib/modules/${releases[$key]}/kernel/example.ko ]]
done
for key in running installed confirmed slot dependency; do
    "${pacman[@]}" -Q "${packages[$key]}" > /dev/null
    [[ -f $root/usr/lib/modules/${releases[$key]}/kernel.sys ]]
    [[ -f $root/usr/lib/modules/${releases[$key]}/kernel/example.ko ]]
done
[[ $(cat "$root/run/prune-hook-order") == $'pre\npre\nsystem\npost' ]]
[[ $(cat "$root/usr/lib/modules/${releases[obsolete]}/user.ko") == 'user module' ]]
find "$root/boot" "$root/.reliefos" -type f -exec sha256sum {} + | sort > "$work/retained.after"
cmp "$work/retained.before" "$work/retained.after"
printf 'PASS separate removal transaction, partial-unlink retry, normal hooks, external modules and persistent/ESP retention\n'

"${prune_command[@]}" --noconfirm "$root" "$root/boot" > "$work/repeat.log" 2>&1
[[ $(cat "$root/run/prune-hook-order") == $'pre\npre\nsystem\npost' ]]
[[ -z $(find "$root/run" -maxdepth 1 -name 'reliefos-kernel-prune.*' -print -quit) ]]
printf 'PASS repeated cleanup is safe and private guards are removed\n'
