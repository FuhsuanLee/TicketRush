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
static int read_full(int fd, void *buf, size_t len) {
    ssize_t n=tr_read_full(fd,buf,len); return n==(ssize_t)len?0:-1;
}
int trp_send_packet(int fd, const trp_packet *p) {
    if (p->payload_length>TRP_MAX_PAYLOAD) { errno=EMSGSIZE; return -1; }
    uint8_t h[TRP_HEADER_SIZE]={0}; trp_put_u32(h,TRP_MAGIC); h[4]=TRP_VERSION; h[5]=p->flags;
    trp_put_u16(h+6,p->opcode); trp_put_u32(h+8,p->request_id); trp_put_u32(h+12,p->payload_length);
    trp_put_u16(h+16,p->status); trp_put_u16(h+18,0); trp_put_u32(h+20,0);
    uint8_t crc_input[TRP_HEADER_SIZE+TRP_MAX_PAYLOAD]; memcpy(crc_input,h,sizeof(h));
    if(p->payload_length) memcpy(crc_input+sizeof(h),p->payload,p->payload_length);
    trp_put_u32(h+20,trp_crc32(crc_input,sizeof(h)+p->payload_length));
    if (tr_write_full(fd,h,sizeof(h))!=(ssize_t)sizeof(h)) return -1;
    if (p->payload_length && tr_write_full(fd,p->payload,p->payload_length)!=(ssize_t)p->payload_length) return -1;
    return 0;
}
int trp_recv_packet(int fd, trp_packet *p) {
    uint8_t h[TRP_HEADER_SIZE]; if(read_full(fd,h,sizeof(h))<0) return -1;
    uint32_t magic=trp_get_u32(h), len=trp_get_u32(h+12), expected=trp_get_u32(h+20);
    if(magic!=TRP_MAGIC || h[4]!=TRP_VERSION || len>TRP_MAX_PAYLOAD ||
       (h[5]&~(TRP_FLAG_RESPONSE|TRP_FLAG_ERROR))!=0 || trp_get_u16(h+18)!=0) { errno=EPROTO; return -1; }
    if(len && read_full(fd,p->payload,len)<0) return -1;
    uint8_t copy[TRP_HEADER_SIZE]; memcpy(copy,h,sizeof(copy)); memset(copy+20,0,4);
    uint8_t crc_input[TRP_HEADER_SIZE+TRP_MAX_PAYLOAD]; memcpy(crc_input,copy,sizeof(copy));
    if(len) memcpy(crc_input+sizeof(copy),p->payload,len);
    if(trp_crc32(crc_input,sizeof(copy)+len)!=expected) { errno=EBADMSG; return -2; }
    p->flags=h[5]; p->opcode=trp_get_u16(h+6); p->request_id=trp_get_u32(h+8); p->payload_length=len; p->status=trp_get_u16(h+16);
    return 0;
}
