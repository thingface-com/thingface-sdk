/* The generated tipos.h in C++, over the engine of fake.c: every type with a plain assignment, every form of a function, and
 * what each answer becomes. outro.cpp includes the same header: there is one `thing`. */
#include <string>
#include <vector>

#include "devui_test.h"
#include "fake.h"
#include "tipos.h"

static const devui_thing_contract_t &K = tipos_generated::tipos_contract;
void outro();

struct Address { /* as an IPAddress of Arduino */
    uint8_t b[4];
    Address(uint8_t a0, uint8_t a1, uint8_t a2, uint8_t a3) : b{a0, a1, a2, a3} {}
    uint8_t operator[](int i) const { return b[i]; }
    uint8_t &operator[](int i) { return b[i]; }
    operator uint32_t() const { return 1; }
    bool operator==(const Address &x) const { return memcmp(b, x.b, 4) == 0; }
};
struct EspAddress { /* as an esp_ip4_addr_t */
    uint32_t addr;
};
struct Config { /* as a devui_config_t */
    const char *project_key, *fw_version;
};

static void values()
{
    CHECK(thing.f != thing.f && thing.d != thing.d && thing.d32 != thing.d32); /* no value yet: NAN */
    CHECK(thing.modo == TiposModo::auto_ && !thing.int_ && thing.i32 == 0 && thing.rede.nome == "" && thing.bruto.len == 0);
    thing.modo = TiposModo::frio;
    CHECK(thing.modo == thing.modo.frio);

    thing.rede.nome = "casa";
    CHECK(thing.rede.nome == "casa" && "casa" == thing.rede.nome && thing.rede.nome != "cas" && thing.rede.nome.length() == 4);
    CHECK(thing.rede.nome == std::string("casa") && std::string("casa") == thing.rede.nome);
    thing.rede.nome = std::string("123456789012");
    CHECK_STREQ(thing.rede.nome, "123456789");
    thing.rede.nome = "12345678\xC3\xA3o"; /* the character that does not fit goes whole */
    CHECK_STREQ(thing.rede.nome.c_str(), "12345678");
    thing.rede.nome = "1234567\xC3\xA3o";
    CHECK_STREQ(thing.rede.nome.c_str(), "1234567\xC3\xA3");
    thing.rede.nome = "12345\xF0\x9F\x98\x80";
    CHECK(thing.rede.nome.length() == 9);
    thing.rede.nome = "123456\xF0\x9F\x98\x80";
    CHECK_STREQ(thing.rede.nome, "123456");
    thing.rede.nome = nullptr;
    CHECK_STREQ(thing.rede.nome, "");
    const tf::Text<20> longer = "um texto maior";
    thing.rede.nome = longer;
    CHECK(thing.rede.nome == "um texto " && thing.rede.nome != longer);

    fake_now = 1000;
    CHECK(thing.forno.falta == 0 && thing.forno.ligado == 1000);
    thing.forno.falta = 300;
    fake_now += 12;
    CHECK(thing.forno.falta == 288 && thing.forno.falta.left == 300 && thing.forno.falta.end == 1300);
    fake_now += 1000;
    CHECK(thing.forno.falta == 0);
    thing.forno.falta = 100000;
    CHECK(thing.forno.falta == 65535);
    thing.forno.falta = -1;
    CHECK(thing.forno.falta == 0 && thing.forno.falta.end == 0);
    thing.forno.ligado = 0;
    fake_now += 5;
    CHECK(thing.forno.ligado == 5);
    thing.forno.ligado = 100000; /* longer than the board is on */
    fake_now += 5;
    CHECK(thing.forno.ligado == 100005);

    const uint8_t four[4] = {10, 0, 0, 1};
    thing.rede.ip = "192.168.0.10";
    CHECK(thing.rede.ip[0] == 192 && thing.rede.ip[3] == 10 && thing.rede.ip == "192.168.0.10" && thing.rede.ip != "192.168.0.11");
    for (const char *bad : {"1.2.3", "1.2.3.4.5", "1.2.3.256", "1.2.3.", "a.b.c.d", "", "1.2.3.4 "}) {
        thing.rede.ip = "1.1.1.1";
        thing.rede.ip = bad;
        CHECK(thing.rede.ip == "0.0.0.0");
    }
    thing.rede.ip = Address(1, 2, 3, 4);
    CHECK(thing.rede.ip == Address(1, 2, 3, 4) && Address(1, 2, 3, 4) == thing.rede.ip);
    const Address back = thing.rede.ip;
    CHECK(back[3] == 4);
    thing.rede.ip = four;
    CHECK(thing.rede.ip == four);
    EspAddress esp;
    memcpy(&esp.addr, "\x05\x06\x07\x08", 4);
    thing.rede.ip = esp;
    CHECK(thing.rede.ip == "5.6.7.8");
    thing.rede.ip = {9, 8, 7, 6};
    CHECK(thing.rede.ip == "9.8.7.6");

    thing.bruto = four;
    CHECK(thing.bruto.len == 4 && thing.bruto.data[0] == 10);
    thing.bruto = std::vector<uint8_t>{1, 2, 3, 4, 5, 6, 7};
    CHECK(thing.bruto.len == 5 && thing.bruto.data[4] == 5);
    thing.bruto.set("ab", 2);
    CHECK(thing.bruto.len == 2 && thing.bruto.data[1] == 'b');

    tf::Optional<uint8_t> o;
    CHECK(!o && o.value_or(50) == 50);
    o = 7;
    CHECK(o && o.value == 7);
    o = nullptr;
    CHECK(!o);
}

