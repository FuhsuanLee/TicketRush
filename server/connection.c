#include "connection.h"
#include "ticket_common.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

bool tr_prepare_response(tr_service *service, int received, const trp_packet *request,
                         trp_packet *response) {
    if (received == -2) {
        memset(response, 0, sizeof(*response));
        response->flags = TRP_FLAG_RESPONSE | TRP_FLAG_ERROR;
        response->opcode = TRP_ERROR;
        response->status = TRP_CRC_MISMATCH;
        return true;
    }
    if (request->flags || request->status) {
        memset(response, 0, sizeof(*response));
        response->flags = TRP_FLAG_RESPONSE | TRP_FLAG_ERROR;
        response->opcode = request->opcode;
        response->request_id = request->request_id;
        response->status = TRP_INVALID_REQUEST;
    } else {
        tr_handle_request(service, request, response);
    }
    return request->opcode == TRP_DISCONNECT;
}

static bool reserve_frame(tr_connection *connection, size_t length) {
    if (length > TRP_MAX_FRAME) return false;
    if (length > connection->capacity) {
        size_t capacity = length < 256 ? 256 : length;
        uint8_t *frame = realloc(connection->frame, capacity);
        if (!frame) return false;
        connection->frame = frame;
        connection->capacity = capacity;
    }
    connection->length = length;
    return true;
}

static bool queue_reply(tr_connection *connection, tr_service *service) {
    trp_packet request, response;
    int rc = trp_decode_frame(connection->frame, connection->length, &request);
    if (rc == -1) return false;
    connection->close_after_write = tr_prepare_response(service, rc, &request, &response);
    if (!reserve_frame(connection, TRP_HEADER_SIZE + response.payload_length)) return false;
    if (trp_encode_frame(connection->frame, connection->capacity, &response) < 0) return false;
    connection->offset = 0;
    connection->writing = true;
    return true;
}

/* Service at most one frame per event. Never read past the current frame. */
bool tr_advance_connection(tr_connection *connection, tr_service *service) {
    if (!connection->length && !reserve_frame(connection, TRP_HEADER_SIZE)) return false;
    service->fd = connection->fd;
    while (!connection->writing) {
        ssize_t n = recv(connection->fd, connection->frame + connection->offset,
                         connection->length - connection->offset, 0);
        if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        if (!n) return false;
        connection->last_io = tr_now_ns();
        connection->offset += (size_t)n;
        if (connection->offset < connection->length) return true;
        if (connection->length == TRP_HEADER_SIZE) {
            int size = trp_frame_size(connection->frame);
            if (size < 0 || !reserve_frame(connection, (size_t)size)) return false;
            if (size > TRP_HEADER_SIZE) continue;
        }
        if (!queue_reply(connection, service)) return false;
    }

    ssize_t n = send(connection->fd, connection->frame + connection->offset,
                     connection->length - connection->offset, MSG_NOSIGNAL);
    if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    if (!n) return false;
    connection->last_io = tr_now_ns();
    connection->offset += (size_t)n;
    if (connection->offset < connection->length) return true;
    if (connection->close_after_write) return false;
    connection->writing = false;
    connection->offset = 0;
    connection->length = TRP_HEADER_SIZE;
    return true;
}
