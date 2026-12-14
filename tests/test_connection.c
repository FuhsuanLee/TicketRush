#include "../server/connection.h"
#include "ticket_common.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Test the actual nonblocking transport independently of the Linux IPC backend. */
static unsigned calls;
int tr_handle_request(tr_service *service, const trp_packet *req, trp_packet *res) {
    assert(service->fd >= 0);
    calls++;
    *res = (trp_packet){.request_id = req->request_id, .opcode = req->opcode,
                        .flags = TRP_FLAG_RESPONSE};
    if (req->opcode == TRP_QUERY_SEATS) {
        res->payload_length = TRP_MAX_PAYLOAD;
        memset(res->payload, 0x5a, sizeof(res->payload));
    }
    return 0;
}

static void check_reply(int fd, unsigned id) {
    trp_packet reply;
    assert(trp_recv_packet(fd, &reply) == 0);
    assert(reply.flags == TRP_FLAG_RESPONSE && reply.request_id == id);
}

int main(void) {
    alarm(10);
    int slow[2], fast[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, slow) == 0);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fast) == 0);
    assert(fcntl(slow[1], F_SETFL, O_NONBLOCK) == 0);
    assert(fcntl(fast[1], F_SETFL, O_NONBLOCK) == 0);
    tr_connection a = {.fd = slow[1]}, b = {.fd = fast[1]};
    tr_service svc = {0};
    trp_packet request = {.opcode = TRP_QUERY_CONCERT, .request_id = 1, .payload_length = 4};
    uint8_t wire[TRP_HEADER_SIZE + 4];
    int size = trp_encode_frame(wire, sizeof(wire), &request);
    assert(size == (int)sizeof(wire));
    assert(trp_encode_frame(wire, sizeof(wire) - 1, &request) == -1);
    assert(tr_write_full(slow[0], wire, 2) == 2);
    assert(tr_advance_connection(&a, &svc) && a.offset == 2 && calls == 0);

    /* Two pipelined requests must complete before the other header arrives. */
    request.request_id = 2;
    assert(trp_send_packet(fast[0], &request) == 0);
    request.request_id = 3;
    assert(trp_send_packet(fast[0], &request) == 0);
    assert(tr_advance_connection(&b, &svc));
    check_reply(fast[0], 2);
    assert(tr_advance_connection(&b, &svc));
    check_reply(fast[0], 3);
    assert(tr_write_full(slow[0], wire + 2, TRP_HEADER_SIZE) == TRP_HEADER_SIZE);
    assert(tr_advance_connection(&a, &svc) && a.offset == TRP_HEADER_SIZE + 2);
    assert(tr_advance_connection(&a, &svc) && calls == 2);
    assert(tr_write_full(slow[0], wire + size - 2, 2) == 2);
    assert(tr_advance_connection(&a, &svc));
    check_reply(slow[0], 1);

    /* A stalled reader cannot force a second dispatch of a partially sent reply. */
    int small = 4096;
    assert(setsockopt(slow[1], SOL_SOCKET, SO_SNDBUF, &small, sizeof(small)) == 0);
    request.opcode = TRP_QUERY_SEATS;
    request.request_id = 4;
    assert(trp_send_packet(slow[0], &request) == 0);
    assert(tr_advance_connection(&a, &svc) && a.writing);
    assert(tr_advance_connection(&a, &svc) && calls == 4);
    request.opcode = TRP_HEARTBEAT;
    request.request_id = 5;
    request.payload_length = 0;
    assert(trp_send_packet(fast[0], &request) == 0);
    assert(tr_advance_connection(&b, &svc));
    check_reply(fast[0], 5);
    uint8_t large[TRP_MAX_FRAME];
    size_t received = 0;
    while (received < sizeof(large)) {
        ssize_t n = read(slow[0], large + received, sizeof(large) - received);
        assert(n > 0);
        received += (size_t)n;
        if (a.writing) assert(tr_advance_connection(&a, &svc));
    }
    trp_packet reply;
    assert(trp_decode_frame(large, received, &reply) == 0 && reply.request_id == 4);
    assert(reply.payload_length == TRP_MAX_PAYLOAD && calls == 5 && !a.writing);

    wire[size - 1] ^= 1;
    assert(tr_write_full(slow[0], wire, size) == size);
    assert(!tr_advance_connection(&a, &svc));
    assert(trp_recv_packet(slow[0], &reply) == 0 && reply.status == TRP_CRC_MISMATCH);
    assert(calls == 5);
    trp_put_u32(wire + 12, TRP_MAX_PAYLOAD + 1);
    assert(tr_write_full(fast[0], wire, TRP_HEADER_SIZE) == TRP_HEADER_SIZE);
    assert(!tr_advance_connection(&b, &svc) && calls == 5);
    free(a.frame);
    free(b.frame);
    close(slow[0]);
    close(slow[1]);
    close(fast[0]);
    close(fast[1]);
    puts("test_connection: PASS (partial frames, pipelining, backpressure, CRC, length)");
    return 0;
}