static int calls;
static uint16_t last_id;
static TiposRound::Answer named(TiposRound &)
{
    calls++;
    return TiposRound::ok;
}

static void actions()
{
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "e208"); /* no function yet */
    thing.on.round_ = [](auto &p) {
        calls += p.role == tf::OPERATOR && p.from == tf::PEOPLE && strcmp(p.who, FAKE_WHO) == 0;
    };
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "e200");
    CHECK(calls == 1);
    thing.on.round_ = named;
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "e200");
    thing.on.round_ = [] { calls++; };
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "e200");
    thing.on.round_ = [](const TiposRound &p) { return p.later; };
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "");
    thing.done.round_.ok(); /* until the loop after it, another one hears "busy" */
    thing.loop();
    thing.on.round_ = [](TiposRound) { calls++; };
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "e200");
    thing.on.round_ = [](auto) { calls++; };
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "e200");
    thing.on.round_ = [](const auto &) { calls++; };
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "e200");
    CHECK(calls == 6);
    thing.on.round_ = nullptr;
    CHECK_STREQ(fake_ask(&K, 0xE1, "01", 2, 1), "e208");

    /* number 2, once: id, boot; nome "ab", volume 80, no som, modo default, peso empty, chave 1 B */
    static const char full[] = "020102030405060708" FAKE_BOOT "01" "0200" "6162" "50" "01" "00000080" "0100" "09";
    static const char last[] = "021112131415161718" FAKE_BOOT "02" "0200" "6162" "0178" "00" "0a000000" "0000";
    thing.on.alarme.salvar = [](auto &p) {
        if (!p.volume) {
            return p.som.value == "x" && p.peso == 1.0 ? p.word_ : p.cheio;
        }
        CHECK(p.nome == "ab" && p.volume.value == 80 && !p.som && p.modo == p.modo.default_ && p.peso != p.peso && p.chave.len == 1);
        p.reply.id = 0x1234;
        p.reply.modo = p.modo;
        p.reply.nota = "bom";
        return p.ok;
    };
    CHECK_STREQ(fake_ask(&K, 0xE1, full, 3, 2), "e2000134120103626f6d0000c07f");
    CHECK_STREQ(fake_ask(&K, 0xE1, last, 3, 2), "e20101");

    thing.on.alarme.toca = [](const AlarmeToca &p) { last_id = p.id.value_or(9); };
    CHECK_STREQ(fake_ask(&K, 0xE1, "03010500", 2, 1), "e200");
    CHECK(last_id == 5);
    CHECK_STREQ(fake_ask(&K, 0xE1, "0300", 2, 1), "e200");
    CHECK(last_id == 9);

    CHECK(thing.ui.avisar({"oi", nullptr}));
    CHECK_STREQ(fake_seen.sent, "0000026f69");
    CHECK(thing.ui.avisar({std::string("oi"), Address(1, 2, 3, 4)}));
    CHECK_STREQ(fake_seen.sent, "0001026f6901020304");
    CHECK(thing.ui.alarme.toca());
    CHECK_STREQ(fake_seen.sent, "0300");
    CHECK(thing.ui.alarme.toca({5}));
    CHECK_STREQ(fake_seen.sent, "03010500");

    thing.done.round_.ok();
    CHECK(fake_seen.done == 1 && fake_seen.answer == 0);
    thing.done.alarme.salvar.word_();
    CHECK(fake_seen.done == 2 && fake_seen.answer == 2);
    TiposAlarmeSalvarReturns r;
    r.id = 1;
    r.media = 0;
    thing.done.alarme.salvar.ok(r);
    CHECK_STREQ(fake_seen.returned, "e200000100" "00" "00000000");
}

