/* lampadas, versão 1. Gerado por `devui schema gen`: não edite; mude o esquema e gere de novo.
 *
 *   tela: 4 dos 4 campos, até 451 B de valores no estado completo
 *   pedido de mudança: 3 dos 4 campos, até 525 B
 *   pedido de action: até 23 B (ordenar)
 *   resposta de action: até 604 B (ler)
 *   action para o front: até 310 B (avisar)
 *   RAM no ESP8266: até 3.460 B (motor 400, fila dos pedidos 1.096, variáveis 604, funções 16, tela 1.172, esquema 140, actions 32)
 *   memória livre que uma função usa enquanto roda: até 620 B, por não caber na pilha
 *   flash: 560 B de tabelas, além do código do SDK
 */
#ifndef LAMPADAS_H
#define LAMPADAS_H

#ifdef DEVUI_THING_SCHEMA
#error "um programa tem um esquema só, e lampadas.h é o segundo: junte os dois num só"
#endif
#define DEVUI_THING_SCHEMA

#if defined(__has_include)
#if !__has_include(<devui/devui_thing.h>)
#error "o SDK do ThingFace instalado não conhece o esquema: atualize o SDK"
#endif
#endif
#include <assert.h>
#include <math.h>
#include <string.h>
#ifdef __cplusplus
#include <devui/devui_thing.hpp>
#else
#include <devui/devui_thing.h>
#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L
#error "lampadas.h pede C11 ou mais novo: compile com -std=gnu11"
#endif
#endif
#if DEVUI_THING_ABI != 1 || DEVUI_SCHEMA_ABI != 1
#error "lampadas.h foi gerado para outra versão do SDK do ThingFace: gere o código de novo com o devui do SDK instalado"
#endif

/* Uma cópia só no programa, por mais arquivos que incluam este. */
#ifndef DEVUI_THING_ONCE
#if defined(__cplusplus)
#define DEVUI_THING_ONCE inline
#define DEVUI_THING_MEMORY(type, name, n) inline type name[n]
#elif defined(_WIN32)
#define DEVUI_THING_ONCE __declspec(selectany)
#define DEVUI_THING_MEMORY(type, name, n) __declspec(selectany) type name[n] = {0}
#else
#define DEVUI_THING_ONCE __attribute__((weak))
#define DEVUI_THING_MEMORY(type, name, n) __attribute__((weak)) type name[n]
#endif
#endif
#ifndef DEVUI_THING_APART /* uma função que o compilador não junta a outra: o que ela tem na pilha é só dela */
#if defined(__GNUC__)
#define DEVUI_THING_APART __attribute__((noinline))
#else
#define DEVUI_THING_APART __declspec(noinline)
#endif
#endif
#ifndef DEVUI_CONTRACT_FLASH /* no ESP8266, uma constante ocupa RAM se não for posta na flash */
#if defined(ARDUINO_ARCH_ESP8266)
#include <pgmspace.h>
#define DEVUI_CONTRACT_FLASH PROGMEM
#else
#define DEVUI_CONTRACT_FLASH
#endif
#endif

#ifdef __cplusplus

struct LampadasLampadasItem {
    uint8_t intensidade = 0; /* até 200 */
    tf::Bytes<3> cor; /* até 3 B */
};
struct LampadasAlarmesItem {
    uint16_t id = 0;
    tf::Text<10> nome; /* até 10 B */
    tf::Optional<uint8_t> volume;
};
struct LampadasState {
    tf::Items<LampadasLampadasItem, 64> lampadas; /* 64 itens; o front muda */
    tf::List<LampadasAlarmesItem, 4> alarmes; /* até 4 itens */
    float alvo = NAN; /* de -10 a 50.5; NAN: sem valor; o front muda */
    float limite = NAN; /* 1 casa; NAN: sem valor; o front muda */
};
struct LampadasOrdenarIdsItem {
    uint16_t id = 0; /* a partir de 1 */
};
struct LampadasOrdenarParams {
    tf::List<LampadasOrdenarIdsItem, 8> ids; /* até 8 itens */
};
struct LampadasLerReturns {
    tf::Text<600> nota; /* até 600 B */
};
struct LampadasAvisarParams {
    tf::Text<300> texto; /* até 300 B */
    tf::Optional<bool> som;
};
struct LampadasOrdenar : LampadasOrdenarParams, tf::Who {
    typedef LampadasOrdenarParams Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, later = DEVUI_THING_LATER };
};
struct LampadasLer : tf::NoParams, tf::Who {
    typedef tf::NoParams Params;
    typedef LampadasLerReturns Reply;
    enum Answer : uint16_t { ok = 0, later = DEVUI_THING_LATER };
    Reply reply;
};
struct LampadasSet : LampadasState, tf::Who { /* o estado como ficaria */
    typedef LampadasState Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, invalid = DEVUI_THING_INVALID | 255u };
};

