#define _POSIX_C_SOURCE 200809L
#include "ticket_ipc.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static void request(tr_service *svc,uint16_t op,uint8_t *payload,uint32_t len,trp_packet *r) { trp_packet q={0}; q.opcode=op; q.payload_length=len; memcpy(q.payload,payload,len); tr_handle_request(svc,&q,r); }
int main(void) {
    tr_shared_state s={0}; pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_setpshared(&a,PTHREAD_PROCESS_SHARED); pthread_mutexattr_setrobust(&a,PTHREAD_MUTEX_ROBUST); assert(pthread_mutex_init(&s.mutex,&a)==0); pthread_mutexattr_destroy(&a);
    s.concert_count=1; s.next_booking_id=101; s.concerts[0].id=7; s.concerts[0].capacity=2; s.concerts[0].available=2; s.concerts[0].price=125; strcpy(s.concerts[0].name,"Test"); tr_service svc={.state=&s}; trp_packet r; uint8_t p[12];
    trp_put_u32(p,42); trp_put_u32(p+4,7); trp_put_u16(p+8,2); request(&svc,TRP_BOOK_TICKET,p,10,&r); assert(r.status==TRP_SUCCESS&&trp_get_u32(r.payload+26)==0); uint64_t id=trp_get_u64(r.payload);
    trp_put_u32(p,43); trp_put_u32(p+4,7); trp_put_u16(p+8,1); request(&svc,TRP_BOOK_TICKET,p,10,&r); assert(r.status==TRP_SOLD_OUT&&s.concerts[0].available==0);
    trp_put_u32(p,99); trp_put_u64(p+4,id); request(&svc,TRP_CANCEL_BOOKING,p,12,&r); assert(r.status==TRP_PERMISSION_DENIED&&s.concerts[0].available==0);
    trp_put_u32(p,42); trp_put_u64(p+4,id); request(&svc,TRP_CANCEL_BOOKING,p,12,&r); assert(r.status==TRP_SUCCESS&&s.concerts[0].available==2);
    request(&svc,TRP_CANCEL_BOOKING,p,12,&r); assert(r.status==TRP_ALREADY_CANCELLED&&s.concerts[0].available==2);
    char msg[128]; assert(tr_verify_invariants(&s,msg,sizeof(msg))==0); pthread_mutex_destroy(&s.mutex); puts("test_booking: PASS (atomic allocation, ownership, idempotent cancellation)"); return 0;
}
