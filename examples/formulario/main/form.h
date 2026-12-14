/* The settings of the "Formulário" example (F2 T12.1) and the page's form, with no ESP-IDF header, so the PC tests it
 * (tests/test_form.c). The Arduino example carries a byte-for-byte copy (tests/test_examples.py). */
#ifndef FORM_H
#define FORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FORM_NOME_MAX_CHARS 32 /* the page's limits too (web/index.html) */
#define FORM_NOME_CAP 129      /* 32 code points of up to 4 bytes of UTF-8, and the NUL */
#define FORM_INTERVALO_MIN 1
#define FORM_INTERVALO_MAX 3600
#define FORM_LIMITE_MIN (-40)
#define FORM_LIMITE_MAX 125
#define FORM_ERROS_CAP 256 /* the JSON object of the errors of every field */

typedef struct {
    char nome[FORM_NOME_CAP]; /* the board's name, 1 to 32 characters, no control character */
    int32_t intervalo_s;      /* how often the board would read its sensor: 1 to 3600 s */
    int32_t limite_c;         /* the alarm's threshold: -40 to 125 °C */
    bool alarme;              /* the alarm on or off */
} form_config_t;

void form_defaults(form_config_t *c);
/* Whether every field is within its bounds (a copy loaded from the flash is checked with it). */
bool form_valid(const form_config_t *c);
/* The page's form, the whole of it ({"rev":N,"nome":"...","intervalo_s":N,"limite_c":N,"alarme":B}: absolute, never
 * one field alone). 0 with *out and *rev set; or the number of bad fields, with erros holding the JSON object that
 * names each one ({"intervalo_s":"de 1 a 3600"}) and *out untouched. Data that is not one JSON object is one error,
 * under "mensagem". */
int form_parse(const uint8_t *data, size_t len, form_config_t *out, long *rev, char *erros, size_t cap);
/* The state the board sends ({"config":{...},"rev":N}): its length, or -1 when it does not fit cap. */
int form_state_json(const form_config_t *c, uint32_t rev, char *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* FORM_H */
