#define _POSIX_C_SOURCE 200809L
#include "ticket_common.h"
#include "ticket_protocol.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define CLIENT_MAX_QTY 10
#define CLIENT_INTERACTIVE_TIMEOUT_SECONDS 120

enum arrival_mode { ARRIVAL_FLASH=0, ARRIVAL_RAMP=1, ARRIVAL_BATCHES=2 };
typedef struct { pthread_mutex_t mutex; pthread_cond_t cond; unsigned ready, total, batches, mode; uint64_t release_ns,duration_ns; int go; } start_gate;
typedef struct { uint64_t latency_ns,elapsed_ns,booking_id,total_price,connect_ns,send_ns; uint32_t worker_pid; uint16_t status,zone_id,ticket_count,attempts; uint32_t seats[CLIENT_MAX_QTY]; int ok; } sample;
typedef struct {
    unsigned tid, requests; const char *host,*port,*scenario; uint32_t concert; uint16_t quantity,zone;
    int export_csv, fallback;
    start_gate *gate; sample *samples; atomic_uint *completed; atomic_uint *connects;
} worker_arg;
static const char *status_name(uint16_t s) {
    static const char *names[]={"SUCCESS","INVALID_REQUEST","INVALID_CONCERT","SOLD_OUT","INSUFFICIENT_TICKETS","BOOKING_NOT_FOUND","PERMISSION_DENIED","ALREADY_CANCELLED","CRC_MISMATCH","UNSUPPORTED_OPCODE","SERVER_BUSY","INTERNAL_ERROR","REQUEST_TIMEOUT","INVALID_PROTOCOL_VERSION","CAPACITY_EXCEEDED"};
    return s<sizeof(names)/sizeof(names[0])?names[s]:"UNKNOWN";
}
static int exchange(int fd,uint16_t opcode,const uint8_t *payload,uint32_t length,trp_packet *reply) {
    static atomic_uint reqid=1; trp_packet q={0}; q.opcode=opcode; q.request_id=atomic_fetch_add(&reqid,1); q.payload_length=length; if(length) memcpy(q.payload,payload,length);
    if(trp_send_packet(fd,&q)<0||trp_recv_packet(fd,reply)<0) return -1;
    if(reply->request_id!=q.request_id || reply->opcode!=opcode || !(reply->flags&TRP_FLAG_RESPONSE)) { errno=EPROTO; return -1; }
    return 0;
}
static void wait_until_ns(uint64_t deadline) {
    for(;;) { uint64_t now=tr_now_ns(); if(now>=deadline) return; uint64_t left=deadline-now; struct timespec pause={.tv_sec=(time_t)(left/UINT64_C(1000000000)),.tv_nsec=(long)(left%UINT64_C(1000000000))}; if(nanosleep(&pause,NULL)==0||errno!=EINTR) return; }
}
static uint64_t arrival_deadline(const start_gate *gate,unsigned tid) {
    uint64_t offset=0;
    if(gate->mode==ARRIVAL_RAMP&&gate->total>1) offset=gate->duration_ns*tid/(gate->total-1);
    else if(gate->mode==ARRIVAL_BATCHES&&gate->batches>1) { unsigned batch=(unsigned)((uint64_t)tid*gate->batches/gate->total); offset=gate->duration_ns*batch/(gate->batches-1); }
    return gate->release_ns+offset;
}
static int monitor(const char *host, const char *port, int once) {
    uint64_t previous_ops = 0, previous_ms = 0;
    do {
        /* A short connection per snapshot leaves a single-worker server available. */
        int fd = tr_connect_tcp(host, port, 5);
        if (fd < 0) { perror("monitor connect"); return 1; }
        trp_packet reply;
        int rc = exchange(fd, TRP_MONITOR, NULL, 0, &reply);
        close(fd);
        if (rc < 0 || reply.status != TRP_SUCCESS || reply.payload_length < TR_MONITOR_HEADER) {
            fprintf(stderr, "Monitor unavailable. Check server version and connection.\n");
            return 1;
        }
        const uint8_t *data = reply.payload;
        uint32_t count = trp_get_u32(data + 48);
        if (!count || count > TR_MAX_WORKERS ||
            reply.payload_length != TR_MONITOR_HEADER + count * TR_MONITOR_WORKER) return 1;
        uint64_t ms = trp_get_u64(data), operations = 0;
        unsigned live = 0, busy = 0, connections = 0;
        for (unsigned i = 0; i < count; i++) {
            const uint8_t *row = data + TR_MONITOR_HEADER + i * TR_MONITOR_WORKER;
            live += trp_get_u32(row) != 0;
            uint32_t active = trp_get_u32(row + 4);
            connections += active;
            busy += active != 0;
            operations += trp_get_u64(row + 8);
        }
        if (!once && isatty(STDOUT_FILENO)) fputs("\033[H\033[2J", stdout);
        printf("uptime=%.3fs workers=%u/%u busy=%u idle=%u connections=%u restarts=%" PRIu64
               " inventory=%s\n", ms / 1000.0, live, count, busy, live - busy, connections,
               trp_get_u64(data + 8), trp_get_u32(data + 52) ? "PASS" : "FAIL");
        printf("requests=%" PRIu64 " bookings=%" PRIu64 " cancellations=%" PRIu64
               " sold_out=%" PRIu64 " operations=%" PRIu64,
               trp_get_u64(data + 16), trp_get_u64(data + 24),
               trp_get_u64(data + 32), trp_get_u64(data + 40), operations);
        if (ms > previous_ms && operations >= previous_ops)
            printf(" throughput=%.2f ops/s", (operations - previous_ops) * 1000.0 / (ms - previous_ms));
        putchar('\n');
        for (unsigned i = 0; i < count; i++) {
            const uint8_t *row = data + TR_MONITOR_HEADER + i * TR_MONITOR_WORKER;
            uint32_t pid = trp_get_u32(row);
            printf("slot=%u pid=%u %-8s connections=%u operations=%" PRIu64 "\n", i, pid,
                   !pid ? "starting" : trp_get_u32(row + 4) ? "busy" : "idle",
                   trp_get_u32(row + 4), trp_get_u64(row + 8));
        }
        fflush(stdout);
        if (!trp_get_u32(data + 52)) return 1;
        previous_ops = operations;
        previous_ms = ms;
        if (!once) sleep(1);
    } while (!once);
    return 0;
}

