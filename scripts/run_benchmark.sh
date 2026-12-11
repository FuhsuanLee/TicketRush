#!/usr/bin/env bash
set -euo pipefail
mkdir -p results
port=$((30000 + $$ % 20000))
./bin/server --port "$port" --workers 12 >results/benchmark_server.log 2>&1 & pid=$!
cleanup() { kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; }
trap cleanup EXIT
for _ in $(seq 1 50); do if ./bin/client --host 127.0.0.1 --port "$port" --stress --threads 1 --requests 1 --scenario query --concert 1 >/dev/null 2>&1; then break; fi; sleep 0.1; done
./bin/client --host 127.0.0.1 --port "$port" --stress --threads 500 --requests 1 --concert 1 --csv results/benchmark_500.csv
./bin/client --host 127.0.0.1 --port "$port" --stress --threads 100 --requests 10 --concert 1 --scenario query --csv results/query_100x10.csv