namespace lampadas_generated {
extern const devui_thing_contract_t lampadas_contract;
struct On {
    tf::On<LampadasOrdenar> ordenar;
    tf::On<LampadasLer> ler;
    tf::On<LampadasSet> set; /* opcional: confere uma mudança antes de ela valer */
    tf::Changed<LampadasState> changed; /* opcional: o front mudou, e já vale */
};
struct Ui {
    static bool avisar(const LampadasAvisarParams &p) { return devui_thing_emit(&lampadas_contract, 2, &p); }
};
struct Done {
    struct {
        static bool ok() { return devui_thing_done(&lampadas_contract, 0, 0, nullptr); }
    } ordenar;
    struct {
        static bool ok(const LampadasLerReturns &p) { return devui_thing_done(&lampadas_contract, 1, 0, &p); }
    } ler;
};
}

struct LampadasThing : LampadasState, tf::Thing<lampadas_generated::lampadas_contract> {
    lampadas_generated::On on;
    static constexpr lampadas_generated::Ui ui{};
    static constexpr lampadas_generated::Done done{};
};
inline LampadasThing thing;

namespace lampadas_generated {
inline uint16_t lampadas_call(devui_thing_call_t *c)
{
    switch (c->action) {
    case 0: return thing.on.ordenar.run(c);
    case 1: return thing.on.ler.run(c);
    case DEVUI_THING_SET: return thing.on.set.run(c);
    case DEVUI_THING_CHANGED: return thing.on.changed.run(thing);
    default: return DEVUI_THING_NONE;
    }
}

#else /* C */

typedef struct {
    uint8_t intensidade; /* até 200 */
    struct { uint16_t len; uint8_t data[3]; } cor; /* até 3 B */
} LampadasLampadasItem;
typedef struct {
    uint16_t id;
    char nome[11]; /* até 10 B */
    struct { bool has; uint8_t value; } volume;
} LampadasAlarmesItem;
typedef struct {
    LampadasLampadasItem lampadas[64]; /* 64 itens; o front muda */
    struct { uint8_t count; LampadasAlarmesItem items[4]; } alarmes; /* até 4 itens */
    float alvo; /* de -10 a 50.5; NAN: sem valor; o front muda */
    float limite; /* 1 casa; NAN: sem valor; o front muda */
} LampadasState;
typedef struct {
    uint16_t id; /* a partir de 1 */
} LampadasOrdenarIdsItem;
typedef struct {
    struct { uint8_t count; LampadasOrdenarIdsItem items[8]; } ids; /* até 8 itens */
} LampadasOrdenarParams;
typedef struct {
    char nota[601]; /* até 600 B */
} LampadasLerReturns;
typedef struct {
    char texto[301]; /* até 300 B */
    struct { bool has; bool value; } som;
} LampadasAvisarParams;
typedef struct {
    union {
        LampadasState state; /* todas as variáveis, para copiar */
        struct {
            LampadasLampadasItem lampadas[64]; /* 64 itens; o front muda */
            struct { uint8_t count; LampadasAlarmesItem items[4]; } alarmes; /* até 4 itens */
            float alvo; /* de -10 a 50.5; NAN: sem valor; o front muda */
            float limite; /* 1 casa; NAN: sem valor; o front muda */
        };
    };
    struct {
        uint16_t (*ordenar)(const LampadasOrdenarParams *p, const devui_thing_who_t *who);
        uint16_t (*ler)(LampadasLerReturns *reply, const devui_thing_who_t *who);
        uint16_t (*set)(const LampadasState *novo, const devui_thing_who_t *who); /* opcional: confere uma mudança antes de ela valer */
        void (*changed)(const LampadasState *s); /* opcional: o front mudou, e já vale */
    } on;
} lampadas_thing_t;
DEVUI_THING_ONCE lampadas_thing_t lampadas = {.state = {.alvo = NAN, .limite = NAN}};

/* Um parâmetro pode ser uma senha: nada do pedido fica na pilha. */
static void lampadas_wipe(void *p, size_t n)
{
    volatile uint8_t *b = (volatile uint8_t *)p; /* um memset no fim da função o compilador tira */
    while (n-- != 0) {
        *b++ = 0;
    }
}
static DEVUI_THING_APART uint16_t lampadas_run_ordenar(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    LampadasOrdenarParams p;
    if (!devui_thing_read(c, &p)) {
        lampadas_wipe(&p, sizeof p);
        return DEVUI_THING_LOST;
    }
    devui_thing_asker(c, &who);
    answer = lampadas.on.ordenar(&p, &who);
    lampadas_wipe(&p, sizeof p);
    return answer;
}
static DEVUI_THING_APART uint16_t lampadas_run_ler(devui_thing_call_t *c)
{
    struct {
        LampadasLerReturns reply;
    } *const m = devui_thing_borrow(sizeof *m); /* grande demais para a pilha */
    devui_thing_who_t who;
    uint16_t answer;
    if (m == NULL) {
        return DEVUI_THING_BUSY;
    }
    devui_thing_asker(c, &who);
    answer = lampadas.on.ler(&m->reply, &who);
    if (answer == 0 && !devui_thing_returns(c, &m->reply)) {
        answer = DEVUI_THING_LOST;
    }
    devui_thing_give_back(m, sizeof *m);
    return answer;
}
static DEVUI_THING_APART uint16_t lampadas_run_set(devui_thing_call_t *c)
{
    struct {
        LampadasState p;
    } *const m = devui_thing_borrow(sizeof *m); /* grande demais para a pilha */
    devui_thing_who_t who;
    uint16_t answer;
    if (m == NULL) {
        return DEVUI_THING_BUSY;
    }
    if (!devui_thing_read(c, &m->p)) {
        devui_thing_give_back(m, sizeof *m);
        return DEVUI_THING_LOST;
    }
    devui_thing_asker(c, &who);
    answer = lampadas.on.set(&m->p, &who);
    devui_thing_give_back(m, sizeof *m);
    return answer;
}
static uint16_t lampadas_call(devui_thing_call_t *c)
{
    switch (c->action) {
    case 0:
        return lampadas.on.ordenar == NULL ? DEVUI_THING_NONE : lampadas_run_ordenar(c);
    case 1:
        return lampadas.on.ler == NULL ? DEVUI_THING_NONE : lampadas_run_ler(c);
    case DEVUI_THING_SET:
        return lampadas.on.set == NULL ? DEVUI_THING_NONE : lampadas_run_set(c);
    case DEVUI_THING_CHANGED:
        if (lampadas.on.changed == NULL) {
            return DEVUI_THING_NONE;
        }
        lampadas.on.changed(&lampadas.state);
        return 0;
    default:
        return DEVUI_THING_NONE;
    }
}

#endif

#ifdef __cplusplus
inline constexpr LampadasState *lampadas_object = &thing;
#else
#define lampadas_object &lampadas.state
#endif
DEVUI_THING_ONCE const devui_schema_value_t lampadas_values[14] DEVUI_CONTRACT_FLASH = {
    /* min, max, tolerance, offset, has, size, type, flags, decimals, set, from */
    {0u, 0u, 0u, offsetof(LampadasState, lampadas), 0u, 64u, DEVUI_CT_LIST, DEVUI_CF_SCREEN | DEVUI_CF_FIXED, 0u, 2u, 3u},
    {1u, 0u, 0u, offsetof(LampadasState, alarmes.items), 0u, 4u, DEVUI_CT_LIST, DEVUI_CF_SCREEN, 0u, 0u, 0u},
    {0xC1200000u, 0x424A0000u, 0x00000000u, offsetof(LampadasState, alvo), 0u, 0u, DEVUI_CT_FLOAT, DEVUI_CF_SCREEN, 0u, 1u, 1u},
    {0xFFFF8001u, 32767u, 0u, offsetof(LampadasState, limite), 0u, 0u, DEVUI_CT_DECIMAL, DEVUI_CF_SCREEN | DEVUI_CF_NULL, 1u, 2u, 3u},
    {0u, 200u, 0u, offsetof(LampadasLampadasItem, intensidade), 0u, 0u, DEVUI_CT_UINT8, 0u, 0u, 0u, 0u}, /* 4: item de lampadas */
    {0u, 0u, 0u, offsetof(LampadasLampadasItem, cor), 0u, 3u, DEVUI_CT_BYTES, 0u, 0u, 0u, 0u},
    {0u, 65535u, 0u, offsetof(LampadasAlarmesItem, id), 0u, 0u, DEVUI_CT_UINT16, 0u, 0u, 0u, 0u}, /* 6: item de alarmes */
    {0u, 0u, 0u, offsetof(LampadasAlarmesItem, nome), 0u, 10u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u},
    {0u, 255u, 0u, offsetof(LampadasAlarmesItem, volume.value), offsetof(LampadasAlarmesItem, volume.has), 0u, DEVUI_CT_UINT8, DEVUI_CF_OPTIONAL, 0u, 0u, 0u},
    {2u, 0u, 0u, offsetof(LampadasOrdenarParams, ids.items), 0u, 8u, DEVUI_CT_LIST, 0u, 0u, 0u, 0u}, /* 9: ordenar, parâmetros */
    {1u, 65535u, 0u, offsetof(LampadasOrdenarIdsItem, id), 0u, 0u, DEVUI_CT_UINT16, 0u, 0u, 0u, 0u}, /* 10: item de ids */
    {0u, 0u, 0u, offsetof(LampadasLerReturns, nota), 0u, 600u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u}, /* 11: ler, retornos */
    {0u, 0u, 0u, offsetof(LampadasAvisarParams, texto), 0u, 300u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u}, /* 12: avisar, parâmetros */
    {0u, 0u, 0u, offsetof(LampadasAvisarParams, som.value), offsetof(LampadasAvisarParams, som.has), 0u, DEVUI_CT_BOOL, DEVUI_CF_OPTIONAL, 0u, 0u, 0u},
};
DEVUI_THING_ONCE const devui_schema_list_t lampadas_lists[3] DEVUI_CONTRACT_FLASH = {
    /* first, stride, count_at, items */
    {4u, sizeof(LampadasLampadasItem), 0u, 2u}, /* 0: lampadas */
    {6u, sizeof(LampadasAlarmesItem), offsetof(LampadasState, alarmes.count), 3u}, /* 1: alarmes */
    {10u, sizeof(LampadasOrdenarIdsItem), offsetof(LampadasOrdenarParams, ids.count), 1u}, /* 2: ids */
};
DEVUI_THING_ONCE const devui_schema_action_t lampadas_actions[3] DEVUI_CONTRACT_FLASH = {
    /* timeout, params, returns, params_size, param_count, return_count, to, role, from, flags */
    {10000u, 9u, 0u, sizeof(LampadasOrdenarParams), 1u, 0u, 1u, 2u, 3u, 0u}, /* 0: ordenar */
    {10000u, 0u, 11u, 0u, 0u, 1u, 1u, 3u, 3u, DEVUI_SCHEMA_READS}, /* 1: ler */
    {0u, 12u, 0u, sizeof(LampadasAvisarParams), 2u, 0u, 2u, 0u, 0u, 0u}, /* 2: avisar */
};
DEVUI_THING_ONCE const devui_contract_field_t lampadas_fields[4] DEVUI_CONTRACT_FLASH = {
    /* os mesmos campos, para o motor da tela e do histórico: offset, tolerance, scale, max, type, flags */
    {(uint32_t)offsetof(LampadasState, lampadas), 0u, (uint32_t)sizeof(((LampadasState *)0)->lampadas), 0u, DEVUI_CT_LIST, DEVUI_CF_SCREEN},
    {(uint32_t)offsetof(LampadasState, alarmes), 0u, (uint32_t)sizeof(((LampadasState *)0)->alarmes), 0u, DEVUI_CT_LIST, DEVUI_CF_SCREEN},
    {(uint32_t)offsetof(LampadasState, alvo), 0u, 1u, 0u, DEVUI_CT_FLOAT, DEVUI_CF_SCREEN},
    {(uint32_t)offsetof(LampadasState, limite), 0u, 10u, 0u, DEVUI_CT_DECIMAL, DEVUI_CF_SCREEN | DEVUI_CF_NULL},
};
DEVUI_THING_MEMORY(uint32_t, lampadas_work, 293);
DEVUI_THING_MEMORY(uint32_t, lampadas_queue, 274);
DEVUI_THING_MEMORY(devui_thing_later_t, lampadas_later, 2);
DEVUI_THING_ONCE const devui_thing_def_t lampadas_def DEVUI_CONTRACT_FLASH = {
    {"lampadas", lampadas_values, lampadas_lists, devui_schema_lists, lampadas_actions,
     {0x96, 0x7b, 0x62, 0x1c, 0xe6, 0xaf, 0xbe, 0x8c, 0xdf, 0x07, 0x07, 0x4f, 0x3f, 0xfc, 0xb6, 0xc9,
      0x52, 0xa5, 0xfa, 0xbb, 0x26, 0x6c, 0xda, 0x67, 0xca, 0xe6, 0x64, 0xf8, 0xf0, 0xad, 0x9b, 0xa6},
     1u, 4u, 3u, 4u, 3u, false}, /* fields, actions, screen, set, history only */
    lampadas_call, lampadas_object, (uint8_t *)lampadas_queue, lampadas_later, NULL,
    1096u, sizeof(LampadasState), false, true}; /* counts, reader */
DEVUI_THING_ONCE const devui_thing_contract_t lampadas_contract = {{
    "lampadas", lampadas_fields, 4u, 1u,
    {0x96, 0x7b, 0x62, 0x1c, 0xe6, 0xaf, 0xbe, 0x8c, 0xdf, 0x07, 0x07, 0x4f, 0x3f, 0xfc, 0xb6, 0xc9,
     0x52, 0xa5, 0xfa, 0xbb, 0x26, 0x6c, 0xda, 0x67, 0xca, 0xe6, 0x64, 0xf8, 0xf0, 0xad, 0x9b, 0xa6},
    /* screen: every, alive, whole, idle; history: every, send.time, send.samples, send.bytes, live */
    {2000u, 30000u, 60000u, 0u, 0u, 0u, 0u, 0u, 0u},
    (uint32_t)sizeof(LampadasState), 0u,
    false, false, false, /* variable sample, history only, app */
    lampadas_work, (uint32_t)sizeof(lampadas_work),
    NULL, 0u
}, &lampadas_def};
#ifndef __cplusplus
#undef lampadas_object
#endif

#ifdef __cplusplus
} /* namespace lampadas_generated */
#else