static int connect_worker(worker_arg *a, uint64_t *duration) {
    uint64_t begin = tr_now_ns();
    int fd = tr_connect_tcp(a->host, a->port, 30);
    *duration = tr_now_ns() - begin;
    return fd;
}

static void *stress_worker(void *opaque) {
    worker_arg *a = opaque;
    start_gate *gate = a->gate;
    uint64_t connect_ns = 0;
    int fd = -1;
    if (gate->mode == ARRIVAL_FLASH) fd = connect_worker(a, &connect_ns);
    pthread_mutex_lock(&gate->mutex);
    gate->ready++;
    pthread_cond_broadcast(&gate->cond);
    while (!gate->go) pthread_cond_wait(&gate->cond, &gate->mutex);
    pthread_mutex_unlock(&gate->mutex);
    if (gate->mode != ARRIVAL_FLASH) {
        wait_until_ns(arrival_deadline(gate, a->tid));
        fd = connect_worker(a, &connect_ns);
    }
    if (fd >= 0) atomic_fetch_add(a->connects, 1);
    sample *rows = a->samples + (size_t)a->tid * a->requests;
    unsigned session_start = 0;
    int booking = !strcmp(a->scenario, "booking");
    uint8_t payload[12];
    /* Only simulated buyers opting in accept every price. Try cheaper
       sections first, then go back up from the preferred price. */
    uint16_t choices[TR_ZONE_COUNT] = {a->zone};
    unsigned choice_count = 1;
    if (booking) {
        if (a->fallback) {
            for (unsigned z = a->zone + 1; z <= TR_ZONE_COUNT; ++z) choices[choice_count++] = z;
            for (unsigned z = a->zone; z > 1; --z) choices[choice_count++] = z - 1;
        }
        trp_put_u32(payload, 100000 + a->tid);
        trp_put_u32(payload + 4, a->concert);
        trp_put_u16(payload + 8, a->quantity);
    } else {
        trp_put_u32(payload, a->concert);
    }
    for (unsigned i = 0; i < a->requests; i++) {
        sample *row = &rows[i];
        if (fd < 0 && i > 0) {
            session_start = i;
            fd = connect_worker(a, &connect_ns);
        }
        row->connect_ns = connect_ns;
        row->zone_id = a->zone;
        row->status = TRP_INTERNAL_ERROR;
        if (fd >= 0) {
            trp_packet reply;
            uint64_t start = tr_now_ns();
            row->send_ns = start - gate->release_ns;
            int rc = -1;
            for (unsigned j = 0; j < choice_count; ++j) {
                if (booking) trp_put_u16(payload + 10, choices[j]);
                row->attempts++;
                rc = exchange(fd, booking ? TRP_BOOK_TICKET : TRP_QUERY_CONCERT,
                              payload, booking ? 12 : 4, &reply);
                /* Only an explicit inventory rejection permits another order. */
                if (rc < 0 || (reply.status != TRP_SOLD_OUT &&
                               reply.status != TRP_INSUFFICIENT_TICKETS)) break;
            }
            uint64_t finish = tr_now_ns();
            row->latency_ns = finish - start;
            row->elapsed_ns = finish - gate->release_ns;
            if (rc == 0 && reply.status == TRP_SUCCESS &&
                reply.payload_length != (booking ? 36u + 4u * a->quantity : 24u)) rc = -1;
            if (rc == 0 && booking && reply.status == TRP_SUCCESS &&
                (trp_get_u16(reply.payload + 16) != choices[row->attempts - 1] ||
                 trp_get_u16(reply.payload + 18) != a->quantity)) rc = -1;
            if (rc < 0) {
                /* A lost response may already represent a committed booking. */
                close(fd);
                fd = -1;
            } else {
                row->status = reply.status;
                row->ok = reply.status == TRP_SUCCESS;
                if (row->ok && booking) {
                    row->zone_id = trp_get_u16(reply.payload + 16);
                    row->booking_id = trp_get_u64(reply.payload);
                    row->total_price = trp_get_u64(reply.payload + 20);
                    row->ticket_count = a->quantity;
                    for (uint16_t k = 0; k < a->quantity; k++)
                        row->seats[k] = trp_get_u32(reply.payload + 36 + 4 * k);
                }
            }
        } else {
            row->elapsed_ns = tr_now_ns() - gate->release_ns;
        }
        atomic_fetch_add(a->completed, 1);
    }
    if (fd >= 0) {
        trp_packet reply;
        if (a->export_csv) {
            /* Ask after the timed operations so HELLO doesn't warm up the first request. */
            uint8_t user[4];
            trp_put_u32(user, 100000 + a->tid);
            if (exchange(fd, TRP_HELLO, user, sizeof(user), &reply) == 0 &&
                reply.status == TRP_SUCCESS && reply.payload_length == 4) {
                for (unsigned i = session_start; i < a->requests; i++)
                    rows[i].worker_pid = trp_get_u32(reply.payload);
            }
        } else {
            exchange(fd, TRP_DISCONNECT, NULL, 0, &reply);
        }
        close(fd);
    }
    return NULL;
}
static int cmp_u64(const void *a,const void *b) { uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b; return (x>y)-(x<y); }
static const sample *sample_order_source;
static int cmp_sample_index(const void *a,const void *b) { size_t x=*(const size_t*)a,y=*(const size_t*)b; uint64_t tx=sample_order_source[x].elapsed_ns,ty=sample_order_source[y].elapsed_ns; if(tx!=ty) return (tx>ty)-(tx<ty); return (x>y)-(x<y); }
static const char *arrival_name(unsigned mode) { return mode==ARRIVAL_RAMP?"ramp":mode==ARRIVAL_BATCHES?"batches":"flash"; }
static void usage(const char *p) {
    fprintf(stderr,"Usage: %s --host HOST --port PORT --interactive | --monitor [--once]\n       %s --host HOST --port PORT --stress --threads N --requests N --concert ID --quantity N [--zone 1..4 | --zone-mix P1,P2,P3,P4] [--fallback] [--arrival flash|ramp|batches --duration SECONDS --batches N] --scenario booking|query [--csv FILE]\n",p,p);
}
static int parse_zone_mix(const char *text,unsigned mix[TR_ZONE_COUNT]) {
    unsigned total=0; int consumed=0;
    if(sscanf(text,"%u,%u,%u,%u%n",&mix[0],&mix[1],&mix[2],&mix[3],&consumed)!=4) return -1;
    const char *tail=text+consumed; while(isspace((unsigned char)*tail)) tail++; if(*tail) return -1;
    for(unsigned z=0;z<TR_ZONE_COUNT;z++) { if(mix[z]>100) return -1; total+=mix[z]; }
    return total==100?0:-1;
}
static void allocate_zone_users(unsigned threads,const unsigned mix[TR_ZONE_COUNT],unsigned counts[TR_ZONE_COUNT]) {
    unsigned remainder[TR_ZONE_COUNT],assigned[TR_ZONE_COUNT]={0},sum=0;
    for(unsigned z=0;z<TR_ZONE_COUNT;z++) { unsigned weighted=threads*mix[z]; counts[z]=weighted/100; remainder[z]=weighted%100; sum+=counts[z]; }
    while(sum<threads) { unsigned best=0; while(best<TR_ZONE_COUNT&&assigned[best]) best++; for(unsigned z=best+1;z<TR_ZONE_COUNT;z++) if(!assigned[z]&&remainder[z]>remainder[best]) best=z; counts[best]++; assigned[best]=1; sum++; }
}
static void spread_zone_assignments(unsigned threads,const unsigned counts[TR_ZONE_COUNT],unsigned assignment[2048]) {
    unsigned used[TR_ZONE_COUNT]={0};
    for(unsigned i=0;i<threads;i++) { unsigned best=TR_ZONE_COUNT; int64_t best_deficit=INT64_MIN; for(unsigned z=0;z<TR_ZONE_COUNT;z++) if(used[z]<counts[z]) { int64_t deficit=(int64_t)(i+1)*counts[z]-(int64_t)used[z]*threads; if(best==TR_ZONE_COUNT||deficit>best_deficit) { best=z; best_deficit=deficit; } } if(best<TR_ZONE_COUNT) { assignment[i]=best+1; used[best]++; } }
}
static int call_and_print(int fd,uint16_t op,uint8_t *p,uint32_t n) {
    trp_packet r; if(exchange(fd,op,p,n,&r)<0) { perror("request"); return -1; }
    if(r.status!=TRP_SUCCESS) { printf("%s (%u)\n",status_name(r.status),r.status); return 0; }
    if(op==TRP_LIST_CONCERTS) { size_t at=2; unsigned count=trp_get_u16(r.payload); for(unsigned i=0;i<count;i++) { uint32_t id=trp_get_u32(r.payload+at); at+=4; uint16_t len=trp_get_u16(r.payload+at); at+=2; printf("%u %-24.*s ",id,(int)len,(char*)r.payload+at); at+=len; printf("total=%u available=%u price=%" PRIu64 "\n",trp_get_u32(r.payload+at),trp_get_u32(r.payload+at+4),trp_get_u64(r.payload+at+8)); at+=16; } }
    else if(op==TRP_QUERY_ZONES) { size_t at=6; unsigned count=trp_get_u16(r.payload+4); printf("Concert %u zone inventory:\n",trp_get_u32(r.payload)); for(unsigned i=0;i<count;i++) { uint16_t id=trp_get_u16(r.payload+at); at+=2; uint32_t cap=trp_get_u32(r.payload+at); at+=4; uint32_t available=trp_get_u32(r.payload+at); at+=4; uint64_t price=trp_get_u64(r.payload+at); at+=8; uint16_t len=trp_get_u16(r.payload+at); at+=2; printf("%u %-10.*s capacity=%u available=%u price=%" PRIu64 "\n",id,(int)len,(char*)r.payload+at,cap,available,price); at+=len; } }
    else if(op==TRP_QUERY_CONCERT) printf("Concert %u total=%u available=%u sold=%u price=%" PRIu64 "\n",trp_get_u32(r.payload),trp_get_u32(r.payload+4),trp_get_u32(r.payload+8),trp_get_u32(r.payload+12),trp_get_u64(r.payload+16));
    else if(op==TRP_BOOK_TICKET || op==TRP_BOOK_ONCE) { uint16_t zone=trp_get_u16(r.payload+16),q=trp_get_u16(r.payload+18); printf("Booked id=%" PRIu64 " user=%u concert=%u zone=%u qty=%u total=%" PRIu64 " remaining=%u zone_available=%u seats=",trp_get_u64(r.payload),trp_get_u32(r.payload+8),trp_get_u32(r.payload+12),zone,q,trp_get_u64(r.payload+20),trp_get_u32(r.payload+28),trp_get_u32(r.payload+32)); for(uint16_t i=0;i<q;i++) printf("%s%u",i?",":"",trp_get_u32(r.payload+36+4*i)); putchar('\n'); }
    else if(op==TRP_QUERY_BOOKING) { unsigned count=trp_get_u16(r.payload); size_t at=2; for(unsigned i=0;i<count;i++) { uint64_t id=trp_get_u64(r.payload+at); at+=8; uint32_t cid=trp_get_u32(r.payload+at); at+=4; uint16_t zone=trp_get_u16(r.payload+at); at+=2; uint16_t qty=trp_get_u16(r.payload+at); at+=2; uint64_t total=trp_get_u64(r.payload+at); at+=8; int active=r.payload[at++]; printf("booking=%" PRIu64 " concert=%u zone=%u qty=%u total=%" PRIu64 " active=%d seats=",id,cid,zone,qty,total,active); for(uint16_t k=0;k<qty;k++) { printf("%s%u",k?",":"",trp_get_u32(r.payload+at)); at+=4; } putchar('\n'); } if(!count) puts("No booking records"); }
    else if(op==TRP_QUERY_SEATS) { unsigned cap=trp_get_u32(r.payload); printf("Seats for concert: "); for(unsigned i=0;i<cap;i++) printf("%s%u:%c",i?" ":"",i+1,r.payload[4+i]?'X':'O'); putchar('\n'); }
    else if(op==TRP_CANCEL_BOOKING) printf("Cancelled concert=%u zone=%u qty=%u remaining=%u zone_available=%u\n",trp_get_u32(r.payload),trp_get_u16(r.payload+4),trp_get_u16(r.payload+6),trp_get_u32(r.payload+8),trp_get_u32(r.payload+12));
    else if(op==TRP_SERVER_STATUS) printf("requests=%" PRIu64 " bookings=%" PRIu64 " cancellations=%" PRIu64 " errors=%" PRIu64 "\n",trp_get_u64(r.payload),trp_get_u64(r.payload+8),trp_get_u64(r.payload+16),trp_get_u64(r.payload+24));
    else puts("OK");
    return 0;
}
static int read_number(const char *prompt,uint64_t max,uint64_t *value) {
    char line[80],*start,*end; unsigned long long parsed;
    fputs(prompt,stdout); fflush(stdout);
    if(!fgets(line,sizeof(line),stdin)) return -1;
    start=line; while(isspace((unsigned char)*start)) start++;
    if(*start=='-') { puts("請輸入有效的正整數。"); return 0; }
    errno=0; parsed=strtoull(start,&end,10);
    while(isspace((unsigned char)*end)) end++;
    if(errno||end==start||*end||parsed==0||parsed>max) { puts("請輸入有效的正整數。"); return 0; }
    *value=(uint64_t)parsed; return 1;
}
static int read_number_retry(const char *prompt,uint64_t max,uint64_t *value) {
    int rc; do { rc=read_number(prompt,max,value); } while(rc==0); return rc;
}
static int session_ready(int *fd,const char *host,const char *port) {
    trp_packet heartbeat;
    if(exchange(*fd,TRP_HEARTBEAT,NULL,0,&heartbeat)==0) return 0;
    close(*fd); *fd=tr_connect_tcp(host,port,CLIENT_INTERACTIVE_TIMEOUT_SECONDS);
    if(*fd<0) { perror("reconnect"); return -1; }
    puts("連線閒置逾時，已重新連線。"); return 0;
}
static void guided_booking(int *fd,const char *host,const char *port) {
    uint8_t p[16]={0}; uint64_t user,concert,quantity,zone_id; trp_packet reply; char confirm[16];
    uint32_t available[TR_ZONE_COUNT]={0}; uint64_t prices[TR_ZONE_COUNT]={0};
    if(session_ready(fd,host,port)<0||call_and_print(*fd,TRP_LIST_CONCERTS,p,0)<0) return;
    if(read_number_retry("使用者編號：",UINT32_MAX,&user)!=1||read_number_retry("演唱會編號：",UINT32_MAX,&concert)!=1) return;
    trp_put_u32(p,(uint32_t)concert);
    if(session_ready(fd,host,port)<0||exchange(*fd,TRP_QUERY_ZONES,p,4,&reply)<0) { perror("即時查詢分區"); return; }
    if(reply.status!=TRP_SUCCESS) { printf("%s (%u)\n",status_name(reply.status),reply.status); return; }
    uint16_t zones=trp_get_u16(reply.payload+4); size_t at=6;
    puts("分區庫存與票價：");
    for(uint16_t i=0;i<zones&&i<TR_ZONE_COUNT;i++) {
        uint16_t id=trp_get_u16(reply.payload+at); at+=2; uint32_t capacity=trp_get_u32(reply.payload+at); at+=4;
        if(!id||id>TR_ZONE_COUNT) { puts("Server 回傳無效分區"); return; } available[id-1]=trp_get_u32(reply.payload+at); at+=4; prices[id-1]=trp_get_u64(reply.payload+at); at+=8;
        uint16_t len=trp_get_u16(reply.payload+at); at+=2;
        printf("%u. %.*s｜剩餘 %u / %u｜NT$ %" PRIu64 "\n",id,(int)len,(char*)reply.payload+at,available[id-1],capacity,prices[id-1]); at+=len;
    }
    if(read_number_retry("選擇分區編號：",zones,&zone_id)!=1||read_number_retry("購買張數（最多 10 張）：",CLIENT_MAX_QTY,&quantity)!=1) return;
    if(quantity>available[zone_id-1]) { printf("該分區庫存不足，目前剩餘 %u 張。\n",available[zone_id-1]); return; }
    if(prices[zone_id-1]&&quantity>UINT64_MAX/prices[zone_id-1]) { puts("訂單金額超出可處理範圍。"); return; }
    printf("訂單總額：NT$ %" PRIu64 "（%" PRIu64 " 張 × NT$ %" PRIu64 "）\n",prices[zone_id-1]*quantity,quantity,prices[zone_id-1]);
    fputs("確認訂票？[y/N]：",stdout); fflush(stdout);
    if(!fgets(confirm,sizeof(confirm),stdin)||(confirm[0]!='y'&&confirm[0]!='Y')) { puts("已取消訂票。"); return; }
    trp_put_u32(p,(uint32_t)user); trp_put_u32(p+4,(uint32_t)concert); trp_put_u16(p+8,(uint16_t)quantity); trp_put_u16(p+10,(uint16_t)zone_id);
    if(session_ready(fd,host,port)==0) call_and_print(*fd,TRP_BOOK_TICKET,p,12);
}
static int guided_menu(int *fd,const char *host,const char *port) {
    char line[32]; uint64_t user,concert,booking; uint8_t p[16];
    for(;;) {
        puts("\nTicketRush 即時售票選單");
        puts("1. 演唱會列表  2. 查詢場次  3. 訂票  4. 我的訂單");
        puts("5. 取消訂單    6. 座位狀態  7. 伺服器狀態  8. 分區票價庫存  0. 返回指令模式");
        fputs("請選擇：",stdout); fflush(stdout);
        if(!fgets(line,sizeof(line),stdin)) return 1;
        char word[32]={0}; if(sscanf(line,"%31s",word)!=1) { puts("選項無效，請輸入 0 到 8。"); continue; }
        if(!strcmp(word,"quit")||!strcmp(word,"exit")) return 1;
        if(!strcmp(word,"back")) return 0;
        char *end=NULL; errno=0; unsigned long parsed=strtoul(word,&end,10);
        if(errno||end==word||*end||parsed>8) { puts("選項無效，請輸入 0 到 8。"); continue; }
        unsigned choice=(unsigned)parsed;
        if(choice==0) return 0;
        memset(p,0,sizeof(p));
        if(choice==1) { if(session_ready(fd,host,port)==0) call_and_print(*fd,TRP_LIST_CONCERTS,p,0); }
        else if(choice==2||choice==6||choice==8) {
            if(read_number_retry("演唱會編號：",UINT32_MAX,&concert)!=1) return 1;
            trp_put_u32(p,(uint32_t)concert);
            if(session_ready(fd,host,port)==0) call_and_print(*fd,choice==2?TRP_QUERY_CONCERT:choice==6?TRP_QUERY_SEATS:TRP_QUERY_ZONES,p,4);
        } else if(choice==3) {
            guided_booking(fd,host,port);
        } else if(choice==4) {
            if(read_number_retry("使用者編號：",UINT32_MAX,&user)!=1) return 1;
            trp_put_u32(p,(uint32_t)user); if(session_ready(fd,host,port)==0) call_and_print(*fd,TRP_QUERY_BOOKING,p,4);
        } else if(choice==5) {
            if(read_number_retry("使用者編號：",UINT32_MAX,&user)!=1||read_number_retry("訂單編號：",UINT64_MAX,&booking)!=1) return 1;
            trp_put_u32(p,(uint32_t)user); trp_put_u64(p+4,booking); if(session_ready(fd,host,port)==0) call_and_print(*fd,TRP_CANCEL_BOOKING,p,12);
        } else if(choice==7) { if(session_ready(fd,host,port)==0) call_and_print(*fd,TRP_SERVER_STATUS,p,0); }
        else puts("選項無效，請重新選擇。");
    }
}
static int interactive(const char *host,const char *port) {
    int fd=tr_connect_tcp(host,port,CLIENT_INTERACTIVE_TIMEOUT_SECONDS); if(fd<0) { perror("connect"); return 1; } char line[256]; puts("已連線 TicketRush。輸入 menu 開啟操作選單，或直接輸入指令：list | query ID | book_once USER ID QTY ZONE KEY | my USER | cancel USER BOOKING | seats ID | zones ID | book USER ID QTY [ZONE] | status | quit");
    while(fputs("ticketrush> ",stdout),fflush(stdout),fgets(line,sizeof(line),stdin)) {
        uint8_t p[16]={0}; unsigned u,c; unsigned long long b; char cmd[32]={0}; if(sscanf(line,"%31s",cmd)!=1) continue;
        if(!strcmp(cmd,"quit")||!strcmp(cmd,"exit")) break;
        if(!strcmp(cmd,"menu")) { if(guided_menu(&fd,host,port)) break; continue; }
        trp_packet heartbeat;
        if(exchange(fd,TRP_HEARTBEAT,NULL,0,&heartbeat)<0) {
            close(fd); fd=tr_connect_tcp(host,port,CLIENT_INTERACTIVE_TIMEOUT_SECONDS);
            if(fd<0) { perror("reconnect"); return 1; }
            puts("(Reconnected after idle timeout)");
        }
        if(!strcmp(cmd,"list")) call_and_print(fd,TRP_LIST_CONCERTS,p,0);
        else if(!strcmp(cmd,"query")&&sscanf(line,"%*s %u",&c)==1) { trp_put_u32(p,c); call_and_print(fd,TRP_QUERY_CONCERT,p,4); }
        else if (!strcmp(cmd, "book") || !strcmp(cmd, "book_once")) {
            int keyed = !strcmp(cmd, "book_once");
            uint64_t fields[5] = {0, 0, 0, TRP_ZONE_VIP, 0};
            char *next = line;
            while (isspace((unsigned char)*next)) next++;
            next += strlen(cmd);
            unsigned count = 0;
            while (count < 5) {
                while (isspace((unsigned char)*next)) next++;
                if (!isdigit((unsigned char)*next)) break;
                char *end;
                uint64_t number = strtoull(next, &end, 10);
                if (!number || number > UINT32_MAX || (*end && !isspace((unsigned char)*end))) break;
                fields[count++] = number;
                next = end;
            }
            while (isspace((unsigned char)*next)) next++;
            if (*next || (keyed ? count != 5 : count < 3 || count > 4) ||
                fields[2] > CLIENT_MAX_QTY || fields[3] > TR_ZONE_COUNT) {
                puts(keyed ? "用法：book_once USER ID QTY ZONE KEY" : "用法：book USER ID QTY [ZONE]");
                continue;
            }
            trp_put_u32(p, fields[0]);
            trp_put_u32(p + 4, fields[1]);
            trp_put_u16(p + 8, fields[2]);
            trp_put_u16(p + 10, fields[3]);
            if (keyed) trp_put_u32(p + 12, fields[4]);
            call_and_print(fd, keyed ? TRP_BOOK_ONCE : TRP_BOOK_TICKET, p, keyed ? 16 : 12);
        }
        else if(!strcmp(cmd,"my")&&sscanf(line,"%*s %u",&u)==1) { trp_put_u32(p,u); call_and_print(fd,TRP_QUERY_BOOKING,p,4); }
        else if(!strcmp(cmd,"cancel")&&sscanf(line,"%*s %u %llu",&u,&b)==2) { trp_put_u32(p,u); trp_put_u64(p+4,(uint64_t)b); call_and_print(fd,TRP_CANCEL_BOOKING,p,12); }
        else if(!strcmp(cmd,"seats")&&sscanf(line,"%*s %u",&c)==1) { trp_put_u32(p,c); call_and_print(fd,TRP_QUERY_SEATS,p,4); }
        else if(!strcmp(cmd,"zones")&&sscanf(line,"%*s %u",&c)==1) { trp_put_u32(p,c); call_and_print(fd,TRP_QUERY_ZONES,p,4); }
        else if(!strcmp(cmd,"status")) call_and_print(fd,TRP_SERVER_STATUS,p,0);
        else puts("Invalid command");
    }
    trp_packet r; exchange(fd,TRP_DISCONNECT,NULL,0,&r); close(fd); return 0;
}
int main(int argc,char **argv) {
    const char *host="127.0.0.1",*port="8080",*scenario="booking",*csv=NULL; unsigned threads=100,requests=1,concert=2,quantity=1,zone=0,zone_mix[TR_ZONE_COUNT]={25,25,25,25},arrival=ARRIVAL_FLASH,batches=10; uint64_t duration_ns=UINT64_C(10000000000); int fallback=0,once=0,mode=0,mix_set=0,batches_set=0,duration_set=0;
    for(int i=1;i<argc;i++) {
        if(!strcmp(argv[i],"--host")&&i+1<argc) host=argv[++i]; else if(!strcmp(argv[i],"--port")&&i+1<argc) port=argv[++i];
        else if(!strcmp(argv[i],"--monitor")) mode=3;
        else if(!strcmp(argv[i],"--once")) once=1;
        else if(!strcmp(argv[i],"--interactive")) mode=1; else if(!strcmp(argv[i],"--stress")) mode=2;
        else if(!strcmp(argv[i],"--threads")&&i+1<argc) threads=(unsigned)strtoul(argv[++i],NULL,10); else if(!strcmp(argv[i],"--requests")&&i+1<argc) requests=(unsigned)strtoul(argv[++i],NULL,10);
        else if(!strcmp(argv[i],"--concert")&&i+1<argc) concert=(unsigned)strtoul(argv[++i],NULL,10); else if(!strcmp(argv[i],"--quantity")&&i+1<argc) quantity=(unsigned)strtoul(argv[++i],NULL,10); else if(!strcmp(argv[i],"--zone")&&i+1<argc) zone=(unsigned)strtoul(argv[++i],NULL,10);
        else if(!strcmp(argv[i],"--fallback")) fallback=1;
        else if(!strcmp(argv[i],"--zone-mix")&&i+1<argc) { if(parse_zone_mix(argv[++i],zone_mix)<0) { fprintf(stderr,"--zone-mix needs four comma-separated percentages adding to 100 (example: 60,20,15,5)\n"); return 2; } mix_set=1; }
        else if(!strcmp(argv[i],"--arrival")&&i+1<argc) { const char *value=argv[++i]; if(!strcmp(value,"flash")) arrival=ARRIVAL_FLASH; else if(!strcmp(value,"ramp")) arrival=ARRIVAL_RAMP; else if(!strcmp(value,"batches")) arrival=ARRIVAL_BATCHES; else { fprintf(stderr,"--arrival must be flash, ramp, or batches\n"); return 2; } }
        else if(!strcmp(argv[i],"--duration")&&i+1<argc) { const char *value=argv[++i]; char *end=NULL; errno=0; double seconds=strtod(value,&end); if(errno||end==value||*end||!isfinite(seconds)||seconds<=0.0||seconds>3600.0) { fprintf(stderr,"--duration must be a number greater than 0 and at most 3600 seconds\n"); return 2; } duration_ns=(uint64_t)(seconds*1e9); if(!duration_ns) { fprintf(stderr,"--duration is below the clock resolution\n"); return 2; } duration_set=1; }
        else if(!strcmp(argv[i],"--batches")&&i+1<argc) { batches=(unsigned)strtoul(argv[++i],NULL,10); batches_set=1; }
        else if(!strcmp(argv[i],"--scenario")&&i+1<argc) scenario=argv[++i]; else if(!strcmp(argv[i],"--csv")&&i+1<argc) csv=argv[++i]; else { usage(argv[0]); return 2; }
    }
    if (fallback && (mode != 2 || strcmp(scenario, "booking"))) { usage(argv[0]); return 2; }
    if (mode == 3) return monitor(host, port, once);
    if (once) { usage(argv[0]); return 2; }
    if(mode==1) return interactive(host,port);
    if(mode!=2||!threads||threads>2048||!requests||requests>100000||!quantity||quantity>CLIENT_MAX_QTY||zone>TR_ZONE_COUNT||(zone&&mix_set)||(mix_set&&strcmp(scenario,"booking"))||(arrival==ARRIVAL_BATCHES&&batches_set&&(!batches||batches>threads))||(batches_set&&arrival!=ARRIVAL_BATCHES)||(duration_set&&arrival==ARRIVAL_FLASH)||(!strcmp(scenario,"booking")&&concert>3)|| (strcmp(scenario,"booking")&&strcmp(scenario,"query"))) { usage(argv[0]); return 2; }
    if(arrival==ARRIVAL_BATCHES&&!batches_set&&batches>threads) batches=threads;
    size_t total=(size_t)threads*requests; if(total>1000000) { fprintf(stderr,"sample limit exceeded\n"); return 2; }
    sample *samples=calloc(total,sizeof(*samples)); pthread_t *ids=calloc(threads,sizeof(*ids)); worker_arg *args=calloc(threads,sizeof(*args)); if(!samples||!ids||!args) { perror("calloc"); return 1; }
    unsigned zone_counts[TR_ZONE_COUNT]={0},zone_assignment[2048]={0};
    if(!strcmp(scenario,"booking")) {
        if(zone) zone_counts[zone-1]=threads;
        else {
            allocate_zone_users(threads,zone_mix,zone_counts); spread_zone_assignments(threads,zone_counts,zone_assignment);
        }
        if(zone) for(unsigned i=0;i<threads;i++) zone_assignment[i]=zone;
    }
    start_gate gate={.mutex=PTHREAD_MUTEX_INITIALIZER,.cond=PTHREAD_COND_INITIALIZER,.total=threads,.batches=batches,.mode=arrival,.duration_ns=duration_ns}; atomic_uint completed=0,connects=0; unsigned created=0;
    uint64_t begin=tr_now_ns();
    for(unsigned i=0;i<threads;i++) { uint16_t thread_zone=zone_assignment[i]; args[i]=(worker_arg){.tid=i,.fallback=fallback,.export_csv=csv!=NULL,.requests=requests,.host=host,.port=port,.scenario=scenario,.concert=concert,.quantity=(uint16_t)quantity,.zone=thread_zone,.gate=&gate,.samples=samples,.completed=&completed,.connects=&connects}; if(pthread_create(&ids[i],NULL,stress_worker,&args[i])!=0) break; created++; }
    pthread_mutex_lock(&gate.mutex); while(gate.ready<created) pthread_cond_wait(&gate.cond,&gate.mutex); gate.total=created; if(gate.batches>created) gate.batches=created; gate.release_ns=tr_now_ns(); gate.go=1; pthread_cond_broadcast(&gate.cond); pthread_mutex_unlock(&gate.mutex);
    for(unsigned i=0;i<created;i++) pthread_join(ids[i],NULL);
    uint64_t elapsed=tr_now_ns()-begin; size_t done=(size_t)created*requests; uint64_t *lat=calloc(done?done:1,sizeof(*lat)); size_t *order=calloc(done?done:1,sizeof(*order)); unsigned success=0,sold=0,other=0; FILE *out=csv?fopen(csv,"w"):NULL;
    if(!lat||!order) { perror("calloc samples order"); if(out) fclose(out); free(order); free(lat); free(samples); free(ids); free(args); return 1; }
    if(csv&&!out) perror("open CSV");
    if(out) fprintf(out,"thread,request,concert_id,zone_id,status,latency_us,elapsed_ms,run_elapsed_ms,arrival_mode,success,booking_id,ticket_count,seat_ids,total_price,scenario,connect_ms,send_ms,worker_pid%s\n", fallback ? ",preferred_zone_id,attempts" : "");
    for(size_t i=0;i<done;i++) { if(samples[i].status==TRP_SUCCESS) success++; else if(samples[i].status==TRP_SOLD_OUT||samples[i].status==TRP_INSUFFICIENT_TICKETS) sold++; else other++; lat[i]=samples[i].latency_ns; order[i]=i; }
    sample_order_source=samples; qsort(order,done,sizeof(*order),cmp_sample_index);
    if(out) for(size_t i=0;i<done;i++) { size_t idx=order[i]; sample *s=&samples[idx]; fprintf(out,"%zu,%zu,%u,%u,%s,%.3f,%.3f,%.3f,%s,%d,%" PRIu64 ",%u,\"",idx/requests,idx%requests,concert,s->zone_id,status_name(s->status),s->latency_ns/1000.0,s->elapsed_ns/1e6,elapsed/1e6,arrival_name(arrival),s->ok,s->booking_id,s->ticket_count); for(uint16_t k=0;k<s->ticket_count;k++) fprintf(out,"%s%u",k?";":"",s->seats[k]); fprintf(out,"\",%" PRIu64 ",%s,%.6f,%.6f,%u", s->total_price, scenario,
            s->connect_ns / 1e6, s->send_ns / 1e6, s->worker_pid);
        if (fallback) fprintf(out, ",%u,%u", zone_assignment[idx/requests], s->attempts);
        fputc('\n', out);
    }
    int csv_failed = csv && !out;
    if (out) {
        csv_failed = ferror(out);
        if (fclose(out) != 0) csv_failed = 1;
        if (csv_failed) perror("write CSV");
    }
    qsort(lat,done,sizeof(*lat),cmp_u64); uint64_t sum=0; for(size_t i=0;i<done;i++) sum+=lat[i]; double seconds=elapsed/1e9;
    printf("stress scenario=%s threads=%u requests/thread=%u connections=%u completed=%u arrival=%s",scenario,created,requests,atomic_load(&connects),atomic_load(&completed),arrival_name(arrival)); if(arrival!=ARRIVAL_FLASH) printf(" duration=%.3fs",duration_ns/1e9); putchar('\n');
    if(!strcmp(scenario,"booking")) { unsigned actual[TR_ZONE_COUNT]={0}; for(unsigned i=0;i<created;i++) actual[zone_assignment[i]-1]++; printf("zone_users VIP=%u Red=%u Yellow=%u Stand=%u%s\n",actual[0],actual[1],actual[2],actual[3],zone?(fallback?" (preferred zone)":" (fixed zone)"):""); }
    if (fallback) {
        unsigned attempts = 0, switched = 0;
        for (size_t i = 0; i < done; ++i) {
            attempts += samples[i].attempts;
            if (samples[i].ok && samples[i].attempts > 1) ++switched;
        }
        printf("fallback=on attempts=%u first_choice=%u switched=%u\n",
               attempts, success - switched, switched);
    }
    printf("success=%u sold_out=%u other=%u elapsed=%.3fs throughput=%.2f %s avg=%.2fms p50=%.2fms p95=%.2fms p99=%.2fms\n",success,sold,other,seconds,seconds?done/seconds:0,fallback?"outcomes/s":"req/s",done?(sum/done)/1e6:0,done?lat[(done-1)*50/100]/1e6:0,done?lat[(done-1)*95/100]/1e6:0,done?lat[(done-1)*99/100]/1e6:0);
    if (created != threads) fprintf(stderr, "Only %u of %u threads started\n", created, threads);
    free(order); free(lat); free(samples); free(ids); free(args);
    return other || csv_failed || created != threads || atomic_load(&connects) != threads ? 1 : 0;
}
