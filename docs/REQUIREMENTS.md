# Final project requirement traceability

The [2026-12-14 Linux results](TESTING.md#linux-verification-on-2026-12-14) cover both blocking and epoll workers, the 500-buyer benchmark and all 60 query trials. Attach dated runtime screenshots for submission.

| Specification | Implementation | Verification |
|---|---|---|
| II.1 Threaded client and 100 simultaneous requests | pthread per user, flash start gate | `make test` checks 100 connections, 50 successful bookings, 50 sold out, and unique seats |
| II.1 Bonus | mean, P50/P95/P99, throughput, dashboard | `make benchmark` and `make scaling` |
| II.2 Multiprocess server and IPC | prefork, shared memory, robust process-shared mutex | inspect child PIDs, shared memory and monitor, then run replacement test |
| II.3 Custom application protocol | TRP over TCP, binary header and typed bodies | [Wire format](PROTOCOL.md) and `test_protocol` |
| II.4 Library | both binaries link libticketcommon.a | inspect archive and linked symbols |
| III Business logic | ticket zones, inventory, booking, cancellation, retry keys | `test_booking` and concurrent inventory audit |
| IV Security | CRC32 across header and body | [Rationale](SECURITY.md), capture CRC rejection |
| IV Reliability | heartbeat, timeout, graceful shutdown, worker replacement | [Rationale](RELIABILITY.md), capture reconnect and IPC cleanup |
| V Submission | [GitHub](https://github.com/FuhsuanLee/TicketRush), Makefile | team roles and dated screenshots pending, verify final commit before submission |
