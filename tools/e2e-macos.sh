#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# End-to-end run of the macOS Host against wifidisplay-fake-display on this Mac (docs/06-macos-host-tasks.md card D).
#
#   tools/e2e-macos.sh [main] [drop] [sigterm] [sigkill]     no argument: all four, about a minute
#
#   main     two displays (the second encrypted), 20 s: frame rate, pictures, discovery, exit codes
#   drop     one display that loses 2 % of the datagrams
#   sigterm  the Host gets SIGTERM while streaming to two displays: ends within 3 s, the monitor then stays
#   sigkill  the Host is killed while streaming
#
# IT USES THE REAL DESKTOP: virtual screens appear for a minute or two and moving pictures are drawn on them
# (never on a physical display). The terminal needs the screen recording permission. The physical displays
# are compared before and after; a difference fails the run.
# ED_BUILD_DIR (default build/macos-debug) holds the built programs, ED_E2E_OUT (default <build>/e2e) takes
# the output of the run.
set -u

cd "$(dirname "$0")/.." || exit 1
build="${ED_BUILD_DIR:-build/macos-debug}"
host="$build/host-macos/app/wifidisplay.app/Contents/MacOS/wifidisplay-host"
fake="$build/bin/wifidisplay-fake-display"
helper="$build/bin/wifidisplay-e2e-helper"
out="${ED_E2E_OUT:-$build/e2e}"
scenarios=("$@")
[ ${#scenarios[@]} -gt 0 ] || scenarios=(main drop sigterm sigkill)

for program in "$host" "$fake" "$helper"; do
    [ -x "$program" ] || { echo "missing $program: build first (tools/macos.sh build)" >&2; exit 2; }
done
for scenario in "${scenarios[@]}"; do
    case "$scenario" in
        main | drop | sigterm | sigkill) ;;
        *) echo "unknown scenario: $scenario" >&2; exit 2 ;;
    esac
done
if "$helper" displays | grep -q '^virtual'; then
    echo "there are virtual screens already: end the running Host first" >&2
    exit 2
fi

# main and drop judge the pictures.
case " ${scenarios[*]} " in
    *" main "* | *" drop "*)
        if "$helper" locked; then
            echo "the screen is locked: the lock screen would cover the test pictures, unlock it first" >&2
            exit 2
        fi
        ;;
esac

mkdir -p "$out" || exit 2
work=$(mktemp -d /tmp/ed-e2e.XXXXXX) || exit 2
pids=()
failures=0

alive() { kill -0 "$1" 2>/dev/null; }

stop_all() {
    local pid
    for pid in ${pids[@]+"${pids[@]}"}; do
        alive "$pid" && kill -TERM "$pid" 2>/dev/null
    done
    for pid in ${pids[@]+"${pids[@]}"}; do
        wait_exit "$pid" 12 || kill -KILL "$pid" 2>/dev/null
    done
    pids=()
}

