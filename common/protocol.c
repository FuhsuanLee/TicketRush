#define _POSIX_C_SOURCE 200809L
#include "ticket_protocol.h"
#include "ticket_common.h"
#include <arpa/inet.h>
#include <errno.h>
#include <string.h>

void trp_put_u16(uint8_t *p, uint16_t v) { v=htons(v); memcpy(p,&v,2); }
void trp_put_u32(uint8_t *p, uint32_t v) { v=htonl(v); memcpy(p,&v,4); }
void trp_put_u64(uint8_t *p, uint64_t v) { trp_put_u32(p,(uint32_t)(v>>32)); trp_put_u32(p+4,(uint32_t)v); }
uint16_t trp_get_u16(const uint8_t *p) { uint16_t v; memcpy(&v,p,2); return ntohs(v); }
uint32_t trp_get_u32(const uint8_t *p) { uint32_t v; memcpy(&v,p,4); return ntohl(v); }
uint64_t trp_get_u64(const uint8_t *p) { return ((uint64_t)trp_get_u32(p)<<32)|trp_get_u32(p+4); }

uint32_t trp_crc32(const void *data, size_t length) {
    const uint8_t *p=data; uint32_t crc=UINT32_C(0xffffffff);
    for (size_t i=0;i<length;i++) { crc^=p[i]; for(unsigned b=0;b<8;b++) crc=(crc>>1)^(UINT32_C(0xedb88320)&(uint32_t)-(int32_t)(crc&1)); }
    return ~crc;
}
int trp_frame_size(const uint8_t header[TRP_HEADER_SIZE]) {
    uint32_t length = trp_get_u32(header + 12);
    if (trp_get_u32(header) != TRP_MAGIC || header[4] != TRP_VERSION ||
        length > TRP_MAX_PAYLOAD || trp_get_u16(header + 18) != 0 ||
        (header[5] & ~(TRP_FLAG_RESPONSE | TRP_FLAG_ERROR))) {
        errno = EPROTO;
        return -1;
    }
    return (int)(TRP_HEADER_SIZE + length);
}

int trp_encode_frame(uint8_t *frame, size_t capacity, const trp_packet *packet) {
    if (packet->payload_length > TRP_MAX_PAYLOAD ||
        capacity < TRP_HEADER_SIZE + packet->payload_length) {
        errno = EMSGSIZE;
        return -1;
    }
    size_t length = TRP_HEADER_SIZE + packet->payload_length;
    trp_put_u32(frame, TRP_MAGIC);
    frame[4] = TRP_VERSION;
    frame[5] = packet->flags;
    trp_put_u16(frame + 6, packet->opcode);
    trp_put_u32(frame + 8, packet->request_id);
    trp_put_u32(frame + 12, packet->payload_length);
    trp_put_u16(frame + 16, packet->status);
    memset(frame + 18, 0, 6);
    memcpy(frame + TRP_HEADER_SIZE, packet->payload, packet->payload_length);
    trp_put_u32(frame + 20, trp_crc32(frame, length));
    return (int)length;
}

int trp_decode_frame(uint8_t *frame, size_t length, trp_packet *packet) {
    if (length < TRP_HEADER_SIZE || length > TRP_MAX_FRAME ||
        trp_frame_size(frame) != (int)length) {
        errno = EPROTO;
        return -1;
    }
    uint32_t expected = trp_get_u32(frame + 20);
    trp_put_u32(frame + 20, 0);
    uint32_t actual = trp_crc32(frame, length);
    trp_put_u32(frame + 20, expected);
    if (actual != expected) {
        errno = EBADMSG;
        return -2;
    }
    packet->flags = frame[5];
    packet->opcode = trp_get_u16(frame + 6);
    packet->request_id = trp_get_u32(frame + 8);
    packet->payload_length = trp_get_u32(frame + 12);
    packet->status = trp_get_u16(frame + 16);
    memcpy(packet->payload, frame + TRP_HEADER_SIZE, packet->payload_length);
    return 0;
}

int trp_send_packet(int fd, const trp_packet *packet) {
    uint8_t frame[TRP_MAX_FRAME];
    int length = trp_encode_frame(frame, sizeof(frame), packet);
    if (length < 0) return -1;
    return tr_write_full(fd, frame, length) == length ? 0 : -1;
}

int trp_recv_packet(int fd, trp_packet *packet) {
    uint8_t frame[TRP_MAX_FRAME];
    if (tr_read_full(fd, frame, TRP_HEADER_SIZE) != TRP_HEADER_SIZE) return -1;
    int length = trp_frame_size(frame);
    if (length < 0) return -1;
    int body = length - TRP_HEADER_SIZE;
    if (body && tr_read_full(fd, frame + TRP_HEADER_SIZE, body) != body) return -1;
    return trp_decode_frame(frame, length, packet);
}
