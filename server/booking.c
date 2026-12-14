#define _POSIX_C_SOURCE 200809L
#include "ticket_ipc.h"
#include "ticket_common.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int tr_lock_state(tr_shared_state *s) {
    int rc = pthread_mutex_lock(&s->mutex);
    if (rc != EOWNERDEAD) return rc;
    char message[128];
    if (tr_verify_invariants(s, message, sizeof(message)) == 0 &&
        pthread_mutex_consistent(&s->mutex) == 0) return 0;
    /* Unlocking without marking consistency permanently rejects subsequent users. */
    pthread_mutex_unlock(&s->mutex);
    return ENOTRECOVERABLE;
}
void tr_unlock_state(tr_shared_state *s) { pthread_mutex_unlock(&s->mutex); }
static tr_concert *concert_find(tr_shared_state *s,uint32_t id) { for(uint32_t i=0;i<s->concert_count;i++) if(s->concerts[i].id==id) return &s->concerts[i]; return NULL; }
int tr_verify_invariants(tr_shared_state *s,char *message,unsigned size) {
    uint8_t seen[TR_MAX_CONCERTS][TR_MAX_SEATS]={0};
    for(uint32_t c=0;c<s->concert_count;c++) {
        uint32_t sold=0,zone_capacity=0,zone_available=0,zone_sold[TR_ZONE_COUNT]={0},zone_seats[TR_ZONE_COUNT]={0}; tr_concert *e=&s->concerts[c];
        if(e->capacity>TR_MAX_SEATS) { snprintf(message,size,"concert capacity exceeds seat map"); return -1; }
        for(uint16_t z=0;z<TR_ZONE_COUNT;z++) {
            tr_zone *zone=&e->zones[z];
            if(zone->id!=z+1||zone->available>zone->capacity) { snprintf(message,size,"invalid zone inventory"); return -1; }
            zone_capacity+=zone->capacity; zone_available+=zone->available;
        }
        if(zone_capacity!=e->capacity||zone_available!=e->available) { snprintf(message,size,"zone totals do not match concert inventory"); return -1; }
        for(uint32_t seat=0;seat<e->capacity;seat++) {
            uint16_t zone=e->seat_zone[seat]; if(!zone||zone>TR_ZONE_COUNT) { snprintf(message,size,"seat has invalid zone"); return -1; }
            zone_seats[zone-1]++;
            if(e->seat_booking[seat]) {
                sold++; zone_sold[zone-1]++;
                int found=0; for(size_t b=0;b<TR_MAX_BOOKINGS;b++) if(s->bookings[b].active&&s->bookings[b].id==e->seat_booking[seat]) found++;
                if(found!=1) { snprintf(message,size,"seat ownership mismatch"); return -1; }
            }
        }
        if(sold+e->available!=e->capacity) { snprintf(message,size,"concert %u: sold+available != capacity",e->id); return -1; }
        for(uint16_t z=0;z<TR_ZONE_COUNT;z++) if(zone_seats[z]!=e->zones[z].capacity||zone_sold[z]+e->zones[z].available!=e->zones[z].capacity) { snprintf(message,size,"zone seat map or inventory mismatch"); return -1; }
    }
    for(size_t i=0;i<TR_MAX_BOOKINGS;i++) if(s->bookings[i].id&&s->bookings[i].active) {
        tr_booking *b=&s->bookings[i]; tr_concert *c=concert_find(s,b->concert_id); if(!c||!b->zone_id||b->zone_id>TR_ZONE_COUNT||!b->quantity||b->quantity>TR_MAX_BOOKING_QTY) { snprintf(message,size,"booking references missing concert, zone, or quantity"); return -1; }
        uint64_t price=c->zones[b->zone_id-1].price; if(price&&b->quantity>UINT64_MAX/price) { snprintf(message,size,"booking total price overflow"); return -1; }
        if(b->total_price!=price*b->quantity) { snprintf(message,size,"booking price mismatch"); return -1; }
        size_t ci=(size_t)(c-s->concerts);
        for(uint16_t k=0;k<b->quantity;k++) { uint32_t seat=b->seats[k]; if(!seat||seat>c->capacity||seen[ci][seat-1]||c->seat_booking[seat-1]!=b->id||c->seat_zone[seat-1]!=b->zone_id) { snprintf(message,size,"duplicate or mismatched active seat"); return -1; } seen[ci][seat-1]=1; }
    }
    for (uint32_t c = 0; c < s->concert_count; c++) {
        for (uint32_t seat = 0; seat < s->concerts[c].capacity; seat++) {
            if (s->concerts[c].seat_booking[seat] && !seen[c][seat]) {
                snprintf(message, size, "seat missing from booking");
                return -1;
            }
        }
    }
    if(size) snprintf(message,size,"all inventory and seat invariants hold");
    return 0;
}
static void error_status(trp_packet *r,uint16_t status) { r->status=status; r->flags|=TRP_FLAG_ERROR; }
static void booking_response(trp_packet *r, const tr_booking *b, const tr_concert *c) {
    trp_put_u64(r->payload, b->id);
    trp_put_u32(r->payload + 8, b->user_id);
    trp_put_u32(r->payload + 12, b->concert_id);
    trp_put_u16(r->payload + 16, b->zone_id);
    trp_put_u16(r->payload + 18, b->quantity);
    trp_put_u64(r->payload + 20, b->total_price);
    trp_put_u32(r->payload + 28, c->available);
    trp_put_u32(r->payload + 32, c->zones[b->zone_id - 1].available);
    for (uint16_t k = 0; k < b->quantity; k++)
        trp_put_u32(r->payload + 36 + 4 * k, b->seats[k]);
    r->payload_length = 36 + 4 * b->quantity;
}

