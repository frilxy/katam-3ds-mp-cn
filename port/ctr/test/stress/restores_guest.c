// guest.c and the whole snapshot, for restores.c.
#include "guest.c"
CALL void guest_whole(void *p) { app_state_save(p); }
CALL size_t guest_size(void) { return app_state_size(); }
