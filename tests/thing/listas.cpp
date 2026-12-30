/* The generated listas.h in C++, over each of the engines of fake.h: the lists of the state, as a parameter and as a return. */
#include <string>

#include "devui_test.h"
#include "fake.h"
#include "listas.h"

static const devui_thing_contract_t &K = listas_generated::listas_contract;

static void items()
{
    int n = 0;
    CHECK(thing.casa.luzes.size() == 3 && thing.casa.luzes[2].alvo != thing.casa.luzes[2].alvo); /* no value yet */
    thing.casa.luzes[1].nivel = 70;
    thing.casa.luzes[1].modo = ListasModo::forte; /* the type of the field `modo`, whose values are the same */
    thing.modo = thing.casa.luzes[1].modo;
    for (auto &x : thing.casa.luzes) {
        n += x.nivel;
    }
    CHECK(n == 70 && thing.modo == thing.modo.forte);
    thing.casa.luzes[1] = {};
    CHECK(thing.casa.luzes[1].nivel == 0);
}

static void adding_and_removing()
{
    auto &l = thing.alarmes;
    CHECK(l.size() == 0 && !l.full() && l.find(7) == nullptr && !l.remove(7) && !l.remove_at(0));
    ListasAlarmesItem *a = l.add();
    CHECK(a == &l[0] && a->peso != a->peso && l.size() == 1);
    a->id = 7;
    a->texto = "sete";
    a->peso = 1.5;
    a->volume = 30;
    CHECK(l.add({8, true, "oito", 2.5, nullptr}) == &l[1] && l.add({65535, false, "", 0, 1}) == &l[2]);
    CHECK(l.full() && l.add() == nullptr && l.add({9, false, "", 0, nullptr}) == nullptr && l.size() == 3);
    CHECK(l.find(8) == &l[1] && l.find(8)->texto == "oito" && l.find((uint32_t)65535) == &l[2]);
    CHECK(l.find((uint32_t)65536 + 7) == nullptr && l.find(-1) == nullptr); /* never cut to the id's own type */
    CHECK(l.find(8.5) == nullptr && l.find(8.0) == &l[1] && !l.remove(7.9) && l.size() == 3);
    const auto &same = l; /* what `[](const auto &s)` has */
    CHECK(same.find(8) == &l[1] && same.find(9) == nullptr);
    CHECK(tf::same_id(0.1f, 0.1) && !tf::same_id(0.1f, 0.2) && !tf::same_id(1.5f, 1) && tf::same_id(2.0f, 2));
    CHECK(l.remove(7) && l.size() == 2 && l[0].id == 8 && l[1].id == 65535 && l.find(7) == nullptr);
    CHECK(l.items[2].id == 0 && !l.items[2].volume); /* nothing stays after the end */
    CHECK(l.remove_at(1) && l.size() == 1 && l[0].default_);
    l.count = 200; /* a quantity past the end is the list full, as on the wire */
    CHECK(l.size() == 3 && l.full() && l.add() == nullptr);
    l.clear();
    CHECK(l.size() == 0 && l.count == 0 && l.begin() == l.end() && l.items[0].id == 0);

    thing.tags.add({"ab"});
    thing.tags.add({std::string("cd")});
    CHECK(thing.tags.find("cd") == &thing.tags[1] && thing.tags.remove("ab") && thing.tags[0].id == "cd");
    thing.leituras.add({2.5f}); /* an item with no id has the rest */
    CHECK(thing.leituras[0].v == 2.5f && thing.leituras.remove_at(0));
}

static int sum;

