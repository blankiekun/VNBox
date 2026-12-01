#!/usr/bin/env bash
# Runs the VNBox probes from ntsync.zip (build.sh) on the native Linux build, headless, and fails unless each one
# ends with "DONE bad=0". Used by vn-ci.yml. The engine's exit code is not the guest's, so the output is the result.
# Not ntsync_test: the kselftest harness hangs at its first test on the native multi-threaded build (it passes in
# the single-threaded web build, run by hand through run.mjs).
# Usage: vn/ntsync-selftest/run-native.sh <boxedwine> <root fs zip> <ntsync.zip>
set -uo pipefail
engine=$(realpath "$1")
rootfs=$(realpath "$2")
probes=$(realpath "$3")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
failed=0
for probe in signal_wait fd_limit futex_clock self_signal robust_futex; do
    mkdir -p "$work/root-$probe"
    # SIGKILL: the engine does not exit on SIGTERM while guest threads are blocked
    env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
        timeout -s KILL 120 "$engine" -novideo -nosound -root "$work/root-$probe" -zip "$rootfs" -zip "$probes" "/$probe" \
        < /dev/null > "$work/$probe.log" 2>&1
    if grep -qx 'DONE bad=0.*' "$work/$probe.log"; then
        echo "ok $probe"
    else
        echo "FAILED $probe"
        sed -n '/^Launching/,$p' "$work/$probe.log"
        failed=1
    fi
done
exit $failed
