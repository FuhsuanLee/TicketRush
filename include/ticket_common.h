#ifndef TICKET_COMMON_H
#define TICKET_COMMON_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
ssize_t tr_read_full(int fd, void *buffer, size_t length);
ssize_t tr_write_full(int fd, const void *buffer, size_t length);
int tr_connect_tcp(const char *host, const char *port, int timeout_seconds);
int tr_set_socket_timeouts(int fd, int seconds);
uint64_t tr_now_ns(void);
void tr_log(const char *level, const char *format, ...);
#endif
