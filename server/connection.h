#ifndef TR_CONNECTION_H
#define TR_CONNECTION_H

#include "ticket_ipc.h"
#include <stdbool.h>
#include <signal.h>

/* Set fd to a nonblocking socket and zero all other fields before the first read. */
typedef struct {
    int fd;
    bool writing, close_after_write;
    size_t offset, length, capacity;
    uint8_t *frame;
    uint64_t last_io;
} tr_connection;

bool tr_prepare_response(tr_service *service, int received, const trp_packet *request,
                         trp_packet *response);
bool tr_advance_connection(tr_connection *connection, tr_service *service);
int tr_epoll_loop(int listener, tr_shared_state *state, unsigned slot,
                  unsigned idle_seconds, const volatile sig_atomic_t *stopping);

#endif
