#!/bin/sh
# Explicit opt-in integration test. This script starts a daemon inside Xvfb.
set -eu

if [ "${RS_TRAY_XVFB_TEST:-}" != 1 ]; then
    exec xvfb-run -a -s '-screen 0 1024x768x24 -noreset' env RS_TRAY_XVFB_TEST=1 "$0"
fi
if [ "$(id -u)" = 0 ]; then
    echo 'Run as a normal user'
    exit 1
fi

base=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
tray=''

cleanup() {
    if [ -n "$tray" ]; then
        kill "$tray" 2>/dev/null || :
        wait "$tray" 2>/dev/null || :
    fi
    "$base/redshaded" --stop >/dev/null 2>&1 || :
    rm -rf "$tmp"
}

trap cleanup EXIT
trap 'exit 1' INT TERM
cp "$base/tests/sample.conf" "$tmp/redshade.conf"
XDG_CACHE_HOME="$tmp/cache" "$base/redshade-gtk" -c "$tmp/redshade.conf" \
    --start --info > "$tmp/log" 2>&1 &
tray=$!

# Wait for both the GUI window and the engine to become available.
i=0
until "$base/redshaded" --status > "$tmp/status" 2>/dev/null &&
      xwininfo -root -tree | grep -q 'Redshade information'
do
    i=$((i + 1))
    if [ "$i" -ge 50 ]; then
        cat "$tmp/log"
        exit 1
    fi
    sleep .2
done

kill -0 "$tray"
grep -q 'OK.*status-v1' "$tmp/status"
"$base/redshaded" --stop
sleep .8
if "$base/redshaded" --status; then
    echo 'The daemon did not stop.'
    exit 1
fi
kill -0 "$tray"
echo 'Tray smoke test passed.'
