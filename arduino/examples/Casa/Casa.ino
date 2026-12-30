// A casa do guia "O esquema": um termômetro, uma lâmpada com intensidade e um portão, no ESP32 e no ESP8266.
//
// O casa.json diz o que a placa tem e o que ela faz. Dele saem o casa.h, que este programa usa, e o web/casa.js, que a página
// usa: aqui você só muda variáveis e escreve a função do portão. O README.md diz como gravar e o que ligar em cada pino.
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <ThingFace.h>
#include "devui_bundle.h"  // gerado: a página da pasta web/
#include "casa.h"          // gerado: o casa.json

const int LAMPADA = 4;     // um LED com resistor de 220 ohms
const int PORTAO = 2;      // ligado enquanto o portão está aberto: num produto, o relé do motor
const int ENERGIA = 5;     // ligado ao GND, faz de conta que faltou energia no motor
#if defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32C6)
const int BOTAO = 9;       // o botão BOOT da placa
#else
const int BOTAO = 0;       // o botão BOOT (FLASH, na NodeMCU)
#endif

unsigned long abertoDesde = 0;
unsigned long abertoPor = 0;  // em ms; 0: fechado

bool temEnergia() {
  return digitalRead(ENERGIA) == HIGH;
}

void abrirPorSegundos(int segundos) {
  abertoDesde = millis();
  abertoPor = segundos * 1000UL;
}

bool portaoEstaAberto() {
  if (abertoPor != 0 && millis() - abertoDesde >= abertoPor) abertoPor = 0;
  return abertoPor != 0;
}

// Uma temperatura de mentira, que sobe e desce 2 graus em 10 minutos. Troque pela leitura do seu sensor; se ela falhar,
// devolva NAN, e a página mostra que não há valor.
float lerTemperatura() {
  return 23.0f + 2.0f * sinf(millis() * (2 * PI / 600000.0f));
}

// true uma vez a cada aperto
bool botaoApertado() {
  static int antes = HIGH;
  static unsigned long mudou = 0;
  const int agora = digitalRead(BOTAO);
  if (agora == antes || millis() - mudou < 30) return false;  // o contato treme por uns instantes
  antes = agora;
  mudou = millis();
  return agora == LOW;
}

void setup() {
  pinMode(LAMPADA, OUTPUT);
  pinMode(PORTAO, OUTPUT);
  pinMode(ENERGIA, INPUT_PULLUP);
  pinMode(BOTAO, INPUT_PULLUP);
#ifdef ESP8266
  analogWriteRange(255);      // o mesmo que no ESP32: de 0 a 255, como o campo do esquema
#endif
  WiFi.begin("rede", "senha");

  thing.on.portao.abrir = [](auto &p) {  // a página chamou
    if (!temEnergia()) return p.sem_energia;
    abrirPorSegundos(p.tempo);
    return p.ok;
  };
  thing.temperatura = lerTemperatura();
  thing.begin(DEVUI_BUNDLE);  // com um produto, para ter histórico e API: thing.begin(DEVUI_BUNDLE, "pk_...")
}

void loop() {
  analogWrite(LAMPADA, thing.lampada.intensidade);  // a página pode ter mudado
  thing.temperatura = lerTemperatura();
  thing.portao.aberto = portaoEstaAberto();
  digitalWrite(PORTAO, thing.portao.aberto ? HIGH : LOW);

  if (botaoApertado()) {
    abrirPorSegundos(5);
    thing.ui.portao.abrir({ tempo: 5 });  // avisa as telas abertas
  }
  thing.loop();
}
