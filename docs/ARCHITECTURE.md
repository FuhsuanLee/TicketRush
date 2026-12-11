# Architecture

```mermaid
flowchart LR
  subgraph Client
    T1[pthread user 1]
    TN[pthread user N]
  end
  T1 -->|TRP v1 over TCP| M[Master listener]
  TN -->|TRP v1 over TCP| M
  M --> W1[Prefork worker]
  M --> WN[Prefork worker]
  W1 <--> S[(POSIX shared memory)]
  WN <--> S
  C[libticketcommon.a] -. linked by .-> M
  C -. linked by .-> T1
```

The master creates the listener and shared-memory object, initializes concert state and a robust `PTHREAD_PROCESS_SHARED` mutex, then forks workers that inherit the listening socket and mapping. Workers accept connections and process one request/response at a time per connection. A single process-shared mutex makes each business update atomic across workers. Seat ownership stores booking IDs; booking records retain user, concert, zone, quantity, seat IDs, zone-based total price, timestamp, and active/cancelled state. Each concert divides global seat IDs into four contiguous price zones, each with independent capacity and remaining inventory.

The lock covers both inventory changes and reads so responses reflect one consistent shared-state snapshot. A booking checks the requested zone inventory before assigning the lowest available seat numbers within that zone. Cancellation checks owner and active status before returning seats to the same zone. Shutdown signals children, reaps them, verifies active seat ownership and inventory totals, and unlinks shared memory.

For Linux inspection, `ps -o pid,ppid,cmd --ppid <master-pid>` shows worker processes. The server logs its shared-memory name and worker PIDs are visible in the process table.