int tr_handle_request(tr_service *svc,const trp_packet *q,trp_packet *r) {
    tr_shared_state *s=svc->state; memset(r,0,sizeof(*r)); r->opcode=q->opcode; r->request_id=q->request_id; r->flags=TRP_FLAG_RESPONSE; r->status=TRP_SUCCESS;
    const uint8_t *p=q->payload; size_t n=q->payload_length;
    if(tr_lock_state(s)!=0) { error_status(r,TRP_SERVER_BUSY); return 0; }
    if (q->opcode != TRP_MONITOR) s->requests++;
    if (svc->slot < s->worker_count && q->opcode != TRP_MONITOR &&
        q->opcode != TRP_HELLO && q->opcode != TRP_HEARTBEAT &&
        q->opcode != TRP_DISCONNECT && q->opcode != TRP_SERVER_STATUS)
        s->workers[svc->slot].operations++;
    switch(q->opcode) {
    case TRP_HELLO:
        if(n!=4||trp_get_u32(p)==0) { error_status(r,TRP_INVALID_REQUEST); break; }
        trp_put_u32(r->payload,(uint32_t)getpid()); r->payload_length=4; break;
    case TRP_LIST_CONCERTS: {
        if(n) { error_status(r,TRP_INVALID_REQUEST); break; }
        trp_put_u16(r->payload,(uint16_t)s->concert_count); size_t at=2;
        for(uint32_t i=0;i<s->concert_count;i++) { size_t len=strnlen(s->concerts[i].name,TR_NAME_LEN); trp_put_u32(r->payload+at,s->concerts[i].id); at+=4; trp_put_u16(r->payload+at,(uint16_t)len); at+=2; memcpy(r->payload+at,s->concerts[i].name,len); at+=len; trp_put_u32(r->payload+at,s->concerts[i].capacity); at+=4; trp_put_u32(r->payload+at,s->concerts[i].available); at+=4; trp_put_u64(r->payload+at,s->concerts[i].price); at+=8; }
        r->payload_length=(uint32_t)at; break;
    }
    case TRP_QUERY_CONCERT: {
        if(n!=4) { error_status(r,TRP_INVALID_REQUEST); break; } tr_concert *c=concert_find(s,trp_get_u32(p)); if(!c) { error_status(r,TRP_INVALID_CONCERT); break; }
        trp_put_u32(r->payload,c->id); trp_put_u32(r->payload+4,c->capacity); trp_put_u32(r->payload+8,c->available); trp_put_u32(r->payload+12,c->capacity-c->available); trp_put_u64(r->payload+16,c->price); r->payload_length=24; break;
    }
    case TRP_QUERY_ZONES: {
        if(n!=4) { error_status(r,TRP_INVALID_REQUEST); break; }
        tr_concert *c=concert_find(s,trp_get_u32(p)); if(!c) { error_status(r,TRP_INVALID_CONCERT); break; }
        trp_put_u32(r->payload,c->id); trp_put_u16(r->payload+4,TR_ZONE_COUNT); size_t at=6;
        for(uint16_t z=0;z<TR_ZONE_COUNT;z++) {
            tr_zone *zone=&c->zones[z]; size_t len=strnlen(zone->name,TR_ZONE_NAME_LEN);
            trp_put_u16(r->payload+at,zone->id); at+=2; trp_put_u32(r->payload+at,zone->capacity); at+=4;
            trp_put_u32(r->payload+at,zone->available); at+=4; trp_put_u64(r->payload+at,zone->price); at+=8;
            trp_put_u16(r->payload+at,(uint16_t)len); at+=2; memcpy(r->payload+at,zone->name,len); at+=len;
        }
        r->payload_length=(uint32_t)at; break;
    }
    case TRP_BOOK_TICKET:
    case TRP_BOOK_ONCE: {
        int keyed = q->opcode == TRP_BOOK_ONCE;
        if (n != (keyed ? 16u : 12u)) { error_status(r, TRP_INVALID_REQUEST); break; }
        uint32_t user = trp_get_u32(p), cid = trp_get_u32(p + 4);
        uint16_t qty = trp_get_u16(p + 8), zone_id = trp_get_u16(p + 10);
        uint32_t key = keyed ? trp_get_u32(p + 12) : 0;
        if (!user || !qty || qty > TR_MAX_BOOKING_QTY || !zone_id ||
            zone_id > TR_ZONE_COUNT || (keyed && !key)) {
            error_status(r, TRP_INVALID_REQUEST);
            break;
        }
        tr_concert *c = concert_find(s, cid);
        if (!c) { error_status(r, TRP_INVALID_CONCERT); break; }
        tr_zone *zone = &c->zones[zone_id - 1];
        /* Check the key before available seats, even if the initial order sold out the zone. */
        if (keyed) {
            for (size_t i = 0; i < TR_MAX_BOOKINGS; i++) {
                tr_booking *prior = &s->bookings[i];
                if (prior->user_id != user || prior->retry_key != key) continue;
                if (prior->concert_id != cid || prior->zone_id != zone_id || prior->quantity != qty)
                    error_status(r, TRP_INVALID_REQUEST);
                else if (!prior->active)
                    error_status(r, TRP_ALREADY_CANCELLED);
                else
                    booking_response(r, prior, c);
                goto done;
            }
        }
        if(zone->available<qty) { error_status(r,zone->available?TRP_INSUFFICIENT_TICKETS:TRP_SOLD_OUT); break; }
        if(zone->price&&qty>UINT64_MAX/zone->price) { error_status(r,TRP_INVALID_REQUEST); break; }
        size_t bi; for(bi=0;bi<TR_MAX_BOOKINGS;bi++) if(!s->bookings[bi].id) break; if(bi==TR_MAX_BOOKINGS) { error_status(r,TRP_CAPACITY_EXCEEDED); break; }
        uint32_t assigned[TR_MAX_BOOKING_QTY],found=0;
        for(uint32_t seat=0;seat<c->capacity&&found<qty;seat++) if(c->seat_zone[seat]==zone_id&&!c->seat_booking[seat]) assigned[found++]=seat;
        if(found!=qty) { error_status(r,TRP_INTERNAL_ERROR); break; }
        tr_booking *b=&s->bookings[bi]; memset(b,0,sizeof(*b)); b->id=s->next_booking_id++; b->user_id=user; b->retry_key=key; b->concert_id=cid; b->zone_id=zone_id; b->quantity=qty; b->total_price=zone->price*qty; b->created_at=(uint64_t)time(NULL); b->active=1;
        for(uint16_t k=0;k<qty;k++) { b->seats[k]=assigned[k]+1; c->seat_booking[assigned[k]]=b->id; }
        c->available-=qty; zone->available-=qty; s->bookings_ok++;
        booking_response(r, b, c);
        break;
    }
    case TRP_CANCEL_BOOKING: {
        if(n!=12) { error_status(r,TRP_INVALID_REQUEST); break; } uint32_t user=trp_get_u32(p); uint64_t id=trp_get_u64(p+4); tr_booking *b=NULL;
        for(size_t i=0;i<TR_MAX_BOOKINGS;i++) if(s->bookings[i].id==id) { b=&s->bookings[i]; break; }
        if(!b) { error_status(r,TRP_BOOKING_NOT_FOUND); break; } if(b->user_id!=user) { error_status(r,TRP_PERMISSION_DENIED); break; } if(!b->active) { error_status(r,TRP_ALREADY_CANCELLED); break; }
        tr_concert *c=concert_find(s,b->concert_id); if(!c||!b->zone_id||b->zone_id>TR_ZONE_COUNT) { error_status(r,TRP_INTERNAL_ERROR); break; } tr_zone *zone=&c->zones[b->zone_id-1];
        if(c->available+b->quantity>c->capacity||zone->available+b->quantity>zone->capacity) { error_status(r,TRP_INTERNAL_ERROR); break; }
        for(uint16_t k=0;k<b->quantity;k++) { uint32_t seat=b->seats[k]; if(!seat||seat>c->capacity||c->seat_booking[seat-1]!=b->id||c->seat_zone[seat-1]!=b->zone_id) { error_status(r,TRP_INTERNAL_ERROR); goto done; } }
        for(uint16_t k=0;k<b->quantity;k++) c->seat_booking[b->seats[k]-1]=0;
        c->available+=b->quantity; zone->available+=b->quantity; b->active=0; s->cancellations++; trp_put_u32(r->payload,c->id); trp_put_u16(r->payload+4,b->zone_id); trp_put_u16(r->payload+6,b->quantity); trp_put_u32(r->payload+8,c->available); trp_put_u32(r->payload+12,zone->available); r->payload_length=16; break;
    }
    case TRP_QUERY_BOOKING: {
        if(n!=4||trp_get_u32(p)==0) { error_status(r,TRP_INVALID_REQUEST); break; } uint32_t user=trp_get_u32(p); size_t at=2; uint16_t count=0;
        for(size_t i=0;i<TR_MAX_BOOKINGS;i++) { tr_booking *b=&s->bookings[i]; if(b->id&&b->user_id==user) { if(at+25+4*b->quantity>TRP_MAX_PAYLOAD) break; trp_put_u64(r->payload+at,b->id); at+=8; trp_put_u32(r->payload+at,b->concert_id); at+=4; trp_put_u16(r->payload+at,b->zone_id); at+=2; trp_put_u16(r->payload+at,b->quantity); at+=2; trp_put_u64(r->payload+at,b->total_price); at+=8; r->payload[at++]=b->active; for(uint16_t k=0;k<b->quantity;k++) { trp_put_u32(r->payload+at,b->seats[k]); at+=4; } count++; } }
        trp_put_u16(r->payload,count); r->payload_length=(uint32_t)at; break;
    }
    case TRP_QUERY_SEATS: {
        if(n!=4) { error_status(r,TRP_INVALID_REQUEST); break; } tr_concert *c=concert_find(s,trp_get_u32(p)); if(!c) { error_status(r,TRP_INVALID_CONCERT); break; } trp_put_u32(r->payload,c->capacity); for(uint32_t i=0;i<c->capacity;i++) r->payload[4+i]=c->seat_booking[i]?1:0; r->payload_length=4+c->capacity; break;
    }
    case TRP_MONITOR: {
        if (n) { error_status(r, TRP_INVALID_REQUEST); break; }
        char detail[128];
        int valid = tr_verify_invariants(s, detail, sizeof(detail)) == 0;
        trp_put_u64(r->payload, (tr_now_ns() - s->started_ns) / 1000000);
        trp_put_u64(r->payload + 8, s->restarts);
        trp_put_u64(r->payload + 16, s->requests);
        trp_put_u64(r->payload + 24, s->bookings_ok);
        trp_put_u64(r->payload + 32, s->cancellations);
        trp_put_u64(r->payload + 40, s->sold_out);
        trp_put_u32(r->payload + 48, s->worker_count);
        trp_put_u32(r->payload + 52, valid);
        size_t at = TR_MONITOR_HEADER;
        for (unsigned i = 0; i < s->worker_count; i++) {
            const tr_worker_info *worker = &s->workers[i];
            trp_put_u32(r->payload + at, worker->pid);
            uint32_t connected = worker->connected;
            if (i == svc->slot && connected) connected--;
            trp_put_u32(r->payload + at + 4, connected);
            trp_put_u64(r->payload + at + 8, worker->operations);
            at += TR_MONITOR_WORKER;
        }
        r->payload_length = (uint32_t)at;
        break;
    }
    case TRP_SERVER_STATUS: {
        if(n) { error_status(r,TRP_INVALID_REQUEST); break; } trp_put_u64(r->payload,s->requests); trp_put_u64(r->payload+8,s->bookings_ok); trp_put_u64(r->payload+16,s->cancellations); trp_put_u64(r->payload+24,s->errors); r->payload_length=32; break;
    }
    case TRP_HEARTBEAT: if(n) error_status(r,TRP_INVALID_REQUEST); break;
    case TRP_DISCONNECT: if(n) error_status(r,TRP_INVALID_REQUEST); break;
    default: error_status(r,TRP_UNSUPPORTED_OPCODE); break;
    }
done:
    if (r->status == TRP_SOLD_OUT) s->sold_out++;
    if (r->status != TRP_SUCCESS) s->errors++;
    tr_unlock_state(s); return 0;
}
