# Runtime screenshot guide

Capture genuine terminal screenshots on the Linux VM after running the commands. Keep the complete command and enough output visible; do not recreate output in an image editor. Save verified captures under `screenshots/` and note the capture date. This workspace currently contains no screenshots.

1. Successful `make clean && make` build.
2. `ar t lib/libticketcommon.a` and `ldd bin/client` / `ldd bin/server`.
3. `ps -o pid,ppid,cmd --ppid <master-pid>` showing worker processes.
4. 100-client run showing concurrent connection count, measured metrics, and exact booking/sold-out totals.
5. Interactive `menu` session showing live concert listings, per-zone prices and inventory, zone selection, booking, cancellation, seat status, and server status; direct command mode also supports `book USER ID QTY ZONE` and `zones ID`.
6. Corrupted CRC rejection and idle-client timeout demonstration.
7. Ctrl-C shutdown showing worker reaping, invariant check, and shared-memory removal.

The screenshot evidence remains to be captured manually in a visible terminal session; test output and CSVs are separate machine-readable evidence.
