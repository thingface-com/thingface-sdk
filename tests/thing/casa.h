/* casa, versão 1. Gerado por `devui schema gen`: não edite; mude o esquema e gere de novo.
 *
 *   tela: 3 dos 3 campos, até 4 B de valores no estado completo
 *   amostra: 2 B no pior caso, uma a cada 1 min
 *   pacote: nenhum, cada amostra vai na hora
 *   memória do histórico: 512 B, 224 amostras fora 4 cabeçalhos de trecho de 16 B: 3 h 44 min sem a nuvem
 *   margem: 444 B acima dos 68 B que as regras pedem
 *   pedido de mudança: 1 dos 3 campos, até 7 B
 *   pedido de action: até 8 B (portao.abrir)
 *   resposta de action: até 2 B (portao.abrir)
 *   action para o front: até 8 B (portao.abrir)
 *   RAM no ESP8266: até 1.412 B (motor 448, histórico 512, fila dos pedidos 256, variáveis 20, funções 12, tela 12, esquema 136, actions 16)
 *   flash: 248 B de tabelas, além do código do SDK
 */
#ifndef CASA_H
#define CASA_H

#ifdef DEVUI_THING_SCHEMA
#error "um programa tem um esquema só, e casa.h é o segundo: junte os dois num só"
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
#error "casa.h pede C11 ou mais novo: compile com -std=gnu11"
#endif
#endif
#if DEVUI_THING_ABI != 1 || DEVUI_SCHEMA_ABI != 1
#error "casa.h foi gerado para outra versão do SDK do ThingFace: gere o código de novo com o devui do SDK instalado"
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

struct CasaState {
    float temperatura = NAN; /* °C; 1 casa; NAN: sem valor */
    struct {
        uint8_t intensidade = 0; /* o front muda */
    } lampada;
    struct {
        bool aberto = false;
    } portao;
};
struct CasaPortaoAbrirParams {
    uint16_t tempo = 0; /* s; de 1 a 120 */
};
struct CasaPortaoAbrir : CasaPortaoAbrirParams, tf::Who {
    typedef CasaPortaoAbrirParams Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, sem_energia = 1, later = DEVUI_THING_LATER };
};
typedef CasaPortaoAbrir PortaoAbrir;
struct CasaSet : CasaState, tf::Who { /* o estado como ficaria */
    typedef CasaState Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, invalid = DEVUI_THING_INVALID | 255u };
};

namespace casa_generated {
extern const devui_thing_contract_t casa_contract;
struct On {
    struct {
        tf::On<CasaPortaoAbrir> abrir;
    } portao;
    tf::On<CasaSet> set; /* opcional: confere uma mudança antes de ela valer */
    tf::Changed<CasaState> changed; /* opcional: o front mudou, e já vale */
};
struct Ui {
    struct {
        static bool abrir(const CasaPortaoAbrirParams &p) { return devui_thing_emit(&casa_contract, 0, &p); }
    } portao;
};
struct Done {
    struct {
        struct {
            static bool ok() { return devui_thing_done(&casa_contract, 0, 0, nullptr); }
            static bool sem_energia() { return devui_thing_done(&casa_contract, 0, 1, nullptr); }
        } abrir;
    } portao;
};
}

struct CasaThing : CasaState, tf::Thing<casa_generated::casa_contract> {
    casa_generated::On on;
    static constexpr casa_generated::Ui ui{};
    static constexpr casa_generated::Done done{};
};
inline CasaThing thing;