cleanup() {
    trap - EXIT INT TERM
    stop_all
    [ -n "${awake:-}" ] && { kill "$awake" && wait "$awake"; } 2>/dev/null
    rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

# $1 pid, $2 seconds: waits until the process has ended.
wait_exit() {
    local n=0
    while alive "$1"; do
        [ $n -ge $(($2 * 10)) ] && return 1
        sleep 0.1
        n=$((n + 1))
    done
    return 0
}

now_ms() { python3 -I -c 'import time; print(int(time.time() * 1000))'; }

check() { # $1 description, then a command that must succeed
    local what=$1
    shift
    if "$@"; then echo "  ok    $what"; else
        echo "  FAIL  $what"
        failures=$((failures + 1))
    fi
}

# $1 file of JSON lines, $2 python expression over `lines` (all) and `summary` (the last summary)
json() {
    python3 -I -c '
import json, sys
lines = []
for text in open(sys.argv[1], encoding="utf-8", errors="replace"):
    try:
        lines.append(json.loads(text))
    except ValueError:
        pass
summary = next((l for l in reversed(lines) if l.get("event") == "summary"), {})
stats = [l for l in lines if l.get("event") == "stats"]
value = eval(sys.argv[2])
if isinstance(value, bool):
    sys.exit(0 if value else 1)
print(value)
' "$1" "$2"
}

physical() { "$helper" displays | grep '^physical'; }
desktop_restored() { # $1 seconds
    local n=0
    while :; do
        if ! "$helper" displays | grep -q '^virtual' && [ "$(physical)" = "$before" ]; then return 0; fi
        [ $n -ge $(($1 * 5)) ] && return 1
        sleep 0.2
        n=$((n + 1))
    done
}

# $1 scenario, $2 seconds: the Host ends by itself; if not, its stacks are kept and it is killed.
expect_exit() {
    wait_exit "$host_pid" "$2" && return 0
    echo "  the Host did not end within $2 s, stacks in $out/$1-host.sample"
    sample "$host_pid" 2 -file "$out/$1-host.sample" >/dev/null 2>&1
    kill -KILL "$host_pid"
    return 1
}

# $1 scenario, $2 number, then more arguments of wifidisplay-fake-display
start_display() {
    local scenario=$1 number=$2
    shift 2
    "$fake" --data-dir "$work/$scenario-display$number" --name "ED e2e $number" --code "11111$number" \
        --duration 120 --png "$out/$scenario-display$number.png" "$@" \
        >"$out/$scenario-display$number.jsonl" 2>"$out/$scenario-display$number.err" &
    pids+=($!)
    eval "display$number=$!"
    local n=0
    until grep -q '"event":"ready"' "$out/$scenario-display$number.jsonl" 2>/dev/null; do
        [ $n -ge 50 ] && { echo "display $number did not start" >&2; exit 1; }
        sleep 0.1
        n=$((n + 1))
    done
    eval "port$number=$(json "$out/$scenario-display$number.jsonl" 'lines[0]["port"]')"
}

stop_animator() {
    kill -TERM "$animator" 2>/dev/null
    wait "$animator" 2>/dev/null
}

start_animator() {
    "$helper" animate >"$out/animator.log" 2>&1 &
    animator=$!
    pids+=($!)
}

# $1 scenario, then the arguments of wifidisplay-host
start_host() {
    local scenario=$1
    shift
    ED_DATA_DIR="$work/$scenario-host" "$host" "$@" >"$out/$scenario-host.jsonl" 2>"$out/$scenario-host.err" &
    host_pid=$!
    pids+=($!)
}

# Waits until each of the display logs has a second with pictures.
wait_streaming() { # $1 seconds, then the logs
    local limit=$(($1 * 5)) n=0 log all
    shift
    while :; do
        all=1
        for log in "$@"; do
            json "$log" 'any(l["fps_decoded"] > 0 for l in stats)' || all=0
        done
        [ $all = 1 ] && return 0
        [ $n -ge $limit ] && return 1
        sleep 0.2
        n=$((n + 1))
    done
}

# Ends a display the normal way and checks its exit code.
end_display() { # $1 scenario, $2 number
    local pid
    eval "pid=\$display$2"
    kill -TERM "$pid" 2>/dev/null
    wait_exit "$pid" 10 || kill -KILL "$pid"
    wait "$pid"
    local code=$?
    echo "  display $2 exit $code: $(grep '"event":"summary"' "$out/$1-display$2.jsonl")"
    check "display $2 exit code 0 (pictures decoded, no decode errors)" [ $code = 0 ]
}

# Frame rate and latency of the stream, without its first seconds (start-up) and the last one.
steady() { # $1 log, $2 seconds to leave out at the start
    json "$1" '(lambda w: "no full second of pictures" if not w else
        "seconds=%d fps_median=%.0f fps_min=%.0f changed_median=%.0f kbps_median=%.0f latency_ms=%s p95_ms=%s" % (
        len(w), sorted(l["fps_decoded"] for l in w)[len(w) // 2], min(l["fps_decoded"] for l in w),
        sorted(l["fps_changed"] for l in w)[len(w) // 2], sorted(l["kbps"] for l in w)[len(w) // 2],
        summary.get("latency_ms"), summary.get("latency_p95_ms")))(stats['"$2"':-1])'
}

discovered() {
    dns-sd -B _virtdisp._tcp local >"$out/dns-sd.log" 2>&1 &
    local browser=$!
    sleep 2
    kill $browser 2>/dev/null
    wait $browser 2>/dev/null
    grep -q "ED e2e 1" "$out/dns-sd.log" && grep -q "ED e2e 2" "$out/dns-sd.log"
}

# $1 seconds: the desktop is restored and stays so, watched from outside the Host.
stays_restored() {
    local end=$(($(now_ms) + $1 * 1000))
    desktop_restored 2 || return 1
    while [ "$(now_ms)" -lt $end ]; do
        if "$helper" displays | grep -q '^virtual' || [ "$(physical)" != "$before" ]; then
            "$helper" displays
            return 1
        fi
        sleep 0.2
    done
}

scenario_main() {
    start_display main 1
    start_display main 2
    check "both displays are found by mDNS" discovered
    check "the Host's discovery finds both, ready to pair" \
        "$helper" discover "ED e2e 1=pairing" "ED e2e 2=pairing"
    start_animator
    local began
    began=$(now_ms)
    start_host main --connect "127.0.0.1:$port1" --pair 111111 --connect "127.0.0.1:$port2" --pair 111112 \
        --encrypt --duration 20
    expect_exit main 75
    wait "$host_pid"
    local code=$? took
    took=$(($(now_ms) - began))
    echo "  host exit $code after ${took} ms: $(grep '"event":"end"' "$out/main-host.jsonl")"
    check "host exit code 0" [ $code = 0 ]
    check "the Host ends within 3 s after its 20 s" [ "$took" -lt 23000 ]
    local n
    for n in 1 2; do
        end_display main $n
        local log="$out/main-display$n.jsonl"
        echo "  display $n: $(steady "$log" 4)"
        check "display $n: median frame rate >= 55 with a moving picture" json "$log" \
            'sorted(l["fps_decoded"] for l in stats[4:-1])[len(stats[4:-1]) // 2] >= 55'
        check "display $n: the picture changes >= 55 times a second" json "$log" \
            'sorted(l["fps_changed"] for l in stats[4:-1])[len(stats[4:-1]) // 2] >= 55'
        check "display $n: no decode errors" json "$log" 'summary["decode_errors"] == 0'
    done
    check "the Host's data: directories 0700, files 0600" sh -c \
        "[ -z \"\$(find '$work/main-host' \( -type d ! -perm 700 \) -o \( -type f ! -perm 600 \))\" ]"
    find "$work/main-host" -exec stat -f '    %Sp %N' {} + | sed "s|$work/||"
    check "only the second display was encrypted" sh -c \
        "grep -q '\"encrypted\":false' '$out/main-display1.jsonl' && grep -q '\"encrypted\":true' '$out/main-display2.jsonl'"
    local first second
    first=$("$helper" colors "$out/main-display1.png")
    second=$("$helper" colors "$out/main-display2.png")
    echo "  picture 1: $first   picture 2: $second   (size, share of screen 1's and 2's colour)"
    check "the two pictures show the two virtual screens" python3 -I -c '
import sys
a, b = (s.split() for s in sys.argv[1:])
which = [max(range(2), key=lambda i: float(p[1 + i])) for p in (a, b)]
sys.exit(0 if a[0] == b[0] == "1920x1080" and which[0] != which[1] and
         all(float(p[1 + w]) > 0.6 for p, w in zip((a, b), which)) else 1)' "$first" "$second"
}

scenario_drop() {
    start_display drop 1 --drop 2 --no-mdns
    start_animator
    start_host drop --connect "127.0.0.1:$port1" --pair 111111 --duration 8
    expect_exit drop 30
    wait "$host_pid"
    local code=$?
    echo "  host exit $code"
    check "host exit code 0" [ $code = 0 ]
    end_display drop 1
    local log="$out/drop-display1.jsonl"
    echo "  display 1: $(steady "$log" 1)"
    check "datagrams were dropped, frames were lost, keyframes were asked for" json "$log" \
        'summary["simulated_drops"] > 0 and summary["frames_dropped"] > 0 and summary["keyframe_requests"] > 0'
    check "the picture came back after losses (>= 60 pictures, no decode errors)" json "$log" \
        'summary["frames_decoded"] >= 60 and summary["decode_errors"] == 0'
}

# Two screens, the normal most: both have to be taken away in time.
scenario_sigterm() {
    start_display sigterm 1 --no-mdns
    start_display sigterm 2 --no-mdns
    start_animator
    start_host sigterm --connect "127.0.0.1:$port1" --pair 111111 --connect "127.0.0.1:$port2" --pair 111112 \
        --duration 90
    check "streaming" wait_streaming 20 "$out/sigterm-display1.jsonl" "$out/sigterm-display2.jsonl"
    sleep 2
    local start took code
    start=$(now_ms)
    kill -TERM "$host_pid"
    expect_exit sigterm 60
    took=$(($(now_ms) - start))
    wait "$host_pid"
    code=$?
    echo "  host exit $code after ${took} ms"
    check "the Host ends within 3 s of SIGTERM" [ "$took" -lt 3000 ]
    check "host exit code 0" [ $code = 0 ]
    stop_animator
    check "no virtual screen and the monitor as before, for 6 s" stays_restored 6
    local n
    for n in 1 2; do
        end_display sigterm $n
        check "display $n received Bye" json "$out/sigterm-display$n.jsonl" 'summary["host_bye"] is not None'
    done
}

scenario_sigkill() {
    start_display sigkill 1 --no-mdns
    start_animator
    start_host sigkill --connect "127.0.0.1:$port1" --pair 111111 --duration 60
    check "streaming" wait_streaming 15 "$out/sigkill-display1.jsonl"
    check "a virtual screen is there" sh -c "'$helper' displays | grep -q '^virtual'"
    sleep 1
    local start
    start=$(now_ms)
    kill -KILL "$host_pid"
    wait "$host_pid" 2>/dev/null
    check "virtual screen gone and the monitor as before within 5 s" desktop_restored 5
    echo "  after $(($(now_ms) - start)) ms"
    end_display sigkill 1
}

# Keeps the screen awake for the run (and ends by itself should this script be killed).
caffeinate -d -u -t 600 &
awake=$!
sleep 1
before=$(physical)
echo "physical displays before:"
echo "$before"

for scenario in "${scenarios[@]}"; do
    echo "== $scenario"
    "scenario_$scenario"
    stop_all
    check "no virtual screen left, physical displays unchanged" desktop_restored 8
done

echo "physical displays after:"
physical
echo "output: $out"
if [ $failures = 0 ]; then echo "all checks passed"; else echo "$failures check(s) failed"; fi
[ $failures = 0 ]
