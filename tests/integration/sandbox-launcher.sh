#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Run the production launcher against uniquely owned host or guest test paths.
set -eu
sandbox=$1
busybox=$2
work=$("$busybox" mktemp -d "${TMPDIR:-/tmp}/sandbox-launcher-XXXXXX")
trap '"$busybox" rm -rf -- "$work"' EXIT HUP INT TERM
"$busybox" mkdir "$work/readonly" "$work/writable"
printf 'read-only fixture\n' > "$work/readonly/input"
printf 'outside secret\n' > "$work/secret"
network=$("$busybox" readlink /proc/self/ns/net)
"$sandbox" -- "$busybox" sh -ceu '
    b=$1
    test "$HOME" = /home/sandbox
    test "$PWD" = /home/sandbox
    test -z "${DISPLAY+x}"
    test -z "${DBUS_SESSION_BUS_ADDRESS+x}"
    test "$("$b" readlink /proc/self/ns/net)" != "$2"
    "$b" grep -Eq "^NoNewPrivs:[[:space:]]+1$" /proc/self/status
    "$b" grep -Eq "^Seccomp:[[:space:]]+2$" /proc/self/status
    for name in CapEff CapPrm CapInh CapBnd CapAmb; do
        "$b" grep -Eq "^$name:[[:space:]]+0+$" /proc/self/status
    done
    printf private > /tmp/private
    printf home > "$HOME/private"
    ! "$b" touch /usr/denied
    ! "$b" unshare -m "$b" true
' sh "$busybox" "$network"
printf '[sandbox-launcher] PASS private root, environment, capabilities, seccomp and network\n'
"$sandbox" --ro "$work/readonly" --rw "$work/writable" --chdir "$work/writable" -- "$busybox" sh -ceu '
    b=$1
    work=$2
    test "$PWD" = "$work/writable"
    test "$("$b" cat "$work/readonly/input")" = "read-only fixture"
    printf allowed > "$work/writable/output"
    ! "$b" chmod 0600 "$work/readonly/input"
    ! "$b" touch "$work/readonly/denied"
    test ! -e "$work/secret"
    "$b" ln -s "$work/secret" "$work/writable/escape"
    ! "$b" cat "$work/writable/escape"
' sh "$busybox" "$work"
test "$("$busybox" cat "$work/writable/output")" = allowed
test "$("$busybox" cat "$work/readonly/input")" = 'read-only fixture'
printf '[sandbox-launcher] PASS explicit read-only/read-write grants and symlink confinement\n'
(
    exec 9<"$work/secret"
    "$sandbox" -- "$busybox" sh -ceu 'test ! -e /proc/self/fd/9'
)
printf '[sandbox-launcher] PASS inherited descriptor cleanup\n'
if command -v strace > /dev/null 2>&1; then
    set +e
    (
        exec 9<"$work/secret"
        strace -f -qq -e trace=close_range,getdents64 \
            -e inject=close_range:error=ENOSYS \
            "$sandbox" -- "$busybox" sh -ceu 'test ! -e /proc/self/fd/9; exit 37'
    ) > "$work/fd-fallback.log" 2>&1
    result=$?
    set -e
    test "$result" -eq 37
    set +e
    strace -f -qq -e trace=close_range,getdents64 \
        -e inject=close_range:error=ENOSYS -e inject=getdents64:error=EIO \
        "$sandbox" -- "$busybox" sh -c 'exit 37' > "$work/fd-errors.log" 2>&1
    result=$?
    set -e
    test "$result" -eq 125
    "$busybox" grep -Fq 'descriptor directory read' "$work/fd-errors.log"
    printf '[sandbox-launcher] PASS descriptor fallback and fatal enumeration errors\n'
fi
"$sandbox" --network -- "$busybox" sh -ceu '
    test "$("$1" readlink /proc/self/ns/net)" = "$2"
' sh "$busybox" "$network"
printf '[sandbox-launcher] PASS explicit shared networking\n'
set +e
"$sandbox" -- "$busybox" sh -c 'exit 37'
status=$?
set -e
test "$status" -eq 37
"$sandbox" -- "$busybox" sh -c '"$1" sleep 120 & exit 0' sh "$busybox"
printf '[sandbox-launcher] PASS exit status and descendant reaping\n'
# Invalid grants and unusual standard descriptors must fail before application exec.
"$busybox" mkdir "$work/writable/child" "$work/writable2"
for arguments in duplicate overlap reserved; do
    set +e
    case $arguments in
        duplicate) "$sandbox" --rw "$work/writable" --ro "$work/writable" -- "$busybox" true ;;
        overlap) "$sandbox" --rw "$work/writable" --ro "$work/writable/child" -- "$busybox" true ;;
        reserved) "$sandbox" --rw /proc -- "$busybox" true ;;
    esac
    result=$?
    set -e
    test "$result" -eq 125
done
"$sandbox" --ro "$work/writable" --ro "$work/writable2" -- "$busybox" true
set +e
("$sandbox" -- "$busybox" true) < "$work/writable"
result=$?
set -e
test "$result" -eq 125
set +e
("$sandbox" -- "$busybox" sh -c 'exit 37') <&- >&- 2>&-
result=$?
set -e
test "$result" -eq 37
printf '[sandbox-launcher] PASS grant validation and closed/directory standard streams\n'

# A retained stdout pipe detects descendants surviving either termination path.
for signal in TERM KILL; do
    fifo=$work/lifecycle-$signal
    "$busybox" mkfifo "$fifo"
    "$sandbox" -- "$busybox" sh -c 'printf "READY\n"; "$1" sleep 120 & wait' sh "$busybox" > "$fifo" &
    monitor=$!
    exec 7< "$fifo"
    IFS= read -r ready <&7
    test "$ready" = READY
    kill -"$signal" "$monitor"
    set +e
    wait "$monitor"
    result=$?
    set -e
    case $signal in TERM) test "$result" -eq 143 ;; KILL) test "$result" -eq 137 ;; esac
    "$busybox" timeout 10 "$busybox" cat <&7 > /dev/null
    exec 7<&-
    # SIGKILL leaves an empty host mountpoint whose name includes its owned PID.
    for empty in /tmp/reliefos-sandbox-"$monitor"-*; do
        if test -d "$empty"; then "$busybox" rmdir "$empty"; fi
    done
done
pids=
for iteration in 1 2 3 4; do
    "$sandbox" -- "$busybox" true &
    pids="$pids $!"
done
for child in $pids; do wait "$child"; done
printf '[sandbox-launcher] PASS concurrent starts, signal forwarding and monitor-death cleanup\n'
printf '[sandbox-launcher] ALL PASS\n'
