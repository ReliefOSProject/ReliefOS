#!/bin/bash
# Stage one downloadable testing snapshot. Only host GnuPG sees private keys.
set -euo pipefail
export LC_ALL=C
source_root=$1
output=$2
image=$3
identity=$4
repo=reliefos-testing

fail() { printf 'arch-rpr-testing: %s\n' "$*" >&2; exit 1; }
for tool in gpg gpgv; do
    command -v "$tool" >/dev/null || fail "missing host tool: $tool"
done
home=$(realpath -e -- "${RPR_GNUPGHOME:?use a dedicated GnuPG signing home}")
fingerprint=${RPR_SIGNING_FINGERPRINT:?set the full primary signing-key fingerprint}
fingerprint=${fingerprint^^}
[[ $fingerprint =~ ^[0-9A-F]{40}$ ]] || fail 'expected the full primary signing-key fingerprint'
[[ -d $home && -O $home && $(stat -c %a -- "$home") == 700 ]] || fail 'expected a caller-owned mode 0700 GnuPG home'
[[ $home/ != "$source_root/"* && $home/ != "$output/"* ]] || fail 'keep the signing home outside the checkout and build output'
gpg=(gpg --no-options --homedir "$home" --batch)
primary=$("${gpg[@]}" --with-colons --fingerprint --list-secret-keys "$fingerprint" |
    awk -F: '$1 == "sec" {primary = 1} $1 == "fpr" && primary {print $10; primary = 0}')
[[ $primary == "$fingerprint" ]] || fail 'specified primary private key is unavailable'

