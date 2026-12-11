#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "ticket_common.h"
#include "ticket_ipc.h"
#include "ticket_protocol.h"
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t stopping=0;
#define TR_SERVER_IDLE_TIMEOUT_SECONDS 120
static void on_signal(int sig) { (void)sig; stopping=1; }
static int make_listener(const char *port) {
    struct addrinfo hints={0},*res=NULL; hints.ai_family=AF_UNSPEC; hints.ai_socktype=SOCK_STREAM; hints.ai_flags=AI_PASSIVE;
    if(getaddrinfo(NULL,port,&hints,&res)!=0) return -1;
    int fd=-1;
    for(struct addrinfo *it=res;it;it=it->ai_next) { fd=socket(it->ai_family,it->ai_socktype,it->ai_protocol); if(fd<0) continue; int one=1; setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one)); if(bind(fd,it->ai_addr,it->ai_addrlen)==0&&listen(fd,2048)==0) break; close(fd); fd=-1; }
    freeaddrinfo(res); return fd;
}
static void serve_connection(int fd,tr_shared_state *state) {
    tr_set_socket_timeouts(fd,TR_SERVER_IDLE_TIMEOUT_SECONDS); tr_service svc={.fd=fd,.state=state};
    for(;;) {
        trp_packet req,res; memset(&req,0,sizeof(req)); int rc=trp_recv_packet(fd,&req);
        if(rc<0) { if(rc==-2) { memset(&res,0,sizeof(res)); res.flags=TRP_FLAG_RESPONSE|TRP_FLAG_ERROR; res.opcode=TRP_ERROR; res.status=TRP_CRC_MISMATCH; trp_send_packet(fd,&res); } break; }
        if(req.flags!=0 || req.status!=0) { memset(&res,0,sizeof(res)); res.flags=TRP_FLAG_RESPONSE|TRP_FLAG_ERROR; res.opcode=req.opcode; res.request_id=req.request_id; res.status=TRP_INVALID_REQUEST; if(trp_send_packet(fd,&res)<0) break; continue; }
        tr_handle_request(&svc,&req,&res); if(trp_send_packet(fd,&res)<0) break; if(req.opcode==TRP_DISCONNECT) break;
    }
}
static void worker_loop(int listener,tr_shared_state *state) {
    struct sigaction sa={0}; sa.sa_handler=on_signal; sigemptyset(&sa.sa_mask); sigaction(SIGTERM,&sa,NULL); sigaction(SIGINT,&sa,NULL);
    tr_log("INFO","worker ready");
    while(!stopping) { int fd=accept(listener,NULL,NULL); if(fd<0) { if(errno==EINTR) continue; if(stopping) break; tr_log("ERROR","accept: %s",strerror(errno)); continue; } serve_connection(fd,state); close(fd); }
    close(listener); _exit(0);
}
static void usage(const char *p) { fprintf(stderr,"Usage: %s [--port PORT] [--workers N]\n",p); }
static void init_concert(tr_concert *concert,uint32_t id,const char *name,uint32_t capacity,const uint64_t prices[TR_ZONE_COUNT]) {
    static const char *zone_names[TR_ZONE_COUNT]={"特區","紅區","黃區","看台"};
    concert->id=id; concert->capacity=capacity; concert->available=capacity; concert->price=prices[TR_ZONE_COUNT-1];
    snprintf(concert->name,sizeof(concert->name),"%s",name);
    uint32_t caps[TR_ZONE_COUNT]={capacity*12/100,capacity*18/100,capacity*30/100,0};
    caps[3]=capacity-caps[0]-caps[1]-caps[2];
    uint32_t seat=0;
    for(uint16_t i=0;i<TR_ZONE_COUNT;i++) {
        concert->zones[i]=(tr_zone){.id=(uint16_t)(i+1),.capacity=caps[i],.available=caps[i],.price=prices[i]};
        snprintf(concert->zones[i].name,sizeof(concert->zones[i].name),"%s",zone_names[i]);
        for(uint32_t j=0;j<caps[i];j++) concert->seat_zone[seat++]=(uint16_t)(i+1);
    }
}
int main(int argc,char **argv) {
    const char *port="8080"; unsigned workers=8;
    for(int i=1;i<argc;i++) { if(!strcmp(argv[i],"--port")&&i+1<argc) port=argv[++i]; else if(!strcmp(argv[i],"--workers")&&i+1<argc) workers=(unsigned)strtoul(argv[++i],NULL,10); else { usage(argv[0]); return 2; } }
    if(!workers||workers>128) { fprintf(stderr,"workers must be 1..128\n"); return 2; }
    char shm_name[96]; snprintf(shm_name,sizeof(shm_name),"/ticketrush_%lu_%s",(unsigned long)getuid(),port);
    int shmfd=shm_open(shm_name,O_RDWR|O_CREAT|O_EXCL,0600); if(shmfd<0) { perror("shm_open (another server may use this port)"); return 1; }
    if(ftruncate(shmfd,sizeof(tr_shared_state))<0) { perror("ftruncate"); shm_unlink(shm_name); close(shmfd); return 1; }
    tr_shared_state *state=mmap(NULL,sizeof(*state),PROT_READ|PROT_WRITE,MAP_SHARED,shmfd,0); if(state==MAP_FAILED) { perror("mmap"); shm_unlink(shm_name); close(shmfd); return 1; }
    memset(state,0,sizeof(*state)); pthread_mutexattr_t attr; pthread_mutexattr_init(&attr); pthread_mutexattr_setpshared(&attr,PTHREAD_PROCESS_SHARED); pthread_mutexattr_setrobust(&attr,PTHREAD_MUTEX_ROBUST); pthread_mutex_init(&state->mutex,&attr); pthread_mutexattr_destroy(&attr);
    state->next_booking_id=((uint64_t)time(NULL)<<16)|((uint64_t)getpid()&0xffff); state->concert_count=3;
    const uint64_t blackpink[TR_ZONE_COUNT]={5800,4880,3880,2880};
    const uint64_t taylor[TR_ZONE_COUNT]={6800,5800,4800,3800};
    const uint64_t iu[TR_ZONE_COUNT]={4800,3880,2880,1880};
    init_concert(&state->concerts[0],1,"BLACKPINK Concert",100,blackpink);
    init_concert(&state->concerts[1],2,"Taylor Swift Concert",50,taylor);
    init_concert(&state->concerts[2],3,"IU World Tour",80,iu);
    int listener=make_listener(port); if(listener<0) { perror("listen socket"); munmap(state,sizeof(*state)); close(shmfd); shm_unlink(shm_name); return 1; }
    pid_t *pids=calloc(workers,sizeof(*pids)); if(!pids) { perror("calloc"); close(listener); shm_unlink(shm_name); return 1; }
    struct sigaction sa={0}; sa.sa_handler=on_signal; sigemptyset(&sa.sa_mask); sigaction(SIGTERM,&sa,NULL); sigaction(SIGINT,&sa,NULL); signal(SIGPIPE,SIG_IGN);
    unsigned started=0;
    for(;started<workers;started++) { pid_t pid=fork(); if(pid<0) { perror("fork"); stopping=1; break; } if(pid==0) worker_loop(listener,state); pids[started]=pid; }
    tr_log("INFO","server listening port=%s workers=%u shm=%s",port,started,shm_name);
    while(!stopping) { int status; pid_t pid=waitpid(-1,&status,WNOHANG); if(pid>0) { tr_log("WARN","worker pid=%ld exited",(long)pid); for(unsigned i=0;i<started;i++) if(pids[i]==pid) pids[i]=0; } else { struct timespec ts={.tv_sec=0,.tv_nsec=100000000}; nanosleep(&ts,NULL); } }
    tr_log("INFO","graceful shutdown requested"); for(unsigned i=0;i<started;i++) if(pids[i]>0) kill(pids[i],SIGTERM); close(listener);
    for(unsigned i=0;i<started;i++) if(pids[i]>0) while(waitpid(pids[i],NULL,0)<0&&errno==EINTR) {}
    char invariant[128]; if(tr_lock_state(state)==0) { if(tr_verify_invariants(state,invariant,sizeof(invariant))<0) tr_log("ERROR","invariant failure at shutdown: %s",invariant); else tr_log("INFO","%s",invariant); tr_unlock_state(state); }
    free(pids); pthread_mutex_destroy(&state->mutex); munmap(state,sizeof(*state)); close(shmfd); shm_unlink(shm_name); tr_log("INFO","shared memory removed"); return 0;
}
