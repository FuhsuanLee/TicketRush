#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "ticket_ipc.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef __linux__
#include <errno.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static void test_owner_death(int interrupted_update) {
    tr_shared_state *state = mmap(NULL, sizeof(*state), PROT_READ | PROT_WRITE,
                                  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(state != MAP_FAILED);
    pthread_mutexattr_t attrs;
    assert(pthread_mutexattr_init(&attrs) == 0);
    assert(pthread_mutexattr_setpshared(&attrs, PTHREAD_PROCESS_SHARED) == 0);
    assert(pthread_mutexattr_setrobust(&attrs, PTHREAD_MUTEX_ROBUST) == 0);
    assert(pthread_mutex_init(&state->mutex, &attrs) == 0);
    pthread_mutexattr_destroy(&attrs);
    state->concert_count = 1;
    for (unsigned i = 0; i < TR_ZONE_COUNT; i++) state->concerts[0].zones[i].id = i + 1;

    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        if (tr_lock_state(state) != 0) _exit(1);
        if (interrupted_update) state->concerts[0].available++;
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    if (interrupted_update) {
        assert(tr_lock_state(state) == ENOTRECOVERABLE);
        assert(tr_lock_state(state) == ENOTRECOVERABLE);
    } else {
        assert(tr_lock_state(state) == 0);
        tr_unlock_state(state);
        assert(tr_lock_state(state) == 0);
        tr_unlock_state(state);
    }
    pthread_mutex_destroy(&state->mutex);
    munmap(state, sizeof(*state));
}
#endif

