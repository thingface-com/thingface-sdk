#include "devui/devui_version.h"

#define DEVUI_STR_(x) #x
#define DEVUI_STR(x) DEVUI_STR_(x)

const char *devui_version(void)
{
    return DEVUI_STR(DEVUI_VERSION_MAJOR) "." DEVUI_STR(DEVUI_VERSION_MINOR) "." DEVUI_STR(DEVUI_VERSION_PATCH);
}
