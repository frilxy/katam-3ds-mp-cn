/* How packets travel. The rest of net/ only knows this: a way to send one packet
 * to whoever plays the server's part, and a way to fetch one from there.
 *
 * A packet arrives whole or not at all. It may be lost, repeated, late or
 * overtaken. send and recv never wait. send must take KN_MAX_DATAGRAM bytes and
 * must not hold a packet back: an input is sent just before its frame runs.
 * recv returns only packets of this session's server. */
#ifndef KN_TRANSPORT_H
#define KN_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    void (*send)(void *self, const uint8_t *data, size_t len);      /* fits kn_client_config.send */
    size_t (*recv)(void *self, uint8_t *buf, size_t cap);           /* 0 = nothing waiting */
    void (*close)(void *self);                                      /* safe to repeat */
    void *self;
} kn_transport;

#endif
