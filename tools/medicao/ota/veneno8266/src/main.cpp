/* O "veneno" do ESP8266 (T37.5): cai no setup(), antes de qualquer conexão. Não faz parte do SDK publicado. */
#include <Arduino.h>

void setup()
{
    Serial.begin(115200);
    delay(200);
    Serial.println();
    Serial.println("VENENO|esp8266|panic de proposito no setup()");
    Serial.flush();
    *(volatile uint32_t *)0 = 0xDEADu; /* StoreProhibited: Exception (29) */
}

void loop()
{
}
