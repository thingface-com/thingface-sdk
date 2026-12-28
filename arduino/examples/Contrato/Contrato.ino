// The binary contract of the screen and the history (P95) in Arduino, on the ESP32 and on the ESP8266: a thermostat whose
// temperature is simulated. contract/thermostat.v1.json says the fields, how often the open pages get what changed
// and how often a sample goes to the history; `devui contract gen` makes thermostat_contract.h (the struct this sketch
// fills) and web/thermostat_contract.js (what the page reads it with). README.md has the way from the board to the
// history in the cloud.
//
// loop() fills the struct and calls DevUI.publish: the SDK sends by itself what changed, to who is watching, and keeps
// the samples until the cloud says it has them, with the network down too.
//
// Commands on the serial, 115200, one a line:
//   sim hold|drift|swing   the temperature: still; +-1.5 C in 30 min (from the start); +-6 C in 4 min
//   status                 the heap, the samples with no answer of the cloud yet, the ones lost to a full memory
//   reset, meter           (ESP8266) counts from zero; the IP packets and bytes to and from the cloud since then
//   lose                   (ESP8266) the next message with news is lost on purpose: the page notices and asks again

#if defined(ARDUINO_ARCH_ESP8266)
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <DevUI.h>
#include <math.h>

#include "devui_bundle.h"
#include "thermostat_contract.h"

static const char *const PROJECT_KEY = nullptr;  // your product's "pk_...": with no product there is no history

enum Sim { SIM_HOLD, SIM_DRIFT, SIM_SWING };

static const float DEAD_BAND = 0.5f;           // on below target - 0.5, off at the target
static const uint32_t REST_MS = 60000;         // off for at least 1 min before it goes on again
static volatile float target = 26.0f;          // set by the page (on the ESP32, in the SDK's task)
static Sim sim = SIM_DRIFT;
static uint32_t simFrom = 0;
static bool relay = false;
static bool rested = true;                     // the relay's rest is over (the first one at the boot does not count)
static uint32_t offSince = 0;

static float temperature(uint32_t now) {
  const float t = (now - simFrom) / 1000.0f;
  float v = 26.4375f;
  if (sim == SIM_DRIFT) v += 1.5f * sinf(t * 2 * (float)PI / 1800);
  if (sim == SIM_SWING) v += 6.0f * sinf(t * 2 * (float)PI / 240);
  return roundf(v * 16) / 16;                  // the steps of a DS18B20
}

// The page's one command: the target, as text
void onMessage(const devui_msg_t *m, void *) {
  char text[8];
  if ((m->flags & DEVUI_TEXT) == 0 || m->len == 0 || m->len >= sizeof text) return;
  memcpy(text, m->data, m->len);
  text[m->len] = '\0';
  const float v = atof(text);
  if (v >= 5 && v <= 35) target = v;
}

static void publishState(uint32_t now) {
  ThermostatState s = {};
  const float goal = target;
  s.temperature = temperature(now);            // NAN when there is no sensor: null in the page
  if (!rested && now - offSince >= REST_MS) rested = true;
  const bool cold = s.temperature < goal - DEAD_BAND;
  if (relay && s.temperature >= goal) {
    relay = false;
    rested = false;
    offSince = now;
  } else if (!relay && cold && rested) {
    relay = true;
  }
  s.target = goal;
  s.heat.relay = relay;
  s.heat.state = relay ? THERMOSTAT_HEAT_STATE_ON : cold ? THERMOSTAT_HEAT_STATE_WAITING : THERMOSTAT_HEAT_STATE_OFF;
  s.heat.wait_s = s.heat.state == THERMOSTAT_HEAT_STATE_WAITING ? (REST_MS - (now - offSince) + 999) / 1000 : 0;
  s.uptime_s = now / 1000;
  s.wifi_rssi = WiFi.RSSI();
  DevUI.publish(s);                            // copies it and returns: called at every turn, as often as you like
}

static void printStatus() {
  devui_history_status_t h;
  Serial.printf("@STATUS heap=%u", (unsigned)ESP.getFreeHeap());
  if (DevUI.historyStatus(&h) == ESP_OK) {
    Serial.printf(" pending=%u unsent=%u dropped=%u refused=%u history=%s", (unsigned)(h.next - h.first),
                  (unsigned)(h.next - h.unsent), (unsigned)h.dropped, (unsigned)h.refused,
                  h.state == DEVUI_HISTORY_ON ? "on" : h.state == DEVUI_HISTORY_OFFLINE ? "offline" : "waiting");
  }
  Serial.printf(" online=%d time_ms=%lld\n", DevUI.status() == DEVUI_STATUS_ONLINE, (long long)DevUI.timeMs());
}

