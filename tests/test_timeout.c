#define _POSIX_C_SOURCE 200809L
#include "ticket_common.h"
#include "ticket_protocol.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
int main(int argc,char **argv) {
    if(argc!=3) return 2;
    int fd=tr_connect_tcp(argv[1],argv[2],8); if(fd<0) { perror("connect"); return 1; }
    struct timespec pause={.tv_sec=6,.tv_nsec=0}; nanosleep(&pause,NULL);
    trp_packet request={0},response; request.opcode=TRP_HEARTBEAT; request.request_id=1;
    if(trp_send_packet(fd,&request)==0&&trp_recv_packet(fd,&response)==0&&response.status==TRP_SUCCESS&&response.request_id==request.request_id) {
        close(fd); puts("test_timeout: PASS (interactive connection survives six seconds idle)"); return 0;
    }
    fprintf(stderr,"idle connection did not recover; errno=%d\n",errno); close(fd); return 1;
}
