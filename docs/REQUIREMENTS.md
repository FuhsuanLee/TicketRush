# Requirement traceability

Statuses reflect actual Debian 13 VM verification on 2026-12-11.

| Requirement | Implementation | Verification | Status |
|---|---|---|---|
| pthread client, ≥100 simultaneous connections | `client/main.c` | exact 100-connection race; 500-connection benchmark | PASS |
| prefork multi-process server | `server/main.c` | four workers observed with `ps` | PASS |
| shared cross-process inventory and locking | `server/main.c`, `server/booking.c` | 50/50 and 100/400 race totals; shutdown invariant audit | PASS |
| custom TCP protocol and static library | `common/`, `include/`, Makefile | warning-free Linux build, archive/member and linked-symbol inspection | PASS |
| CRC32 and malformed input rejection | `common/protocol.c` | known vector, corrupt packet rejected | PASS |
| booking, cancellation, query and unique seats | `server/booking.c` | unit tests, interactive list/book/query/seats/status, concurrent seat audit | PASS |
| timeout, graceful shutdown, child cleanup | `server/main.c`, `common/socket_utils.c` | idle timeout test, workers exited, shared memory removed, same-port restart | PASS |
| docs, team responsibilities, GitHub, screenshot evidence | README and `docs/` | documents present; real member names still needed; repository not published; screenshots not captured | PARTIAL |
