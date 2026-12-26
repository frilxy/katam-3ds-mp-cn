// For builds without multiplayer.
#include "net_if.h"
#include <string.h>

const char *nif_missing(void) { return "Online play comes with a later version. Single Player works."; }
bool nif_connect(const NifConnect *c, uint64_t now_ms) { return (void)c, (void)now_ms, false; }
void nif_leave(void) {}
bool nif_closing(void) { return false; }
void nif_poll(uint64_t now_ms) { (void)now_ms; }
NifState nif_state(void) { return NIF_OFF; }
void nif_lobby(NifLobby *out) { memset(out, 0, sizeof *out); }
bool nif_request_start(const uint8_t *save, size_t len) { return (void)save, (void)len, false; }
bool nif_start_info(NifStart *out) { return (void)out, false; }
uint32_t nif_game_id(void) { return 0; }
const char *nif_last_error(void) { return nif_missing(); }
const char *nif_notice(void) { return NULL; }
bool nif_advance(uint16_t keys, uint32_t flags, const NifGame *g) { return (void)keys, (void)flags, (void)g, false; }
void nif_stats(NifStats *out) { memset(out, 0, sizeof *out); }
