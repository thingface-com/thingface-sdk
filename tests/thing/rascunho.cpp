// ESP32 / ESP8266 (Arduino). Rascunho: nada disto existe ainda.
#include <ThingFace.h>
#include "casa.h"            // gerado a partir do esquema: o thing e os tipos das actions

const int LAMPADA = 4;       // saída analógica (PWM)
const int BOTAO_PORTAO = 14;

void setup()
{
  pinMode(LAMPADA, OUTPUT);
  pinMode(BOTAO_PORTAO, INPUT_PULLUP);

  thing.lampada.intensidade = 0;   // 0 é apagada, 255 é o máximo

  // ACTION, front -> placa: o que fazer quando o front chamar
  thing.on.portao.abrir = [](const PortaoAbrir& p) {
    abrirPorSegundos(p.tempo);
  };

  thing.begin();
}

void loop()
{
  // ESTADO, front -> placa: se o front mudou, a variável já está com o valor novo
  analogWrite(LAMPADA, thing.lampada.intensidade);

  // ESTADO, placa -> front: é só mudar a variável
  thing.temperatura = lerTemperatura();
  thing.portao.aberto = portaoEstaAberto();

  // ACTION, placa -> front: chama as telas abertas
  if (botaoApertado(BOTAO_PORTAO)) {
    abrirPorSegundos(5);
    thing.ui.portao.abrir({ tempo: 5 });
  }

  // manda o que mudou e recebe o que chegou
  thing.loop();
}
