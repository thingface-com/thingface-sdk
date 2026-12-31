// Um sensor de água, e o celular toca, também no silencioso, até alguém parar. Quando a pessoa para
// o alerta no celular, a placa fica sabendo e cala a sirene dela. ESP32 e ESP8266. O guia é "Recursos do celular"
// (docs/recursos-do-celular.md).
//
// Antes, o produto declara o recurso "alert" (no console ou com `devui phone push celular.json`), e a pessoa permite os
// alertas deste dispositivo no aplicativo. O alerta é para o que não pode esperar: 3 por hora e 10 por dia.
//
// Ligação: o sensor no GPIO 4 (D2 no NodeMCU), em LOW com água; a sirene no GPIO 5 (D1 no NodeMCU).
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <DevUI.h>

static const int SENSOR = 4;
static const int SIRENE = 5;
static const uint8_t TIPO_AGUA = 2;
static const uint32_t REPETE_MS = 60 * 60000;         // ainda molhado depois de uma hora: outro alerta
static const uint32_t TENTA_MS = 5000;

static bool molhado, falta;                           // falta: há um alerta que ainda não saiu
static uint32_t alertouEm, tentouEm;
static volatile bool parou;                           // o callback guarda, e o loop() trata

// No SDK (a task dele no ESP32; o loop() no ESP8266): só guarda e devolve.
void aoEvento(const devui_event_t *ev, void *) {
  if (ev->type == DEVUI_EV_PHONE && ev->phone->kind == DEVUI_PHONE_ALERT_STOPPED) parou = true;
}

void tentar() {
  tentouEm = millis();
  devui_err_t e = DevUI.notify("Vazamento na cozinha", TIPO_AGUA, DEVUI_ALERT);
  if (e == ESP_OK) {
    falta = false;
    alertouEm = millis();
    Serial.println("alerta enviado");
  } else if (e == ESP_ERR_NOT_SUPPORTED) {
    falta = false;
    alertouEm = millis();
    Serial.println("o produto não declara os alertas: só a sirene toca");
  }
  // sem conexão ou acima do limite: tenta de novo enquanto houver água
}

void setup() {
  Serial.begin(115200);
  pinMode(SENSOR, INPUT_PULLUP);
  pinMode(SIRENE, OUTPUT);
  digitalWrite(SIRENE, LOW);
  WiFi.begin("rede", "senha");
  DevUI.onEvent(aoEvento);
  devui_config_t cfg = DEVUI_CONFIG_DEFAULT();        // sem página: a placa só alerta
  cfg.fw_version = "1.0.0";
  cfg.options = DEVUI_OPT_PHONE;                      // sem isto, a nuvem não conta o que acontece no celular
  DevUI.begin(cfg);
}

void loop() {
  bool agora = digitalRead(SENSOR) == LOW;
  if (agora != molhado) {
    delay(200);                                       // um respingo não é um vazamento
    if ((digitalRead(SENSOR) == LOW) == agora) {
      molhado = agora;
      falta = molhado;
      tentouEm = millis() - TENTA_MS;
      digitalWrite(SIRENE, molhado ? HIGH : LOW);
    }
  }
  if (parou) {
    parou = false;
    digitalWrite(SIRENE, LOW);
    Serial.println("alguém parou o alerta no celular");
  }
  if (molhado && !falta && millis() - alertouEm >= REPETE_MS) {
    falta = true;
    digitalWrite(SIRENE, HIGH);
  }
  if (falta && millis() - tentouEm >= TENTA_MS) tentar();
  delay(10);
}
