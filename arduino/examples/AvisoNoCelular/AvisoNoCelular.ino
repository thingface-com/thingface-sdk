// Um contato no portão, e o celular avisa quando ele abre e quando fica aberto por 10 minutos, com ou sem a interface
// aberta. ESP32 e ESP8266. O guia é "Recursos do celular" (docs/recursos-do-celular.md).
//
// Antes, o produto declara o recurso "notice" (no console ou com `devui phone push celular.json`), e a pessoa permite os
// avisos deste dispositivo no aplicativo. Sem a declaração, DevUI.notify responde ESP_ERR_NOT_SUPPORTED.
//
// Ligação: o contato entre o GPIO 4 (D2 no NodeMCU) e o GND, fechado com o portão fechado.
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <DevUI.h>

static const int CONTATO = 4;
static const uint8_t TIPO_PORTAO = 1;                 // o aviso novo toma o lugar do último deste tipo
static const uint32_t ABERTO_DEMAIS_MS = 10 * 60000;
static const uint32_t DESISTE_MS = 5 * 60000;         // "o portão abriu" de uma hora atrás só confunde

static bool aberto, demorou;
static uint32_t abriuEm;
static const char *aviso;                             // o que ainda não saiu
static uint32_t avisoDesde, tentouEm;

void avisar(const char *texto) {
  aviso = texto;
  avisoDesde = millis();
  tentouEm = avisoDesde - 5000;                       // tenta já
}

void tentar() {
  tentouEm = millis();
  devui_err_t e = DevUI.notify(aviso, TIPO_PORTAO);
  if (e == ESP_ERR_INVALID_STATE || e == ESP_ERR_NO_MEM) return;  // sem conexão, ou sem espaço agora: tenta de novo
  if (e == ESP_OK) {
    Serial.printf("enviado: %s\n", aviso);
  } else if (e == ESP_ERR_NOT_SUPPORTED) {
    Serial.println("o produto não declara os avisos");
  } else if (e == DEVUI_ERR_OVER_QUOTA) {
    Serial.println("avisos demais: este ficou de fora");
  } else {
    Serial.printf("aviso recusado aqui: %s\n", esp_err_to_name(e));
  }
  aviso = nullptr;
}

void setup() {
  Serial.begin(115200);
  pinMode(CONTATO, INPUT_PULLUP);
  delay(10);
  aberto = digitalRead(CONTATO) == HIGH;              // já estava aberto: a placa que reinicia não avisa que ele abriu
  abriuEm = millis();
  WiFi.begin("rede", "senha");
  static const DevUIBundle semUI = {nullptr, 0, nullptr, 0, nullptr};  // sem página: a placa só avisa
  DevUI.begin(semUI, "1.0.0");
}

void loop() {
  bool agora = digitalRead(CONTATO) == HIGH;
  if (agora != aberto) {
    delay(50);                                        // o contato treme ao abrir e ao fechar
    if ((digitalRead(CONTATO) == HIGH) == agora) {
      aberto = agora;
      demorou = false;
      abriuEm = millis();
      if (aberto) avisar("O portão abriu");
      else aviso = nullptr;                           // fechou antes de o aviso sair: não é mais verdade
    }
  }
  if (aberto && !demorou && millis() - abriuEm >= ABERTO_DEMAIS_MS) {
    demorou = true;
    avisar("O portão está aberto há 10 minutos");
  }
  if (aviso != nullptr && millis() - avisoDesde >= DESISTE_MS) aviso = nullptr;
  if (aviso != nullptr && millis() - tentouEm >= 5000) tentar();
  delay(10);
}