static void request(tr_service *svc,uint16_t op,uint8_t *payload,uint32_t len,trp_packet *r) { trp_packet q={0}; q.opcode=op; q.payload_length=len; if(len) memcpy(q.payload,payload,len); tr_handle_request(svc,&q,r); }
int main(void) {
#ifdef __linux__
    test_owner_death(0);
    test_owner_death(1);
    puts("PASS: robust owner death, recovery and rejection of inconsistent state");
#endif
    tr_shared_state s={0}; pthread_mutexattr_t a;
    pthread_mutexattr_init(&a); pthread_mutexattr_setpshared(&a,PTHREAD_PROCESS_SHARED); pthread_mutexattr_setrobust(&a,PTHREAD_MUTEX_ROBUST);
    assert(pthread_mutex_init(&s.mutex,&a)==0); pthread_mutexattr_destroy(&a);
    s.concert_count=1; s.next_booking_id=101; s.concerts[0].id=7; s.concerts[0].capacity=3; s.concerts[0].available=3; s.concerts[0].price=75; strcpy(s.concerts[0].name,"Test");
    s.concerts[0].zones[0]=(tr_zone){.id=1,.capacity=2,.available=2,.price=125}; strcpy(s.concerts[0].zones[0].name,"VIP");
    s.concerts[0].zones[1]=(tr_zone){.id=2,.capacity=1,.available=1,.price=75}; strcpy(s.concerts[0].zones[1].name,"Stand");
    s.concerts[0].zones[2]=(tr_zone){.id=3}; s.concerts[0].zones[3]=(tr_zone){.id=4};
    s.concerts[0].seat_zone[0]=1; s.concerts[0].seat_zone[1]=1; s.concerts[0].seat_zone[2]=2;
    s.worker_count = 2;
    s.workers[0].pid = 321;
    s.workers[1].pid = 322;
    s.workers[0].connected = s.workers[1].connected = 1;
    tr_service svc={.state=&s}; trp_packet r; uint8_t p[16];
    trp_put_u32(p,7); request(&svc,TRP_QUERY_ZONES,p,4,&r); assert(r.status==TRP_SUCCESS&&trp_get_u16(r.payload+4)==TR_ZONE_COUNT);
    trp_put_u32(p,42); trp_put_u32(p+4,7); trp_put_u16(p+8,2); trp_put_u16(p+10,1); request(&svc,TRP_BOOK_TICKET,p,12,&r);
    assert(r.status==TRP_SUCCESS&&trp_get_u16(r.payload+16)==1&&trp_get_u16(r.payload+18)==2&&trp_get_u64(r.payload+20)==250&&trp_get_u32(r.payload+28)==1&&trp_get_u32(r.payload+32)==0);
    uint64_t id=trp_get_u64(r.payload); assert(trp_get_u32(r.payload+36)==1&&trp_get_u32(r.payload+40)==2);
    trp_put_u32(p,43); trp_put_u32(p+4,7); trp_put_u16(p+8,1); trp_put_u16(p+10,1); request(&svc,TRP_BOOK_TICKET,p,12,&r);
    assert(r.status==TRP_SOLD_OUT&&s.concerts[0].available==1&&s.concerts[0].zones[0].available==0);
    trp_put_u32(p,43); trp_put_u32(p+4,7); trp_put_u16(p+8,1); trp_put_u16(p+10,2); request(&svc,TRP_BOOK_TICKET,p,12,&r);
    assert(r.status==TRP_SUCCESS&&trp_get_u64(r.payload+20)==75&&trp_get_u32(r.payload+36)==3);
    trp_put_u32(p,99); trp_put_u64(p+4,id); request(&svc,TRP_CANCEL_BOOKING,p,12,&r); assert(r.status==TRP_PERMISSION_DENIED&&s.concerts[0].zones[0].available==0);
    trp_put_u32(p,42); trp_put_u64(p+4,id); request(&svc,TRP_CANCEL_BOOKING,p,12,&r);
    assert(r.status==TRP_SUCCESS&&s.concerts[0].available==2&&s.concerts[0].zones[0].available==2&&trp_get_u16(r.payload+4)==1);
    request(&svc,TRP_CANCEL_BOOKING,p,12,&r); assert(r.status==TRP_ALREADY_CANCELLED&&s.concerts[0].zones[0].available==2);
    uint64_t before = s.requests;
    request(&svc, TRP_MONITOR, NULL, 0, &r);
    assert(r.status == TRP_SUCCESS && s.requests == before);
    assert(r.payload_length == TR_MONITOR_HEADER + 2 * TR_MONITOR_WORKER);
    assert(trp_get_u64(r.payload + 24) == 2 && trp_get_u64(r.payload + 32) == 1);
    assert(trp_get_u64(r.payload + 40) == 1 && trp_get_u32(r.payload + 52) == 1);
    assert(trp_get_u32(r.payload + TR_MONITOR_HEADER) == 321);
    assert(trp_get_u32(r.payload + TR_MONITOR_HEADER + 4) == 0);
    assert(trp_get_u32(r.payload + TR_MONITOR_HEADER + TR_MONITOR_WORKER + 4) == 1);
    assert(trp_get_u64(r.payload + TR_MONITOR_HEADER + 8) == before);
    s.workers[0].connected = 4;
    request(&svc, TRP_MONITOR, NULL, 0, &r);
    assert(trp_get_u32(r.payload + TR_MONITOR_HEADER + 4) == 3);
    request(&svc, TRP_SERVER_STATUS, NULL, 0, &r);
    assert(r.status == TRP_SUCCESS && r.payload_length == 32);
    trp_put_u32(p, 42);
    trp_put_u32(p + 4, 7);
    trp_put_u16(p + 8, 2);
    trp_put_u16(p + 10, 1);
    trp_put_u32(p + 12, 9001);
    request(&svc, TRP_BOOK_ONCE, p, 16, &r);
    assert(r.status == TRP_SUCCESS && s.concerts[0].available == 0);
    uint64_t once_id = trp_get_u64(r.payload);
    request(&svc, TRP_BOOK_ONCE, p, 16, &r);
    assert(r.status == TRP_SUCCESS && trp_get_u64(r.payload) == once_id && s.bookings_ok == 3);
    trp_put_u16(p + 8, 1);
    request(&svc, TRP_BOOK_ONCE, p, 16, &r);
    assert(r.status == TRP_INVALID_REQUEST);
    uint8_t cancel[12];
    trp_put_u32(cancel, 42);
    trp_put_u64(cancel + 4, once_id);
    request(&svc, TRP_CANCEL_BOOKING, cancel, 12, &r);
    assert(r.status == TRP_SUCCESS);
    trp_put_u16(p + 8, 2);
    request(&svc, TRP_BOOK_ONCE, p, 16, &r);
    assert(r.status == TRP_ALREADY_CANCELLED && s.concerts[0].available == 2);
    char msg[128]; assert(tr_verify_invariants(&s,msg,sizeof(msg))==0); pthread_mutex_destroy(&s.mutex);
    puts("test_booking: PASS (zone inventory/pricing, atomic allocation, ownership, cancellation, retry keys, monitor)"); return 0;
}
