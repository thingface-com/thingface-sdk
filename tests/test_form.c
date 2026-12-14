/* The form of the "Formulário" example (examples/formulario/main/form.c, copied into the Arduino example), on the PC:
 * the whole form or nothing, each bad field named in the errors' object, the state the board sends, and a copy
 * loaded from the flash checked field by field. */

#include <stdint.h>
#include <string.h>

#include "devui_test.h"
#include "form.h"
#include "json_campos.h"

/* The page's form, member by member (C joins the literals): FORM("3", "\"Ana\"", "60", "30", "true") */
#define FORM(rev, nome, iv, lim, al) \
    "{\"rev\":" rev ",\"nome\":" nome ",\"intervalo_s\":" iv ",\"limite_c\":" lim ",\"alarme\":" al "}"

static int parse(const char *s, form_config_t *c, long *rev, char *erros)
{
    return form_parse((const uint8_t *)s, strlen(s), c, rev, erros, FORM_ERROS_CAP);
}

static void test_valid(void)
{
    form_config_t c;
    long rev = -1;
    char erros[FORM_ERROS_CAP];
    form_defaults(&c);
    CHECK(form_valid(&c));
    CHECK(parse(FORM("3", "\"Estufa\"", "60", "-5", "true"), &c, &rev, erros) == 0);
    CHECK_STREQ(c.nome, "Estufa");
    CHECK(c.intervalo_s == 60 && c.limite_c == -5 && c.alarme && rev == 3);
    CHECK_STREQ(erros, "{}");
    /* the bounds themselves are in */
    CHECK(parse(FORM("0", "\"x\"", "1", "-40", "false"), &c, &rev, erros) == 0);
    CHECK(parse(FORM("0", "\"x\"", "3600", "125", "false"), &c, &rev, erros) == 0);
    CHECK(c.intervalo_s == 3600 && c.limite_c == 125 && !c.alarme);
    /* 32 characters of two bytes each: characters count, not bytes */
    CHECK(parse("{\"rev\":0,\"nome\":\"\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3"
                "\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3"
                "\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\xc3\xa3\","
                "\"intervalo_s\":1,\"limite_c\":0,\"alarme\":false}", &c, &rev, erros) == 0);
    CHECK(strlen(c.nome) == 64);
}

/* Each bad field is named, and nothing is applied: the form is absolute, never part of it. */
static void test_errors(void)
{
    form_config_t c, before;
    long rev = 7;
    char erros[FORM_ERROS_CAP];
    form_defaults(&c);
    before = c;
    CHECK(parse(FORM("3", "\"Estufa\"", "0", "30", "true"), &c, &rev, erros) == 1);
    CHECK_STREQ(erros, "{\"intervalo_s\":\"um inteiro de 1 a 3600\"}");
    CHECK(memcmp(&c, &before, sizeof c) == 0 && rev == 7);
    CHECK(parse(FORM("3", "\"Estufa\"", "3601", "126", "true"), &c, &rev, erros) == 2);
    CHECK_STREQ(erros, "{\"intervalo_s\":\"um inteiro de 1 a 3600\",\"limite_c\":\"um inteiro de -40 a 125\"}");
    CHECK(parse(FORM("3", "\"Estufa\"", "60", "-41", "true"), &c, &rev, erros) == 1);
    CHECK(parse(FORM("3", "\"Estufa\"", "1.5", "30", "true"), &c, &rev, erros) == 1);
    CHECK(parse(FORM("3", "\"Estufa\"", "\"60\"", "30", "true"), &c, &rev, erros) == 1);
    CHECK(parse(FORM("3", "\"Estufa\"", "60", "30", "1"), &c, &rev, erros) == 1);
    CHECK_STREQ(erros, "{\"alarme\":\"true ou false\"}");
    CHECK(parse(FORM("3", "\"\"", "60", "30", "true"), &c, &rev, erros) == 1);
    CHECK_STREQ(erros, "{\"nome\":\"de 1 a 32 caracteres, sem controle\"}");
    CHECK(parse("{\"rev\":3,\"nome\":\"abcdefghijklmnopqrstuvwxyz0123456\",\"intervalo_s\":60,\"limite_c\":30,"
                "\"alarme\":true}", &c, &rev, erros) == 1); /* 33 characters */
    CHECK(parse(FORM("3", "\"a\\tb\"", "60", "30", "true"), &c, &rev, erros) == 1);
    CHECK(parse(FORM("-1", "\"x\"", "60", "30", "true"), &c, &rev, erros) == 1);
    CHECK_STREQ(erros, "{\"rev\":\"revisão inválida\"}");
    /* a field missing is an error of its own: the form is always the whole of it */
    CHECK(parse("{\"rev\":3,\"nome\":\"Estufa\",\"limite_c\":30,\"alarme\":true}", &c, &rev, erros) == 1);
    CHECK_STREQ(erros, "{\"intervalo_s\":\"falta o intervalo\"}");
    CHECK(parse("{}", &c, &rev, erros) == 5);
    CHECK_STREQ(erros, "{\"rev\":\"falta a revisão\",\"nome\":\"falta o nome\",\"intervalo_s\":\"falta o intervalo\","
                       "\"limite_c\":\"falta o limite\",\"alarme\":\"falta o alarme\"}");
    CHECK(jc_check((const uint8_t *)erros, strlen(erros)) == 0); /* the errors' object is JSON */
    /* not a JSON object at all */
    CHECK(parse("{\"rev\":3,", &c, &rev, erros) == 1);
    CHECK_STREQ(erros, "{\"mensagem\":\"não é um objeto JSON\"}");
    CHECK(memcmp(&c, &before, sizeof c) == 0 && rev == 7);
}

