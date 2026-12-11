#!/usr/bin/env bash
set -euo pipefail
mkdir -p results
port=$((20000 + $$ % 20000))
log="/tmp/ticketrush-server-$$.log"
start_server() {
    ./bin/server --port "$port" --workers 8 >"$log" 2>&1 & server_pid=$!
    for _ in $(seq 1 50); do
        if ./bin/client --host 127.0.0.1 --port "$port" --stress --threads 1 --requests 1 --scenario query --concert 2 >/dev/null 2>&1; then return 0; fi
        sleep 0.1
    done
    cat "$log"; return 1
}
stop_server() {
    kill -TERM "$server_pid" 2>/dev/null || true
    wait "$server_pid" 2>/dev/null || true
    grep -q 'all inventory and seat invariants hold' "$log"
    grep -q 'shared memory removed' "$log"
}
cleanup() { if kill -0 "$server_pid" 2>/dev/null; then kill -TERM "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi; }
trap cleanup EXIT
start_server
out=$(./bin/client --host 127.0.0.1 --port "$port" --stress --threads 100 --requests 1 --concert 2 --quantity 1 --scenario booking --csv results/concurrency_100.csv)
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
! grep -q 'Reconnected after idle timeout' <<<"$interactive_out"
stop_server
start_server
./bin/client --host 127.0.0.1 --port "$port" --stress --threads 1 --requests 1 --scenario query --concert 2
stop_server
trap - EXIT
printf 'test_concurrency: PASS (100 clients, unique seats, timeout, shutdown and clean restart)\n'
