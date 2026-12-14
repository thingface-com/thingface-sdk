/* Stub of the Arduino core's WiFi.h (tests/arduino, F2 T11.1): what the hello world of scope §6.3 calls. */
#ifndef WIFI_H
#define WIFI_H
#include <stdint.h>
#include <string>

#define WL_CONNECTED 3 /* wl_status_t of the core */

class WiFiStub {
public:
    void begin(const char *ssid, const char *password);
    /* only declared, for the examples' sketches (F2 T12.1) */
    bool setAutoReconnect(bool autoReconnect);
    int status();
    int8_t RSSI();
    std::string ssid, password;
    int step = 0; /* when it was called, against the SDK's fakes (test_arduino.cpp) */
};
extern WiFiStub WiFi;
#endif
