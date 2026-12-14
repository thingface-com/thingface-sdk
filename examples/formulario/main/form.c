/* The settings of the "Formulário" example and the page's form (form.h). */
#include "form.h"

#include <stdio.h>
#include <string.h>

#include "json_campos.h"

void form_defaults(form_config_t *c)
{
    memset(c, 0, sizeof *c);
    strcpy(c->nome, "Minha placa");
    c->intervalo_s = 60;
    c->limite_c = 30;
    c->alarme = false;
}

static bool nome_ok(const char *s)
{
    int n = jc_utf8_chars(s);
    if (n < 1 || n > FORM_NOME_MAX_CHARS) {
        return false;
    }
    for (; *s != '\0'; s++) { /* no control character (the page's input never has one) */
        if ((unsigned char)*s < 0x20u || *s == 0x7F) {
            return false;
        }
    }
    return true;
}

bool form_valid(const form_config_t *c)
{
    return memchr(c->nome, '\0', sizeof c->nome) != NULL && nome_ok(c->nome) &&
           c->intervalo_s >= FORM_INTERVALO_MIN && c->intervalo_s <= FORM_INTERVALO_MAX &&
           c->limite_c >= FORM_LIMITE_MIN && c->limite_c <= FORM_LIMITE_MAX;
}

/* One more member of the errors' object: "campo":"texto" (the texts are this file's, with nothing to escape), only
 * when it fits whole with room for the closing brace: the object is never cut in the middle of a member. */
static void erro(char *erros, size_t cap, int *n, const char *campo, const char *texto)
{
    size_t used = strlen(erros);
    int need = snprintf(NULL, 0, "%s\"%s\":\"%s\"", *n ? "," : "", campo, texto);
    if (need > 0 && used + (size_t)need + 2u <= cap) {
        snprintf(erros + used, cap - used, "%s\"%s\":\"%s\"", *n ? "," : "", campo, texto);
    }
    (*n)++;
}

int form_parse(const uint8_t *data, size_t len, form_config_t *out, long *rev, char *erros, size_t cap)
{
    form_config_t c;
    long v = 0, r = 0;
    bool b = false;
    int n = 0;
    int got;
    if (erros == NULL || cap < 3u) { /* no room for even "{}" */
        return 1;
    }
    strcpy(erros, "{");
    if (jc_check(data, len) != 0) {
        erro(erros, cap, &n, "mensagem", "não é um objeto JSON");
        goto done;
    }
    memset(&c, 0, sizeof c);
    got = jc_int(data, len, "rev", &r);
    if (got != 0 || r < 0) {
        erro(erros, cap, &n, "rev", got == JC_MISSING ? "falta a revisão" : "revisão inválida");
    }
    got = jc_string(data, len, "nome", c.nome, sizeof c.nome);
    if (got < 0 || !nome_ok(c.nome)) {
        erro(erros, cap, &n, "nome", got == JC_MISSING ? "falta o nome" : "de 1 a 32 caracteres, sem controle");
    }
    got = jc_int(data, len, "intervalo_s", &v);
    if (got != 0 || v < FORM_INTERVALO_MIN || v > FORM_INTERVALO_MAX) {
        erro(erros, cap, &n, "intervalo_s", got == JC_MISSING ? "falta o intervalo" : "um inteiro de 1 a 3600");
    } else {
        c.intervalo_s = (int32_t)v;
    }
    got = jc_int(data, len, "limite_c", &v);
    if (got != 0 || v < FORM_LIMITE_MIN || v > FORM_LIMITE_MAX) {
        erro(erros, cap, &n, "limite_c", got == JC_MISSING ? "falta o limite" : "um inteiro de -40 a 125");
    } else {
        c.limite_c = (int32_t)v;
    }
    got = jc_bool(data, len, "alarme", &b);
    if (got != 0) {
        erro(erros, cap, &n, "alarme", got == JC_MISSING ? "falta o alarme" : "true ou false");
    } else {
        c.alarme = b;
    }
done:
    {
        size_t used = strlen(erros); /* erro() always left room for the brace */
        erros[used] = '}', erros[used + 1u] = '\0';
    }
    if (n == 0) {
        *out = c;
        *rev = r;
    }
    return n;
}

int form_state_json(const form_config_t *c, uint32_t rev, char *buf, size_t cap)
{
    char esc[2 * FORM_NOME_CAP]; /* no control character in the name: escaping at most doubles it */
    if (jc_escape(esc, sizeof esc, c->nome) >= sizeof esc) {
        return -1;
    }
    int n = snprintf(buf, cap,
                     "{\"config\":{\"nome\":\"%s\",\"intervalo_s\":%ld,\"limite_c\":%ld,\"alarme\":%s},\"rev\":%lu}",
                     esc, (long)c->intervalo_s, (long)c->limite_c, c->alarme ? "true" : "false", (unsigned long)rev);
    return n > 0 && (size_t)n < cap ? n : -1;
}
