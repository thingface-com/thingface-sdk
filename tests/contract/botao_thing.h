/* botao, versão 1. Gerado por `devui schema gen`: não edite; mude o esquema e gere de novo.
 *
 *   pedido de action: até 6 B (tocar)
 *   resposta de action: até 2 B (tocar)
 *   RAM no ESP8266: até 820 B (motor 400, fila dos pedidos 256, variáveis 8, funções 4, esquema 136, actions 16)
 *   flash: 104 B de tabelas, além do código do SDK
 */
#ifndef BOTAO_H
#define BOTAO_H

#ifdef DEVUI_THING_SCHEMA
#error "um programa tem um esquema só, e botao.h é o segundo: junte os dois num só"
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
#error "botao.h pede C11 ou mais novo: compile com -std=gnu11"
#endif
#endif
#if DEVUI_THING_ABI != 1 || DEVUI_SCHEMA_ABI != 1
#error "botao.h foi gerado para outra versão do SDK do ThingFace: gere o código de novo com o devui do SDK instalado"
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

struct BotaoState {
};
struct BotaoTocar : tf::NoParams, tf::Who {
    typedef tf::NoParams Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, later = DEVUI_THING_LATER };
};

namespace botao_generated {
extern const devui_thing_contract_t botao_contract;
struct On {
    tf::On<BotaoTocar> tocar;
};
struct Done {
    struct {
        static bool ok() { return devui_thing_done(&botao_contract, 0, 0, nullptr); }
    } tocar;
};
}

struct BotaoThing : BotaoState, tf::Thing<botao_generated::botao_contract> {
    botao_generated::On on;
    static constexpr botao_generated::Done done{};
};
inline BotaoThing thing;

namespace botao_generated {
inline uint16_t botao_call(devui_thing_call_t *c)
{
    switch (c->action) {
    case 0: return thing.on.tocar.run(c);
    default: return DEVUI_THING_NONE;
    }
}

#else /* C */

typedef struct {
    uint8_t empty; /* sem campos */
} BotaoState;
typedef struct {
    union {
        BotaoState state; /* todas as variáveis, para copiar */
        struct {
            uint8_t empty; /* sem campos */
        };
    };
    struct {
        uint16_t (*tocar)(const devui_thing_who_t *who);
    } on;
} botao_thing_t;
DEVUI_THING_ONCE botao_thing_t botao = {0};

static DEVUI_THING_APART uint16_t botao_run_tocar(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    devui_thing_asker(c, &who);
    answer = botao.on.tocar(&who);
    return answer;
}
static uint16_t botao_call(devui_thing_call_t *c)
{
    switch (c->action) {
    case 0:
        return botao.on.tocar == NULL ? DEVUI_THING_NONE : botao_run_tocar(c);
    default:
        return DEVUI_THING_NONE;
    }
}

#endif

#ifdef __cplusplus
inline constexpr BotaoState *botao_object = &thing;
#else
#define botao_object &botao.state
#endif
DEVUI_THING_ONCE const devui_schema_action_t botao_actions[1] DEVUI_CONTRACT_FLASH = {
    /* timeout, params, returns, params_size, param_count, return_count, to, role, from, flags */
    {10000u, 0u, 0u, 0u, 0u, 0u, 1u, 2u, 3u, 0u}, /* 0: tocar */
};
DEVUI_THING_MEMORY(uint32_t, botao_queue, 64);
DEVUI_THING_MEMORY(devui_thing_later_t, botao_later, 1);
DEVUI_THING_ONCE const devui_thing_def_t botao_def DEVUI_CONTRACT_FLASH = {
    {"botao", NULL, NULL, NULL, botao_actions,
     {0x27, 0xfa, 0xae, 0x08, 0xae, 0x71, 0x57, 0x57, 0x5a, 0xa1, 0x5e, 0x25, 0xcf, 0x74, 0x11, 0x5c,
      0xa3, 0xad, 0x1b, 0x92, 0xe5, 0xc3, 0xd2, 0xbc, 0x56, 0xfe, 0x67, 0xe7, 0x82, 0x8d, 0x82, 0x06},
     1u, 0u, 1u, 0u, 0u, false}, /* fields, actions, screen, set, history only */
    botao_call, botao_object, (uint8_t *)botao_queue, botao_later, NULL,
    256u, sizeof(BotaoState), false, false}; /* counts, reader */
DEVUI_THING_ONCE const devui_thing_contract_t botao_contract = {{
    "botao", NULL, 0u, 1u,
    {0x27, 0xfa, 0xae, 0x08, 0xae, 0x71, 0x57, 0x57, 0x5a, 0xa1, 0x5e, 0x25, 0xcf, 0x74, 0x11, 0x5c,
     0xa3, 0xad, 0x1b, 0x92, 0xe5, 0xc3, 0xd2, 0xbc, 0x56, 0xfe, 0x67, 0xe7, 0x82, 0x8d, 0x82, 0x06},
    /* screen: every, alive, whole, idle; history: every, send.time, send.samples, send.bytes, live */
    {0u, 30000u, 60000u, 0u, 0u, 0u, 0u, 0u, 0u},
    (uint32_t)sizeof(BotaoState), 0u,
    false, false, false, /* variable sample, history only, app */
    NULL, 0u,
    NULL, 0u
}, &botao_def};
#ifndef __cplusplus
#undef botao_object
#endif

#ifdef __cplusplus
} /* namespace botao_generated */
#else

/* A versão do firmware de quem não dá outra, nem tem a do projeto (o PROJECT_VER do ESP-IDF): a data em que o arquivo que
 * chama o begin foi compilado. */
static inline const char *botao_built(void)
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
static inline int botao_begin_with(botao_thing_t *c, const struct devui_thing_options *o)
{
    struct devui_thing_options x = *o;
    (void)c;
    x.abi = DEVUI_THING_ABI;
    x.built = botao_built();
    return devui_thing_begin(&botao_contract, &x);
}
/* `key`: a chave do produto (pk_...). */
static inline int botao_begin(botao_thing_t *c, const char *key)
{
    const struct devui_thing_options o = {.key = key};
    return botao_begin_with(c, &o);
}
/* Publica o que mudou e atende os pedidos; depois dorme até wait_ms, ou até chegar um pedido. */
static inline void botao_loop(botao_thing_t *c, uint32_t wait_ms)
{
    (void)c;
    devui_thing_wait(&botao_contract, wait_ms);
}
static inline bool botao_done_tocar(botao_thing_t *c, uint16_t answer) { (void)c; return devui_thing_done(&botao_contract, 0, answer, NULL); }

#endif
#endif
