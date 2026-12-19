// "Buscar pela nuvem" (spec devui-1 §13o): a placa lê um endereço da internet pela conexão que já tem com a nuvem, sem
// abrir um TLS próprio. Nenhum contexto TLS a mais, nenhum pacote de certificados: a RAM que um segundo TLS pediria
// fica livre (no ESP8266, um segundo TLS nem cabe).
//
// Antes, o fabricante declara o destino no produto, na aba "Acesso à internet pela nuvem" do console (ou com
// `devui fetch push destinos.json`), por exemplo:
//   [{"host":"outlook.office365.com","path_prefix":"/owa/calendar/","methods":["GET"],"max_bytes":131072,
//     "min_interval_s":60}]
// A placa só alcança o que está na lista; um endereço fora dela volta DEVUI_FETCH_FORBIDDEN.
//
// A cada 2 minutos, a placa pede o calendário com a marca (SHA-256) do que já tem: se nada mudou, a nuvem responde
// DEVUI_FETCH_SAME sem mandar o corpo, mesmo de um servidor que não tem ETag. O corpo chega em pedaços de ~1 KB, em
// ordem, direto ao callback: aqui só conta as linhas que começam com "SUMMARY:" (os eventos). ESP32 e ESP8266.
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <DevUI.h>

static const char *AGENDA = "https://outlook.office365.com/owa/calendar/SEU_LINK/calendar.ics";
static const uint32_t A_CADA_MS = 120000;

static uint8_t marca[32];             // o SHA-256 do último corpo lido inteiro
static bool temMarca;
static uint8_t marcaNova[32];         // a do corpo que está chegando
static volatile bool acabou;          // o callback guardou um desfecho para o loop() imprimir
static volatile uint8_t resultado;
static volatile uint16_t status;
static volatile uint32_t eventos, bytes, esperar; // o que o loop() imprime
static uint32_t contaEventos, contaBytes;         // o que o callback conta enquanto o corpo chega
static char linha[16];                // o começo da linha que está chegando
static size_t naLinha;
static uint32_t ultimo;
static bool pedindo;

// No SDK (a task dele no ESP32; o loop() no ESP8266): curto, sem Serial demorado.
void aoBuscar(const devui_fetch_event_t *e, void *) {
  if (e->kind == DEVUI_FETCH_HEAD) {
    status = e->status;
    contaEventos = 0;
    contaBytes = 0;
    naLinha = 0;
    if (e->tag != nullptr) memcpy(marcaNova, e->tag, 32);
  } else if (e->kind == DEVUI_FETCH_DATA) {
    contaBytes += e->len;
    for (size_t i = 0; i < e->len; i++) {
      char c = (char)e->data[i];
      if (c == '\n') {
        naLinha = 0;
        continue;
      }
      if (naLinha < sizeof linha) linha[naLinha] = c;
      naLinha++;
      if (naLinha == 8 && memcmp(linha, "SUMMARY:", 8) == 0) contaEventos++;
    }
  } else {
    eventos = contaEventos;
    bytes = contaBytes;
    resultado = e->result;
    esperar = e->retry_after_ms;
    if (e->result == DEVUI_FETCH_OK) {
      memcpy(marca, marcaNova, 32);  // só um corpo lido inteiro vira a marca do próximo pedido
      temMarca = true;
    }
    acabou = true;
  }
}

void buscar() {
  devui_err_t e = DevUI.fetchGet(AGENDA, aoBuscar, nullptr, temMarca ? marca : nullptr, 131072);
  if (e == ESP_OK) {
    pedindo = true;
  } else if (e == DEVUI_ERR_FETCH_OFF) {
    Serial.println("esta nuvem não faz requisições pela nuvem");
  } else {
    Serial.printf("pedido recusado aqui: %s\n", esp_err_to_name(e));
  }
}

void setup() {
  Serial.begin(115200);
  WiFi.begin("rede", "senha");
  static const DevUIBundle semUI = {nullptr, 0, nullptr, 0, nullptr};  // sem página: a placa só busca
  DevUI.begin(semUI, "1.0.0");
}

void loop() {
  if (acabou) {
    acabou = false;
    pedindo = false;
    switch (resultado) {
    case DEVUI_FETCH_OK:
      Serial.printf("agenda: HTTP %u, %lu bytes, %lu eventos\n", status, (unsigned long)bytes, (unsigned long)eventos);
      break;
    case DEVUI_FETCH_SAME:
      Serial.println("agenda: igual à última (nenhum byte veio)");
      break;
    case DEVUI_FETCH_FORBIDDEN:
      Serial.println("agenda: o endereço não está na lista do produto");
      break;
    default:
      Serial.printf("agenda: resultado %u, tente em %lu ms\n", resultado, (unsigned long)esperar);
    }
  }
  if (!pedindo && DevUI.status() == DEVUI_STATUS_ONLINE && (ultimo == 0 || millis() - ultimo >= A_CADA_MS)) {
    ultimo = millis();
    buscar();
  }
  delay(10);
}
