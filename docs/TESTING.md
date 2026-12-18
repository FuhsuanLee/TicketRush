# Testing and measured evidence

Run on Debian/Ubuntu with GCC, GNU Make, Bash, and procps:

```sh
make clean && make
make test
make benchmark
make compare
```

## Linux VM and comparison

From the local checkout run `bash scripts/verify_vm.sh SSH_ALIAS` with a configured SSH host alias. The script uses the existing SSH configuration, builds in a new directory under the remote home directory and collects the log and run data locally. It leaves the remote copy available for inspection. For direct execution on Linux use the commands above.

`make test-io` uses local socket pairs and a test handler for partial headers, split bodies, pipelined requests, a blocked receiver, CRC rejection and the maximum frame limit. The Linux suite also starts one epoll worker, keeps two incomplete headers open and requires a concurrent 100-client booking race to finish within ten seconds, with exactly 50 successful orders and 50 sold-out responses.

`make compare` runs the scaling procedure for both modes at each worker count. `make scaling IO=epoll` selects only epoll. Compare the same worker count and the same environment. The per-trial first P95 covers 100 request-zero samples. Later P95 covers the other 900 calls. `mean_first_p95_ms` and `mean_later_p95_ms` average those per-trial values over five runs each. These are client round-trip measurements and include queueing after send. They exclude the initial TCP handshake. A separate `io` column identifies each mode.

## Latest revision

### Linux verification on 2026-12-14

Linux 6.12.113+deb13-amd64, x86_64, Debian GCC 14.2.0, loopback TCP. The VM built the C programs and static archive. Protocol, nonblocking transport, owner-death recovery and booking tests passed. Both I/O modes passed the integration suite, including worker replacement, partial-input shutdown, reconnect with a shortened timeout, ramp and batch arrivals. All 20 server logs recorded child reaping, successful inventory and seat audits, and shared-memory removal.

| Workload | Observed result |
|---|---|
| 100 concurrent buyers, 50 tickets, both modes | 50 successful and 50 sold out per run, 50 distinct seats |
| Zone demand 60/20/15/5, both modes | 35 successful and 65 sold out per run, 35 distinct seats |
| One epoll worker with two incomplete headers open | 100 other requests completed, 50 successful and 50 sold out |
| 500 buyers, 100 tickets, 12 blocking workers | 100 successful and 400 sold out, 100 distinct seats, 6,194.91 req/s |
| 100 clients × 10 queries, 12 blocking workers | 1,000 successful, 88,566.44 req/s, P95 2.67 ms |

#### Query comparison

Each row summarizes five runs of 100 connections × 10 requests. All 60,000 queries succeeded. Reported P95 columns are means of per-run percentiles. First and later columns separate the first request on each connection from the following nine requests.

| Workers | I/O | Mean req/s ± SD | P95 (ms) | First P95 (ms) | Later P95 (ms) |
|---:|---|---:|---:|---:|---:|
| 1 | blocking | 38975.53 ± 1312.28 | 10.80 | 20.014003 | 0.023137 |
| 1 | epoll | 76075.49 ± 1430.84 | 0.69 | 0.980496 | 0.609183 |
| 2 | blocking | 61155.31 ± 3749.37 | 6.11 | 11.292661 | 0.028596 |
| 2 | epoll | 83905.42 ± 4261.52 | 0.63 | 1.080457 | 0.554786 |
| 4 | blocking | 91786.22 ± 6007.25 | 3.40 | 6.189637 | 0.038216 |
| 4 | epoll | 79386.50 ± 5027.23 | 0.49 | 0.828689 | 0.389182 |
| 8 | blocking | 91683.36 ± 3164.38 | 2.92 | 5.863175 | 0.117610 |
| 8 | epoll | 83784.96 ± 4561.45 | 1.11 | 1.245283 | 1.057337 |
| 16 | blocking | 90362.21 ± 2286.09 | 2.31 | 5.869130 | 0.217987 |
| 16 | epoll | 76674.75 ± 3780.03 | 0.93 | 1.281168 | 0.873951 |
| 32 | blocking | 86039.90 ± 3786.04 | 2.19 | 5.330615 | 0.379672 |
| 32 | epoll | 76575.34 ± 9015.15 | 1.30 | 1.532210 | 1.200628 |

For the interactive demo, use four epoll workers. This configuration had the lowest mean overall and first-request P95. Four blocking workers had the highest observed mean query throughput, close to eight blocking workers. At four workers, subsequent requests were faster in blocking mode. These short runs compare query workloads on this VM. The 500-buyer benchmark used blocking mode only.

### Reproducing the tests

Each automated target prints its unique output directory under `results/runs/`. Check the command exit status and server logs before citing results. A manual `--csv` path is opened for writing, so choose a fresh filename for each manual trial.

- `make test` exercises CRC rejection and fragmented frames, zone inventory and pricing, retry keys, monitor encoding, 100 concurrent connections and unique seat IDs. It checks continuity after one child exits, shutdown during a partial request, same-port restart, short-timeout reconnect, ramp and batch scheduling and uneven demand. The default timeout test keeps a connection idle for six seconds. The reconnect test temporarily shortens the server timeout to one second. For a full default-timeout demonstration, open an interactive client, wait 125 seconds, then enter `list`.
- `make benchmark` runs a 500-client booking race and a 100-client query workload with 10 requests per connection.
- `make scaling` starts a fresh server for each of 1, 2, 4, 8, 16 and 32 workers. Each setting runs five 100-client query trials with ten calls per connection. Report the mean and sample standard deviation of throughput and per-trial P95 from `summary.csv`. Inspect `trials.csv` for individual runs. Keep CPU allocation, network placement and competing workloads fixed.

## CSV and dashboard

