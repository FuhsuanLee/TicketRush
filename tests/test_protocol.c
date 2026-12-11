#define _POSIX_C_SOURCE 200809L
#include "ticket_protocol.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
typedef struct { int fd; } writer_arg;
static void *fragment_writer(void *p) {
    int fd=((writer_arg*)p)->fd; trp_packet packet={0}; packet.opcode=TRP_HEARTBEAT; packet.request_id=99; packet.payload_length=7; memcpy(packet.payload,"fragment",7);
    int pair[2]; assert(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0); assert(trp_send_packet(pair[0],&packet)==0); uint8_t all[31]; size_t got=0; while(got<sizeof(all)) { ssize_t n=read(pair[1],all+got,sizeof(all)-got); assert(n>0); got+=(size_t)n; } close(pair[0]); close(pair[1]);
    for(size_t i=0;i<sizeof(all);i++) assert(write(fd,all+i,1)==1);
    close(fd); return NULL;
}
int main(void) {
    assert(trp_crc32("123456789",9)==UINT32_C(0xcbf43926)); uint8_t b[8]; trp_put_u64(b,UINT64_C(0x0123456789abcdef)); assert(trp_get_u64(b)==UINT64_C(0x0123456789abcdef));
    int sv[2]; assert(socketpair(AF_UNIX,SOCK_STREAM,0,sv)==0); writer_arg a={.fd=sv[0]}; pthread_t t; assert(pthread_create(&t,NULL,fragment_writer,&a)==0); trp_packet r; assert(trp_recv_packet(sv[1],&r)==0); assert(r.opcode==TRP_HEARTBEAT&&r.request_id==99&&r.payload_length==7&&!memcmp(r.payload,"fragment",7)); pthread_join(t,NULL); close(sv[1]);
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,sv)==0); trp_packet q={0}; q.opcode=TRP_HEARTBEAT; q.payload_length=1; q.payload[0]=7; assert(trp_send_packet(sv[0],&q)==0); uint8_t frame[25]; size_t got=0; while(got<sizeof(frame)) { ssize_t n=read(sv[1],frame+got,sizeof(frame)-got); assert(n>0); got+=(size_t)n; } close(sv[0]); close(sv[1]); frame[24]^=0x80;
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,sv)==0); assert(write(sv[0],frame,sizeof(frame))==(ssize_t)sizeof(frame)); assert(trp_recv_packet(sv[1],&r)==-2); close(sv[0]); close(sv[1]);
    puts("test_protocol: PASS (CRC32, integer encoding, fragmented frame, CRC rejection)"); return 0;
}
