#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "ticket_common.h"
#include "connection.h"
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
static unsigned idle_seconds = 120;
static bool use_epoll;
static volatile sig_atomic_t worker_listener = -1;
static volatile sig_atomic_t worker_client = -1;
static void on_signal(int sig) { (void)sig; stopping=1; }
static void stop_worker(int sig) {
    int saved_errno = errno;
    on_signal(sig);
    /* Interrupt both a blocked accept and a partial TRP frame. */
    if (worker_listener >= 0) {
        close(worker_listener);
        worker_listener = -1;
    }
    if (worker_client >= 0) shutdown(worker_client, SHUT_RDWR);
    errno = saved_errno;
}

static int make_listener(const char *port) {
    struct addrinfo hints={0},*res=NULL; hints.ai_family=AF_UNSPEC; hints.ai_socktype=SOCK_STREAM; hints.ai_flags=AI_PASSIVE;
    if(getaddrinfo(NULL,port,&hints,&res)!=0) return -1;
    int fd=-1;
    for(struct addrinfo *it=res;it;it=it->ai_next) { fd=socket(it->ai_family,it->ai_socktype,it->ai_protocol); if(fd<0) continue; int one=1; setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one)); if(bind(fd,it->ai_addr,it->ai_addrlen)==0&&listen(fd,2048)==0) break; close(fd); fd=-1; }
    freeaddrinfo(res); return fd;
}
static void serve_connection(int fd, tr_shared_state *state, unsigned slot) {
    if (tr_set_socket_timeouts(fd, idle_seconds) < 0) return;
    tr_service service = {.fd = fd, .state = state, .slot = slot};
    while (!stopping) {
        trp_packet req, res;
        int rc = trp_recv_packet(fd, &req);
        if (stopping || rc == -1) break;
        bool finish = tr_prepare_response(&service, rc, &req, &res);
        if (trp_send_packet(fd, &res) < 0 || finish) break;
    }
}

static void worker_loop(int listener, tr_shared_state *state, unsigned slot) {
    if (!use_epoll) worker_listener = listener;
    struct sigaction sa = {0};
    sa.sa_handler = stop_worker;
    sigfillset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    tr_worker_info *info = &state->workers[slot];
    if (tr_lock_state(state) != 0) _exit(1);
    info->pid = (uint32_t)getpid();
    info->connected = 0;
    tr_unlock_state(state);
    tr_log("INFO", "worker ready slot=%u io=%s", slot, use_epoll ? "epoll" : "blocking");
    if (use_epoll) {
        int rc = tr_epoll_loop(listener, state, slot, idle_seconds, &stopping);
        close(listener);
        _exit(rc == 0 ? 0 : 1);
    }
    while (!stopping) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            if (stopping) break;
            if (errno == EINTR || errno == ECONNABORTED) continue;
            tr_log("ERROR", "accept: %s", strerror(errno));
            _exit(1);
        }
        worker_client = fd;
        if (tr_lock_state(state) != 0) _exit(1);
        info->connected = 1;
        tr_unlock_state(state);
        serve_connection(fd, state, slot);
        worker_client = -1;
        close(fd);
        if (tr_lock_state(state) != 0) _exit(1);
        info->connected = 0;
        tr_unlock_state(state);
    }
    _exit(0);
}

static pid_t spawn_worker(int listener, tr_shared_state *state, unsigned slot) {
    pid_t pid = fork();
    if (pid == 0) worker_loop(listener, state, slot);
    if (pid < 0) perror("fork");
    return pid;
}

static int replace_worker(int listener, tr_shared_state *state, pid_t *pids, pid_t dead) {
    unsigned slot = 0;
    while (slot < state->worker_count && pids[slot] != dead) slot++;
    if (slot == state->worker_count) return -1;
    pids[slot] = 0;
    if (tr_lock_state(state) != 0) return -1;
    state->workers[slot].pid = 0;
    state->workers[slot].connected = 0;
    char detail[128];
    int valid = tr_verify_invariants(state, detail, sizeof(detail));
    tr_unlock_state(state);
    if (valid < 0) {
        tr_log("ERROR", "cannot replace worker: %s", detail);
        return -1;
    }
    if (stopping) return 0;
    pids[slot] = spawn_worker(listener, state, slot);
    if (pids[slot] < 0 || tr_lock_state(state) != 0) return -1;
    state->restarts++;
    tr_unlock_state(state);
    tr_log("WARN", "worker replaced slot=%u old=%ld new=%ld", slot,
           (long)dead, (long)pids[slot]);
    return 0;
}

static void usage(const char *program) {
    fprintf(stderr, "Usage: %s [--port PORT] [--workers N] [--idle-timeout SECONDS] [--io blocking|epoll]\n", program);
}

