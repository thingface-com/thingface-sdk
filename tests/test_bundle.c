/* devui_add_bundle in the build (T5.1): the container embedded by CMake starts with DVU1, and its SHA-256, computed
 * here as the SDK does at boot, is the container_sha256 the embedded manifest names. */

#include "devui_test.h"
#include "sha256.h"

#include <stdio.h>

extern const unsigned char devui_bundle[];
extern const unsigned long devui_bundle_size;
extern const unsigned char devui_manifest[];
extern const unsigned long devui_manifest_size;

int main(void)
{
    uint8_t h[32];
    char hex[65];
    char manifest[512];
    int i;

    CHECK(devui_bundle_size > 8);
    CHECK(memcmp(devui_bundle, "DVU1", 4) == 0);
    CHECK(devui_bundle[4] == 2 && devui_bundle[5] == 0); /* the two files of tests/web */

    test_sha256(devui_bundle, devui_bundle_size, h);
    for (i = 0; i < 32; i++) {
        sprintf(hex + 2 * i, "%02x", h[i]);
    }
    CHECK(devui_manifest_size < sizeof manifest);
    memcpy(manifest, devui_manifest, devui_manifest_size);
    manifest[devui_manifest_size] = '\0';
    CHECK(strstr(manifest, "\"format\":\"DVU1\"") != NULL);
    CHECK(strstr(manifest, hex) != NULL);
    return TEST_RESULT();
}
