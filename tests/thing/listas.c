/* The generated listas.h in C, over each of the engines of fake.h. */
#include "devui_test.h"
#include "fake.h"
#include "listas.h"

#define K (&listas_contract)

static int sum;

static uint16_t on_ordenar(const ListasOrdenarParams *p, const devui_thing_who_t *who)
{
    int i;
    CHECK(who->role == DEVUI_SCHEMA_OPERATOR);
    if (p->ids.count == 0) {
        return LISTAS_ORDENAR_FALTAM;
    }
    for (sum = 0, i = 0; i < p->ids.count; i++) {
        sum = 10 * sum + p->ids.items[i].id;
    }
    sum += p->par.has ? 1000 * p->par.value[1].x : 0;
    sum += p->nomes.has ? 100000 * p->nomes.value.count + p->nomes.value.items[1].vezes.value : 0;
    return 0;
}

static uint16_t on_ler(const ListasLerParams *p, ListasLerReturns *reply, const devui_thing_who_t *who)
{
    (void)who;
    CHECK(reply->total == 0 && reply->itens.count == 0 && reply->extremos[1].grau != reply->extremos[1].grau); /* no value yet */
    reply->total = p->de;
    if (p->de == 9) {
        reply->itens.count = 2; /* and what the function does not say has none either, as in C++ */
        return 0;
    }
    reply->itens.count = 1;
    listas_text(reply->itens.items[0].titulo, sizeof reply->itens.items[0].titulo, "um");
    reply->itens.items[0].grau = 2.5f;
    reply->extremos[0].grau = 1.0f;
    return 0;
}

static uint16_t on_set(const ListasState *novo, const devui_thing_who_t *who)
{
    (void)who;
    CHECK(listas.casa.luzes[1].nivel == 0);
    return novo->casa.luzes[1].nivel > 60 ? DEVUI_THING_INVALID : 0u;
}

int main(void)
{
    ListasMostrarParams cores = {0};
    ListasAlarmesItem *a;
    int i;

    CHECK(listas.casa.luzes[0].alvo != listas.casa.luzes[0].alvo && listas.state.casa.luzes[2].alvo != listas.casa.luzes[2].alvo);
    for (i = 0; i < 3; i++) {
        a = listas_add_alarmes(&listas);
        CHECK(a == &listas.alarmes.items[i] && a->peso != a->peso && a->id == 0);
        a->id = (uint16_t)(7 + i);
    }
    CHECK(listas_add_alarmes(&listas) == NULL && listas.alarmes.count == 3);
    CHECK(listas_remove_alarmes(&listas, 0) && listas.alarmes.count == 2 && listas.alarmes.items[0].id == 8 && listas.alarmes.items[1].id == 9);
    CHECK(listas.alarmes.items[2].id == 0 && !listas_remove_alarmes(&listas, 2) && listas_remove_alarmes(&listas, 1));
    CHECK(listas.alarmes.count == 1 && listas.alarmes.items[0].id == 8);

    listas.on.ordenar = on_ordenar;
    listas.on.ler = on_ler;
    CHECK_STREQ(fake_ask(K, 0xE1, "00" "03" "02" "05000700" "fe05" "02" "00" "0161" "01" "026263" "0900", 2, 1), "e200");
    CHECK(sum == 57 + 5000 + 200000 + 9);
    CHECK_STREQ(fake_ask(K, 0xE1, "00" "00" "00", 2, 1), "e20100");
    CHECK_STREQ(fake_ask(K, 0xE1, "0107", 2, 1), "e200" "07" "01" "02756d1900" "0000803f" "0000c07f");
    CHECK_STREQ(fake_ask(K, 0xE1, "0109", 2, 1), "e200" "09" "02" "000080" "000080" "0000c07f" "0000c07f");

    CHECK_STREQ(fake_ask(K, 0xE0, "01" "01" "00" "01" "32", 2, 1), "e200");
    CHECK(listas.casa.luzes[0].nivel == 50);
    listas.on.set = on_set;
    CHECK_STREQ(fake_ask(K, 0xE0, "01" "01" "01" "01" "3d", 2, 1), "e20200");
    CHECK_STREQ(fake_ask(K, 0xE0, "01" "01" "01" "01" "3c", 2, 1), "e200");
    CHECK(listas.casa.luzes[1].nivel == 60);

    cores.cores[0].cor.len = 1;
    cores.cores[0].cor.data[0] = 9;
    CHECK(listas_ui_mostrar(&listas, &cores));
    CHECK_STREQ(fake_seen.sent, "02" "010009" "0000");
    CHECK(!fake_seen.left);
    if (fake_seen.borrowed != 0) { /* fake.c */
        CHECK(fake_seen.borrowed == 2);
        fake_seen.no_memory = true;
        CHECK_STREQ(fake_ask(K, 0xE1, "0107", 2, 1), "e205");
    }
    return TEST_RESULT();
}
