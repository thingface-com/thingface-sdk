// Uma caixa de remédios que põe os horários dela no celular. O alarme toca na hora mesmo com a placa
// desligada e o celular sem internet. ESP32 e ESP8266. O guia é "Recursos do celular" (docs/recursos-do-celular.md).
//
// Antes, o produto declara o recurso "alarm" (no console ou com `devui phone push celular.json`), e a pessoa permite os
// alarmes deste dispositivo no aplicativo.
//
// A placa manda a lista inteira de uma vez, e ela toma o lugar da anterior. Com a etiqueta, a placa que reinicia não manda
// de novo a lista que já está em vigor: troque a etiqueta sempre que mudar um alarme. O LED acende enquanto um deles toca.
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <DevUI.h>

#ifdef LED_BUILTIN
static const int LED = LED_BUILTIN;                   // em muitas placas ele acende em LOW
#else
static const int LED = 2;
#endif
static const uint8_t TODO_DIA = 0x7F, DIAS_UTEIS = 0x1F;  // bit 0 segunda, até o bit 6 domingo

struct Horario {
  const char *id, *texto, *nota;
  uint8_t hora, minuto, dias;
};
static const Horario HORARIOS[] = {
  {"manha", "Remédio da manhã", "1 comprimido, com água", 8, 0, TODO_DIA},
  {"almoco", "Vitamina", nullptr, 12, 30, DIAS_UTEIS},
  {"noite", "Remédio da noite", "Meio comprimido", 21, 0, TODO_DIA},
};
static const uint16_t QUANTOS = sizeof HORARIOS / sizeof HORARIOS[0];
static const char *ETIQUETA = "remedios-1";

static bool pronta;                                   // a lista está em vigor, ou não adianta insistir
static bool enviando;
static uint32_t tentouEm, esperar;
static volatile bool chegou, mudou, conferir;         // os callbacks guardam, e o loop() trata
static volatile uint8_t resultado, oQue;
static volatile bool foiAgora;
static volatile uint32_t celulares, espera;
static volatile uint16_t recusado;
static char qual[17];

// O SDK pede um alarme de cada vez, na ordem, e pode pedir o mesmo duas vezes: responda sempre igual.
bool alarme(uint16_t i, devui_alarm_t *a, void *) {
  const Horario &h = HORARIOS[i];
  a->id = h.id;
  a->text = h.texto;
  a->note = h.nota;
  a->hour = h.hora;
  a->minute = h.minuto;
  a->days = h.dias;                                   // um alarme de uma vez só: a->at, em segundos desde 1970, no lugar destes
  return true;
}

// Os dois no SDK (a task dele no ESP32; o loop() no ESP8266): só guardam e devolvem.
void aoResultado(const devui_alarms_result_t *r, void *) {
  resultado = r->status;
  foiAgora = r->sent;
  celulares = r->phones;
  recusado = r->bad;
  espera = r->retry_after_ms;
  chegou = true;
}
void aoEvento(const devui_event_t *ev, void *) {
  // a lista é do dono: um dono novo começa sem ela. Conferir a cada conexão custa um pedido pequeno
  if (ev->type == DEVUI_EV_ONLINE || ev->type == DEVUI_EV_PAIRED || ev->type == DEVUI_EV_OWNER_CHANGED) conferir = true;
  if (ev->type != DEVUI_EV_PHONE || ev->phone->alarm == nullptr) return;
  strlcpy(qual, ev->phone->alarm, sizeof qual);
  oQue = ev->phone->kind;
  mudou = true;
}

void setup() {
  Serial.begin(115200);
  pinMode(LED, OUTPUT);
  WiFi.begin("rede", "senha");
  DevUI.onEvent(aoEvento);
  devui_config_t cfg = DEVUI_CONFIG_DEFAULT();        // sem página: a placa só manda os alarmes
  cfg.fw_version = "1.0.0";
  cfg.options = DEVUI_OPT_PHONE;                      // sem isto, a nuvem não conta o que acontece no celular
  DevUI.begin(cfg);
}

void loop() {
  if (conferir && !enviando) {
    conferir = false;
    pronta = false;
    esperar = 0;
  }
  if (!pronta && !enviando && DevUI.status() == DEVUI_STATUS_ONLINE && millis() - tentouEm >= esperar) {
    tentouEm = millis();
    esperar = 10000;
    enviando = DevUI.alarmsSet(QUANTOS, ETIQUETA, alarme, aoResultado) == ESP_OK;
  }
  if (chegou) {
    chegou = false;
    enviando = false;
    if (resultado == DEVUI_DB_OK) {
      pronta = true;
      if (foiAgora) Serial.printf("lista enviada a %lu celular(es)\n", (unsigned long)celulares);
      else Serial.println("a lista em vigor já é esta");
    } else if (resultado == DEVUI_DB_INVALID) {
      pronta = true;                                  // insistir daria no mesmo
      if (recusado != DEVUI_ALARMS_NONE) Serial.printf("o alarme %u está fora das regras\n", recusado);
      else Serial.println("a nuvem não aceitou a lista");
    } else {
      esperar = espera > 60000 ? espera : 60000;      // sem dono ainda, limite ou sem resposta: mais tarde
      Serial.printf("lista não enviada (%u): tenta em %lu s\n", resultado, (unsigned long)(esperar / 1000));
    }
  }
  if (mudou) {
    mudou = false;
    digitalWrite(LED, oQue == DEVUI_PHONE_ALARM_RANG ? HIGH : LOW);
    Serial.printf("%s: %s\n", qual, oQue == DEVUI_PHONE_ALARM_RANG ? "tocou" : oQue == DEVUI_PHONE_ALARM_STOPPED ? "parou" : "soneca");
  }
  delay(10);
}