shopt -s nullglob
inputs=()
archives=()
for package in libreliefos:x86_64 paru:x86_64 reliefos-filesystem:any; do
    name=${package%:*}
    arch=${package#*:}
    candidates=("$output"/packages/arch/"$name"-*-"$arch".pkg.tar.zst)
    [[ ${#candidates[@]} == 1 && -f ${candidates[0]} && ! -L ${candidates[0]} ]] ||
        fail "expected exactly one regular $name archive; run arch-build in this output"
    [[ ${candidates[0]##*/} =~ ^[A-Za-z0-9._+-]+$ ]] || fail 'invalid package filename'
    inputs+=("${candidates[0]}")
    archives+=("${candidates[0]##*/}")
done

boot_pointer=$output/packages/arch/reliefos-boot-current
[[ -f $boot_pointer && ! -L $boot_pointer ]] || fail 'missing regular boot package pointer; run arch-build'
mapfile -t boot_packages < "$boot_pointer"
boot_pattern='^reliefos-boot-1\.([1-9][0-9]*)-1-any\.pkg\.tar\.zst$'
[[ ${#boot_packages[@]} == 1 && ${boot_packages[0]} =~ $boot_pattern ]] || fail 'invalid boot package pointer'
boot=${boot_packages[0]}
boot_sequence=${BASH_REMATCH[1]}
[[ -f $output/packages/arch/$boot && ! -L $output/packages/arch/$boot ]] || fail 'missing regular boot package'
inputs+=("$output/packages/arch/$boot")
archives+=("$boot")

current=$output/packages/arch/reliefos-kernel-current
[[ -f $current && ! -L $current ]] || fail 'missing regular kernel package pointer; run arch-build'
mapfile -t kernel_packages < "$current"
[[ ${#kernel_packages[@]} == 2 ]] || fail 'kernel package pointer must contain two filenames'
payload=${kernel_packages[0]}
update=${kernel_packages[1]}
payload_pattern='^reliefos-kernel-[a-z0-9._+-]+-[0-9a-f]{64}-1-1-x86_64\.pkg\.tar\.zst$'
update_pattern='^reliefos-kernel-1\.[1-9][0-9]*-1-x86_64\.pkg\.tar\.zst$'
[[ $payload =~ $payload_pattern && $update =~ $update_pattern ]] || fail 'invalid kernel package filename'
for file in "$payload" "$update"; do
    [[ -f $output/packages/arch/$file && ! -L $output/packages/arch/$file ]] ||
        fail "missing regular kernel package: $file"
done

work=$(mktemp -d "$output/.rpr-testing.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
site=$work/site
public=$site/$repo.gpg
mkdir -m 755 -- "$site"
mkdir -m 700 -- "$work/verify"
"${gpg[@]}" --export-options export-minimal --export "$fingerprint" > "$public"
[[ -s $public ]] || fail 'public-key export is empty'
printf '%s:4:\n' "$fingerprint" > "$work/$repo-trusted"
: > "$work/$repo-revoked"
cp -- "$public" "$work/$repo.gpg"
cp -- "${inputs[@]}" "$site/"

parent=$output/rpr-testing
[[ ! -L $parent ]] || fail 'refusing a symlinked snapshot directory'
mkdir -p -- "$parent"
pointer=$parent/current-$fingerprint
previous_update=
kernel_archives=()
if [[ -e $pointer || -L $pointer ]]; then
    [[ -f $pointer && ! -L $pointer ]] || fail 'kernel history pointer is not a regular file'
    mapfile -t previous_id < "$pointer"
    [[ ${#previous_id[@]} == 1 && ${previous_id[0]} =~ ^[0-9a-f]{64}$ ]] || fail 'invalid kernel history pointer'
    previous=$parent/${previous_id[0]}
    [[ -d $previous && ! -L $previous && -f $previous/SHA256SUMS && ! -L $previous/SHA256SUMS ]] ||
        fail 'previous snapshot is missing'
    manifest_id=$(sha256sum -- "$previous/SHA256SUMS")
    [[ ${manifest_id%% *} == "${previous_id[0]}" ]] || fail 'previous snapshot manifest does not match its identity'
    (cd -- "$previous" && sha256sum --quiet -c SHA256SUMS) || fail 'previous snapshot checksum failed'
    gpgv --homedir "$work/verify" --keyring "$public" -- "$previous/$repo.db.sig" "$previous/$repo.db" ||
        fail 'previous snapshot is not signed by this key'
    previous_boots=("$previous"/reliefos-boot-*-any.pkg.tar.zst)
    (( ${#previous_boots[@]} <= 1 )) || fail 'previous snapshot has multiple boot packages'
    if (( ${#previous_boots[@]} == 1 )); then
        previous_boot=${previous_boots[0]}
        [[ ${previous_boot##*/} =~ $boot_pattern && -f $previous_boot && ! -L $previous_boot ]] ||
            fail 'invalid previous boot package'
        previous_boot_sequence=${BASH_REMATCH[1]}
        gpgv --homedir "$work/verify" --keyring "$public" -- "$previous_boot.sig" "$previous_boot"
        if (( ${#boot_sequence} < ${#previous_boot_sequence} )) ||
            { (( ${#boot_sequence} == ${#previous_boot_sequence} )) && [[ $boot_sequence < $previous_boot_sequence ]]; }; then
            fail 'boot package version is older than the previous snapshot'
        fi
        if [[ $boot_sequence == "$previous_boot_sequence" ]]; then
            cmp -s -- "$previous_boot" "$output/packages/arch/$boot" ||
                fail 'boot package version has different contents from the previous snapshot'
        fi
    fi
    previous_updates=("$previous"/reliefos-kernel-1.*-1-x86_64.pkg.tar.zst)
    [[ ${#previous_updates[@]} == 1 && ${previous_updates[0]##*/} =~ $update_pattern ]] ||
        fail 'previous snapshot has no unique kernel update package'
    gpgv --homedir "$work/verify" --keyring "$public" -- "${previous_updates[0]}.sig" "${previous_updates[0]}"
    cp -- "${previous_updates[0]}" "$work/previous-update.pkg.tar.zst"
    previous_update=/rpr-work/previous-update.pkg.tar.zst
    previous_payloads=("$previous"/reliefos-kernel-*-1-1-x86_64.pkg.tar.zst)
    (( ${#previous_payloads[@]} > 0 )) || fail 'previous snapshot has no versioned kernel packages'
    for file in "${previous_payloads[@]}"; do
        [[ ${file##*/} =~ $payload_pattern && -f $file && ! -L $file ]] || fail 'invalid previous kernel package'
        gpgv --homedir "$work/verify" --keyring "$public" -- "$file.sig" "$file"
        cp -- "$file" "$site/"
        kernel_archives+=("${file##*/}")
    done
fi

if [[ -e $site/$payload ]]; then
    cmp -s -- "$site/$payload" "$output/packages/arch/$payload" ||
        fail 'kernel package identity has different contents from the previous snapshot'
else
    cp -- "$output/packages/arch/$payload" "$site/"
    kernel_archives+=("$payload")
fi
cp -- "$output/packages/arch/$update" "$site/"
archives+=("${kernel_archives[@]}" "$update")

# Mount only the recipe and scratch data, not the outer O, Git, or signing home.
arch() {
    docker run --rm --pull=never --platform=linux/amd64 --read-only --network none \
        --cap-drop=ALL --security-opt=no-new-privileges --user "$identity" \
        --tmpfs /tmp:rw,nosuid,nodev,mode=1777 --env HOME=/tmp \
        --mount "type=bind,src=$work,dst=/rpr-work,bind-recursive=disabled" \
        --mount "type=bind,src=$source_root/packages/arch/reliefos-testing-keyring,dst=/keyring,readonly,bind-recursive=disabled" \
        --mount "type=bind,src=$source_root/tools/build/arch-rpr-kernel-check.sh,dst=/kernel-check.sh,readonly" \
        --workdir /rpr-work/site "$image" "$@"
}
arch bash /kernel-check.sh "$payload" "$update" "$previous_update" "${kernel_archives[@]}"
[[ $(arch pacman -Qp -- "/rpr-work/site/$boot") == "reliefos-boot 1.$boot_sequence-1" ]] ||
    fail 'boot package metadata disagrees with its filename'
arch env "SOURCE_DATE_EPOCH=$(git -C "$source_root" show -s --format=%ct HEAD)" \
    RELIEFOS_TESTING_KEYRING_DIR=/rpr-work \
    makepkg --dir /keyring --nocolor --nosign \
    SRCDEST=/rpr-work BUILDDIR=/rpr-work/build PKGDEST=/rpr-work/site

keyrings=("$site"/reliefos-testing-keyring-*-any.pkg.tar.zst)
[[ ${#keyrings[@]} == 1 ]] || fail 'keyring packaging did not produce one archive'
archives+=("${keyrings[0]##*/}")
arch repo-add --nocolor "$repo.db.tar.gz" "${archives[@]}"
# Publish ordinary files so static HTTP hosts need not support symlink aliases.
for kind in db files; do
    mv -fT -- "$site/$repo.$kind.tar.gz" "$site/$repo.$kind"
done

for file in "${archives[@]}" "$repo.db" "$repo.files"; do
    "${gpg[@]}" --local-user "$fingerprint" --output "$site/$file.sig" --detach-sign -- "$site/$file"
    gpgv --homedir "$work/verify" --keyring "$public" -- "$site/$file.sig" "$site/$file"
done
(cd -- "$site" && sha256sum -- ./*) > "$work/SHA256SUMS"
id=$(sha256sum -- "$work/SHA256SUMS")
mv -- "$work/SHA256SUMS" "$site/"
snapshot=$parent/${id%% *}
if [[ -e $snapshot || -L $snapshot ]]; then
    [[ -d $snapshot && ! -L $snapshot ]] || fail 'snapshot path is not a regular directory'
    diff -qr -- "$site" "$snapshot" || fail 'snapshot already exists with different contents'
else
    mv -T -- "$site" "$snapshot"
fi
printf '%s\n' "${id%% *}" > "$work/current"
mv -fT -- "$work/current" "$pointer"
printf 'arch-rpr-testing: snapshot %s\n' "$snapshot"
