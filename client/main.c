#define _POSIX_C_SOURCE 200809L
#include "ticket_common.h"
#include "ticket_protocol.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CLIENT_MAX_QTY 10
#define CLIENT_INTERACTIVE_TIMEOUT_SECONDS 120

typedef struct { pthread_mutex_t mutex; pthread_cond_t cond; unsigned ready, total; int go; } start_gate;
typedef struct { uint64_t latency_ns,booking_id,total_price; uint16_t status,zone_id,ticket_count; uint32_t seats[CLIENT_MAX_QTY]; int ok; } sample;
typedef struct {
    unsigned tid, requests; const char *host,*port,*scenario; uint32_t concert; uint16_t quantity,zone;
    start_gate *gate; sample *samples; atomic_uint *completed; atomic_uint *connects;
} worker_arg;
static const char *status_name(uint16_t s) {
    static const char *names[]={"SUCCESS","INVALID_REQUEST","INVALID_CONCERT","SOLD_OUT","INSUFFICIENT_TICKETS","BOOKING_NOT_FOUND","PERMISSION_DENIED","ALREADY_CANCELLED","CRC_MISMATCH","UNSUPPORTED_OPCODE","SERVER_BUSY","INTERNAL_ERROR","REQUEST_TIMEOUT","INVALID_PROTOCOL_VERSION","CAPACITY_EXCEEDED"};
    return s<sizeof(names)/sizeof(names[0])?names[s]:"UNKNOWN";
}
static int exchange(int fd,uint16_t opcode,const uint8_t *payload,uint32_t length,trp_packet *reply) {
    static atomic_uint reqid=1; trp_packet q={0}; q.opcode=opcode; q.request_id=atomic_fetch_add(&reqid,1); q.payload_length=length; if(length) memcpy(q.payload,payload,length);
    if(trp_send_packet(fd,&q)<0||trp_recv_packet(fd,reply)<0) return -1;
    if(reply->request_id!=q.request_id||!(reply->flags&TRP_FLAG_RESPONSE)) { errno=EPROTO; return -1; }
    return 0;
}
static void *stress_worker(void *opaque) {
    worker_arg *a=opaque; int fd=tr_connect_tcp(a->host,a->port,30); if(fd>=0) atomic_fetch_add(a->connects,1);
    pthread_mutex_lock(&a->gate->mutex); a->gate->ready++; pthread_cond_broadcast(&a->gate->cond); while(!a->gate->go) pthread_cond_wait(&a->gate->cond,&a->gate->mutex); pthread_mutex_unlock(&a->gate->mutex);
    for(unsigned i=0;i<a->requests;i++) {
        sample *s=&a->samples[(size_t)a->tid*a->requests+i]; if(!strcmp(a->scenario,"booking")) s->zone_id=a->zone; if(fd<0) { s->status=TRP_INTERNAL_ERROR; atomic_fetch_add(a->completed,1); continue; }
        uint8_t p[12]; uint16_t op;
        if(!strcmp(a->scenario,"booking")) { trp_put_u32(p,100000+a->tid); trp_put_u32(p+4,a->concert); trp_put_u16(p+8,a->quantity); trp_put_u16(p+10,a->zone); op=TRP_BOOK_TICKET; }
        else { trp_put_u32(p,a->concert); op=TRP_QUERY_CONCERT; }
        uint64_t start=tr_now_ns(); trp_packet r; int rc=exchange(fd,op,p,op==TRP_BOOK_TICKET?12:4,&r); s->latency_ns=tr_now_ns()-start;
        if(rc==0) { s->status=r.status; s->ok=(r.status==TRP_SUCCESS); if(s->ok&&op==TRP_BOOK_TICKET) { s->booking_id=trp_get_u64(r.payload); s->total_price=trp_get_u64(r.payload+20); s->ticket_count=a->quantity; for(uint16_t k=0;k<a->quantity;k++) s->seats[k]=trp_get_u32(r.payload+36+4*k); } }
        else {
            s->status=TRP_INTERNAL_ERROR; fprintf(stderr,"request failed thread=%u request=%u: %s\n",a->tid,i,strerror(errno));
            close(fd); fd=tr_connect_tcp(a->host,a->port,30);
        }
        atomic_fetch_add(a->completed,1);
    }
    if(fd>=0) { trp_packet r; exchange(fd,TRP_DISCONNECT,NULL,0,&r); close(fd); } return NULL;
}
static int cmp_u64(const void *a,const void *b) { uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b; return (x>y)-(x<y); }
static void usage(const char *p) {
    fprintf(stderr,"Usage: %s --host HOST --port PORT --interactive\n       %s --host HOST --port PORT --stress --threads N --requests N --concert ID --quantity N [--zone 1..4] --scenario booking|query [--csv FILE]\n",p,p);
}
static int call_and_print(int fd,uint16_t op,uint8_t *p,uint32_t n) {
    trp_packet r; if(exchange(fd,op,p,n,&r)<0) { perror("request"); return -1; }
    if(r.status!=TRP_SUCCESS) { printf("%s (%u)\n",status_name(r.status),r.status); return 0; }
    if(op==TRP_LIST_CONCERTS) { size_t at=2; unsigned count=trp_get_u16(r.payload); for(unsigned i=0;i<count;i++) { uint32_t id=trp_get_u32(r.payload+at); at+=4; uint16_t len=trp_get_u16(r.payload+at); at+=2; printf("%u %-24.*s ",id,(int)len,(char*)r.payload+at); at+=len; printf("total=%u available=%u price=%" PRIu64 "\n",trp_get_u32(r.payload+at),trp_get_u32(r.payload+at+4),trp_get_u64(r.payload+at+8)); at+=16; } }
    else if(op==TRP_QUERY_ZONES) { size_t at=6; unsigned count=trp_get_u16(r.payload+4); printf("Concert %u zone inventory:\n",trp_get_u32(r.payload)); for(unsigned i=0;i<count;i++) { uint16_t id=trp_get_u16(r.payload+at); at+=2; uint32_t cap=trp_get_u32(r.payload+at); at+=4; uint32_t available=trp_get_u32(r.payload+at); at+=4; uint64_t price=trp_get_u64(r.payload+at); at+=8; uint16_t len=trp_get_u16(r.payload+at); at+=2; printf("%u %-10.*s capacity=%u available=%u price=%" PRIu64 "\n",id,(int)len,(char*)r.payload+at,cap,available,price); at+=len; } }
    else if(op==TRP_QUERY_CONCERT) printf("Concert %u total=%u available=%u sold=%u price=%" PRIu64 "\n",trp_get_u32(r.payload),trp_get_u32(r.payload+4),trp_get_u32(r.payload+8),trp_get_u32(r.payload+12),trp_get_u64(r.payload+16));
    else if(op==TRP_BOOK_TICKET) { uint16_t zone=trp_get_u16(r.payload+16),q=trp_get_u16(r.payload+18); printf("Booked id=%" PRIu64 " user=%u concert=%u zone=%u qty=%u total=%" PRIu64 " remaining=%u zone_available=%u seats=",trp_get_u64(r.payload),trp_get_u32(r.payload+8),trp_get_u32(r.payload+12),zone,q,trp_get_u64(r.payload+20),trp_get_u32(r.payload+28),trp_get_u32(r.payload+32)); for(uint16_t i=0;i<q;i++) printf("%s%u",i?",":"",trp_get_u32(r.payload+36+4*i)); putchar('\n'); }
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
    int fd=tr_connect_tcp(host,port,CLIENT_INTERACTIVE_TIMEOUT_SECONDS); if(fd<0) { perror("connect"); return 1; } char line[256]; puts("已連線 TicketRush。輸入 menu 開啟操作選單，或直接輸入指令：list | query ID | book USER ID QTY | my USER | cancel USER BOOKING | seats ID | zones ID | book USER ID QTY [ZONE] | status | quit");
    while(fputs("ticketrush> ",stdout),fflush(stdout),fgets(line,sizeof(line),stdin)) {
        uint8_t p[16]={0}; unsigned u,c,q; unsigned long long b; char cmd[32]={0}; if(sscanf(line,"%31s",cmd)!=1) continue;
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
        else if(!strcmp(cmd,"book")) { unsigned z=TRP_ZONE_VIP; int fields=sscanf(line,"%*s %u %u %u %u",&u,&c,&q,&z); if(fields<3) { puts("用法：book USER ID QTY [ZONE]"); continue; } if(q>CLIENT_MAX_QTY||z<1||z>TR_ZONE_COUNT) { puts("數量或分區無效"); continue; } trp_put_u32(p,u); trp_put_u32(p+4,c); trp_put_u16(p+8,(uint16_t)q); trp_put_u16(p+10,(uint16_t)z); call_and_print(fd,TRP_BOOK_TICKET,p,12); }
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
    const char *host="127.0.0.1",*port="8080",*scenario="booking",*csv=NULL; unsigned threads=100,requests=1,concert=2,quantity=1,zone=0; int mode=0;
    for(int i=1;i<argc;i++) {
        if(!strcmp(argv[i],"--host")&&i+1<argc) host=argv[++i]; else if(!strcmp(argv[i],"--port")&&i+1<argc) port=argv[++i];
        else if(!strcmp(argv[i],"--interactive")) mode=1; else if(!strcmp(argv[i],"--stress")) mode=2;
        else if(!strcmp(argv[i],"--threads")&&i+1<argc) threads=(unsigned)strtoul(argv[++i],NULL,10); else if(!strcmp(argv[i],"--requests")&&i+1<argc) requests=(unsigned)strtoul(argv[++i],NULL,10);
        else if(!strcmp(argv[i],"--concert")&&i+1<argc) concert=(unsigned)strtoul(argv[++i],NULL,10); else if(!strcmp(argv[i],"--quantity")&&i+1<argc) quantity=(unsigned)strtoul(argv[++i],NULL,10); else if(!strcmp(argv[i],"--zone")&&i+1<argc) zone=(unsigned)strtoul(argv[++i],NULL,10);
        else if(!strcmp(argv[i],"--scenario")&&i+1<argc) scenario=argv[++i]; else if(!strcmp(argv[i],"--csv")&&i+1<argc) csv=argv[++i]; else { usage(argv[0]); return 2; }
    }
    if(mode==1) return interactive(host,port);
    if(mode!=2||!threads||threads>2048||!requests||requests>100000||!quantity||quantity>CLIENT_MAX_QTY||zone>TR_ZONE_COUNT||(!strcmp(scenario,"booking")&&concert>3)|| (strcmp(scenario,"booking")&&strcmp(scenario,"query"))) { usage(argv[0]); return 2; }
    size_t total=(size_t)threads*requests; if(total>1000000) { fprintf(stderr,"sample limit exceeded\n"); return 2; }
    sample *samples=calloc(total,sizeof(*samples)); pthread_t *ids=calloc(threads,sizeof(*ids)); worker_arg *args=calloc(threads,sizeof(*args)); if(!samples||!ids||!args) { perror("calloc"); return 1; }
    start_gate gate={.mutex=PTHREAD_MUTEX_INITIALIZER,.cond=PTHREAD_COND_INITIALIZER,.total=threads}; atomic_uint completed=0,connects=0; unsigned created=0;
    uint64_t begin=tr_now_ns();
    for(unsigned i=0;i<threads;i++) { args[i]=(worker_arg){.tid=i,.requests=requests,.host=host,.port=port,.scenario=scenario,.concert=concert,.quantity=(uint16_t)quantity,.zone=(uint16_t)(zone?zone:(i%TR_ZONE_COUNT)+1),.gate=&gate,.samples=samples,.completed=&completed,.connects=&connects}; if(pthread_create(&ids[i],NULL,stress_worker,&args[i])!=0) break; created++; }
    pthread_mutex_lock(&gate.mutex); while(gate.ready<created) pthread_cond_wait(&gate.cond,&gate.mutex); gate.go=1; pthread_cond_broadcast(&gate.cond); pthread_mutex_unlock(&gate.mutex);
    for(unsigned i=0;i<created;i++) pthread_join(ids[i],NULL);
    uint64_t elapsed=tr_now_ns()-begin; size_t done=(size_t)created*requests; uint64_t *lat=calloc(done?done:1,sizeof(*lat)); unsigned success=0,sold=0,other=0; FILE *out=csv?fopen(csv,"w"):NULL;
    if(out) fputs("thread,request,concert_id,zone_id,status,latency_us,success,booking_id,ticket_count,seat_ids,total_price\n",out);
    for(size_t i=0;i<done;i++) { if(samples[i].status==TRP_SUCCESS) success++; else if(samples[i].status==TRP_SOLD_OUT||samples[i].status==TRP_INSUFFICIENT_TICKETS) sold++; else other++; lat[i]=samples[i].latency_ns; if(out) { fprintf(out,"%zu,%zu,%u,%u,%s,%.3f,%d,%" PRIu64 ",%u,\"",i/requests,i%requests,concert,samples[i].zone_id,status_name(samples[i].status),samples[i].latency_ns/1000.0,samples[i].ok,samples[i].booking_id,samples[i].ticket_count); for(uint16_t k=0;k<samples[i].ticket_count;k++) fprintf(out,"%s%u",k?";":"",samples[i].seats[k]); fprintf(out,"\",%" PRIu64 "\n",samples[i].total_price); } }
    if(out) fclose(out);
    qsort(lat,done,sizeof(*lat),cmp_u64); uint64_t sum=0; for(size_t i=0;i<done;i++) sum+=lat[i]; double seconds=elapsed/1e9;
    printf("stress scenario=%s threads=%u requests/thread=%u connections=%u completed=%u\n",scenario,created,requests,atomic_load(&connects),atomic_load(&completed));
    printf("success=%u sold_out=%u other=%u elapsed=%.3fs throughput=%.2f req/s avg=%.2fms p50=%.2fms p95=%.2fms p99=%.2fms\n",success,sold,other,seconds,seconds?done/seconds:0,done?(sum/done)/1e6:0,done?lat[(done-1)*50/100]/1e6:0,done?lat[(done-1)*95/100]/1e6:0,done?lat[(done-1)*99/100]/1e6:0);
    free(lat); free(samples); free(ids); free(args); return other?1:0;
}
