#!/usr/bin/env bash
set -euo pipefail
mode=${1:-blocking}
echo "Integration test: $mode"
mkdir -p results/runs
run_dir=$(mktemp -d "results/runs/test.$mode.XXXXXXXX")
echo "Results in $run_dir"
port=$((20000 + $$ % 20000))
log="$run_dir/server.log"
start_server() {
    local count=8
    if [[ ${1:-} == --workers ]]; then count=$2; shift 2; fi
    ./bin/server --port "$port" --workers "$count" --io "$mode" "$@" >"$log" 2>&1 & server_pid=$!
    for _ in $(seq 1 50); do
        kill -0 "$server_pid" || { cat "$log"; return 1; }
        if ./bin/client --port "$port" --monitor --once 2>/dev/null |
            grep "workers=$count/$count .*inventory=PASS" >/dev/null; then return 0; fi
        sleep 0.1
    done
    cat "$log"; return 1
}
stop_server() {
    kill -TERM "$server_pid" 2>/dev/null || true
    wait "$server_pid"
    grep -q 'workers reaped' "$log"
    grep -q 'all inventory and seat invariants hold' "$log"
    grep -q 'shared memory removed' "$log"
}
cleanup() { if kill -0 "$server_pid" 2>/dev/null; then kill -TERM "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi; }
trap cleanup EXIT
start_server
out=$(./bin/client --host 127.0.0.1 --port "$port" --stress --threads 100 --requests 1 --concert 2 --quantity 1 --scenario booking --csv "$run_dir/concurrency_100.csv")
printf '%s\n' "$out"
grep -q 'connections=100 completed=100' <<<"$out"
grep -q 'success=50 sold_out=50 other=0' <<<"$out"
audit=$( { printf 'query 2\nzones 2\nseats 2\n'; for i in $(seq 0 99); do printf 'my %u\n' "$((100000+i))"; done; printf 'quit\n'; } | ./bin/client --host 127.0.0.1 --port "$port" --interactive)
grep -q 'available=0 sold=50' <<<"$audit"
[[ $(grep -c 'available=0 price=' <<<"$audit") -eq 4 ]]
booking_count=$(grep -c 'booking=' <<<"$audit")
[[ "$booking_count" == 50 ]]
seat_count=$(grep 'Seats for concert:' <<<"$audit" | grep -oE '[0-9]+:X' | wc -l)
[[ "$seat_count" -eq 50 ]]
duplicates=$(grep 'booking=' <<<"$audit" | sed 's/.* seats=//' | tr ',' '\n' | sort -n | uniq -d)
[[ -z "$duplicates" ]]
./bin/test_timeout 127.0.0.1 "$port"
interactive_out=$( { sleep 6; printf 'list\nquit\n'; } | ./bin/client --host 127.0.0.1 --port "$port" --interactive)
grep -q 'BLACKPINK Concert' <<<"$interactive_out"
if grep -q 'Reconnected after idle timeout' <<<"$interactive_out"; then exit 1; fi

# Kill one child owned by this test server and verify replacement and inventory.
victim=$(ps -o pid= --ppid "$server_pid" | awk 'NR == 1 {print $1}')
[[ "$victim" =~ ^[0-9]+$ ]]
kill -KILL "$victim"
monitor() { ./bin/client --host 127.0.0.1 --port "$port" --monitor --once; }
for _ in $(seq 1 50); do
    if snapshot=$(monitor) && grep -q 'workers=8/8 .*restarts=1 inventory=PASS' <<<"$snapshot"; then break; fi
    sleep 0.1
done
echo "$snapshot"
grep -q 'workers=8/8 .*restarts=1 inventory=PASS' <<<"$snapshot"
grep -q 'bookings=50 cancellations=0 sold_out=50' <<<"$snapshot"
if grep -q "pid=$victim " <<<"$snapshot"; then exit 1; fi

# Leave a partial TRP header in a live socket. Shutdown must interrupt recv.
exec 9<>"/dev/tcp/127.0.0.1/$port"
printf 'TR' >&9
for _ in $(seq 1 30); do
    if snapshot=$(monitor) && grep -q 'busy=1 ' <<<"$snapshot"; then break; fi
    sleep 0.1
done
grep -q 'busy=1 ' <<<"$snapshot"
started=$SECONDS
stop_server
exec 9>&-
(( SECONDS - started < 5 ))
echo 'PASS: replacement, inventory audit and shutdown with partial input'

log="$run_dir/restart.log"
start_server --idle-timeout 1
reconnect=$( { sleep 3; printf 'list\nquit\n'; } | ./bin/client --host 127.0.0.1 --port "$port" --interactive)
grep -q 'Reconnected after idle timeout' <<<"$reconnect"
grep -q 'BLACKPINK Concert' <<<"$reconnect"
stop_server

log="$run_dir/schedules.log"
start_server
for arrival in ramp batches; do
    extra=()
    if [[ $arrival == batches ]]; then extra=(--batches 4); fi
    csv="$run_dir/$arrival.csv"
    ./bin/client --host 127.0.0.1 --port "$port" --stress --threads 12 --requests 1 \
        --scenario query --arrival "$arrival" --duration 0.4 "${extra[@]}" --csv "$csv"
    awk -F, -v mode="$arrival" '
        NR == 1 { if ($15 != "scenario" || $18 != "worker_pid") exit 1; next }
        $9 != mode || $15 != "query" || $18 <= 0 || $7 < last || $7 + 0.001 < $17 { exit 1 }
        { last = $7 }
        END { if (NR != 13 || last < 395) exit 1 }
    ' "$csv"
done
mix=$(./bin/client --host 127.0.0.1 --port "$port" --stress --threads 100 --concert 2 \
    --zone-mix 60,20,15,5 --csv "$run_dir/zone_mix_100.csv")
echo "$mix"
grep -q 'success=35 sold_out=65 other=0' <<<"$mix"
stop_server
# Same preferences on fresh inventory, this time allowing alternate prices.
log="$run_dir/fallback.log"
start_server
fallback=$(./bin/client --port "$port" --stress --threads 100 --concert 2 \
    --zone-mix 60,20,15,5 --fallback --csv "$run_dir/fallback_100.csv")
echo "$fallback"
grep -q 'connections=100 completed=100' <<<"$fallback"
grep -q 'success=50 sold_out=50 other=0' <<<"$fallback"
awk -F, '
    NR == 1 { if ($19 != "preferred_zone_id" || $20 != "attempts") exit 1; next }
    seen_user[$1]++ || $20 < 1 || $20 > 4 { exit 1 }
    { first[$19]++; attempts += $20 }
    $5 == "SOLD_OUT" { if ($20 != 4 || $10 != 0) exit 1; next }
    {
        gsub(/"/, "", $13)
        if ($5 != "SUCCESS" || $10 != 1 || $12 != 1 || $13+0 < 1 || $13+0 > 50 ||
            seen_seat[$13]++ || seen_booking[$11]++) exit 1
        zone = ($13+0 <= 6 ? 1 : $13+0 <= 15 ? 2 : $13+0 <= 30 ? 3 : 4)
        if ($4 != zone || $14 != 7800 - 1000*zone || (($19 == $4) != ($20 == 1))) exit 1
        wins++
    }
    END {
        if (NR != 101 || wins != 50 || first[1] != 60 || first[2] != 20 ||
            first[3] != 15 || first[4] != 5) exit 1
        print attempts
    }
' "$run_dir/fallback_100.csv" > "$run_dir/attempts.txt"
attempts=$(cat "$run_dir/attempts.txt")
grep -q "fallback=on attempts=$attempts " <<<"$fallback"
snapshot=$(monitor)
grep -q 'inventory=PASS' <<<"$snapshot"
grep -q "bookings=50 cancellations=0 sold_out=$((attempts-50)) operations=$attempts " <<<"$snapshot"
stop_server
echo 'PASS: fallback filled all four zones with 50 distinct seats'
if [[ "$mode" == epoll ]]; then
    log="$run_dir/single_worker.log"
    start_server --workers 1
    exec 8<>"/dev/tcp/127.0.0.1/$port"
    exec 9<>"/dev/tcp/127.0.0.1/$port"
    printf 'TR' >&8
    printf 'T' >&9
    for _ in $(seq 1 30); do
        if snapshot=$(monitor) && grep -q 'busy=1 idle=0 connections=2 ' <<<"$snapshot"; then break; fi
        sleep 0.1
    done
    grep -q 'busy=1 idle=0 connections=2 ' <<<"$snapshot"
    # The two partial requests stay open for the entire race.
    race=$(timeout 10 ./bin/client --port "$port" --stress --threads 100 --concert 2)
    echo "$snapshot"
    echo "$race"
    grep -q 'connections=100 completed=100' <<<"$race"
    grep -q 'success=50 sold_out=50 other=0' <<<"$race"
    exec 8>&-
    exec 9>&-
    stop_server
    echo 'PASS: one epoll worker served 100 clients alongside two incomplete headers'
fi
trap - EXIT
echo 'test_concurrency: PASS (100 clients, unique seats, reconnect, arrival modes, zone mix)'
