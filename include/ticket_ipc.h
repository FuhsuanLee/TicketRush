#ifndef TICKET_IPC_H
#define TICKET_IPC_H

#include <pthread.h>
#include <stdint.h>
#include <sys/types.h>
#include "ticket_protocol.h"

#define TR_MAX_CONCERTS 3
#define TR_MAX_SEATS 100
#define TR_MAX_BOOKINGS 8192
#define TR_MAX_BOOKING_QTY 10
#define TR_NAME_LEN 64
#define TR_ZONE_NAME_LEN 24

typedef struct {
    uint16_t id;
    uint32_t capacity, available;
    uint64_t price;
    char name[TR_ZONE_NAME_LEN];
} tr_zone;

typedef struct {
    uint32_t id, capacity, available;
    uint64_t price;
    char name[TR_NAME_LEN];
    tr_zone zones[TR_ZONE_COUNT];
    uint16_t seat_zone[TR_MAX_SEATS];
    uint64_t seat_booking[TR_MAX_SEATS];
} tr_concert;

typedef struct {
    uint64_t id;
    uint32_t user_id, concert_id, retry_key;
    uint16_t zone_id;
    uint16_t quantity;
    uint32_t seats[TR_MAX_BOOKING_QTY];
    uint64_t total_price, created_at;
    uint8_t active;
} tr_booking;

typedef struct {
    uint32_t pid;
    uint32_t connected;
    uint64_t operations;
} tr_worker_info;

typedef struct {
    pthread_mutex_t mutex;
    uint64_t started_ns, restarts, sold_out;
    uint32_t worker_count;
    tr_worker_info workers[TR_MAX_WORKERS];
    uint64_t next_booking_id;
    uint32_t concert_count;
    tr_concert concerts[TR_MAX_CONCERTS];
    tr_booking bookings[TR_MAX_BOOKINGS];
    uint64_t requests, bookings_ok, cancellations, errors;
} tr_shared_state;

typedef struct {
    int fd;
    unsigned slot;
    tr_shared_state *state;
} tr_service;

int tr_lock_state(tr_shared_state *state);
void tr_unlock_state(tr_shared_state *state);
int tr_handle_request(tr_service *service, const trp_packet *request,
                      trp_packet *response);
int tr_verify_invariants(tr_shared_state *state, char *message, unsigned size);

#endif
