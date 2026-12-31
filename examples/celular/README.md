# Exemplo "Recursos do celular"

Uma interface que usa o celular da pessoa: cria um alarme, lê a localização, abre o pedido de socorro e lê uma balança Bluetooth. Cada recurso
está num arquivo só, para copiar. Não precisa de placa nem de celular: roda no computador, com os dois simulados. O guia é
[Recursos do celular](../../docs/recursos-do-celular.md).

## Os arquivos

| Arquivo | O que mostra |
|---|---|
| `celular.json` | o que o produto declara, para o `devui phone push` |
| `web/celular.js` | a conexão, mostrar cada parte só onde o recurso existe, pedir a permissão e o que dizer quando não dá |
| `web/alarme.js` | um alarme de todo dia, ligar e desligar |
| `web/localizacao.js` | uma leitura da localização, mostrada na página e mandada à placa |
| `web/socorro.js` | abrir a tela de socorro do aplicativo |
| `web/bluetooth.js` | escolher a balança, conectar, ouvir o peso e perceber que a conexão caiu |
| `device.mjs` | a placa do simulador: a lista de alarmes dela, um aviso e um alerta |

O que é da placa está em três sketches, para o ESP32 e o ESP8266:
[`AvisoNoCelular`](../../arduino/examples/AvisoNoCelular/AvisoNoCelular.ino),
[`AlertaNoCelular`](../../arduino/examples/AlertaNoCelular/AlertaNoCelular.ino) e
[`AlarmesDaPlaca`](../../arduino/examples/AlarmesDaPlaca/AlarmesDaPlaca.ino).

## Rodar

Com o simulador da [biblioteca da página](https://github.com/thingface-com/thingface-js) (Node.js 24 ou mais novo):

```sh
git clone https://github.com/thingface-com/thingface-sdk
git clone https://github.com/thingface-com/thingface-js
cd thingface-js
npm ci
npm run sim -- ../thingface-sdk/examples/celular/web --device ../thingface-sdk/examples/celular/device.mjs \
  --phone notice=granted,alert=granted,alarm,location,sos,ble
```

Abra `http://127.0.0.1:8787/`. À esquerda está a interface; à direita, em "celular", o que aparece na tela do celular:

1. Toque em **Ligar** e permita. O alarme da interface e os da placa aparecem à direita. O botão "tocar" faz cada um tocar.
2. Cinco segundos depois de abrir, chega o aviso do portão. Dez segundos depois, o alerta da água, até você tocar em "parar".
3. Conecte a balança. Ela é simulada e não manda peso; "derrubar o Bluetooth" mostra o que a página diz quando ela some.
4. Em "celular", troque um recurso para `denied` ou "não declarado" e veja a página mudar.

## As mensagens

Da página para a placa, só uma: `{"local":{"lat":-23.55052,"lon":-46.633308}}`, depois de a pessoa tocar em "Usar a posição do celular". Os alarmes,
o socorro e o Bluetooth não passam pela placa.
