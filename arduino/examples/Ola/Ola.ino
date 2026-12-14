// The "Olá" example in Arduino (F2 T12.1): the same page, the same messages and the same rules as examples/ola of
// the SDK (ESP-IDF). The page sends a name; the board answers "Olá, <nome>!" to every tab, and the page shows the
// three levels at which it learns that a message got through (D8; devui.js):
//
//   send(m)                    the relay took it: the board may not even be online;
//   send(m, {ack: 'device'})   the SDK of the board got it, and onMsg returned: the sketch has not applied it yet;
//   request(m)                 the sketch applied it and answered (DevUI.reply): only this one is "done".
//
// The state is absolute (D20): the whole of it, marked as state, to a tab as it opens and to all after each change.
// The callbacks run in the SDK's task: they only copy and queue (never block); loop() applies, answers and sends.
// DevUI.begin puts the pairing code on the serial by itself.

#include <WiFi.h>
#include <DevUI.h>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "devui_bundle.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "json_campos.h"

static const unsigned NOME_MAX_CHARS = 32;   // the page's limit too (web/index.html)
static const size_t NOME_CAP = 129;          // 32 code points of up to 4 bytes of UTF-8, and the NUL
static const size_t MSG_CAP = 256;           // a bigger message is refused, never cut
static const uint32_t MSG_MAX_AGE_MS = 10000; // the lib's TIMEOUT: a message older than this is dropped

struct Item {
  bool isMsg;
  uint8_t ev;      // event: devui_event_type_t
  uint8_t flags;   // message: DEVUI_TEXT, DEVUI_ACK_REQ, DEVUI_REQUEST
  uint16_t session;
  uint16_t len;    // message: its bytes in data, or MSG_CAP + 1 when it did not fit
  uint32_t id;     // message: DevUI.reply needs session, id, flags and conn
  uint32_t conn;
  uint32_t gen;    // message: the sketch's count of connections when it came
  uint32_t atMs;
  uint8_t data[MSG_CAP];
};

static QueueHandle_t queue;
static std::atomic<unsigned> dropped{0};
static std::atomic<unsigned> gen{0};  // +1 at each OFFLINE, from the event callback

// The state, loop()'s alone.
static char nome[NOME_CAP] = "mundo";
static unsigned vezes = 0;
static bool resend = false;  // the last state did not go (queue full, quota): to every tab again, later
static char json[768];
static Item item;            // loop()'s copy of what it takes from the queue

// millis() is an unsigned long: 32 bits here, so the differences below wrap as they should
static uint32_t nowMs() { return (uint32_t)millis(); }

static void post(const Item &it) {
  if (xQueueSend(queue, &it, 0) != pdTRUE) dropped++;  // a request lost here ends in the page's TIMEOUT
}

// The SDK's task: copy, queue, return. With ack: 'device', the SDK sends the ACK when this returns.
static void onMsg(const devui_msg_t *m, void *) {
  static Item it;  // the SDK's task only: off its stack
  memset(&it, 0, offsetof(Item, data));
  it.isMsg = true, it.flags = m->flags, it.session = m->session, it.id = m->id, it.conn = m->conn;
  it.gen = gen.load(), it.atMs = nowMs();
  if (m->len <= sizeof it.data) {
    memcpy(it.data, m->data, m->len);
    it.len = (uint16_t)m->len;
  } else {
    it.len = (uint16_t)(MSG_CAP + 1);
  }
  post(it);
}

static void onEvent(const devui_event_t *ev, void *) {
  static Item it;
  memset(&it, 0, offsetof(Item, data));
  it.ev = (uint8_t)ev->type, it.session = ev->session, it.atMs = nowMs();
  if (ev->type == DEVUI_EV_OFFLINE) gen++;  // the requests still queued were of the connection that ended
  if (ev->type == DEVUI_EV_OFFLINE || ev->type == DEVUI_EV_SESSION_OPEN || ev->type == DEVUI_EV_TX_READY) post(it);
}

// The whole state as JSON, in json: its length, or -1 when it does not fit.
static int stateJson(bool replyOk) {
  char esc[2 * NOME_CAP];  // the name has no control character: escaping at most doubles it
  if (jc_escape(esc, sizeof esc, nome) >= sizeof esc) return -1;
  int n = snprintf(json, sizeof json, "{%s\"nome\":\"%s\",\"saudacao\":\"Olá, %s!\",\"vezes\":%u}",
                   replyOk ? "\"ok\":true," : "", esc, esc, vezes);
  return n > 0 && (size_t)n < sizeof json ? n : -1;
}

