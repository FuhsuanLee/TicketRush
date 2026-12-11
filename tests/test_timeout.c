#define _POSIX_C_SOURCE 200809L
#include "ticket_common.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
int main(int argc,char **argv) {
    if(argc!=3) return 2;
    int fd=tr_connect_tcp(argv[1],argv[2],8); if(fd<0) { perror("connect"); return 1; }
    struct timespec pause={.tv_sec=6,.tv_nsec=0}; nanosleep(&pause,NULL); tr_set_socket_timeouts(fd,2); char byte; ssize_t n=recv(fd,&byte,1,0); close(fd);
    if(n==0||(n<0&&(errno==ECONNRESET||errno==ETIMEDOUT))) { puts("test_timeout: PASS (idle connection closed after server timeout)"); return 0; }
    fprintf(stderr,"timeout not observed; recv=%zd errno=%d\n",n,errno); return 1;
}
