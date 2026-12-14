#define _POSIX_C_SOURCE 200809L
#include "ticket_common.h"
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

ssize_t tr_read_full(int fd, void *buffer, size_t length) {
    size_t done=0; while(done<length) { ssize_t n=recv(fd,(char*)buffer+done,length-done,0); if(n==0) return (ssize_t)done; if(n<0) { if(errno==EINTR) continue; return -1; } done+=(size_t)n; } return (ssize_t)done;
}
ssize_t tr_write_full(int fd, const void *buffer, size_t length) {
    size_t done=0; while(done<length) { ssize_t n=send(fd,(const char*)buffer+done,length-done,MSG_NOSIGNAL); if(n<0) { if(errno==EINTR) continue; return -1; } if(n==0) { errno=EPIPE; return -1; } done+=(size_t)n; } return (ssize_t)done;
}
int tr_set_socket_timeouts(int fd, int seconds) {
    /* Avoid buffering short request/reply frames while a previous ACK is pending. */
    int enabled = 1;
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled)) < 0)
        return -1;
    struct timeval tv={.tv_sec=seconds,.tv_usec=0};
    return setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv)) || setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv)) ? -1:0;
}
int tr_connect_tcp(const char *host,const char *port,int timeout_seconds) {
    struct addrinfo hints={0},*res=NULL; hints.ai_family=AF_UNSPEC; hints.ai_socktype=SOCK_STREAM;
    if(getaddrinfo(host,port,&hints,&res)!=0) return -1;
    int fd=-1;
    for(struct addrinfo *it=res;it;it=it->ai_next) { fd=socket(it->ai_family,it->ai_socktype,it->ai_protocol); if(fd<0) continue; if(connect(fd,it->ai_addr,it->ai_addrlen)==0) break; close(fd); fd=-1; }
    freeaddrinfo(res);
    if (fd >= 0 && tr_set_socket_timeouts(fd, timeout_seconds) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}
uint64_t tr_now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); return (uint64_t)ts.tv_sec*UINT64_C(1000000000)+(uint64_t)ts.tv_nsec; }
