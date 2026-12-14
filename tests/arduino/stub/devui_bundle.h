/* Stub of the devui_bundle.h that `devui pack` writes from a sketch's web/ (tests/arduino, F2 T11.1): DEVUI_BUNDLE over
 * arrays that test_arduino.cpp defines, so the test can compare addresses. The generated header (inline arrays, the
 * manifest as text) is tested by test_arduino_bundle.cpp. */
#ifndef DEVUI_BUNDLE_H
#define DEVUI_BUNDLE_H
#include <DevUI.h>
extern const unsigned char devui_bundle_data[7];
extern const unsigned char devui_manifest_data[5];
#define DEVUI_BUNDLE (DevUIBundle{devui_bundle_data, sizeof devui_bundle_data, devui_manifest_data, \
                                  sizeof devui_manifest_data, nullptr})
#endif
