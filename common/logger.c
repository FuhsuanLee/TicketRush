#define _POSIX_C_SOURCE 200809L
#include "ticket_common.h"
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
void tr_log(const char *level,const char *format,...) {
    struct timespec ts; clock_gettime(CLOCK_REALTIME,&ts); struct tm tm; localtime_r(&ts.tv_sec,&tm);
    fprintf(stderr,"%04d-%02d-%02dT%02d:%02d:%02d.%03ld [%s] pid=%ld ",tm.tm_year+1900,tm.tm_mon+1,tm.tm_mday,tm.tm_hour,tm.tm_min,tm.tm_sec,ts.tv_nsec/1000000,level,(long)getpid());
    va_list ap; va_start(ap,format); vfprintf(stderr,format,ap); va_end(ap); fputc('\n',stderr);
}
