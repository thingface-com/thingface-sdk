/* The alarms and the calendar of the Meetings (the vector `meetings`), as who writes the program of its board would: a list that
 * the front changes by actions, with the `id` of the item, and one that goes in parts in the reply of an action. The ESP8266 does
 * not take this schema, and the compiler says why. */
#include "meetings.h"

static uint16_t ultimo_id;

struct Evento {
    uint32_t inicio, fim;
    const char *titulo;
};
static Evento eventos[70]; /* more than one reply takes */

void programa();
void programa()
{
    thing.on.alarme.salvar = [](auto &p) {
        auto *a = p.id ? thing.alarmes.find(p.id.value) : thing.alarmes.add();
        if (!a) {
            return p.id ? p.nao_existe : p.cheio;
        }
        if (!p.id) {
            a->id = ++ultimo_id;
        }
        a->min = p.min;
        a->dias = p.dias;
        a->on = p.on;
        a->texto = p.texto;
        a->som = p.som;
        a->volume = p.volume;
        a->brilho = p.brilho;
        p.reply.id = a->id;
        return p.ok;
    };
    thing.on.alarme.remover = [](auto &p) { return thing.alarmes.remove(p.id) ? p.ok : p.nao_existe; };
    thing.on.eventos.ler = [](auto &p) {
        p.reply.total = 70;
        for (int i = p.de; i < 70; i++) {
            const Evento &e = eventos[i];
            if (!p.reply.itens.add({e.inicio, e.fim, 0, e.titulo})) {
                break; /* full: the page asks again, from the next one */
            }
        }
        return p.ok;
    };
}

#ifdef DEVUI_THING_HOST
#include <string>

#include "devui_test.h"
#include "fake.h"

static const devui_thing_contract_t &K = meetings_generated::meetings_contract;

static std::string ask(const char *body, uint8_t role = DEVUI_SCHEMA_OWNER)
{
    return fake_ask(&K, 0xE1, body, role, DEVUI_SCHEMA_PEOPLE);
}

int main()
{
    programa();
    eventos[69] = {1, 2, "fim"};
    for (int i = 1; i <= 10; i++) { /* 8:00, every day, on, "oi", som sino, brilho 50; no id: a new one */
        char reply[16];
        snprintf(reply, sizeof reply, "e200%02x00", i);
        CHECK(ask("05" "0a" "e001" "7f" "01" "026f69" "04" "32") == reply && thing.alarmes.size() == (size_t)i);
    }
    CHECK(thing.alarmes[9].min == 480 && thing.alarmes[9].texto == "oi" && thing.alarmes[9].som.value == MeetingsAlarmesSom::sino);
    CHECK(!thing.alarmes[9].volume && thing.alarmes[9].brilho.value == 50);
    CHECK(ask("05" "00" "e001" "7f" "01" "00") == "e20100"); /* cheio */
    CHECK(ask("06" "0300") == "e200" && thing.alarmes.size() == 9 && thing.alarmes[2].id == 4);
    CHECK(ask("06" "0300") == "e20100"); /* nao_existe */
    CHECK(ask("05" "01" "0300" "0000" "01" "00" "00") == "e20101");
    CHECK(ask("05" "01" "0400" "0a00" "01" "00" "0178") == "e2000400"); /* the 4 changes, where it is */
    CHECK(thing.alarmes[2].min == 10 && !thing.alarmes[2].on && !thing.alarmes[2].som && thing.alarmes.size() == 9);
    CHECK(ask("05" "00" "e001" "7f" "01" "00") == "e2000b00"); /* the id of one that is gone is nobody else's */
    CHECK(ask("06" "0400", DEVUI_SCHEMA_OPERATOR) == "e206" && thing.alarmes.size() == 10);

    CHECK(ask("01" "0000").substr(0, 10) == "e20046001e"); /* 30 of the 70 */
    CHECK(ask("01" "4500") == "e200" "4600" "01" "01000000" "02000000" "00" "0366696d");
    return TEST_RESULT();
}
#endif
