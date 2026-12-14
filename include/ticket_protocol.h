#ifndef TICKET_PROTOCOL_H
#define TICKET_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define TRP_MAGIC UINT32_C(0x54525553)
#define TRP_VERSION 1
#define TRP_HEADER_SIZE 24
#define TRP_MAX_PAYLOAD 65536
#define TRP_MAX_FRAME (TRP_HEADER_SIZE + TRP_MAX_PAYLOAD)
#define TR_ZONE_COUNT 4
#define TR_MAX_WORKERS 128
#define TR_MONITOR_HEADER 56
#define TR_MONITOR_WORKER 16

enum trp_opcode {
    TRP_HELLO = 0x0001, TRP_LIST_CONCERTS = 0x0002,
    TRP_QUERY_CONCERT = 0x0003, TRP_BOOK_TICKET = 0x0004,
    TRP_CANCEL_BOOKING = 0x0005, TRP_QUERY_BOOKING = 0x0006,
    TRP_QUERY_SEATS = 0x0007, TRP_SERVER_STATUS = 0x0008,
    TRP_HEARTBEAT = 0x0009, TRP_DISCONNECT = 0x000a,
    TRP_QUERY_ZONES = 0x000b, TRP_MONITOR = 0x000c,
    TRP_BOOK_ONCE = 0x000d,
    TRP_ERROR = 0x00ff
};
enum trp_zone_id { TRP_ZONE_VIP=1, TRP_ZONE_RED=2, TRP_ZONE_YELLOW=3, TRP_ZONE_STAND=TR_ZONE_COUNT };
enum trp_status {
    TRP_SUCCESS = 0, TRP_INVALID_REQUEST = 1, TRP_INVALID_CONCERT = 2,
    TRP_SOLD_OUT = 3, TRP_INSUFFICIENT_TICKETS = 4,
    TRP_BOOKING_NOT_FOUND = 5, TRP_PERMISSION_DENIED = 6,
    TRP_ALREADY_CANCELLED = 7, TRP_CRC_MISMATCH = 8,
    TRP_UNSUPPORTED_OPCODE = 9, TRP_SERVER_BUSY = 10,
    TRP_INTERNAL_ERROR = 11, TRP_REQUEST_TIMEOUT = 12,
    TRP_INVALID_PROTOCOL_VERSION = 13, TRP_CAPACITY_EXCEEDED = 14
};
#define TRP_FLAG_RESPONSE 0x01
#define TRP_FLAG_ERROR 0x02

typedef struct {
    uint8_t flags;
    uint16_t opcode;
    uint32_t request_id;
    uint32_t payload_length;
    uint16_t status;
    uint8_t payload[TRP_MAX_PAYLOAD];
} trp_packet;

uint32_t trp_crc32(const void *data, size_t length);
/* Frame functions return a byte count or -1. Decode returns 0, -1 or -2 (CRC). */
int trp_frame_size(const uint8_t header[TRP_HEADER_SIZE]);
int trp_encode_frame(uint8_t *frame, size_t capacity, const trp_packet *packet);
int trp_decode_frame(uint8_t *frame, size_t length, trp_packet *packet);
int trp_send_packet(int fd, const trp_packet *packet);
int trp_recv_packet(int fd, trp_packet *packet);
void trp_put_u16(uint8_t *p, uint16_t v);
void trp_put_u32(uint8_t *p, uint32_t v);
void trp_put_u64(uint8_t *p, uint64_t v);
uint16_t trp_get_u16(const uint8_t *p);
uint32_t trp_get_u32(const uint8_t *p);
uint64_t trp_get_u64(const uint8_t *p);

#endif