/* A versão do firmware de quem não dá outra, nem tem a do projeto (o PROJECT_VER do ESP-IDF): a data em que o arquivo que
 * chama o begin foi compilado. */
static inline const char *lampadas_built(void)
{
    static char text[17];
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *const d = __DATE__, *const t = __TIME__;
    int m = 0;
    while (m < 11 && memcmp(months + 3 * m, d, 3) != 0) {
        m++;
    }
    memcpy(text, d + 7, 4);
    text[4] = text[7] = '-';
    text[5] = (char)('0' + (m + 1) / 10);
    text[6] = (char)('0' + (m + 1) % 10);
    text[8] = d[4] == ' ' ? '0' : d[4];
    text[9] = d[5];
    text[10] = ' ';
    memcpy(text + 11, t, 5);
    return text;
}
/* `o->config`: um devui_config_t inteiro, para quem não usa o padrão; `abi` e `built` não precisam ser preenchidos. 0, ou o
 * erro do SDK. */
static inline int lampadas_begin_with(lampadas_thing_t *c, const struct devui_thing_options *o)
{
    struct devui_thing_options x = *o;
    (void)c;
    x.abi = DEVUI_THING_ABI;
    x.built = lampadas_built();
    return devui_thing_begin(&lampadas_contract, &x);
}
/* `key`: a chave do produto (pk_...). */
static inline int lampadas_begin(lampadas_thing_t *c, const char *key)
{
    const struct devui_thing_options o = {.key = key};
    return lampadas_begin_with(c, &o);
}
/* Publica o que mudou e atende os pedidos; depois dorme até wait_ms, ou até chegar um pedido. */
static inline void lampadas_loop(lampadas_thing_t *c, uint32_t wait_ms)
{
    (void)c;
    devui_thing_wait(&lampadas_contract, wait_ms);
}
/* Um texto numa variável, num parâmetro ou num retorno: lampadas_text(p.nome, sizeof p.nome, "..."). O maior é cortado onde
 * começa um caractere. */