namespace casa_generated {
inline uint16_t casa_call(devui_thing_call_t *c)
{
    switch (c->action) {
    case 0: return thing.on.portao.abrir.run(c);
    case DEVUI_THING_SET: return thing.on.set.run(c);
    case DEVUI_THING_CHANGED: return thing.on.changed.run(thing);
    default: return DEVUI_THING_NONE;
    }
}

#else /* C */

typedef struct {
    float temperatura; /* °C; 1 casa; NAN: sem valor */
    struct {
        uint8_t intensidade; /* o front muda */
    } lampada;
    struct {
        bool aberto;
    } portao;
} CasaState;
typedef struct {
    uint16_t tempo; /* s; de 1 a 120 */
} CasaPortaoAbrirParams;
enum { CASA_PORTAO_ABRIR_SEM_ENERGIA = 1 }; /* portao.abrir: 0 é ok, e DEVUI_THING_LATER, depois */
typedef struct {
    union {
        CasaState state; /* todas as variáveis, para copiar */
        struct {
            float temperatura; /* °C; 1 casa; NAN: sem valor */
            struct {
                uint8_t intensidade; /* o front muda */
            } lampada;
            struct {
                bool aberto;
            } portao;
        };
    };
    struct {
        uint16_t (*portao_abrir)(const CasaPortaoAbrirParams *p, const devui_thing_who_t *who);
        uint16_t (*set)(const CasaState *novo, const devui_thing_who_t *who); /* opcional: confere uma mudança antes de ela valer */
        void (*changed)(const CasaState *s); /* opcional: o front mudou, e já vale */
    } on;
} casa_thing_t;
DEVUI_THING_ONCE casa_thing_t casa = {.state = {.temperatura = NAN}};

/* Um parâmetro pode ser uma senha: nada do pedido fica na pilha. */
static void casa_wipe(void *p, size_t n)
{
    volatile uint8_t *b = (volatile uint8_t *)p; /* um memset no fim da função o compilador tira */
    while (n-- != 0) {
        *b++ = 0;
    }
}
static DEVUI_THING_APART uint16_t casa_run_portao_abrir(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    CasaPortaoAbrirParams p;
    if (!devui_thing_read(c, &p)) {
        casa_wipe(&p, sizeof p);
        return DEVUI_THING_LOST;
    }
    devui_thing_asker(c, &who);
    answer = casa.on.portao_abrir(&p, &who);
    casa_wipe(&p, sizeof p);
    return answer;
}
static DEVUI_THING_APART uint16_t casa_run_set(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    CasaState novo;
    if (!devui_thing_read(c, &novo)) {
        casa_wipe(&novo, sizeof novo);
        return DEVUI_THING_LOST;
    }
    devui_thing_asker(c, &who);
    answer = casa.on.set(&novo, &who);
    casa_wipe(&novo, sizeof novo);
    return answer;
}
static uint16_t casa_call(devui_thing_call_t *c)
{
    switch (c->action) {
    case 0:
        return casa.on.portao_abrir == NULL ? DEVUI_THING_NONE : casa_run_portao_abrir(c);
    case DEVUI_THING_SET:
        return casa.on.set == NULL ? DEVUI_THING_NONE : casa_run_set(c);
    case DEVUI_THING_CHANGED:
        if (casa.on.changed == NULL) {
            return DEVUI_THING_NONE;
        }
        casa.on.changed(&casa.state);
        return 0;
    default:
        return DEVUI_THING_NONE;
    }
}

#endif

#ifdef __cplusplus
inline constexpr CasaState *casa_object = &thing;
#else
#define casa_object &casa.state
#endif
DEVUI_THING_ONCE const devui_schema_value_t casa_values[4] DEVUI_CONTRACT_FLASH = {
    /* min, max, tolerance, offset, has, size, type, flags, decimals, set, from */
    {0xFFFF8001u, 32767u, 0u, offsetof(CasaState, temperatura), 0u, 0u, DEVUI_CT_DECIMAL, DEVUI_CF_SCREEN | DEVUI_CF_HISTORY, 1u, 0u, 0u},
    {0u, 255u, 0u, offsetof(CasaState, lampada.intensidade), 0u, 0u, DEVUI_CT_UINT8, DEVUI_CF_SCREEN, 0u, 2u, 3u},
    {0u, 0u, 0u, offsetof(CasaState, portao.aberto), 0u, 0u, DEVUI_CT_BOOL, DEVUI_CF_SCREEN | DEVUI_CF_URGENT, 0u, 0u, 0u},
    {1u, 120u, 0u, offsetof(CasaPortaoAbrirParams, tempo), 0u, 0u, DEVUI_CT_UINT16, 0u, 0u, 0u, 0u}, /* 3: portao.abrir, parâmetros */
};
DEVUI_THING_ONCE const devui_schema_action_t casa_actions[1] DEVUI_CONTRACT_FLASH = {
    /* timeout, params, returns, params_size, param_count, return_count, to, role, from, flags */
    {10000u, 3u, 0u, sizeof(CasaPortaoAbrirParams), 1u, 0u, 3u, 2u, 3u, 0u}, /* 0: portao.abrir */
};
DEVUI_THING_ONCE const devui_contract_field_t casa_fields[3] DEVUI_CONTRACT_FLASH = {
    /* os mesmos campos, para o motor da tela e do histórico: offset, tolerance, scale, max, type, flags */
    {(uint32_t)offsetof(CasaState, temperatura), 0u, 10u, 0u, DEVUI_CT_DECIMAL, DEVUI_CF_SCREEN | DEVUI_CF_HISTORY | DEVUI_CF_NULL},
    {(uint32_t)offsetof(CasaState, lampada.intensidade), 0u, 1u, 0u, DEVUI_CT_UINT8, DEVUI_CF_SCREEN},
    {(uint32_t)offsetof(CasaState, portao.aberto), 0u, 1u, 0u, DEVUI_CT_BOOL, DEVUI_CF_SCREEN | DEVUI_CF_URGENT},
};
DEVUI_THING_MEMORY(uint32_t, casa_work, 3);
DEVUI_THING_MEMORY(uint32_t, casa_history, 128);
DEVUI_THING_MEMORY(uint32_t, casa_queue, 64);
DEVUI_THING_MEMORY(devui_thing_later_t, casa_later, 1);
DEVUI_THING_ONCE const devui_thing_def_t casa_def DEVUI_CONTRACT_FLASH = {
    {"casa", casa_values, NULL, NULL, casa_actions,
     {0x71, 0xa8, 0x7f, 0x41, 0x4f, 0x90, 0xd0, 0x60, 0xe2, 0x8b, 0xdb, 0x2e, 0x46, 0x3f, 0x19, 0xa3,
      0xd4, 0x30, 0x39, 0x58, 0x51, 0xa8, 0x02, 0x0f, 0x58, 0x9f, 0x63, 0x78, 0x3c, 0xe9, 0xb6, 0x52},
     1u, 3u, 1u, 3u, 1u, false}, /* fields, actions, screen, set, history only */
    casa_call, casa_object, (uint8_t *)casa_queue, casa_later, NULL,
    256u, sizeof(CasaState), false, false}; /* counts, reader */
DEVUI_THING_ONCE const devui_thing_contract_t casa_contract = {{
    "casa", casa_fields, 3u, 1u,
    {0x71, 0xa8, 0x7f, 0x41, 0x4f, 0x90, 0xd0, 0x60, 0xe2, 0x8b, 0xdb, 0x2e, 0x46, 0x3f, 0x19, 0xa3,
     0xd4, 0x30, 0x39, 0x58, 0x51, 0xa8, 0x02, 0x0f, 0x58, 0x9f, 0x63, 0x78, 0x3c, 0xe9, 0xb6, 0x52},
    /* screen: every, alive, whole, idle; history: every, send.time, send.samples, send.bytes, live */
    {2000u, 30000u, 60000u, 0u, 60000u, 0u, 0u, 0u, 1u},
    (uint32_t)sizeof(CasaState), 2u,
    false, false, false, /* variable sample, history only, app */
    casa_work, (uint32_t)sizeof(casa_work),
    casa_history, 512u
}, &casa_def};
#ifndef __cplusplus
#undef casa_object
#endif

#ifdef __cplusplus
} /* namespace casa_generated */
#else

