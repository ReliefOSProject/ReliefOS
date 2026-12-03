#!/bin/bash
# Stage one downloadable signed snapshot. Only host GnuPG sees private keys.
set -euo pipefail
export LC_ALL=C
source_root=$1
output=$2
image=$3
identity=$4
repo=rpr
keyring=reliefos

fail() { printf 'arch-rpr-testing: %s\n' "$*" >&2; exit 1; }
source_commit=$(git -C "$source_root" rev-parse --verify 'HEAD^{commit}') ||
    fail 'cannot determine the ReliefOS source commit'
for tool in gpg gpgv; do
    command -v "$tool" >/dev/null || fail "missing host tool: $tool"
done
fixed_archives=("${archives[@]}")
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
for package in paru:x86_64 reliefos-filesystem:any reliefos-st:x86_64 reliefos-desktop:any; do
    name=${package%:*}
    arch=${package#*:}
    candidates=("$output"/packages/arch/"$name"-*-"$arch".pkg.tar.zst)
    [[ ${#candidates[@]} == 1 && -f ${candidates[0]} && ! -L ${candidates[0]} ]] ||
        fail "expected exactly one regular $name archive; run arch-build in this output"
    [[ ${candidates[0]##*/} =~ ^[A-Za-z0-9._+-]+$ ]] || fail 'invalid package filename'
    inputs+=("${candidates[0]}")
    archives+=("${candidates[0]##*/}")
done

runtime_pointer=$output/packages/arch/libreliefos-current
[[ -f $runtime_pointer && ! -L $runtime_pointer ]] || fail 'missing regular runtime package pointer; run arch-build'
mapfile -t runtime_packages < "$runtime_pointer"
runtime_pattern='^libreliefos-([0-9][A-Za-z0-9._+]*)-([0-9]+(\.[0-9]+)?)-x86_64\.pkg\.tar\.zst$'
[[ ${#runtime_packages[@]} == 1 && ${runtime_packages[0]} =~ $runtime_pattern ]] || fail 'invalid runtime package pointer'
runtime=${runtime_packages[0]}
runtime_version=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
[[ -f $output/packages/arch/$runtime && ! -L $output/packages/arch/$runtime ]] || fail 'missing regular runtime package'
inputs+=("$output/packages/arch/$runtime")
archives+=("$runtime")

# shellcheck source=/dev/null
source "$source_root/tools/build/arch-guest-packages.sh"
declare -a application_packages=() glibc_only_packages=()
reliefos_application_packages || fail 'invalid application package manifest'
app_packages=("${application_packages[@]}")
declare -A app_archives app_versions previous_app_versions glibc_only
for name in "${glibc_only_packages[@]}"; do glibc_only[$name]=1; done
for name in "${app_packages[@]}"; do
    pointer=$output/packages/arch/$name-current
    [[ -f $pointer && ! -L $pointer ]] || fail "missing regular $name package pointer; run arch-build"
    mapfile -t selected < "$pointer"
    pattern="^${name}-([0-9][A-Za-z0-9._+]*)-([0-9]+(\\.[0-9]+)?)-x86_64\\.pkg\\.tar\\.zst$"
    [[ ${#selected[@]} == 1 && ${selected[0]} =~ $pattern ]] || fail "invalid $name package pointer"
    app_archives[$name]=${selected[0]}
    app_versions[$name]=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
    [[ -f $output/packages/arch/${selected[0]} && ! -L $output/packages/arch/${selected[0]} ]] ||
        fail "missing regular $name package"
    inputs+=("$output/packages/arch/${selected[0]}")
    archives+=("${selected[0]}")
done

boot_pointer=$output/packages/arch/reliefos-boot-current
[[ -f $boot_pointer && ! -L $boot_pointer ]] || fail 'missing regular boot package pointer; run arch-build'
mapfile -t boot_packages < "$boot_pointer"
boot_pattern='^reliefos-boot-1\.([1-9][0-9]*)-1-(any|x86_64)\.pkg\.tar\.zst$'
[[ ${#boot_packages[@]} == 1 && ${boot_packages[0]} =~ $boot_pattern ]] || fail 'invalid boot package pointer'
boot=${boot_packages[0]}
boot_sequence=${BASH_REMATCH[1]}
boot_arch=${BASH_REMATCH[2]}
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
printf '%s:4:\n' "$fingerprint" > "$work/$keyring-trusted"
: > "$work/$keyring-revoked"
cp -- "$public" "$work/$keyring.gpg"
cp -- "${inputs[@]}" "$site/"

parent=$output/rpr-testing
[[ ! -L $parent ]] || fail 'refusing a symlinked snapshot directory'
mkdir -p -- "$parent"
pointer=$parent/current-$fingerprint
previous_update=
previous_runtime=
previous=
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
    previous_runtimes=("$previous"/libreliefos-*-x86_64.pkg.tar.zst)
    [[ ${#previous_runtimes[@]} == 1 && ${previous_runtimes[0]##*/} =~ $runtime_pattern &&
       -f ${previous_runtimes[0]} && ! -L ${previous_runtimes[0]} ]] || fail 'previous snapshot has no unique runtime package'
    previous_runtime_version=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
    gpgv --homedir "$work/verify" --keyring "$public" -- "${previous_runtimes[0]}.sig" "${previous_runtimes[0]}"
    cp -- "${previous_runtimes[0]}" "$work/previous-runtime.pkg.tar.zst"
    previous_runtime=/rpr-work/previous-runtime.pkg.tar.zst
    for name in "${app_packages[@]}"; do
        previous_apps=("$previous"/"$name"-*-x86_64.pkg.tar.zst)
        (( ${#previous_apps[@]} <= 1 )) || fail "previous snapshot has multiple $name packages"
        if (( ${#previous_apps[@]} == 1 )); then
            pattern="^${name}-([0-9][A-Za-z0-9._+]*)-([0-9]+(\\.[0-9]+)?)-x86_64\\.pkg\\.tar\\.zst$"
            [[ ${previous_apps[0]##*/} =~ $pattern && -f ${previous_apps[0]} && ! -L ${previous_apps[0]} ]] ||
                fail "invalid previous $name package"
            previous_app_versions[$name]=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
            gpgv --homedir "$work/verify" --keyring "$public" -- "${previous_apps[0]}.sig" "${previous_apps[0]}"
            cp -- "${previous_apps[0]}" "$work/previous-$name.pkg.tar.zst"
        fi
    done
    previous_boots=("$previous"/reliefos-boot-*-any.pkg.tar.zst "$previous"/reliefos-boot-*-x86_64.pkg.tar.zst)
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
        --mount "type=bind,src=$source_root/packages/arch/reliefos-keyring,dst=/keyring,readonly,bind-recursive=disabled" \
        --mount "type=bind,src=$source_root/tools/build/arch-rpr-kernel-check.sh,dst=/kernel-check.sh,readonly" \
        --workdir /rpr-work/site "$image" "$@"
}
arch bash /kernel-check.sh "$payload" "$update" "$previous_update" "${kernel_archives[@]}"
[[ $(arch pacman -Qp -- "/rpr-work/site/$runtime") == "libreliefos $runtime_version" ]] ||
    fail 'runtime package metadata disagrees with its filename'
if [[ -n $previous_runtime ]]; then
    [[ $(arch pacman -Qp -- "$previous_runtime") == "libreliefos $previous_runtime_version" ]] ||
        fail 'previous runtime package metadata disagrees with its filename'
    comparison=$(arch vercmp "$runtime_version" "$previous_runtime_version")
    [[ $comparison != -1 ]] || fail 'runtime package version is older than the previous snapshot'
    if [[ $comparison == 0 ]]; then
        cmp -s -- "$work/previous-runtime.pkg.tar.zst" "$output/packages/arch/$runtime" ||
            fail 'runtime package version has different contents from the previous snapshot'
    fi
fi
for name in "${app_packages[@]}"; do
    [[ $(arch pacman -Qp -- "/rpr-work/site/${app_archives[$name]}") == "$name ${app_versions[$name]}" ]] ||
        fail "$name package metadata disagrees with its filename"
    app_metadata=$(arch bsdtar -xOf "/rpr-work/site/${app_archives[$name]}" .PKGINFO) ||
        fail "cannot read $name package metadata"
    mapfile -t app_runtime_dependencies < <(printf '%s\n' "$app_metadata" |
        awk '/^depend = libreliefos([<>=]|$)/ {sub(/^depend = /, ""); print}')
    if [[ ${glibc_only[$name]:-} == 1 ]]; then
        if [[ ${#app_runtime_dependencies[@]} != 0 ]] || ! grep -Fxq 'depend = glibc' <<< "$app_metadata"; then
            fail "$name package must depend on glibc directly"
        fi
    else
        app_dependency_pattern='^libreliefos>=([0-9][A-Za-z0-9._+]*)-([0-9]+(\.[0-9]+)?)$'
        [[ ${#app_runtime_dependencies[@]} == 1 && ${app_runtime_dependencies[0]} =~ $app_dependency_pattern ]] ||
            fail "$name package lacks a valid minimum runtime dependency"
        app_runtime_version=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
        [[ $(arch vercmp "$runtime_version" "$app_runtime_version") != -1 ]] ||
            fail "$name package requires a newer runtime"
    fi
    if [[ -n ${previous_app_versions[$name]:-} ]]; then
        [[ $(arch pacman -Qp -- "/rpr-work/previous-$name.pkg.tar.zst") == "$name ${previous_app_versions[$name]}" ]] ||
            fail "previous $name package metadata disagrees with its filename"
        comparison=$(arch vercmp "${app_versions[$name]}" "${previous_app_versions[$name]}")
        [[ $comparison != -1 ]] || fail "$name package version is older than the previous snapshot"
        if [[ $comparison == 0 ]]; then
            cmp -s -- "$work/previous-$name.pkg.tar.zst" "$output/packages/arch/${app_archives[$name]}" ||
                fail "$name package version has different contents from the previous snapshot"
        fi
    fi
done
[[ $(arch pacman -Qp -- "/rpr-work/site/$boot") == "reliefos-boot 1.$boot_sequence-1" ]] ||
    fail 'boot package metadata disagrees with its filename'
boot_metadata=$(arch bsdtar -xOf "/rpr-work/site/$boot" .PKGINFO) || fail 'cannot read boot package metadata'
mapfile -t boot_arches < <(printf '%s\n' "$boot_metadata" | sed -n 's/^arch = //p')
[[ ${#boot_arches[@]} == 1 && ${boot_arches[0]} == "$boot_arch" ]] ||
    fail 'boot package architecture disagrees with its filename'
if [[ $boot_arch == x86_64 ]]; then
    mapfile -t boot_runtime_dependencies < <(printf '%s\n' "$boot_metadata" |
        awk '/^depend = libreliefos([<>=]|$)/ {sub(/^depend = /, ""); print}')
    boot_dependency_pattern='^libreliefos>=([0-9][A-Za-z0-9._+]*)-([0-9]+(\.[0-9]+)?)$'
    [[ ${#boot_runtime_dependencies[@]} == 1 && ${boot_runtime_dependencies[0]} =~ $boot_dependency_pattern ]] ||
        fail 'boot package lacks a valid minimum runtime dependency'
    boot_runtime_version=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
    comparison=$(arch vercmp "$runtime_version" "$boot_runtime_version")
    [[ $comparison != -1 ]] || fail 'boot package requires a newer runtime'
fi
arch env "SOURCE_DATE_EPOCH=$(git -C "$source_root" show -s --format=%ct "$source_commit")" \
    RELIEFOS_KEYRING_DIR=/rpr-work \
    makepkg --dir /keyring --nocolor --nosign \
    SRCDEST=/rpr-work BUILDDIR=/rpr-work/build PKGDEST=/rpr-work/site

keyrings=("$site"/reliefos-keyring-*-any.pkg.tar.zst)
[[ ${#keyrings[@]} == 1 ]] || fail 'keyring packaging did not produce one archive'
archives+=("${keyrings[0]##*/}")
if [[ -n $previous ]]; then
    # Keep published bytes for recipes with manually managed package versions.
    for file in "${fixed_archives[@]}" "${keyrings[0]##*/}"; do
        [[ -f $previous/$file ]] || continue
        gpgv --homedir "$work/verify" --keyring "$public" -- "$previous/$file.sig" "$previous/$file"
        cp -- "$previous/$file" "$site/$file"
    done
fi
arch repo-add --nocolor "$repo.db.tar.gz" "${archives[@]}"
# Publish ordinary files so static HTTP hosts need not support symlink aliases.
for kind in db files; do
    mv -fT -- "$site/$repo.$kind.tar.gz" "$site/$repo.$kind"
done

for file in "${archives[@]}" "$repo.db" "$repo.files"; do
    "${gpg[@]}" --local-user "$fingerprint" --output "$site/$file.sig" --detach-sign -- "$site/$file"
    gpgv --homedir "$work/verify" --keyring "$public" -- "$site/$file.sig" "$site/$file"
done
printf '%s\n' "$source_commit" > "$site/source-commit"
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