static inline void lampadas_text(char *to, size_t size, const char *from)
{
    size_t n = 0;
    from = from != NULL ? from : "";
    for (; n + 1 < size && *from != 0; n++) {
        to[n] = *from++;
    }
    if (((uint8_t)*from & 0xC0u) == 0x80u) {
        while (n != 0 && ((uint8_t)to[--n] & 0xC0u) == 0x80u) {
        }
    }
    memset(to + n, 0, size - n);
}
/* Um item novo no fim de alarmes, vazio, para preencher; NULL com a lista cheia. */
static inline LampadasAlarmesItem *lampadas_add_alarmes(lampadas_thing_t *c)
{
    LampadasAlarmesItem *x;
    if (c->alarmes.count >= 4u) {
        return NULL;
    }
    x = &c->alarmes.items[c->alarmes.count++];
    memset(x, 0, sizeof *x);
    return x;
}
/* Tira o item da posição `at`, de 0 em diante; false se não há. */
static inline bool lampadas_remove_alarmes(lampadas_thing_t *c, size_t at)
{
    if (at >= c->alarmes.count || c->alarmes.count > 4u) {
        return false;
    }
    c->alarmes.count--;
    memmove(&c->alarmes.items[at], &c->alarmes.items[at + 1u], (c->alarmes.count - at) * sizeof c->alarmes.items[0]);
    memset(&c->alarmes.items[c->alarmes.count], 0, sizeof c->alarmes.items[0]);
    return true;
}
static inline bool lampadas_done_ordenar(lampadas_thing_t *c, uint16_t answer) { (void)c; return devui_thing_done(&lampadas_contract, 0, answer, NULL); }
static inline bool lampadas_done_ler(lampadas_thing_t *c, uint16_t answer, const LampadasLerReturns *reply) { (void)c; return devui_thing_done(&lampadas_contract, 1, answer, reply); }
static inline bool lampadas_ui_avisar(lampadas_thing_t *c, const LampadasAvisarParams *p) { (void)c; return devui_thing_emit(&lampadas_contract, 2, p); }

#endif

#ifdef DEVUI_CONN_TXQ
#define LAMPADAS_TXQ DEVUI_CONN_TXQ
#else
#define LAMPADAS_TXQ 4096u /* o padrão de devui_conn.h */
#endif
static_assert(476u <= LAMPADAS_TXQ, "lampadas: o estado completo chega a 466 B e não cabe na fila de envio deste chip, DEVUI_CONN_TXQ; o que mais pesa é lampadas, com 384 B (uma lista maior se devolve em partes, por uma action, ou fica no banco de dados)");
static_assert(614u <= LAMPADAS_TXQ, "lampadas: a resposta de ler chega a 604 B e não cabe na fila de envio deste chip, DEVUI_CONN_TXQ; o que mais pesa é nota, com 602 B");
static_assert(320u <= LAMPADAS_TXQ, "lampadas: a action avisar para o front chega a 310 B e não cabe na fila de envio deste chip, DEVUI_CONN_TXQ; o que mais pesa é texto, com 302 B");
#undef LAMPADAS_TXQ

#endif
