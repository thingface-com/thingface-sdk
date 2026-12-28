#ifndef SIM_RECORDS_H
#define SIM_RECORDS_H

/* The app's side of "buffer": "app": the records in a file, one after the other as they came, and beside it ("<file>.pos") how
 * much of them the cloud answered for. A thread of its own answers DEVUI_EV_HISTORY_WANT, as slow as it is told to be. */

#include "devui.h"

bool records_open(const char *path, uint32_t slow_ms);
/* From devui_on_event: any of the three events of the history. */
void records_event(const devui_event_t *ev);
void records_close(void);
typedef struct {
    unsigned long kept, waiting, given, stored, refused; /* records: in all, with no answer, handed over, and the answers */
} records_count_t;
void records_count(records_count_t *out);

#endif /* SIM_RECORDS_H */
