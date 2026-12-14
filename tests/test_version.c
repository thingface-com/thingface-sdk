#include <stdio.h>
#include <string.h>

#include "devui/devui_version.h"
#include "devui_test.h"

int main(void)
{
    char macros[32];
    /* the macros of the header are the version the library reports; the number itself is not written here (P86: it
     * goes up with each delivery, by tools/bump_version.py, and tools/check_version.py keeps its copies equal) */
    (void)snprintf(macros, sizeof macros, "%d.%d.%d", DEVUI_VERSION_MAJOR, DEVUI_VERSION_MINOR, DEVUI_VERSION_PATCH);
    CHECK_STREQ(devui_version(), macros);
    /* since the launch (1.0.0, 19/11/2026): MAJOR 1, read from the text (a constant condition, as DEVUI_VERSION_MAJOR
     * == 1 would be, is C4127 for MSVC 17 with /W4 /WX), as check_version's MAX_MAJOR */
    CHECK(strncmp(devui_version(), "1.", 2) == 0);
    return TEST_RESULT();
}
