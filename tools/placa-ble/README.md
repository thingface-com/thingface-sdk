# Placa Bluetooth de prova

Prova o `tf.phone.ble` de ponta a ponta: uma ESP32 faz o papel do aparelho Bluetooth (a balança, a fechadura), e uma página fala com ela
pelo celular, dentro do aplicativo do ThingFace. Use quando mudar o Bluetooth na lib, no aplicativo ou no contrato (`recursos-1`, §5.5).

| Pasta | O que é |
|---|---|
| `equipamento/` | o firmware da placa (Arduino, core 3.3.12, sem o SDK e sem Wi-Fi): um serviço com leitura, escrita e notificação, e outro que o produto não declara |
| `web/` | a página: `prova.js` tem os passos, e `pagina.js`, os botões |
| `celular.json` | o que o produto declara |

`tests/test_placa_ble.mjs` roda os mesmos passos contra uma placa de mentira, com um defeito de cada vez.

## O serviço

`7f0a0001-5b1d-4c0e-9a53-2f6d1c7e8b10`. As características mudam só o fim do primeiro grupo:

| Característica | Aceita | O que faz |
|---|---|---|
| `7f0a0002` | ler, escrever | devolve o que foi escrito, até 512 bytes |
| `7f0a0003` | ler, ouvir | um contador de 32 bits: 1, 2, 3… |
| `7f0a0004` | escrever | `01 n`: n avisos por segundo, de 0 a 200, do 1 de novo. `02`: a placa encerra a conexão |

O segundo serviço é o `7f0a0101`, com a característica `7f0a0102`. O aplicativo tem de recusar os pedidos a ele.

## Montar

1. Compile e grave o `equipamento/` numa ESP32, S3, C3 ou C6:

   ```sh
   arduino-cli compile -b esp32:esp32:esp32 tools/placa-ble/equipamento
   arduino-cli upload -b esp32:esp32:esp32 -p <porta> tools/placa-ble/equipamento
   ```

   Na serial, a 115200, aparece `@ pronto TF-Prova-XXXX`. No S3, no C3 e no C6 pela USB nativa, some `:CDCOnBoot=cdc` ao nome da placa.
2. Declare o Bluetooth no produto do dispositivo que vai mostrar a página: `python tools/devui.py phone push tools/placa-ble/celular.json
   --project-key pk_...`. O `push` troca a declaração inteira. Se o produto já declara outros recursos, junte o `ble` ao arquivo dele.
3. Ponha a `web/` como a interface desse dispositivo. Ele pode ser outra placa, ou uma simulada: a página não fala com ele.

## Provar

No aplicativo, abra o dispositivo, toque em **Escolher a placa**, permita e escolha a `TF-Prova-XXXX`. Depois, **Conferir tudo**: são 13 passos, em
cerca de 20 segundos, e a página diz qual falhou. A serial da placa mostra o outro lado: `@ conectado`, `@ escrita 512`, `@ ritmo 10`.

O que os passos não alcançam se prova à mão, com **Conectar e ouvir** e o contador andando:

- sair da tela, bloquear o celular ou desligar o Bluetooth encerra a conexão, e a serial diz `@ desconectado`;
- tirar a placa da energia mostra "A conexão acabou" na página;
- com o aplicativo aberto noutro dispositivo, a lista não oferece a placa se o produto dele não declara o serviço.

No simulador da lib a página abre e a escolha funciona, mas "Conferir tudo" reprova: o aparelho simulado só devolve o que se escreve nele.
