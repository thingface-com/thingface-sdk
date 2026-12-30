/* What tests/thing/rascunho.cpp takes from the Arduino core and from its own program, only declared. */
#include <stdint.h>
#define OUTPUT 1
#define INPUT_PULLUP 2
void pinMode(uint8_t pin, uint8_t mode);
void analogWrite(uint8_t pin, int value);
void abrirPorSegundos(int segundos);
float lerTemperatura();
bool portaoEstaAberto();
bool botaoApertado(int pino);
