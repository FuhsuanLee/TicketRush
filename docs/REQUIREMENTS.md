# Requirement traceability

Existing PASS evidence is from Debian 13 VM runs on 2026-12-11. The zone-aware protocol and inventory changes are newer and still require a fresh Linux rebuild and regression run.

| Requirement | Implementation | Verification | Status |
|---|---|---|---|
| pthread client, ≥100 simultaneous connections | `client/main.c` | exact 100-connection race; 500-connection benchmark | PASS |
| prefork multi-process server | `server/main.c` | four workers observed with `ps` | PASS |
| shared cross-process inventory and locking | `server/main.c`, `server/booking.c` | 50/50 and 100/400 race totals; shutdown invariant audit | PASS |
| custom TCP protocol and static library | `common/`, `include/`, Makefile | prior Linux build passed; updated zone payload requires rebuild | PENDING |
| CRC32 and malformed input rejection | `common/protocol.c` | known vector, corrupt packet rejected | PASS |
| zone-aware booking, cancellation, query and unique seats | `server/booking.c` | zone-price/capacity unit coverage added; Linux regression pending | PENDING |
| timeout, graceful shutdown, child cleanup | `server/main.c`, `common/socket_utils.c` | six-second idle heartbeat, workers exited, shared memory removed, same-port restart; rerun against latest 120-second timeout | PENDING |
| docs, team responsibilities, GitHub, screenshot evidence | README and `docs/` | documents present; real member names still needed; repository not published; screenshots not captured | PARTIAL |
