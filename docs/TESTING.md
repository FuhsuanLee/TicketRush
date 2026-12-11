# Testing and measured evidence

Run on Debian/Ubuntu with GCC, GNU Make, and Bash:

```sh
make clean && make
make test
make benchmark
```

The measured results below are historical. The user verified zone-aware booking on the Debian VM. The later interactive-idle, menu recovery, and dashboard zone-summary changes still need a fresh `make clean && make test` run before being treated as regression evidence. The unit coverage includes zone-specific capacity, price, seat allocation, and cancellation; the idle test confirms a heartbeat still works after six seconds without input.

`make test` checks CRC32 and integer encoding, a deliberately byte-fragmented TCP frame, booking all-or-nothing behavior, ownership checks, cancellation idempotency, a six-second interactive idle heartbeat, and a 100-thread race for 50 tickets. The concurrency test writes per-request measurements to `results/concurrency_100.csv`. `make benchmark` runs a 500-client booking race and 100×10 query workload and writes separate CSV files.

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
