#!/bin/sh
# Deterministic lock interleavings, using FIFOs instead of build timing.
set -eu
repo=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd -P)
w=$(mktemp -d)
pids=''
trap 'kill $pids 2>/dev/null || :; rm -rf "$w"' EXIT
export repo w
cat > "$w/fixture.mk" <<'MAKE'
.PHONY: delayed hold attempt clean
 delayed:
	@touch $(w)/older-ready; read x < $(w)/older-go; $(MAKE) -s -f $(w)/fixture.mk attempt
 hold:
	@sh $(repo)/scripts/build-lock.sh acquire $(w)/out/.build-lock $(w)/out > $(w)/token; touch $(w)/held; read x < $(w)/finish
 attempt:
	@sh $(repo)/scripts/build-lock.sh acquire $(w)/out/.build-lock $(w)/out
 clean:
	@O="$(CLEAN_OUTPUT)" SRC="$(repo)" sh "$(repo)/scripts/clean.sh"
MAKE
# The older make itself must acquire, not a later child make.
sed -i 's@$(MAKE) -s -f $(w)/fixture.mk attempt@sh $(repo)/scripts/build-lock.sh acquire $(w)/out/.build-lock $(w)/out@' "$w/fixture.mk"
mkfifo "$w/older-go" "$w/finish"
wait_file() { n=0; while [ ! -e "$1" ]; do n=$((n+1)); [ "$n" -lt 500 ] || exit 2; sleep .01; done; }
make -s -f "$w/fixture.mk" delayed > "$w/older.log" 2>&1 & older=$!; pids="$pids $older"
wait_file "$w/older-ready"
make -s -f "$w/fixture.mk" hold > "$w/newer.log" 2>&1 & newer=$!; pids="$pids $newer"
wait_file "$w/held"
printf 'go\n' > "$w/older-go"
fail=0
if wait "$older"; then echo 'FAIL: delayed older make bypassed active owner'; fail=1; else echo 'ok: delayed older make refused'; fi
if RELIEFOS_BUILD_OWNER="$(cat "$w/token")" make -s -f "$w/fixture.mk" attempt > "$w/forged.log" 2>&1; then echo 'FAIL: unrelated make inherited owner'; fail=1; else echo 'ok: unrelated owner token refused'; fi
# Cleaning regenerable metadata must not discard the active owner's guard.
printf 'reliefos-build-out version=1 root=%s\n' "$repo" > "$w/out/.reliefos-out"
mkdir -p "$w/out/meta"
if make -s -f "$w/fixture.mk" CLEAN_OUTPUT="$w/out" clean >/dev/null 2>&1; then
    echo 'FAIL: clean accepted an active native build'; fail=1
else
    echo 'ok: clean refused an active native build'
fi
[ -d "$w/out/meta" ] || fail=1
if make -s -f "$w/fixture.mk" attempt > "$w/clean-contender.log" 2>&1; then echo 'FAIL: clean dropped active lock'; fail=1; else echo 'ok: clean preserves active lock'; fi
printf 'done\n' > "$w/finish"
wait "$newer"
make -s -f "$w/fixture.mk" attempt >/dev/null
echo 'ok: stale owner recovered'
mkdir -p "$w/real/output/obj"
printf 'reliefos-build-out version=1 root=%s\n' "$repo" > "$w/real/output/.reliefos-out"
touch "$w/real/output/obj/keep"
ln -s "$w/real" "$w/alias"
if O="$w/alias/output" SRC="$repo" sh "$repo/scripts/clean.sh" >/dev/null 2>&1; then echo 'FAIL: clean accepted symlink parent'; fail=1; else echo 'ok: clean rejected symlink parent'; fi
[ -f "$w/real/output/obj/keep" ] || fail=1

mkdir -p "$w/new-marker/generated"
printf 'reliefos-build-out version=1 root=%s\n' "$repo" > "$w/new-marker/.reliefos-out"
touch "$w/new-marker/generated/remove" "$w/new-marker/keep"
make -s -f "$w/fixture.mk" CLEAN_OUTPUT="$w/new-marker" clean >/dev/null
[ ! -e "$w/new-marker/generated" ] && [ -f "$w/new-marker/keep" ] || {
    echo 'FAIL: clean did not restrict removal to known outputs'; fail=1;
}
echo 'ok: clean accepts ReliefOS ownership marker'

mkdir -p "$w/unknown/obj"
printf 'unknown-build-out version=1 root=%s\n' "$repo" > "$w/unknown/.reliefos-out"
touch "$w/unknown/obj/keep"
if O="$w/unknown" SRC="$repo" sh "$repo/scripts/clean.sh" >/dev/null 2>&1; then
    echo 'FAIL: clean accepted an unknown ownership marker'
    fail=1
else
    echo 'ok: clean rejected an unknown ownership marker'
fi
[ -f "$w/unknown/obj/keep" ] || fail=1

mkdir -p "$w/symlink-marker/obj"
printf 'reliefos-build-out version=1 root=%s\n' "$repo" > "$w/marker-real"
ln -s "$w/marker-real" "$w/symlink-marker/.reliefos-out"
touch "$w/symlink-marker/obj/keep"
if O="$w/symlink-marker" SRC="$repo" sh "$repo/scripts/clean.sh" >/dev/null 2>&1; then
    echo 'FAIL: clean accepted a symlink ownership marker'
    fail=1
else
    echo 'ok: clean rejected a symlink ownership marker'
fi
[ -f "$w/symlink-marker/obj/keep" ] || fail=1

mkdir -p "$w/distclean/config"
printf 'reliefos-build-out version=1 root=%s\n' "$repo" > "$w/distclean/.reliefos-out"
printf 'CONFIG_OLD=y\n' > "$w/distclean/config/.config"
KEEP_CONFIG=0 make -s -f "$w/fixture.mk" CLEAN_OUTPUT="$w/distclean" clean >/dev/null
[ -f "$w/distclean/.reliefos-out" ]
[ ! -e "$w/distclean/config" ]
echo 'ok: distclean removes configuration and preserves the ownership marker'

if O="$repo" SRC="$repo" sh "$repo/scripts/clean.sh" >/dev/null 2>&1; then
    echo 'FAIL: clean accepted the source root'
    fail=1
else
    echo 'ok: clean rejected the source root'
fi
exit "$fail"