// The whole state to one tab (as it opens) or to all (DEVUI_ALL, after a change), marked as state (D20).
static void tell(uint16_t session) {
  int n = stateJson(false);
  devui_err_t r = n < 0 ? ESP_ERR_INVALID_SIZE : DevUI.send(session, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
  if (r == ESP_OK) {
    resend = resend && session != DEVUI_ALL;
  } else if (r == ESP_ERR_NO_MEM || r == DEVUI_ERR_OVER_QUOTA) {
    resend = true;  // the latest state to all after DEVUI_EV_TX_READY, or in a second (the quota)
  } else if (r != ESP_ERR_INVALID_STATE) {  // offline is no error: each tab gets the state as it opens again
    Serial.printf("ola: DevUI.send: %s\n", esp_err_to_name(r));
  }
}

static void answer(const Item &it, const char *text, size_t len) {
  // DevUI.reply needs the request's session, id, flags and conn: the copy the callback made
  devui_msg_t req = {};
  req.session = it.session, req.id = it.id, req.flags = it.flags, req.conn = it.conn;
  devui_err_t r = DevUI.reply(&req, text, len);
  if (r == DEVUI_ERR_STALE_REQUEST) {  // its connection ended: the page already failed it with OFFLINE
    Serial.printf("ola: resposta descartada: a conexão do pedido já caiu\n");
  } else if (r != ESP_OK) {
    Serial.printf("ola: DevUI.reply: %s\n", esp_err_to_name(r));
  }
}

static void refuse(const Item &it, const char *why) {
  char b[96];
  int n = snprintf(b, sizeof b, "{\"ok\":false,\"erro\":\"%s\"}", why);
  Serial.printf("ola: mensagem recusada: %s\n", why);
  if ((it.flags & DEVUI_REQUEST) && n > 0) answer(it, b, (size_t)n);
}

static void onMessage(const Item &it) {
  char novo[NOME_CAP];
  bool request = (it.flags & DEVUI_REQUEST) != 0;
  if (request && it.gen != gen.load()) {  // the page got OFFLINE for it: applying it now would be a command run late
    Serial.printf("ola: pedido da sessão %u descartado: a conexão dele caiu\n", (unsigned)it.session);
    return;
  }
  if (nowMs() - it.atMs > MSG_MAX_AGE_MS) {  // the page gave up on it (TIMEOUT)
    Serial.printf("ola: mensagem da sessão %u descartada: esperou demais na fila\n", (unsigned)it.session);
    return;
  }
  if (it.len > MSG_CAP) {
    refuse(it, "mensagem grande demais");
    return;
  }
  int r = jc_string(it.data, it.len, "nome", novo, sizeof novo);
  int chars = r >= 0 ? jc_utf8_chars(novo) : -1;
  if (chars < 1 || chars > (int)NOME_MAX_CHARS) {
    refuse(it, "o nome tem de 1 a 32 caracteres, sem controle");
    return;
  }
  strcpy(nome, novo);
  vezes++;
  Serial.printf("ola: Olá, %s! (vez %u)\n", nome, vezes);
  if (request) {
    int n = stateJson(true);
    if (n > 0) answer(it, json, (size_t)n);
  }
  tell(DEVUI_ALL);  // every tab sees the new state, the one that asked included
}

void setup() {
  Serial.begin(115200);
  queue = xQueueCreate(8, sizeof(Item));
  WiFi.setAutoReconnect(true);  // the Wi-Fi is the sketch's; the SDK reconnects to the cloud by itself
  WiFi.begin("rede", "senha");  // before DevUI.begin: the key is born with the radio on (scope §6.12)
  DevUI.onMessage(onMsg);
  DevUI.onEvent(onEvent);
  devui_err_t r = DevUI.begin(DEVUI_BUNDLE, "1.0.0");  // 1st boot: makes the key and puts the pairing code on the serial
  Serial.printf("ola: DevUI.begin: %s, device_id %s\n", esp_err_to_name(r), DevUI.deviceId());
}

void loop() {
  if (queue != NULL && xQueueReceive(queue, &item, pdMS_TO_TICKS(1000)) == pdTRUE) {
    if (item.isMsg) {
      onMessage(item);
    } else if (item.ev == DEVUI_EV_SESSION_OPEN) {  // a tab opened, or came back after a reconnection
      tell(item.session);
    } else if (item.ev == DEVUI_EV_OFFLINE) {
      resend = false;
    }
  }
  if (resend && DevUI.status() == DEVUI_STATUS_ONLINE) tell(DEVUI_ALL);  // after TX_READY, or a second later
  static unsigned seen = 0;
  if (dropped.load() != seen) {
    seen = dropped.load();
    Serial.printf("ola: %u itens descartados com a fila cheia até agora\n", seen);
  }
}
