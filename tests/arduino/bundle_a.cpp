/* F2 T11.2: the first of two translation units that include the devui_bundle.h that `devui pack` writes for tests/web
 * (test_arduino_bundle.cpp is the other). It hands its view of the arrays to the other one. */
#include "devui_bundle.h"

const unsigned char *bundle_a_data() { return devui_bundle_data; }
const unsigned char *bundle_a_manifest() { return devui_manifest_data; }
DevUIBundle bundle_a_ui() { return DEVUI_BUNDLE; }
