#ifndef DEVUI_PC_DIRECT_H
#define DEVUI_PC_DIRECT_H

/* The direct channel (spec §13p): WebRTC between a page and this program, negotiated through the cloud. A thread of its own
 * runs the program's callback and hands the pieces to libdatachannel; the SDK's thread only brings the RTC frames here. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t port;
    const char *address; /* the extra addresses, already checked by direct_address_ok; NULL: none */
    size_t memory;
    bool reader_data;                                             /* DEVUI_OPT_READER_DATA */
    void (*send)(uint16_t session, const uint8_t *tlvs, size_t n); /* an RTC to the cloud; from the channel's thread */
    void (*log)(int level, const char *msg);
} direct_config_t;

bool direct_address_ok(const char *list, uint16_t port);
bool direct_start(const direct_config_t *cfg);
/* Every channel closes, its CLOSE told: asked, and true once the thread ended (and joined); never from the channel's thread. */
void direct_stop_ask(void);
bool direct_stopped(void);
bool direct_in_thread(void); /* this is the channel's thread */
bool direct_in_sdk(void);    /* of devui.c: this is the SDK's */
/* from the SDK's thread */
void direct_session(uint16_t session, uint8_t role, uint8_t kind);
void direct_frame(uint16_t session, const uint8_t *tlvs, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_PC_DIRECT_H */