`latency_us` measures one request/reply. `connect_ms` is the connection setup duration repeated across its requests. `send_ms` and `elapsed_ms` measure request start and completion relative to the release gate. `run_elapsed_ms` covers thread creation through join, including setup and the final HELLO used to obtain `worker_pid` for CSV runs. PID zero indicates an unavailable mapping. `scenario` records booking or query. The client reports initial successful connections separately from completed samples, which can include failures. Use error-free trials for throughput comparisons.

Import a raw CSV into `ui/index.html`. Check automatic scenario and elapsed time, play and pause a timed run, and compare zone counts with the terminal. The completion chart groups events by finish time. The header and latency KPIs summarize the entire run. Legacy CSVs use row order and need manual confirmation of the scenario and duration.

For a deliberately uneven demand scenario, run 100 booking users with 60% VIP, 20% Red, 15% Yellow, and 5% Stand demand:

```sh
./bin/client --host 127.0.0.1 --port 8080 --stress --threads 100 --requests 1 \
  --concert 2 --quantity 1 --scenario booking --zone-mix 60,20,15,5 \
  --csv results/zone_mix_example.csv
```

The client reports the actual user count assigned to each zone (`60/20/15/5` for 100 threads). With a fresh 50-ticket Taylor Swift inventory, expected outcomes by zone are 6/6 VIP sold, 9/9 Red sold, 15/15 Yellow sold, and 5/20 Stand sold. The dashboard CSV summary then shows 54 VIP, 11 Red, 0 Yellow, and 0 Stand sold-out requests, with 15 Stand tickets remaining.

Repeat on fresh inventory with `--fallback` appended to the booking command and a separate CSV. Each buyer tries the preferred zone, then cheaper zones, then progressively higher prices above the initial price. No zone is repeated. Only `SOLD_OUT` and `INSUFFICIENT_TICKETS` permit a new attempt. All tickets in a single order must fit in one zone. For 100 one-ticket buyers accepting all prices, both Linux integration modes check 50 distinct seats, 50 final sold-out results, per-seat prices and inventory consistency.

With fallback enabled, `preferred_zone_id` is the initial choice, `zone_id` the actual zone on success or initial choice on failure, and `attempts` counts booking attempts. Each CSV row is one final outcome. Latency starts at the first attempt and includes all switches. Throughput is completed outcomes per second. The server monitor counts individual operations, including intermediate refusals. The worker HELLO is outside that operations counter. See [the local replay evidence](../results/README.md).

To compare a simultaneous opening rush with a gradual arrival profile, restart the server to reset inventory and run:

```sh
./bin/client --host 127.0.0.1 --port 8080 --stress --threads 100 --requests 1 \
  --concert 2 --quantity 1 --scenario booking --arrival ramp --duration 10 \
  --csv results/ramp_100.csv
```

Use `--arrival batches --duration 10 --batches 10` for ten evenly spaced groups. New CSVs contain `elapsed_ms` and `arrival_mode`, and are written in request-completion order. The dashboard uses those timestamps for its completion chart and replay. Old CSVs remain importable but do not have a real time axis.

## Historical baseline from 2026-12-11

Historical baseline measured on Debian 13, Linux 6.12.113 x86_64, GCC 14.2, 4 vCPU and 7.8 GiB RAM (2026-12-11). At that revision, `make clean && make` completed without compiler warnings and the then-current test suite passed. Those measurements predate the current protocol and UX changes and must not be attributed to this revision.

| Run | Result | Verification | Evidence |
|---|---|---|---|
| Build | PASS, no compiler warnings | `make clean && make` on Debian 13 | GCC output |
| Unit/integration tests | PASS | `make test` | terminal output; timeout and restart included |
| 100-client booking race | 50 success, 50 sold out, 0 errors | PASS | `results/concurrency_100.csv` |
| 500-client booking race | 100 success, 400 sold out, 0 errors | PASS | `results/benchmark_500.csv` |
| 100×10 query workload | 1,000 success, 0 errors | PASS | `results/query_100x10.csv` |
| Demo | PASS, five concurrent queries | `make demo` | terminal output |

| Booking race | Tickets available initially | Sold | Remaining | Oversold | Duplicate active seats |
|---|---:|---:|---:|---:|---:|
| 100 clients, concert 2 | 50 | 50 | 0 | 0 | 0 |
| 500 clients, concert 1 | 100 | 100 | 0 | 0 | 0 |

Measured performance from those runs:

| Workload | Connections / requests | Avg latency | P50 | P95 | P99 | Throughput |
|---|---:|---:|---:|---:|---:|---:|
| Booking, concert 2 (50 tickets) | 100 / 100 | 1.51 ms | 1.51 ms | 2.87 ms | 3.35 ms | 12,754.10 req/s |
| Booking, concert 1 (100 tickets) | 500 / 500 | 8.16 ms | 8.35 ms | 15.06 ms | 16.24 ms | 7,540.63 req/s |
| Query, concert 1 | 100 / 1,000 | 359.58 ms | 88.01 ms | 3,059.63 ms | 5,352.12 ms | 145.77 req/s |

The 100-client booking run also queried every user's booking record and verified 50 distinct active seat IDs and exactly 50 occupied seats. On shutdown the server logged `all inventory and seat invariants hold` and `shared memory removed`. A separate runtime check showed four worker PIDs, the live `/dev/shm/ticketrush_*` object, static archive members, and the `trp_crc32` symbol linked into the Client.

For each booking run report requested concurrency, connected clients, successful bookings, sold-out responses, inventory remaining, invariant result, average/P50/P95/P99 latency, and throughput. Latency percentiles use nearest lower-index samples from sorted per-request elapsed times; throughput uses completed requests divided by wall-clock duration.