static int init_mutex(pthread_mutex_t *mutex) {
    pthread_mutexattr_t attr;
    int rc = pthread_mutexattr_init(&attr);
    if (rc != 0) return rc;
    rc = pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    if (!rc) rc = pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
    if (!rc) rc = pthread_mutex_init(mutex, &attr);
    pthread_mutexattr_destroy(&attr);
    return rc;
}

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
    for (int i = 1; i < argc; i++) {
        const char *option = argv[i];
        if (++i >= argc) { usage(argv[0]); return 2; }
        if (!strcmp(option, "--io")) {
            if (!strcmp(argv[i], "epoll")) use_epoll = true;
            else if (!strcmp(argv[i], "blocking")) use_epoll = false;
            else { usage(argv[0]); return 2; }
            continue;
        }
        char *end;
        unsigned long value = strtoul(argv[i], &end, 10);
        if (*end || !value || value > 65535) { usage(argv[0]); return 2; }
        if (!strcmp(option, "--port")) port = argv[i];
        else if (!strcmp(option, "--workers") && value <= TR_MAX_WORKERS) workers = value;
        else if (!strcmp(option, "--idle-timeout") && value <= 3600) idle_seconds = value;
        else { usage(argv[0]); return 2; }
    }
    char shm_name[96]; snprintf(shm_name,sizeof(shm_name),"/ticketrush_%lu_%s",(unsigned long)getuid(),port);
    int shmfd=shm_open(shm_name,O_RDWR|O_CREAT|O_EXCL,0600); if(shmfd<0) { perror("shm_open (another server may use this port)"); return 1; }
    if(ftruncate(shmfd,sizeof(tr_shared_state))<0) { perror("ftruncate"); shm_unlink(shm_name); close(shmfd); return 1; }
    tr_shared_state *state=mmap(NULL,sizeof(*state),PROT_READ|PROT_WRITE,MAP_SHARED,shmfd,0); if(state==MAP_FAILED) { perror("mmap"); shm_unlink(shm_name); close(shmfd); return 1; }
    memset(state, 0, sizeof(*state));
    int rc = init_mutex(&state->mutex);
    if (rc != 0) {
        tr_log("ERROR", "shared mutex: %s", strerror(rc));
        munmap(state, sizeof(*state));
        close(shmfd);
        shm_unlink(shm_name);
        return 1;
    }
    state->worker_count = workers;
    state->started_ns = tr_now_ns();
    state->next_booking_id=((uint64_t)time(NULL)<<16)|((uint64_t)getpid()&0xffff); state->concert_count=3;
    const uint64_t blackpink[TR_ZONE_COUNT]={5800,4880,3880,2880};
    const uint64_t taylor[TR_ZONE_COUNT]={6800,5800,4800,3800};
    const uint64_t iu[TR_ZONE_COUNT]={4800,3880,2880,1880};
    init_concert(&state->concerts[0],1,"BLACKPINK Concert",100,blackpink);
    init_concert(&state->concerts[1],2,"Taylor Swift Concert",50,taylor);
    init_concert(&state->concerts[2],3,"IU World Tour",80,iu);
    int listener=make_listener(port); if(listener<0) { perror("listen socket"); munmap(state,sizeof(*state)); close(shmfd); shm_unlink(shm_name); return 1; }
    /* The shared listener must stay nonblocking when several workers wake up. */
    if (use_epoll) {
        int flags = fcntl(listener, F_GETFL);
        if (flags < 0 || fcntl(listener, F_SETFL, flags | O_NONBLOCK) < 0) {
            perror("nonblocking listener");
            close(listener);
            pthread_mutex_destroy(&state->mutex);
            munmap(state, sizeof(*state));
            close(shmfd);
            shm_unlink(shm_name);
            return 1;
        }
    }
    pid_t pids[TR_MAX_WORKERS] = {0};
    struct sigaction sa = {0};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    int failed = 0;
    for (unsigned i = 0; i < workers && !stopping; i++) {
        pids[i] = spawn_worker(listener, state, i);
        if (pids[i] < 0) { failed = 1; break; }
    }
    if (!failed) tr_log("INFO", "server listening port=%s workers=%u shm=%s", port, workers, shm_name);
    unsigned recent_exits = 0;
    uint64_t window = tr_now_ns();
    while (!stopping && !failed) {
        pid_t dead = waitpid(-1, NULL, WNOHANG);
        if (dead > 0) {
            uint64_t now = tr_now_ns();
            if (now - window >= UINT64_C(10000000000)) {
                recent_exits = 0;
                window = now;
            }
            if (++recent_exits > workers + 3) {
                for (unsigned i = 0; i < workers; i++)
                    if (pids[i] == dead) pids[i] = 0;
                tr_log("ERROR", "worker restart limit exceeded");
                failed = 1;
            } else if (replace_worker(listener, state, pids, dead) < 0) {
                tr_log("ERROR", "worker recovery failed");
                failed = 1;
            }
        } else if (dead < 0 && errno != EINTR) {
            failed = 1;
        } else {
            struct timespec pause = {.tv_nsec = 100000000};
            nanosleep(&pause, NULL);
        }
    }
    tr_log("INFO", "graceful shutdown requested");
    close(listener);
    for (unsigned i = 0; i < workers; i++)
        if (pids[i] > 0) kill(pids[i], SIGTERM);
    for (unsigned i = 0; i < workers; i++) {
        if (pids[i] <= 0) continue;
        while (waitpid(pids[i], NULL, 0) < 0 && errno == EINTR) {}
    }
    tr_log("INFO", "workers reaped");
    char invariant[128];
    if (tr_lock_state(state) == 0) {
        if (tr_verify_invariants(state, invariant, sizeof(invariant)) < 0) failed = 1;
        tr_log(failed ? "ERROR" : "INFO", "%s", invariant);
        tr_unlock_state(state);
    } else {
        tr_log("ERROR", "inventory audit unavailable");
        failed = 1;
    }
    pthread_mutex_destroy(&state->mutex);
    munmap(state, sizeof(*state));
    close(shmfd);
    if (shm_unlink(shm_name) < 0) { perror("shm_unlink"); return 1; }
    tr_log("INFO", "shared memory removed");
    return failed;
}
