#!/usr/bin/env bash
set -euo pipefail
port=$((40000 + $$ % 20000))
./bin/server --port "$port" --workers 4 & pid=$!
cleanup() { kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; }
trap cleanup EXIT
sleep 0.3
./bin/client --host 127.0.0.1 --port "$port" --stress --threads 5 --requests 1 --scenario query --concert 1
