/* The structs of devui_thing.h as this compiler lays them out, against what sys.rs measured: the sizes, and where the last member
 * of each is. */
#include <stddef.h>

#include "devui/devui_thing.h"

#define OF(t, last) sizeof(t), offsetof(t, last)
const size_t layout_of_sdk[] = {
    OF(devui_contract_field_t, flags), OF(devui_contract_rates_t, history_live), OF(devui_contract_t, history_size),
    OF(devui_schema_value_t, from),    OF(devui_schema_list_t, items),           OF(devui_schema_action_t, flags),
    OF(devui_schema_codec_t, write),   OF(devui_schema_t, history_only),         OF(devui_schema_once_t, seen),
    OF(devui_thing_who_t, who),        OF(devui_thing_later_t, result),          OF(devui_thing_call_t, reply_len),
    OF(devui_thing_def_t, reader),     OF(devui_thing_contract_t, def),          OF(devui_countdown_t, end),
    OF(devui_countup_t, since),        OF(struct devui_thing_options, config)};
const size_t layout_of_sdk_count = sizeof layout_of_sdk / sizeof layout_of_sdk[0];