/* A small buffer for the errors: members that do not fit are left out whole, and the object stays JSON. */
static void test_small_errors(void)
{
    form_config_t c;
    long rev = 0;
    char erros[40];
    form_defaults(&c);
    CHECK(form_parse((const uint8_t *)"{}", 2, &c, &rev, erros, sizeof erros) == 5);
    CHECK_STREQ(erros, "{\"rev\":\"falta a revisão\"}");
    CHECK(form_parse((const uint8_t *)"{}", 2, &c, &rev, erros, 2) == 1); /* no room even for {} */
    CHECK(form_parse((const uint8_t *)"{}", 2, &c, &rev, NULL, 0) == 1);
}

static void test_state(void)
{
    form_config_t c;
    char b[256];
    form_defaults(&c);
    strcpy(c.nome, "a \"b\"");
    c.intervalo_s = 5, c.limite_c = -40, c.alarme = true;
    CHECK(form_state_json(&c, 12, b, sizeof b) > 0);
    CHECK_STREQ(b, "{\"config\":{\"nome\":\"a \\\"b\\\"\",\"intervalo_s\":5,\"limite_c\":-40,"
                   "\"alarme\":true},\"rev\":12}");
    CHECK(jc_check((const uint8_t *)b, strlen(b)) == 0);
    CHECK(form_state_json(&c, 12, b, 20) == -1); /* does not fit: refused, never cut */
    /* what the board sends is what its own form reads back (the page sends the config back with the rev) */
    {
        form_config_t back;
        long rev = 0;
        char erros[FORM_ERROS_CAP], form[256];
        strcpy(c.nome, "Estufa \\ 2");
        CHECK(form_state_json(&c, 4, b, sizeof b) > 0);
        /* the page's form is the config's members with the rev: the same values */
        snprintf(form, sizeof form, FORM("4", "\"Estufa \\\\ 2\"", "5", "-40", "true"));
        CHECK(parse(form, &back, &rev, erros) == 0);
        CHECK_STREQ(back.nome, c.nome);
        CHECK(rev == 4);
    }
}

static void test_loaded_copy(void)
{
    form_config_t c;
    form_defaults(&c);
    CHECK(form_valid(&c));
    c.intervalo_s = 0;
    CHECK(!form_valid(&c));
    form_defaults(&c);
    c.limite_c = 126;
    CHECK(!form_valid(&c));
    form_defaults(&c);
    c.nome[0] = '\0';
    CHECK(!form_valid(&c));
    form_defaults(&c);
    memset(c.nome, 'a', sizeof c.nome); /* no NUL: a copy of the flash that is not this version's */
    CHECK(!form_valid(&c));
    form_defaults(&c);
    strcpy(c.nome, "a\x01");
    CHECK(!form_valid(&c));
}

int main(void)
{
    test_valid();
    test_errors();
    test_small_errors();
    test_state();
    test_loaded_copy();
    return TEST_RESULT();
}
