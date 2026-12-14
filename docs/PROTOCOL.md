# TicketRush Protocol (TRP) v1

TRP is a binary application protocol over TCP. Integers wider than one byte use network byte order. C structures are never sent directly. The maximum payload is 65,536 bytes.

## Header

| Offset | Size | Field | Encoding |
|---:|---:|---|---|
| 0 | 4 | Magic `0x54525553` (`TRUS`) | u32 big-endian |
| 4 | 1 | Version (`1`) | u8 |
| 5 | 1 | Flags (response `0x01`, error `0x02`) | u8 |
| 6 | 2 | OpCode | u16 big-endian |
| 8 | 4 | Request ID | u32 big-endian |
| 12 | 4 | Payload length | u32 big-endian |
| 16 | 2 | Status | u16 big-endian |
| 18 | 2 | Reserved (zero) | u16 big-endian |
| 20 | 4 | CRC32 | u32 big-endian |

CRC is reflected CRC-32/ISO-HDLC (polynomial `0xEDB88320`, initial/final XOR `0xFFFFFFFF`) over the 24-byte header with CRC bytes zeroed, followed by the complete payload. A bad CRC closes the connection after an error response when possible. TCP framing reads exactly the fixed header and then the declared payload; malformed or oversized packets are rejected.

## Operations

| Code | Operation | Request payload | Success response payload |
|---:|---|---|---|
| `0001` | HELLO | user ID: u32 | worker PID: u32 |
| `0002` | LIST_CONCERTS | empty | count:u16, repeated id:u32, name length:u16, UTF-8 name, capacity:u32, available:u32, starting price:u64 |
| `0003` | QUERY_CONCERT | concert ID:u32 | id, capacity, available, sold (u32 each), starting price:u64 |
| `0004` | BOOK_TICKET | user:u32, concert:u32, quantity:u16, zone:u16 | booking:u64, user:u32, concert:u32, zone:u16, quantity:u16, total:u64, concert remaining:u32, zone remaining:u32, seat IDs (quantity × u32) |
| `0005` | CANCEL_BOOKING | user:u32, booking:u64 | concert:u32, zone:u16, returned quantity:u16, concert remaining:u32, zone remaining:u32 |
| `0006` | QUERY_BOOKING | user:u32 | count:u16, repeated booking:u64, concert:u32, zone:u16, quantity:u16, total:u64, active:u8, seat IDs (quantity × u32) |
| `0007` | QUERY_SEATS | concert:u32 | capacity:u32, one byte per global seat (`0` available, `1` booked) |
| `0008` | SERVER_STATUS | empty | requests, successful bookings, cancellations, errors (u64 each) |
| `0009` | HEARTBEAT | empty | empty |
| `000A` | DISCONNECT | empty | empty, then close |
| `000B` | QUERY_ZONES | concert:u32 | concert:u32, zone count:u16, repeated zone records |
| `000C` | MONITOR | empty | six u64 counters, two u32 fields, then worker records |
| `000D` | BOOK_ONCE | BOOK_TICKET body followed by retry key:u32 | same as BOOK_TICKET |
| `00FF` | ERROR | implementation-defined | empty |

Each `QUERY_ZONES` record is `zone:u16, capacity:u32, available:u32, price:u64, name length:u16, UTF-8 name`. Zone IDs are `1=VIP`, `2=Red`, `3=Yellow`, and `4=Stand`. Seat IDs are one-based and unique across a concert; each seat belongs to exactly one zone. A booking can contain multiple tickets, but all tickets in that booking must be in the same zone. The Server allocates the lowest available seat IDs within the requested zone while holding the process-shared mutex. Cancellation restores those seats and zone inventory once.

`LIST_CONCERTS` and `QUERY_CONCERT` report the lowest (starting) price. Use `QUERY_ZONES` for per-zone prices and availability. All strings are UTF-8, length-prefixed with u16, and limited to 63 bytes in this MVP. Concert IDs are 1–3, user IDs must be nonzero, zone IDs are 1–4, and booking quantity is 1–10. Responses echo the request ID and operation code and set the response flag.

## Status codes

`0 SUCCESS`, `1 INVALID_REQUEST`, `2 INVALID_CONCERT`, `3 SOLD_OUT`, `4 INSUFFICIENT_TICKETS`, `5 BOOKING_NOT_FOUND`, `6 PERMISSION_DENIED`, `7 ALREADY_CANCELLED`, `8 CRC_MISMATCH`, `9 UNSUPPORTED_OPCODE`, `10 SERVER_BUSY`, `11 INTERNAL_ERROR`, `12 REQUEST_TIMEOUT`, `13 INVALID_PROTOCOL_VERSION`, `14 CAPACITY_EXCEEDED`.

## Compatibility and monitoring

Build both endpoints from the zone-aware revision. Pre-zone clients used a different BOOK_TICKET body under the same v1 header. MONITOR and BOOK_ONCE add new opcodes. SERVER_STATUS retains its 32-byte response.

MONITOR returns uptime in milliseconds, replacement count, request count, bookings, cancellations and SOLD_OUT responses (six u64), followed by configured slots and inventory validity (two u32). Each slot contains PID:u32, connection count:u32 and cumulative business operations:u64. PID zero indicates a slot starting up. The sampling connection is excluded. A slot can hold multiple connections in epoll mode. The client reports busy slots separately from the total connection count. A busy slot holds an accepted connection, including time spent waiting for its next frame. Operation counts survive replacement and exclude monitoring, status, handshake, heartbeat and disconnect. The first rate uses uptime, later rates use differences between snapshots.

BOOK_ONCE uses a nonzero u32 key scoped to a user and server lifetime. A matching active order returns its original ID, seats and price with current inventory. Changing concert, quantity or zone returns INVALID_REQUEST. A cancelled order returns ALREADY_CANCELLED. Only created orders reserve keys. Request IDs correlate individual responses and may change between attempts.