static void as_a_parameter()
{
    thing.on.ordenar = [](auto &p) {
        if (p.ids.size() == 0) {
            return p.faltam;
        }
        sum = 0;
        for (auto &x : p.ids) {
            sum = 10 * sum + x.id;
        }
        sum += p.par ? 1000 * p.par.value[1].x + p.par.value[0].x : 0;
        if (p.nomes) {
            CHECK(p.nomes.value.size() == 2 && p.nomes.value[0].nome == "a" && !p.nomes.value[0].vezes);
            CHECK(p.nomes.value[1].nome == "bc" && p.nomes.value[1].vezes.value == 9);
        }
        return p.ok;
    };
    CHECK_STREQ(fake_ask(&K, 0xE1, "00" "00" "02" "05000700", 2, 1), "e200");
    CHECK(sum == 57);
    CHECK_STREQ(fake_ask(&K, 0xE1, "00" "03" "01" "0300" "fe05" "02" "00" "0161" "01" "026263" "0900", 2, 1), "e200");
    CHECK(sum == 3 + 5000 - 2);
    CHECK_STREQ(fake_ask(&K, 0xE1, "00" "00" "00", 2, 1), "e20100");
    CHECK_STREQ(fake_ask(&K, 0xE1, "00" "00" "05" "01000100010001000100", 2, 1), "e202ff"); /* one more than the list takes */
    CHECK_STREQ(fake_ask(&K, 0xE1, "00" "00" "01" "0000", 2, 1), "e20200");               /* out of the item's range */

    ListasMostrarParams p;
    p.cores[1].cor.set("\1\2", 2);
    CHECK(thing.ui.mostrar(p));
    CHECK_STREQ(fake_seen.sent, "02" "0000" "02000102");
}

static void as_a_return()
{
    thing.on.ler = [](auto &p) {
        p.reply.total = 40;
        for (int i = 0; i < 2; i++) {
            if (auto *x = p.reply.itens.add()) {
                x->titulo = i == 0 ? "um" : "";
                x->grau = i == 0 ? 2.5f : x->grau;
            }
        }
        p.reply.extremos[0].grau = 1.0f;
        return p.de == 0 ? p.ok : p.later;
    };
    CHECK_STREQ(fake_ask(&K, 0xE1, "0100", 2, 1), "e200" "28" "02" "02756d1900" "000080" "0000803f" "0000c07f");
    CHECK_STREQ(fake_ask(&K, 0xE1, "0101", 2, 1), "");
    static ListasLerReturns r;
    r.itens.add({"x", 1.0f});
    thing.done.ler.ok(r);
    CHECK_STREQ(fake_seen.returned, "e200" "00" "01" "01780a00" "0000c07f" "0000c07f");
    thing.loop();
}

static int changes;

static void changed_by_the_front()
{
    /* luzes: two of them; of the 0, nivel and nome; of the 2, alvo, with no value */
    static const char two[] = "01" "02" "00" "09" "32" "026f69" "02" "04" "0080";
    thing.casa.luzes[2].alvo = 9;
    CHECK_STREQ(fake_ask(&K, 0xE0, two, 2, 1), "e200");
    CHECK(thing.casa.luzes[0].nivel == 50 && thing.casa.luzes[0].nome == "oi" && thing.casa.luzes[2].alvo != thing.casa.luzes[2].alvo);
    thing.on.set = [](auto &novo) { return novo.casa.luzes[1].nivel > 60 && thing.casa.luzes[1].nivel == 0 ? novo.invalid : novo.ok; };
    thing.on.changed = [](auto &s) { changes += s.casa.luzes[1].nivel; };
    CHECK_STREQ(fake_ask(&K, 0xE0, "01" "01" "01" "01" "3d", 2, 1), "e202ff");
    CHECK(thing.casa.luzes[1].nivel == 0);
    CHECK_STREQ(fake_ask(&K, 0xE0, "01" "01" "01" "01" "3c", 2, 1), "e200");
    CHECK(thing.casa.luzes[1].nivel == 60 && changes == 60);
    CHECK_STREQ(fake_ask(&K, 0xE0, "01" "01" "03" "01" "3c", 2, 1), "e202ff"); /* there is no fourth */
    CHECK_STREQ(fake_ask(&K, 0xE0, "01" "01" "01" "01" "65", 2, 1), "e20200"); /* nivel 101 */
    CHECK_STREQ(fake_ask(&K, 0xE0, "01" "01" "01" "01" "05", 3, 1), "e206");   /* a reader */
}

int main()
{
    items();
    adding_and_removing();
    as_a_parameter();
    as_a_return();
    changed_by_the_front();
    CHECK(!fake_seen.left);
    if (fake_seen.borrowed != 0) { /* fake.c: `ler` is too big for the stack, and the others are not */
        CHECK(fake_seen.borrowed == 2);
        fake_seen.no_memory = true;
        CHECK_STREQ(fake_ask(&K, 0xE1, "0100", 2, 1), "e205");
        CHECK_STREQ(fake_ask(&K, 0xE1, "00" "00" "02" "05000700", 2, 1), "e200");
    }
    return TEST_RESULT();
}
