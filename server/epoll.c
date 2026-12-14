#define _GNU_SOURCE
#include "connection.h"
#include "ticket_common.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct peer {
    tr_connection io;
    struct peer *prev, *next;
} peer;

static int watch(int queue, int operation, int fd, peer *client) {
    struct epoll_event event = {0};
    event.events = client && client->io.writing ? EPOLLOUT : EPOLLIN;
    event.data.ptr = client;
    return epoll_ctl(queue, operation, fd, &event);
}

static int accept_peer(int queue, int listener, peer **head, unsigned idle_seconds) {
    int fd = accept4(listener, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) {
        if (errno == EAGAIN || errno == EINTR || errno == ECONNABORTED) return 0;
        return -1;
    }
    peer *client = calloc(1, sizeof(*client));
    if (!client || tr_set_socket_timeouts(fd, idle_seconds) < 0 ||
        watch(queue, EPOLL_CTL_ADD, fd, client) < 0) {
        int saved = errno;
        free(client);
        close(fd);
        errno = saved;
        return -1;
    }
    client->io.fd = fd;
    client->io.last_io = tr_now_ns();
    client->next = *head;
    if (*head) (*head)->prev = client;
    *head = client;
    return 1;
}

static void drop_peer(peer **head, peer *client) {
    if (client->prev) client->prev->next = client->next;
    else *head = client->next;
    if (client->next) client->next->prev = client->prev;
    /* Each accepted fd belongs to this process alone. close removes the watch. */
    close(client->io.fd);
    free(client->io.frame);
    free(client);
}

static int set_connections(tr_service *service, unsigned count) {
    if (tr_lock_state(service->state) != 0) return -1;
    service->state->workers[service->slot].connected = count;
    tr_unlock_state(service->state);
    return 0;
}

int tr_epoll_loop(int listener, tr_shared_state *state, unsigned slot,
                  unsigned idle_seconds, const volatile sig_atomic_t *stopping) {
    int queue = epoll_create1(EPOLL_CLOEXEC);
    if (queue < 0) return -1;
    int rc = watch(queue, EPOLL_CTL_ADD, listener, NULL);
    peer *head = NULL;
    unsigned count = 0;
    bool accepting = true;
    tr_service service = {.state = state, .slot = slot};
    uint64_t timeout = (uint64_t)idle_seconds * UINT64_C(1000000000);
    uint64_t next_sweep = tr_now_ns();
    struct epoll_event events[64];
    while (!*stopping && rc == 0) {
        int ready = epoll_wait(queue, events, 64, 100);
        if (ready < 0) {
            if (errno == EINTR) continue;
            rc = -1;
            break;
        }
        for (int i = 0; i < ready && !*stopping; i++) {
            peer *client = events[i].data.ptr;
            if (!client) {
                int accepted = accept_peer(queue, listener, &head, idle_seconds);
                if (accepted < 0 && (errno == EMFILE || errno == ENFILE)) {
                    /* Keep established clients alive while descriptors are scarce. */
                    rc = epoll_ctl(queue, EPOLL_CTL_DEL, listener, NULL);
                    accepting = false;
                    if (rc < 0) break;
                    continue;
                }
                if (accepted < 0) { rc = -1; break; }
                if (accepted && set_connections(&service, ++count) < 0) { rc = -1; break; }
                continue;
            }
            bool was_writing = client->io.writing;
            bool keep = !(events[i].events & EPOLLERR) &&
                        tr_advance_connection(&client->io, &service);
            if (keep && was_writing != client->io.writing)
                keep = watch(queue, EPOLL_CTL_MOD, client->io.fd, client) == 0;
            if (!keep) {
                drop_peer(&head, client);
                if (set_connections(&service, --count) < 0) { rc = -1; break; }
            }
        }
        /* Sweep after dispatch so no pending event can reference a freed peer. */
        uint64_t now = tr_now_ns();
        if (now < next_sweep) continue;
        next_sweep = now + UINT64_C(100000000);
        unsigned before = count;
        for (peer *client = head, *next; client; client = next) {
            next = client->next;
            if (now - client->io.last_io >= timeout) {
                drop_peer(&head, client);
                count--;
            }
        }
        if (before != count && set_connections(&service, count) < 0) rc = -1;
        if (!accepting && !rc && !*stopping) {
            rc = watch(queue, EPOLL_CTL_ADD, listener, NULL);
            accepting = rc == 0;
        }
    }
    if (rc < 0 && !*stopping) tr_log("ERROR", "epoll worker: %s", strerror(errno));
    while (head) drop_peer(&head, head);
    close(queue);
    return *stopping ? 0 : rc;
}
