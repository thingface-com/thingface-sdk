// "Chamar outro dispositivo" (F3 B18, etapa 4): esta placa aperta o botão de outro dispositivo pela própria conexão
// com a nuvem, sem segunda conexão TLS e sem chave no firmware. O dono liga as duas no portal, na página desta placa
// ("Ligar a outro dispositivo"), com um apelido (portao) e um papel; o sketch só conhece o apelido. O mesmo exemplo em
// ESP-IDF: examples/chamar-outro. ESP32 e ESP8266.
//
// Cada aperto do botão (o BOOT/FLASH, GPIO 0) manda {"acao":"pulso","nonce":"<16 hex>"} e imprime o que voltou. Depois
// de sem_resposta ou offline (a outra placa PODE ter feito) ou de uma chamada que não saiu, o próximo aperto repete o
// mesmo nonce.
// A placa também atende as chamadas das outras: uma sessão de outro dispositivo recebe {"ok":true}.
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <DevUI.h>

static const char *APELIDO = "portao";
static const int BOTAO = 0;

static char nonce[17];
static bool repetir;                  // a última pode ter rodado, ou não saiu: a próxima repete o nonce
static volatile bool chegou;          // o callback guardou um resultado para o loop() imprimir
static devui_call_result_t resultado; // só status, retry_after_ms e o texto copiado valem fora do callback
static char resposta[128];

// No SDK (a task dele no ESP32; o loop() no ESP8266): copia o que vale e devolve.
void aoResultado(const devui_call_result_t *r, void *) {
  resultado = *r;
  size_t n = r->len < sizeof resposta - 1 ? r->len : sizeof resposta - 1;
  memcpy(resposta, r->data, n);
  resposta[n] = '\0';
  chegou = true;
}

// As chamadas das outras placas: só a de outro dispositivo é atendida aqui.
void aoMensagem(const devui_msg_t *m, void *) {
  devui_session_info_t info;
  if (!(m->flags & DEVUI_REQUEST) || DevUI.sessionInfo(m->session, &info) != ESP_OK) return;
  if (info.kind == DEVUI_SESSION_DEVICE) {
    DevUI.reply(m, "{\"ok\":true}", 11);
  } else {
    DevUI.reply(m, "{\"erro\":\"so_dispositivos\"}", 26);
  }
}

void chamar() {
  if (!repetir) {
    for (int i = 0; i < 16; i++) nonce[i] = "0123456789abcdef"[random(16)];
    nonce[16] = '\0';
  }
  char payload[64];
  int n = snprintf(payload, sizeof payload, "{\"acao\":\"pulso\",\"nonce\":\"%s\"}", nonce);
  devui_err_t e = DevUI.call(APELIDO, payload, n, aoResultado);
  if (e != ESP_OK) {
    Serial.printf("chamada recusada aqui: %s\n", esp_err_to_name(e));
    return;
  }
  Serial.printf("chamando %s: %s\n", APELIDO, payload);
}

void setup() {
  Serial.begin(115200);
  pinMode(BOTAO, INPUT_PULLUP);
  WiFi.begin("rede", "senha");
  DevUI.onMessage(aoMensagem);
  static const DevUIBundle semUI = {nullptr, 0, nullptr, 0, nullptr};  // sem página: a placa só chama e atende
  DevUI.begin(semUI, "1.0.0");
}

void loop() {
  if (chegou) {
    chegou = false;
    repetir = resultado.status == DEVUI_CALL_NO_REPLY || resultado.status == DEVUI_CALL_OFFLINE ||
              resultado.status == DEVUI_CALL_NOT_SENT;
    if (resultado.status == DEVUI_CALL_OK) {
      Serial.printf("%s respondeu: %s\n", APELIDO, resposta);
    } else if (resultado.status == DEVUI_CALL_LIMIT) {
      Serial.printf("limite: espere %lu ms\n", (unsigned long)resultado.retry_after_ms);
    } else {
      Serial.printf("sem resposta de %s: status %u%s\n", APELIDO, resultado.status,
                    repetir ? " (o próximo aperto repete o nonce)" : "");
    }
  }
  if (digitalRead(BOTAO) == LOW) {
    delay(30);
    if (digitalRead(BOTAO) == LOW) {
      chamar();
      while (digitalRead(BOTAO) == LOW) delay(20);
    }
  }
  delay(10);
}