/* A versão do firmware de quem não dá outra, nem tem a do projeto (o PROJECT_VER do ESP-IDF): a data em que o arquivo que
 * chama o begin foi compilado. */
static inline const char *casa_built(void)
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
static inline int casa_begin_with(casa_thing_t *c, const struct devui_thing_options *o)
{
    struct devui_thing_options x = *o;
    (void)c;
    x.abi = DEVUI_THING_ABI;
    x.built = casa_built();
    return devui_thing_begin(&casa_contract, &x);
}
/* `key`: a chave do produto (pk_...). */
static inline int casa_begin(casa_thing_t *c, const char *key)
{
    const struct devui_thing_options o = {.key = key};
    return casa_begin_with(c, &o);
}
/* Publica o que mudou e atende os pedidos; depois dorme até wait_ms, ou até chegar um pedido. */
static inline void casa_loop(casa_thing_t *c, uint32_t wait_ms)
{
    (void)c;
    devui_thing_wait(&casa_contract, wait_ms);
}
static inline bool casa_ui_portao_abrir(casa_thing_t *c, const CasaPortaoAbrirParams *p) { (void)c; return devui_thing_emit(&casa_contract, 0, p); }
static inline bool casa_done_portao_abrir(casa_thing_t *c, uint16_t answer) { (void)c; return devui_thing_done(&casa_contract, 0, answer, NULL); }

#endif
#endif
