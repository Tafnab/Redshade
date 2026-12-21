#!/bin/sh
# Explicit opt-in integration test. Run only on a disposable virtual screen.
set -eu
if [ "${RS_XVFB_TEST:-}" != 1 ]; then
    exec xvfb-run -a -s '-screen 0 800x600x24 -noreset' env RS_XVFB_TEST=1 "$0"
fi
if [ "$(id -u)" = 0 ]; then
    echo 'Run as a normal user'
    exit 1
fi

base=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
daemon="$base/redshaded"
tmp=$(mktemp -d)
pid=''

cleanup() {
    if [ -n "$pid" ]; then
        kill -TERM "$pid" 2>/dev/null || :
        wait "$pid" 2>/dev/null || :
    fi
    rm -rf "$tmp"
}

trap cleanup EXIT
trap 'exit 1' INT TERM
output=$("$daemon" --list-monitors | head -n1 | cut -f1)
[ -n "$output" ]

write_conf() {
    # Set identical day and night targets so the test is independent of local time.
    cat > "$tmp/new.conf" <<CONFIG
[redshade]
fade=0
preserve=0
temp-day=6500
temp-night=6500
[monitor:$output]
temp-day=$1
temp-night=$1
CONFIG
    mv "$tmp/new.conf" "$tmp/redshade.conf"
}

wait_log() {
    i=0
    until grep -q "$1" "$tmp/log"; do
        i=$((i + 1))
        if [ "$i" -ge 50 ]; then
            cat "$tmp/log"
            exit 1
        fi
        sleep .1
    done
    sleep .6
}

check_ramp() {
    # The socket acknowledges state changes before the next display update.
    sleep .6
    "$base/read-gamma" > "$tmp/actual"
    cmp "$tmp/$1" "$tmp/actual"
}

"$base/read-gamma" > "$tmp/original"
write_conf 3500
"$daemon" -c "$tmp/redshade.conf" > "$tmp/log" 2>&1 &
pid=$!
wait_log Ready
"$base/read-gamma" > "$tmp/warm"
if cmp -s "$tmp/original" "$tmp/warm"; then
    echo 'Virtual gamma did not change.'
    exit 1
fi

write_conf 5000
kill -HUP "$pid"
wait_log 'Reloaded configuration'
"$base/read-gamma" > "$tmp/reloaded"
if cmp -s "$tmp/warm" "$tmp/reloaded"; then
    echo 'Reload did not change the ramp.'
    exit 1
fi

# Exercise output-specific and master switches independently.
"$daemon" --status > "$tmp/status"
grep -q 'OK.*status-v1' "$tmp/status"
grep -q 'META.*PID' "$tmp/status"
grep -q "MON.*$output" "$tmp/status"
"$daemon" --disable-monitor "$output"
check_ramp original
"$daemon" --status > "$tmp/status"
grep -q 'temporary' "$tmp/status"
"$daemon" --reset-monitor "$output"
check_ramp reloaded
"$daemon" --disable
check_ramp original
"$daemon" --enable
check_ramp reloaded
"$daemon" --suspend 30
check_ramp original
"$daemon" --enable
check_ramp reloaded

if "$daemon" --disable-monitor NONEXISTENT; then
    exit 1
fi
if "$daemon" -c "$tmp/redshade.conf" > "$tmp/duplicate" 2>&1; then
    exit 1
fi
grep -q 'control bind' "$tmp/duplicate"

# A valid reload clears temporary overrides. A rejected reload leaves the
# previous configuration in force.
"$daemon" --disable-monitor "$output"
"$daemon" --reload
check_ramp reloaded
printf '[redshade]\ntemp-day=$(id)\n' > "$tmp/new.conf"
mv "$tmp/new.conf" "$tmp/redshade.conf"
kill -HUP "$pid"
wait_log 'Reload rejected'
check_ramp reloaded

kill -USR1 "$pid"
check_ramp original
kill -USR1 "$pid"
check_ramp reloaded
kill -TERM "$pid"
wait "$pid"
pid=''
check_ramp original
cat "$tmp/log"
echo 'XRandR integration test passed.'