// ---- the meter: what the board puts on the network, counted where the core hands each frame to the Wi-Fi ----
#if defined(ARDUINO_ARCH_ESP8266)
extern void (*phy_capture)(int netif, const char *data, size_t len, int out, int success);  // the core's (lwIP glue)
extern "C" bool devui_8266_bench_lose(void);                                                // the SDK's, for this test

#if defined(CONFIG_DEVUI_ENDPOINT_PORT)
static const uint16_t CLOUD_PORT = CONFIG_DEVUI_ENDPOINT_PORT;
#else
static const uint16_t CLOUD_PORT = DEVUI_RELEASE_PORT;
#endif

struct Way {
  volatile uint32_t packets, bytes, payload;   // bytes: the whole IP packets, what a mobile operator counts
};
static Way up, down;
static volatile uint32_t refused = 0;          // the radio did not take them: TCP sends them again
static uint32_t meterFrom = 0;

static void capture(int, const char *data, size_t len, int out, int success) {
  const uint8_t *p = (const uint8_t *)data;
  if (len < 14 + 20 + 20 || p[12] != 0x08 || p[13] != 0x00) return;  // IPv4 only
  const uint8_t *ip = p + 14;
  const size_t head = (ip[0] & 15) * 4;
  if (ip[9] != 6 || len < 14 + head + 14) return;                    // TCP only
  const uint8_t *tcp = ip + head;
  const uint16_t port = out ? (tcp[2] << 8 | tcp[3]) : (tcp[0] << 8 | tcp[1]);
  if (port != CLOUD_PORT) return;
  if (out && !success) {
    refused = refused + 1;
    return;
  }
  const uint16_t total = ip[2] << 8 | ip[3];
  Way &w = out ? up : down;
  w.packets = w.packets + 1;
  w.bytes = w.bytes + total;
  w.payload = w.payload + (total - head - (tcp[12] >> 4) * 4);
}

static void meterReset() {
  up.packets = up.bytes = up.payload = 0;
  down.packets = down.bytes = down.payload = 0;
  refused = 0;
  meterFrom = millis();
}

static void meterBegin() {
  phy_capture = capture;
  meterReset();
}

static void meterPrint() {
  Serial.printf("@METER ms=%lu up_pk=%lu up_ip=%lu up_tcp=%lu down_pk=%lu down_ip=%lu down_tcp=%lu refused=%lu\n",
                (unsigned long)(millis() - meterFrom), (unsigned long)up.packets, (unsigned long)up.bytes,
                (unsigned long)up.payload, (unsigned long)down.packets, (unsigned long)down.bytes,
                (unsigned long)down.payload, (unsigned long)refused);
}

static bool loseNext() { return devui_8266_bench_lose(); }
#else
static void meterBegin() {}
static void meterReset() {}
static void meterPrint() { Serial.println("meter: only on the ESP8266"); }
static bool loseNext() { return false; }
#endif

static void command(const char *c) {
  if (strncmp(c, "sim ", 4) == 0) {
    sim = strcmp(c + 4, "hold") == 0 ? SIM_HOLD : strcmp(c + 4, "swing") == 0 ? SIM_SWING : SIM_DRIFT;
    simFrom = millis();                        // starts over, so two runs see the same temperatures
    Serial.printf("@SIM %s\n", sim == SIM_HOLD ? "hold" : sim == SIM_SWING ? "swing" : "drift");
  } else if (strcmp(c, "meter") == 0) {
    meterPrint();
  } else if (strcmp(c, "reset") == 0) {
    meterReset();
    Serial.println("@RESET");
  } else if (strcmp(c, "lose") == 0) {
    Serial.println(loseNext() ? "@LOSE next" : "lose: not here, or not started");
  } else if (strcmp(c, "status") == 0) {
    printStatus();
  } else {
    Serial.println("sim hold|drift|swing | meter | reset | lose | status");
  }
}

static void readSerial() {
  static char line[24];
  static size_t n = 0;
  while (Serial.available() > 0) {
    const char ch = (char)Serial.read();
    if (ch != '\n' && ch != '\r') {
      if (n < sizeof line - 1) line[n++] = ch;
    } else if (n > 0) {
      line[n] = '\0';
      n = 0;
      command(line);
    }
  }
}

void setup() {
  Serial.begin(115200);
  WiFi.begin("rede", "senha");
  meterBegin();
  simFrom = millis();
  publishState(millis());                      // before begin: the first connection already announces the contract
  DevUI.onMessage(onMessage);
  devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
  const DevUIBundle ui = DEVUI_BUNDLE;
  cfg.bundle = ui.bundle;
  cfg.bundle_size = ui.bundle_size;
  cfg.manifest = ui.manifest;
  cfg.manifest_size = ui.manifest_size;
  cfg.fw_version = "1.0.0";
  cfg.project_key = PROJECT_KEY;
  DevUI.begin(cfg);
}

void loop() {
  readSerial();
  publishState(millis());
}
