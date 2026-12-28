// Local wireless between consoles: finding a game, the network, and the packets (net/LOCAL_WIRELESS.md).
//
// Everything that may take long runs in a thread of its own. What is asked for replaces what was asked for
// before, and nothing here waits, except uds_link_stop_within(). While it is on there is no internet: it ends the
// debug link and closes its sockets before it starts.
//
// The calls that send and fetch have a thread of their own too: on an Old 3DS each of them holds its caller up for 0.2 to
// 5 ms. It runs before the main thread, so a frame leaves at the moment it is sent, and the game goes on during the call.
//
// All of it belongs to the main thread. While a game is hosted, uds_link_poll(), uds_link_event(), uds_link_info(),
// uds_link_block() and uds_relay_*() may move to one other thread together, which has to end before anything else is
// called; uds_host() stays with the thread of the game.
#pragma once
#include "../../../net/transport.h"
#include "uds_frame.h"

typedef enum {
    UDS_OFF,        // the wireless hardware is free
    UDS_STARTING,
    UDS_SCANNING,   // looking for games, again and again
    UDS_HOSTING,    // the network is up
    UDS_CONNECTING,
    UDS_JOINED,     // in the host's network
    UDS_ENDING,     // on the way to UDS_OFF
    UDS_ERROR,      // see uds_link_error(). uds_link_stop() or another try goes on from here
} UdsState;

typedef struct {
    uint32_t id; // the same as long as this game is there, never 0
    UdsInfo info;
} UdsGame;
#define UDS_GAMES_MAX 8

typedef enum { UDS_NODE_JOINED, UDS_NODE_LOST, UDS_ENDED } UdsEventKind; // UDS_ENDED: a client has lost its host
typedef struct {
    UdsEventKind kind;
    uint16_t node;
} UdsEvent;

typedef struct {
    uint32_t frames_out; // given to the thread that sends, which begins with them at once
    uint32_t frames_in;
    uint32_t not_now;  // of frames_out: could not go out at that moment
    uint32_t refused;  // the service refused to send or to fetch
    uint32_t bad;      // not one of our frames
    uint32_t foreign;  // from somebody who does not belong here
    uint32_t box_full; // lost on the way to the relay, or to the thread that sends
    uint32_t calls, call_us, call_worst_us; // into the service, to send and to fetch. The game does not wait for them
} UdsStats;

// False: UDS_ERROR, nothing was started.
bool uds_link_scan(void);
bool uds_link_host(const UdsInfo *info);
bool uds_link_join(uint32_t id); // a game of the last list
void uds_link_stop(void);              // also after an error. UDS_ENDING until the hardware is free
bool uds_link_stop_within(uint32_t ms); // the same, and waits. False: still ending
void uds_link_cut(bool closing); // HOME, sleep or the end of the program: releases the service, waits 3 s at most
void uds_link_poll(void); // every frame

UdsState uds_link_state(void);
const char *uds_link_error(void); // one sentence, never NULL
int uds_link_games(UdsGame *out, int max); // in a steady order; -1: the first look around is not finished
bool uds_link_event(UdsEvent *out);
void uds_link_info(const UdsInfo *info); // the host: what the others see in their list. May be called every frame
void uds_link_block(bool block);         // the host: nobody new comes into the network
UdsStats uds_link_stats(void);

// Packets. close() does nothing: uds_link_stop() ends the network, after the last goodbye.
kn_transport uds_client(void); // a client that has joined, to the host
kn_transport uds_host(void);   // the host's own client, in memory
#define UDS_HOST_NODE 1        // its address
// For the relay beside it. The address is the node: 1 the host's own client, others from 2 on.
size_t uds_relay_recv(uint64_t *addr, uint8_t *buf, size_t cap); // 0 = nothing waiting
void uds_relay_send(void *user, uint64_t addr, const uint8_t *data, size_t len); // collected, for one frame per node
void uds_relay_flush(void); // and sent, after each turn of the relay

// For the measuring page (uds_measure.c): networks of another kind, which no game finds.
void uds_link_measuring(bool on); // only while UDS_OFF
void uds_link_hold(bool on);      // uds_link_cut(false) does nothing meanwhile
uint32_t uds_link_scans(void);    // how many looks around are finished
uint32_t uds_link_took_us(void);  // of the last call that took long: start, look around, open or connect
