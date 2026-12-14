# Exemplo "Hora local" (fuso da conta, T23.2)

A placa imprime a hora local **no fuso da conta dona dela**, sem nada de fuso no firmware. A nuvem manda as
preferências da conta (o fuso IANA, a regra POSIX dele e o idioma) a cada conexão com dono e de novo quando o dono as
troca no portal (`devui.1` §13l, P83). O SDK as guarda na NVS e, por padrão, aplica a regra com `setenv("TZ", …)` e
`tzset()`: daí em diante, `localtime()` e `strftime()` já saem no fuso da conta. O app só fica sabendo
(`DEVUI_EV_PREFS`) e, se quiser, lê as três com `devui_get_prefs()`.

## O que ele faz

1. Entra no Wi-Fi (o de `examples/comum`) e na nuvem.
2. No começo, mostra o fuso que a NVS guardou de uma conexão anterior: sem nuvem, a placa já sai no fuso da conta.
3. A cada `DEVUI_EV_PREFS` (a primeira vez, ou o dono trocou o fuso ou o idioma no portal), imprime o fuso e a hora:

   ```
   I (5230) hora: fuso da conta: America/Sao_Paulo (regra <-03>3), idioma pt-BR
   I (5240) hora: hora local: 2026-11-10 09:00:00 -0300 dst=0 (America/Sao_Paulo, idioma pt-BR)
   ```

4. Imprime a hora local a cada `HORA_INTERVALO_S` segundos (60, no menuconfig).

O relógio é o que o SDK acerta pela hora da nuvem (`DEVUI_EV_CLOCK_SET`), ou o SNTP do app. Quem opera a placa por
convite vê, na interface, o próprio fuso; a placa segue sempre o da conta **dona**. Quando a placa fica sem dono
(desvínculo, revenda) ou passa por `devui_factory_reset()`, o SDK apaga as preferências e o `TZ` volta ao do firmware
(`DEVUI_EV_PREFS` com `prefs` NULL).

## Desligar o fuso automático

`devui_config_t.manual_tz = true`: o SDK nunca mexe no `TZ`, e o app faz o que quiser com `devui_prefs_t.posix_tz`
(um fuso próprio do produto, um menu na tela).

Uma regra que a newlib do ESP-IDF lê errado não é aplicada: medido em placa (ESP32-S3, IDF 5.5.5, todas as
transições de 2027 contra a tzdata 2026f), as horas de transição acima de 24 (`/26` de Asia/Jerusalem, `/50` de
Asia/Gaza) saem certas, e a hora com sinal (`/-1` de America/Nuuk) sai errada. Para um fuso assim, o `TZ` fica o do
firmware (UTC, se ele não tem um) e um aviso vai para o log; as preferências chegam ao app do mesmo jeito.

## Em teste, sem nuvem

`sdkconfig.teste` (os ganchos de teste do SDK, sem rede; nunca num produto) troca a nuvem por um console na serial:
`prefs <time_zone> <posix_tz> <locale>` entrega um `PREFS` ao SDK como se viesse da nuvem (`devui_test_prefs`: a mesma
conferência, a mesma NVS, o mesmo `TZ`), `quando <segundos desde 1970>` responde a hora local daquele instante e
`fuso` diz o que está guardado e o `TZ` em vigor. A chave do SDK já precisa existir na placa (sem rádio, ela não nasce).

```
cd examples/hora-local
idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.teste" set-target esp32s3 build flash
python ../../tools/hora_local_teste.py PORT
```

O `tools/hora_local_teste.py` confere 10 fusos em todas as transições do ano contra o `zoneinfo` do Python (com o
pacote `tzdata` onde o sistema não tem a base), o controle (um `POSIX_TZ` malformado é recusado e o fuso de antes
fica) e o fuso guardado depois de um reset.

## Compilar

```
cd examples/hora-local
idf.py set-target esp32s3
idf.py build flash monitor
```

O Wi-Fi vem do menuconfig (`devui examples: network and gateway`), ou de um `sdkconfig.local` que o git ignora (um
gateway de teste, só no build de desenvolvimento do serviço, com o `sdkconfig.dev`); o intervalo, de `devui example: the local time`.
