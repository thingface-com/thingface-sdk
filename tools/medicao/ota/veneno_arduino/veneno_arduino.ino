// O "veneno" do Arduino-ESP32 (T42.2): uma imagem que sobe, conecta e cai DEPOIS do boot (abort() VENENO_MS depois do
// setup(), antes dos 60 s da confirmação do SDK). É a prova da sobrescrita de verifyRollbackLater() pela biblioteca
// (arduino/src/devui_ota_arduino.c): o initArduino do core confirmaria a imagem no boot, antes do setup(), e um veneno
// que cai depois disso nunca voltaria.
//
//   com a biblioteca (o padrão): o core deixa a imagem PENDING_VERIFY (o registro devui.fw_pend do SDK), o abort()
//       reinicia a placa antes da confirmação, e o bootloader volta à imagem anterior; ela conta FW_STATUS revertida
//       (18, sem_confirmacao) e suspende a release.
//   -DVENENO_SEM_DEVUI (o controle): sem a biblioteca, o core confirma a imagem no boot, e a placa cai em laço no
//       veneno para sempre; só sai por cabo.
//
// Não faz parte do SDK publicado. Como compilar, publicar e o que olhar: ../README.md, "Provas em placa da E2".

#include <WiFi.h>

#include "esp_ota_ops.h"

#if !defined(VENENO_SEM_DEVUI)
#include <DevUI.h>
#include <DevUIOta.h>
#endif

#ifndef VENENO_MS
#define VENENO_MS 20000
#endif
#ifndef CHAVE_FIRMWARE
#define CHAVE_FIRMWARE ""
#endif

static const char *state_name(void) {
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) != ESP_OK) return "?";
  switch (st) {
    case ESP_OTA_IMG_PENDING_VERIFY: return "pendente";
    case ESP_OTA_IMG_VALID: return "valida";
    case ESP_OTA_IMG_NEW: return "nova";
    default: return "outro";
  }
}

void setup() {
  Serial.begin(115200);
  Serial.printf("VENENO|arduino|particao=%s|estado=%s|biblioteca=%s|cai em %u ms\n",
                esp_ota_get_running_partition()->label, state_name(),
#if defined(VENENO_SEM_DEVUI)
                "nao",
#else
                "sim",
#endif
                (unsigned)VENENO_MS);
  WiFi.begin("rede", "senha");
#if !defined(VENENO_SEM_DEVUI)
  // uma imagem do produto como as outras: o OTA e o SDK de pé (é o que tornaria a imagem "saudável" se não caísse)
  DevUIOta.begin(CHAVE_FIRMWARE);
  devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
  cfg.fw_version = "veneno";
  DevUI.begin(cfg);
#endif
}

void loop() {
  if (millis() >= VENENO_MS) {
    Serial.printf("VENENO|abort|estado=%s\n", state_name());
    Serial.flush();
    abort();
  }
  delay(100);
}
