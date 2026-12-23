/* The public header of the computer's SDK compiled alone, as C99 and as C++ (api_pc_cpp.cpp includes this file), by each
 * compiler: the structs that never change (devui.h, "What may change") have here the size and the offsets they were
 * published with, on the 64-bit machines the SDK ships for. */
#include "devui.h"

#include <stddef.h>

#define CHECK(name, cond) typedef char check_##name[(cond) ? 1 : -1]
CHECK(session_info, sizeof(devui_session_info_t) == 3);
CHECK(prefs, sizeof(devui_prefs_t) == 65 + 65 + 36);
CHECK(event_enum, sizeof(devui_event_type_t) == 4);
#if UINTPTR_MAX > 0xFFFFFFFFu
CHECK(fetch_header, sizeof(devui_fetch_header_t) == 16);
CHECK(fetch_request, sizeof(devui_fetch_request_t) == 64 && offsetof(devui_fetch_request_t, max) == 56);
CHECK(msg, offsetof(devui_msg_t, data) == 16 && offsetof(devui_msg_t, len) == 24);
CHECK(config_first, offsetof(devui_config_t, struct_size) == 0 && offsetof(devui_config_t, data_dir) == 8);
#endif

int main(void)
{
#ifndef __cplusplus
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    return cfg.struct_size == sizeof cfg && cfg.port == 443 && cfg.data_dir == NULL ? 0 : 1;
#else
    devui_config_t cfg = {};
    cfg.struct_size = sizeof cfg;
    return cfg.data_dir == nullptr ? 0 : 1;
#endif
}
