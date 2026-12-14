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

The master creates the listener and shared-memory object, initializes concert state and a robust `PTHREAD_PROCESS_SHARED` mutex, then forks workers that inherit the listening socket and mapping. Workers accept connections and process one request/response at a time per connection. The default blocking mode dedicates a worker to one connection. In epoll mode the master marks the inherited listener nonblocking and each worker creates its own level-triggered epoll instance after fork. Each accepted socket belongs to one worker until it closes.

A connection retains its current byte offset and one buffer, allocated on first input and grown only after validating the header or calculating the reply size. Each readiness event processes at most one frame. Partial headers, bodies and replies resume on the next event. A blocked write subscribes to EPOLLOUT until the reply is complete. Reads then resume in TCP order. The shared protocol library encodes and checks the same TRP frames for both modes. The state mutex is released before sending a response.

A single process-shared mutex makes each business update atomic across workers. Seat ownership stores booking IDs; booking records retain user, concert, zone, quantity, seat IDs, zone-based total price, timestamp, and active/cancelled state. Each concert divides global seat IDs into four contiguous price zones, each with independent capacity and remaining inventory.

The lock covers both inventory changes and reads so responses reflect one consistent shared-state snapshot. A booking checks the requested zone inventory before assigning the lowest available seat numbers within that zone. Cancellation checks owner and active status before returning seats to the same zone. Shutdown signals children, reaps them, verifies active seat ownership and inventory totals, and unlinks shared memory.

For Linux inspection, `ps -o pid,ppid,cmd --ppid <master-pid>` shows worker processes. The server logs its shared-memory name and worker PIDs are visible in the process table.

## Load generation

Flash workers connect before a condition-variable broadcast releases all threads. Ramp and batch workers wait for their scheduled monotonic deadline before opening the socket. This prevents future arrivals from holding idle server workers. Each client thread reuses its connection for sequential requests. The monitor uses a separate, short connection per sample and the same protocol library.

The shared mutex provides a single consistency boundary for seat allocation, cancellation and retry-key lookup. This serializes business updates, so adding server workers can eventually yield diminishing throughput. The scaling experiment keeps client count and query workload fixed to make this visible.
