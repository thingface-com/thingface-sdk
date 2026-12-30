/* The generated tipos.h in C, over the engine of fake.c; outro.c includes the same header. */
#include "devui_test.h"
#include "fake.h"
#include "tipos.h"

#define K (&tipos_contract)
void outro(void);

static int calls, changes;

static uint16_t on_round(const devui_thing_who_t *who)
{
    calls += who->role == DEVUI_SCHEMA_OPERATOR && who->from == DEVUI_SCHEMA_PEOPLE && strcmp(who->who, FAKE_WHO) == 0;
    return DEVUI_THING_LATER;
}

static uint16_t on_salvar(const TiposAlarmeSalvarParams *p, TiposAlarmeSalvarReturns *reply, const devui_thing_who_t *who)
{
    (void)who;
    if (!p->volume.has) {
        return TIPOS_ALARME_SALVAR_WORD;
    }
    CHECK(strcmp(p->nome, "ab") == 0 && p->volume.value == 80 && !p->som.has && p->modo == TIPOS_ALARME_SALVAR_MODO_DEFAULT);
    CHECK(p->peso != p->peso && p->chave.len == 1);
    reply->id = 0x1234;
    reply->modo = p->modo;
    reply->nota.has = true;
    tipos_text(reply->nota.value, sizeof reply->nota.value, "bom");
    return 0;
}

static uint16_t on_set(const TiposState *novo, const devui_thing_who_t *who)
{
    (void)who;
    CHECK(tipos.i8 == 5);
    return novo->i8 == 2 ? TIPOS_SET_BIT : novo->i8 == 3 ? DEVUI_THING_INVALID + 2u : 0u;
}

static void on_changed(const TiposState *s)
{
    changes += s->i8 == 7 && s == &tipos.state;
}

int main(void)
{
    const uint8_t ip[4] = {1, 2, 3, 4};
    TiposAvisarParams avisar = {.ip = {.has = true, .value = {1, 2, 3, 4}}};
    const TiposAlarmeSalvarReturns reply = {.id = 1};
    const struct devui_thing_options o = {.key = "pk_b", .config = &avisar};

    CHECK(tipos.f != tipos.f && tipos.state.d32 != tipos.state.d32 && tipos.modo == TIPOS_MODO_AUTO);
    fake_now = 1000;
    tipos_set_forno_falta(&tipos, 300);
    CHECK(tipos.forno.falta.left == 300 && tipos.forno.falta.end == 1300);
    tipos_set_forno_falta(&tipos, 100000);
    CHECK(tipos.forno.falta.left == 65535 && tipos.forno.falta.end == 1000 + 65535);
    tipos_set_forno_falta(&tipos, 0);
    CHECK(tipos.forno.falta.left == 0 && tipos.forno.falta.end == 0);
    tipos_set_forno_ligado(&tipos, 10);
    CHECK(tipos.forno.ligado.past == 10 && tipos.forno.ligado.since == 990);
    tipos_set_rede_nome(&tipos, "12345678\xC3\xA3o");
    CHECK_STREQ(tipos.rede.nome, "12345678");
    tipos_set_rede_nome(&tipos, "1234567\xC3\xA3o");
    CHECK_STREQ(tipos.state.rede.nome, "1234567\xC3\xA3");
    tipos_set_rede_nome(&tipos, NULL);
    CHECK_STREQ(tipos.rede.nome, "");
    tipos_set_rede_ip(&tipos, ip);
    CHECK(tipos.rede.ip[3] == 4);
    tipos_set_bruto(&tipos, "1234567", 7);
    CHECK(tipos.bruto.len == 5 && tipos.bruto.data[4] == '5');

    CHECK_STREQ(fake_ask(K, 0xE1, "01", 2, 1), "e208");
    tipos.on.round_ = on_round;
    CHECK_STREQ(fake_ask(K, 0xE1, "01", 2, 1), "");
    CHECK(calls == 1);
    tipos.on.alarme_salvar = on_salvar;
    CHECK_STREQ(fake_ask(K, 0xE1, "020102030405060708" FAKE_BOOT "01" "0200" "6162" "50" "01" "00000080" "0100" "09", 3, 2),
                "e2000134120103626f6d0000c07f");
    CHECK_STREQ(fake_ask(K, 0xE1, "021112131415161718" FAKE_BOOT "00" "0000" "00" "00000000" "0000", 3, 2), "e20101");

    CHECK_STREQ(fake_ask(K, 0xE0, "05000105", 2, 1), "e200");
    CHECK(tipos.int_ && tipos.i8 == 5);
    tipos.on.set = on_set;
    tipos.on.changed = on_changed;
    CHECK_STREQ(fake_ask(K, 0xE0, "040002", 2, 1), "e20101");
    CHECK_STREQ(fake_ask(K, 0xE0, "040003", 2, 1), "e20202");
    CHECK(tipos.i8 == 5 && changes == 0);
    CHECK_STREQ(fake_ask(K, 0xE0, "040007", 2, 1), "e200");
    CHECK(tipos.i8 == 7 && changes == 1);

    tipos_text(avisar.texto, sizeof avisar.texto, "oi");
    CHECK(tipos_ui_avisar(&tipos, &avisar));
    CHECK_STREQ(fake_seen.sent, "0001026f6901020304");
    tipos_done_round(&tipos, 0);
    CHECK(fake_seen.done == 1 && fake_seen.answer == 0);
    tipos_done_alarme_salvar(&tipos, 0, &reply);
    CHECK_STREQ(fake_seen.returned, "e20000010000" "00000000");

    CHECK(tipos_begin(&tipos, "pk_a") == 0);
    CHECK_STREQ(fake_seen.key, "pk_a");
    CHECK(strlen(fake_seen.version) == 16 && memcmp(fake_seen.version, &__DATE__[7], 4) == 0 && fake_seen.version[13] == ':');
    CHECK(tipos_begin_with(&tipos, &o) == 0);
    CHECK(fake_seen.config == &avisar && strlen(fake_seen.version) == 16);
    tipos_loop(&tipos, 100);
    CHECK(fake_seen.loops == 1 && fake_seen.waited == 100);
    CHECK(!fake_seen.left);
    outro();
    CHECK(tipos.u32 == 77);
    return TEST_RESULT();
}