static int changes;

static void changing()
{
    /* the bits of int, modo, i8, i32, f, d, d32, nome, ip, bruto: here int and i8 */
    CHECK_STREQ(fake_ask(&K, 0xE0, "05000105", 2, 1), "e200"); /* with no function it just goes */
    CHECK(thing.int_ && thing.i8 == 5);
    thing.on.set = [](auto &novo) {
        CHECK(thing.i8 == 5 || novo.rede.nome == "oi"); /* the variables have not changed yet */
        return novo.i8 == 1 ? novo.trocados : novo.i8 == 2 ? novo.bit_ : novo.i8 == 3 ? novo.invalid : novo.ok;
    };
    thing.on.changed = [](auto &s) { changes += s.i8 == 7 && &s == &thing; };
    CHECK_STREQ(fake_ask(&K, 0xE0, "040001", 2, 1), "e20100");
    CHECK_STREQ(fake_ask(&K, 0xE0, "040002", 2, 1), "e20101");
    CHECK_STREQ(fake_ask(&K, 0xE0, "040003", 2, 1), "e202ff");
    CHECK(thing.i8 == 5 && changes == 0);
    CHECK_STREQ(fake_ask(&K, 0xE0, "040007", 2, 1), "e200");
    CHECK(thing.i8 == 7 && changes == 1);
    thing.on.changed = [](const TiposState &) { return ++changes; }; /* what it gives back is dropped */
    CHECK_STREQ(fake_ask(&K, 0xE0, "8000026f69", 2, 1), "e200");
    CHECK(thing.rede.nome == "oi" && changes == 2);
}

static void starting()
{
    const Config bare = {"pk_c", nullptr}, whole = {"pk_d", "2.0"};
    const int before = fake_seen.loops;
    CHECK(thing.begin());
    CHECK_STREQ(fake_seen.key, "(none)");
    CHECK(strlen(fake_seen.version) == 16 && memcmp(fake_seen.version, &__DATE__[7], 4) == 0 && fake_seen.version[4] == '-' &&
          fake_seen.version[7] == '-' && fake_seen.version[10] == ' ' && fake_seen.version[13] == ':');
    CHECK(tf::Built("Jan  2 2027", "03:04:05").text == std::string("2027-01-02 03:04"));
    CHECK(tf::Built("Oct 12 2027", "13:14:05").text == std::string("2027-10-12 13:14"));
    CHECK(tf::Built("Dec 31 2027", "13:14:05").text == std::string("2027-12-31 13:14"));
    CHECK(thing.begin("pk_a", "1.4.0"));
    CHECK_STREQ(fake_seen.key, "pk_a");
    CHECK_STREQ(fake_seen.version, "1.4.0");
    CHECK(fake_seen.config == nullptr);
    thing.begin(bare);
    CHECK_STREQ(fake_seen.key, "pk_c");
    CHECK(fake_seen.config == &bare && strlen(fake_seen.version) == 16);
    thing.begin(whole);
    CHECK_STREQ(fake_seen.version, "2.0");
    const Config empty = {"pk_e", ""}; /* as none */
    thing.begin(empty, "3.0");
    CHECK_STREQ(fake_seen.version, "3.0");
    thing.loop();
    thing.loop(250);
    CHECK(fake_seen.loops == before + 2 && fake_seen.waited == 250);
}

int main()
{
    values();
    actions();
    changing();
    starting();
    CHECK(!fake_seen.left);
    outro();
    CHECK(thing.u32 == 77 && fake_ask(&K, 0xE1, "04", 1, 1) == std::string("e200"));
    return TEST_RESULT();
}
