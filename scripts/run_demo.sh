#!/usr/bin/env bash
# Run from the repository root on Linux with make demo.
set -euo pipefail
mkdir -p results/runs
out=$(mktemp -d results/runs/demo.XXXXXXXX)
port=$((40000 + $$ % 20000))
log="$out/server.log"
date -Is
uname -smr
echo "TicketRush | epoll | 4 workers | TCP 127.0.0.1:$port | $out"
./bin/server --port "$port" --workers 4 --io epoll >"$log" 2>&1 &
pid=$!
cleanup() {
    if [[ -n "$pid" ]]; then
        kill -TERM "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT
client=(./bin/client --host 127.0.0.1 --port "$port")
ready=0
for _ in {1..50}; do
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    if grep -q "server listening port=$port " "$log" &&
       "${client[@]}" --monitor --once 2>/dev/null | grep 'workers=4/4 .*inventory=PASS' >/dev/null; then
        ready=1
        break
    fi
    sleep 0.1
done
if (( ! ready )); then cat "$log"; exit 1; fi

ps -o pid,ppid,cmd -p "$pid" --ppid "$pid"
"${client[@]}" --stress --scenario query --threads 5 --requests 1 --concert 1
"${client[@]}" --stress --scenario booking --threads 100 --requests 1 --concert 2 \
    --quantity 1 --arrival flash --csv "$out/booking.csv" | tee "$out/booking.log"
grep -q 'connections=100 completed=100' "$out/booking.log"
grep -q 'success=50 sold_out=50 other=0' "$out/booking.log"
# These orders have one seat each. Check the actual ID set, including bounds.
awk -F, '
    NR == 1 { if ($13 != "seat_ids") exit 1; next }
    $10 == 1 {
        gsub(/"/, "", $13)
        if ($13 !~ /^[0-9]+$/ || $13 + 0 < 1 || $13 + 0 > 50 || seen[$13 + 0]++) exit 1
        sold++
    }
    END { if (sold != 50) exit 1 }
' "$out/booking.csv"
echo "PASS: 50 distinct seats"
"${client[@]}" --monitor --once | tee "$out/monitor.log"
grep -q 'workers=4/4 .*restarts=0 inventory=PASS' "$out/monitor.log"
kill -TERM "$pid"
wait "$pid"
pid=
tail -n 4 "$log"
grep -q 'workers reaped' "$log"
grep -q 'all inventory and seat invariants hold' "$log"
grep -q 'shared memory removed' "$log"
