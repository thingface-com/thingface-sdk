# QR na tela

O QR da rede da placa e, depois, o do link de pareamento, desenhados numa tela TFT com a matriz do `devui_qr`
(`DevUIQr.h`). Precisa da biblioteca TFT_eSPI configurada para a tela da placa (o `User_Setup` dela); a CYD
(ESP32-2432S028) é uma dessas placas.

As duas regras de um QR que o celular lê de primeira: cada módulo com um número inteiro de pixels (nunca uma escala
fracionária) e uma margem clara em volta. Um produto com LVGL pode usar o `lv_qrcode` dele com os mesmos dois textos
([Wi-Fi pelo celular](../../../docs/wifi-pelo-celular.md)).
