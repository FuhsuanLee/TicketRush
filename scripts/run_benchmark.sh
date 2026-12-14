#!/usr/bin/env bash
set -euo pipefail
mkdir -p results/runs
run_dir=$(mktemp -d "results/runs/benchmark.XXXXXXXX")
echo "Results in $run_dir"
port=$((30000 + $$ % 20000))
./bin/server --port "$port" --workers 12 >"$run_dir/benchmark_server.log" 2>&1 & pid=$!
cleanup() { kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; }
trap cleanup EXIT
ready=0
for _ in $(seq 1 50); do
    kill -0 "$pid" || { cat "$run_dir/benchmark_server.log"; exit 1; }
    if ./bin/client --port "$port" --monitor --once 2>/dev/null |
        grep 'workers=12/12 .*inventory=PASS' >/dev/null; then
        ready=1
        break
    fi
    sleep 0.1
done
if (( ! ready )); then cat "$run_dir/benchmark_server.log"; exit 1; fi
./bin/client --host 127.0.0.1 --port "$port" --stress --threads 500 --requests 1 --concert 1 --csv "$run_dir/benchmark_500.csv" | tee "$run_dir/booking.log"
grep -q 'success=100 sold_out=400 other=0' "$run_dir/booking.log"
./bin/client --host 127.0.0.1 --port "$port" --stress --threads 100 --requests 10 --concert 1 --scenario query --csv "$run_dir/query_100x10.csv" | tee "$run_dir/query.log"
grep -q 'success=1000 sold_out=0 other=0' "$run_dir/query.log"
kill -TERM "$pid"
wait "$pid"
trap - EXIT
grep -q 'all inventory and seat invariants hold' "$run_dir/benchmark_server.log"
grep -q 'shared memory removed' "$run_dir/benchmark_server.log"
