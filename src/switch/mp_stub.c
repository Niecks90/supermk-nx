/*
 * mp_stub.c — Local single-console Switch implementation of mp_session.h.
 * Local 2-player races run via two Switch controllers directly (no TCP netplay).
 */
#include "snesrecomp/mp_session.h"

void mp_init(void) {}
void mp_shutdown(void) {}

bool mp_host(int port) { (void)port; return false; }
bool mp_join(const char *ip, int port) { (void)ip; (void)port; return false; }
void mp_disconnect(void) {}

MpState mp_get_state(void) { return MP_IDLE; }
bool mp_is_host(void) { return false; }
const char *mp_status_text(void) { return "Local Switch 2P Ready"; }

void mp_set_delay(int frames) { (void)frames; }
int  mp_get_delay(void) { return 0; }

bool mp_send_blob(const uint8_t *data, int size) { (void)data; (void)size; return false; }
bool mp_recv_blob(uint8_t **data, int *size) { (void)data; (void)size; return false; }
bool mp_recv_blob_any(uint8_t **data, int *size) { (void)data; (void)size; return false; }
void mp_set_status(const char *text) { (void)text; }

bool mp_exchange(uint16_t local, uint16_t state_sum, uint16_t *p1, uint16_t *p2) {
    (void)local; (void)state_sum; (void)p1; (void)p2;
    return false;
}

int mp_desync_frame(void) { return -1; }
int mp_frame(void) { return 0; }
