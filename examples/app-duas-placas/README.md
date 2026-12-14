# Exemplo "Duas placas" (aplicação de várias placas, F3 B10)

Uma página só que controla o LED de duas placas, cada uma ligada pelo dono dela a um apelido (`sala` e `varanda`). A
página não mora em placa nenhuma: é a interface de uma **aplicação** da conta, com endereço próprio, e fala com cada
placa por `app.device(apelido)`, com o mesmo `send`, `on('message')` e estado da página de uma placa. As placas rodam o
[exemplo do LED](../led/README.md), sem mudar nada nele.

## Como funciona

- O manifesto da aplicação declara os apelidos e o `project_key` do produto de cada um (`devices`). Uma placa só entra
  num apelido do produto declarado, e um apelido aceita uma placa por vez.
- Quem liga é o **dono de cada placa**, pela página do dispositivo no app ("Ligar a uma aplicação"), com o código da
  aplicação e o papel máximo que ela terá ali (operador ou leitor). Ligar pede o segundo fator dele. Ele revoga quando
  quiser, e desvincular, transferir ou resetar a placa desfaz a ligação.
- Na página, o papel em cada placa é o menor entre o da pessoa na aplicação e o teto que o dono da placa deu: um leitor
  vê o LED e não manda (`send` falha com `FORBIDDEN`). Um apelido sem placa ligada dá `null` em `app.device()`.

## As mensagens

As do exemplo do LED: a página manda o estado absoluto `{"led":true}` ou `{"led":false}` com `ack: 'device'`, e a
placa devolve o estado a todas as abas. A página diz "feito" só depois do ACK da placa.

## Passo a passo

1. Grave o [exemplo do LED](../led/README.md) nas duas placas, com o `project_key` do produto de cada uma
   (`CONFIG_EXAMPLE_PROJECT_KEY`), e pareie cada uma na conta do dono dela. As duas podem ser do mesmo produto.
2. Copie `devices.exemplo.json` para `devices.json` e troque os dois `project_key` pelos dos produtos das placas.
3. Empacote a página com os apelidos no manifesto, a partir da raiz do SDK:

   ```
   python tools/devui.py pack examples/app-duas-placas/web build/app-duas-placas --devices examples/app-duas-placas/devices.json
   ```

   Saem o `bundle.dvu` e o `bundle.manifest.json` com `"devices":{"sala":"pk_...","varanda":"pk_..."}`. O empacotador
   recusa um apelido fora da regra da nuvem (de 1 a 16 caracteres, minúsculas, dígitos, `-` e `_`, começando por
   letra), mais de 6 apelidos e um manifesto acima de 4096 B.
4. No console, em **Aplicações**, crie a aplicação e publique a interface: o contêiner (`bundle.dvu`) e o manifesto
   (`bundle.manifest.json`). Copie o **código da aplicação**.
5. No app, na página de cada placa, **Ligar a uma aplicação**: o código, o apelido (`sala` numa, `varanda` na outra) e
   o papel máximo.
6. Abra a aplicação (**Aplicações › Abrir**): as duas placas aparecem, cada uma com o LED e o botão "Alternar".

## O que olhar

- Os dois botões acendem e apagam o LED da placa certa, e o estado volta à página pelo ACK.
- Revogue a ligação de uma placa no app: o cartão dela passa a dizer "sem placa ligada" ao reabrir a página.
- Ligue uma placa como **leitor**: o botão dela fica desligado, e o LED continua a aparecer.
