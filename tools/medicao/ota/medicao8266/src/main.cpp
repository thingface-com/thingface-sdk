/*
 * Firmware de teste da T37.4 (OTA, proposta 2026-11-14 §5, "ESP8266"), core 3.1.2: mede a 80 e a 160 MHz
 *   A. sem Wi-Fi: os verificadores Ed25519 candidatos (correção nos vetores, tempo de UMA verificação do cabeçalho de
 *      100 B, pilha na cont), e o sha256 do BearSSL do core sobre 1 MB em RAM e lendo da flash (0x100000, só leitura);
 *   B. com Wi-Fi: a vazão do modo canal (D-OTA14) contra canal_servidor.py: pedaços de 1016 B por WSS (TLS 1.2,
 *      ECDHE-ECDSA-CHACHA20-POLY1305, buffers de 4 KB + 512 B como os do SDK), pedidos com crédito, cada um gravado
 *      pelo Updater do core no espaço livre abaixo do sistema de arquivos. O Update.end() só é chamado antes do fim
 *      (falha de propósito: nada de comando ao eboot, o firmware não troca). No fim, a região gravada é relida da
 *      flash e o sha256 conferido com o do servidor.
 * Nunca escreve fora de [FS_start - (tamanho + 4 KB), FS_start); o Wi-Fi usa a configuração já gravada na placa, sem
 * gravar nada (persistent(false)). As linhas começam por "T374|"; o resumo se repete a cada 15 s.
 * Não faz parte do SDK publicado (tools/medicao).
 */
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <Updater.h>
#include <WiFiClientSecureBearSSL.h>
#include <bearssl/bearssl_hash.h>
#include <cont.h>
#include <flash_hal.h>
#include <umm_malloc/umm_malloc.h>
#include <umm_malloc/umm_malloc_cfg.h>

extern "C" {
#include <user_interface.h>
#include "candidatos.h"
#include "vetores.h"
}

#ifndef MED_CANAL
#define MED_CANAL 1
#endif
#if MED_CANAL
#include "cert_teste.h"
#endif

#ifndef CANAL_HOST
#define CANAL_HOST 192, 168, 0, 138
#endif
#ifndef CANAL_PORTA
#define CANAL_PORTA 18443
#endif

#define OUT "T374|"
#define PEDACO 1016u
#ifndef MED_REPETE
#define MED_REPETE 3 /* cada tamanho e janela, 3 vezes */
#endif

extern "C" cont_t *g_pcont;

static char s_log[3600];
static size_t s_log_len;
static int s_falhas;

static void sai(const char *fmt, ...)
{
    char linha[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(linha, sizeof linha, fmt, ap);
    va_end(ap);
    Serial.print(linha);
    size_t k = strlen(linha);
    if (s_log_len + k < sizeof s_log) {
        memcpy(s_log + s_log_len, linha, k);
        s_log_len += k;
    }
}

/* o watchdog de hardware (~8 s) e o de software (~3 s) não são alimentados durante uma verificação longa */
static void wdt_desliga()
{
    ESP.wdtDisable();
    *((volatile uint32_t *)0x60000900) &= ~1u;
}
static void wdt_liga()
{
    *((volatile uint32_t *)0x60000900) |= 1u;
    ESP.wdtEnable(0u);
    ESP.wdtFeed();
}

/* Com MED_THUNK (o env cmp), cada verificação roda na pilha de 6.200 B que o core aloca no heap para o BearSSL
 * (StackThunk), fora da cont de 4 KB: o orlp e o TweetNaCl estouram a cont (visto em 14/11: a placa travou), e a
 * pilha de cada um sai pelo stack_thunk_get_max_usage() do core. Sem ele (o env med), a chamada é direta, na cont. */
#ifndef MED_THUNK
#define MED_THUNK 0
#endif
#if MED_THUNK
#include <StackThunk.h>
static const candidato_t *s_tc;
static const vetor_t *s_tx;
extern "C" int med_chama(void);
extern "C" int med_chama(void)
{
    return s_tc->verificar(s_tx->sig, s_tx->pk, s_tx->msg, s_tx->len);
}
make_stack_thunk(med_chama);
extern "C" int thunk_med_chama(void);
#endif

static int verifica(const candidato_t *c, const vetor_t *x)
{
#if MED_THUNK
    s_tc = c;
    s_tx = x;
    return thunk_med_chama();
#else
    return c->verificar(x->sig, x->pk, x->msg, x->len);
#endif
}

static void correcao()
{
    for (size_t c = 0; c + 1 < N_CANDIDATOS; c++) {
        int erros = 0, estrito = 1;
        for (size_t v = 0; v < N_VETORES; v++) {
            const vetor_t *x = &VETORES[v];
            wdt_desliga();
            int r = verifica(&CANDIDATOS[c], x);
            wdt_liga();
            if (x->so_estrito) {
                estrito = (r == 0);
            } else if (r != x->esperado) {
                erros++;
                sai(OUT "FALHA|vetor|%s|%s|deu %d\n", CANDIDATOS[c].nome, x->nome, r);
            }
            delay(1);
        }
        s_falhas += erros;
        sai(OUT "V|%s|%u vetores|erros=%d|estrito=%s\n", CANDIDATOS[c].nome, (unsigned)N_VETORES, erros,
            estrito ? "sim" : "nao");
    }
}

static const uint32_t GUARDA = 0xfeefeffe; /* o CONT_STACKGUARD do core (cont_util.cpp) */

/* A pilha de uma chamada na cont (4 KB; só no env med, com o Monocypher: o orlp e o TweetNaCl estouram a cont e
 * corrompem o que fica abaixo dela, como se viu em 14/11): pinta de CONT_STACKGUARD o que está abaixo do sp atual
 * (menos 64 B de folga) e, depois da chamada, conta de baixo para cima o que ficou pintado. */
static void __attribute__((noinline)) pilha_de(const candidato_t *c, unsigned *usada, unsigned *livre_cont)
{
    uint32_t sp;
    asm volatile("mov %0, a1" : "=r"(sp));
    uint32_t *fundo = &g_pcont->stack[0];
    uint32_t *ate = (uint32_t *)((sp - 64u) & ~3u);
    for (uint32_t *p = fundo; p < ate; p++) {
        *p = GUARDA;
    }
    const vetor_t *x = &VETORES[V_MEDIDO];
    wdt_desliga();
    int r = c->verificar(x->sig, x->pk, x->msg, x->len);
    wdt_liga();
    uint32_t *p = fundo;
    while (p < ate && *p == GUARDA) {
        p++;
    }
    *usada = sp - (uint32_t)p;
    *livre_cont = (uint32_t)p - (uint32_t)fundo;
    if (r != 1 && c != &CANDIDATOS[N_CANDIDATOS - 1]) { /* a base (a última) sempre devolve 0 */
        s_falhas++;
        sai(OUT "FALHA|pilha|%s recusou\n", c->nome);
    }
}

static void pilha()
{
#if MED_THUNK
    {
        unsigned u[6];
        for (size_t c = 0; c < N_CANDIDATOS && c < 6; c++) {
            stack_thunk_repaint();
            wdt_desliga();
            verifica(&CANDIDATOS[c], &VETORES[V_MEDIDO]);
            wdt_liga();
            u[c] = stack_thunk_get_max_usage();
            delay(1);
        }
        unsigned b = u[N_CANDIDATOS - 1];
        for (size_t c = 0; c + 1 < N_CANDIDATOS; c++) {
            sai(OUT "P|%s|pilha_us=%u|bruta=%u|base=%u|pilha_do_thunk=%u\n", CANDIDATOS[c].nome, u[c] - b, u[c], b,
                (unsigned)(stack_thunk_get_stack_top() - stack_thunk_get_stack_bot() + 4u));
        }
        return;
    }
#endif
    unsigned usada[6], livre[6];
    for (size_t c = 0; c < N_CANDIDATOS && c < 6; c++) {
        pilha_de(&CANDIDATOS[c], &usada[c], &livre[c]);
        delay(1);
    }
    unsigned base = usada[N_CANDIDATOS - 1];
    for (size_t c = 0; c + 1 < N_CANDIDATOS; c++) {
        sai(OUT "P|%s|pilha_us=%u|bruta=%u|base=%u|cont_livre_no_pico=%u\n", CANDIDATOS[c].nome, usada[c] - base,
            usada[c], base, livre[c]);
    }
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void tempo(int mhz)
{
    const vetor_t *x = &VETORES[V_MEDIDO];
    for (size_t c = 0; c + 1 < N_CANDIDATOS; c++) {
        const int n = strcmp(CANDIDATOS[c].nome, "tweetnacl") == 0 ? 3 : 9;
        uint32_t us[9], cic_min = UINT32_MAX;
        for (int i = -1; i < n; i++) {
            wdt_desliga();
            uint32_t c0 = ESP.getCycleCount();
            uint32_t t0 = micros();
            int r = verifica(&CANDIDATOS[c], x);
            uint32_t t1 = micros();
            uint32_t c1 = ESP.getCycleCount();
            wdt_liga();
            if (r != 1) {
                s_falhas++;
                sai(OUT "FALHA|tempo|%s\n", CANDIDATOS[c].nome);
            }
            if (i >= 0) {
                us[i] = t1 - t0;
                if (c1 - c0 < cic_min) {
                    cic_min = c1 - c0;
                }
            }
            delay(2);
        }
        qsort(us, n, sizeof us[0], cmp_u32);
        sai(OUT "T|%d|%s|n=%d|med_us=%u|min_us=%u|max_us=%u|min_ciclos=%u\n", mhz, CANDIDATOS[c].nome, n,
            (unsigned)us[n / 2], (unsigned)us[0], (unsigned)us[n - 1], (unsigned)cic_min);
    }
}

static uint32_t s_buf32[1024]; /* 4 KB alinhados para o ESP.flashRead */
static uint8_t *const s_buf = (uint8_t *)s_buf32;

static void hexa(char *o, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        sprintf(o + 2 * i, "%02x", b[i]);
    }
}

static void sha(int mhz)
{
    uint8_t d[32];
    char hx[65];
    br_sha256_context h;
    for (size_t i = 0; i < 4096; i++) {
        s_buf[i] = (uint8_t)(i * 7 + 3);
    }
    uint32_t t0 = micros();
    br_sha256_init(&h);
    for (int i = 0; i < 256; i++) {
        br_sha256_update(&h, s_buf, 4096);
        if ((i & 15) == 15) {
            yield();
        }
    }
    br_sha256_out(&h, d);
    uint32_t t_ram = micros() - t0;
    hexa(hx, d, 32);
    sai(OUT "S|%d|sha256_ram_1MiB|us=%u|digest=%s\n", mhz, (unsigned)t_ram, hx);

    t0 = micros();
    for (uint32_t off = 0; off < (1u << 20); off += 4096) {
        ESP.flashRead(0x100000 + off, s_buf32, 4096);
        if ((off & 0xFFFF) == 0) {
            yield();
        }
    }
    uint32_t t_le = micros() - t0;
    t0 = micros();
    br_sha256_init(&h);
    for (uint32_t off = 0; off < (1u << 20); off += 4096) {
        ESP.flashRead(0x100000 + off, s_buf32, 4096);
        br_sha256_update(&h, s_buf, 4096);
        if ((off & 0xFFFF) == 0) {
            yield();
        }
    }
    br_sha256_out(&h, d);
    uint32_t t_fl = micros() - t0;
    hexa(hx, d, 32);
    sai(OUT "S|%d|sha256_flash_1MiB|us=%u|so_leitura_us=%u|de=0x100000|digest=%s\n", mhz, (unsigned)t_fl,
        (unsigned)t_le, hx);
}

#if MED_CANAL
/* --- o canal ------------------------------------------------------------------------------------------------------ */

static BearSSL::WiFiClientSecure *s_cli;
static uint8_t s_rx[PEDACO + 64];

static bool ler_exato(uint8_t *b, size_t n, uint32_t prazo_ms)
{
    size_t got = 0;
    uint32_t t0 = millis();
    while (got < n) {
        int k = s_cli->read(b + got, n - got);
        if (k > 0) {
            got += (size_t)k;
            continue;
        }
        if (!s_cli->connected() || millis() - t0 > prazo_ms) {
            return false;
        }
        yield();
    }
    return true;
}

/* um quadro do servidor (sem máscara); devolve o tamanho dos dados em s_rx, ou -1 */
static int ler_quadro(uint32_t prazo_ms)
{
    uint8_t h[4];
    if (!ler_exato(h, 2, prazo_ms)) {
        return -1;
    }
    size_t n = h[1] & 0x7F;
    if (n == 126) {
        if (!ler_exato(h + 2, 2, prazo_ms)) {
            return -1;
        }
        n = ((size_t)h[2] << 8) | h[3];
    }
    if (n > sizeof s_rx || !ler_exato(s_rx, n, prazo_ms)) {
        return -1;
    }
    return (int)n;
}

static bool mandar(const uint8_t *d, size_t n)
{
    uint8_t q[80];
    static const uint8_t M[4] = {0x5a, 0x17, 0xc3, 0x09};
    if (n > sizeof q - 6) {
        return false;
    }
    q[0] = 0x82;
    q[1] = 0x80 | (uint8_t)n;
    memcpy(q + 2, M, 4);
    for (size_t i = 0; i < n; i++) {
        q[6 + i] = d[i] ^ M[i & 3];
    }
    return s_cli->write(q, n + 6) == n + 6;
}

static bool want(uint32_t off, uint16_t cred)
{
    uint8_t m[7] = {'W'};
    memcpy(m + 1, &off, 4);
    memcpy(m + 5, &cred, 2);
    return mandar(m, 7);
}

static bool conectar(unsigned *heap_antes, unsigned *heap_tls, uint32_t *ms_abrir)
{
    static X509List ta(CERT_TESTE);
    *heap_antes = ESP.getFreeHeap();
    s_cli = new BearSSL::WiFiClientSecure();
    s_cli->setTrustAnchors(&ta);
    s_cli->setBufferSizes(4096, 512);
    s_cli->setX509Time(1794700000); /* 14/11/2026: o certificado de teste vale de 2026 a 2036 */
    s_cli->setNoDelay(true);
    uint32_t t0 = millis();
    if (!s_cli->connect(IPAddress(CANAL_HOST), CANAL_PORTA)) {
        char e[80];
        int code = s_cli->getLastSSLError(e, sizeof e);
        sai(OUT "FALHA|canal|connect|ssl=%d %s\n", code, e);
        return false;
    }
    static const char REQ[] = "GET /canal HTTP/1.1\r\nHost: canal.teste\r\nUpgrade: websocket\r\n"
                              "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                              "Sec-WebSocket-Version: 13\r\n\r\n";
    s_cli->write((const uint8_t *)REQ, sizeof REQ - 1);
    /* a resposta, até o \r\n\r\n */
    uint32_t casou = 0, n = 0;
    static const char FIM[] = "\r\n\r\n";
    char primeira[16] = {0};
    while (casou < 4) {
        uint8_t ch;
        if (!ler_exato(&ch, 1, 5000)) {
            sai(OUT "FALHA|canal|upgrade sem resposta\n");
            return false;
        }
        if (n < sizeof primeira - 1) {
            primeira[n] = (char)ch;
        }
        n++;
        casou = (ch == (uint8_t)FIM[casou]) ? casou + 1 : (ch == '\r' ? 1 : 0);
    }
    if (strncmp(primeira, "HTTP/1.1 101", 12) != 0) {
        sai(OUT "FALHA|canal|upgrade: %s\n", primeira);
        return false;
    }
    *ms_abrir = millis() - t0;
    *heap_tls = ESP.getFreeHeap();
    return true;
}

static void rodar(int mhz, uint32_t tamanho, uint16_t janela)
{
    char linha[200];
    umm_free_heap_size_min_reset();
    unsigned heap_0 = ESP.getFreeHeap();
    if (!Update.begin(tamanho + 4096u)) {
        sai(OUT "FALHA|canal|Update.begin: %s\n", Update.getErrorString().c_str());
        s_falhas++;
        return;
    }
    unsigned heap_upd = ESP.getFreeHeap();
    const uint32_t inicio = FS_start - 0x40200000u - ((tamanho + 4096u + 4095u) & ~4095u);
    uint8_t m[7] = {'S'};
    uint16_t ped = PEDACO;
    memcpy(m + 1, &tamanho, 4);
    memcpy(m + 5, &ped, 2);
    mandar(m, 7);
    uint8_t esperado[32];
    int n = ler_quadro(5000);
    if (n != 33 || s_rx[0] != 'I') {
        sai(OUT "FALHA|canal|sem o sha do servidor (%d)\n", n);
        s_falhas++;
        Update.end(false);
        return;
    }
    memcpy(esperado, s_rx + 1, 32);
    br_sha256_context h;
    br_sha256_init(&h);
    uint32_t recebido = 0, pedido = 0, t_flash = 0, wants = 0, maior_min = UINT32_MAX;
    const uint32_t jan_b = (uint32_t)janela * PEDACO;
    uint32_t t0 = micros();
    uint16_t cred = janela;
    want(0, cred);
    wants++;
    pedido = jan_b < tamanho ? jan_b : tamanho;
    bool ok = true;
    uint8_t byte2 = 0; /* o byte do modo da flash, como veio (o Updater o reescreve) */
    while (recebido < tamanho) {
        n = ler_quadro(10000);
        uint32_t off;
        if (n < 6 || s_rx[0] != 'C') {
            ok = false;
            break;
        }
        memcpy(&off, s_rx + 1, 4);
        if (off != recebido) {
            ok = false;
            break;
        }
        size_t k = (size_t)n - 5;
        if (off == 0 && k > 2) {
            byte2 = s_rx[5 + 2];
        }
        uint32_t tw = micros();
        if (Update.write(s_rx + 5, k) != k) {
            ok = false;
            break;
        }
        t_flash += micros() - tw;
        br_sha256_update(&h, s_rx + 5, k);
        recebido += k;
        uint32_t mb = ESP.getMaxFreeBlockSize();
        if (mb < maior_min) {
            maior_min = mb;
        }
        uint32_t pendente = pedido - recebido;
        if (pedido < tamanho && pendente <= jan_b / 2) {
            cred = (uint16_t)((jan_b - pendente) / PEDACO);
            want(pedido, cred);
            wants++;
            pedido += (uint32_t)cred * PEDACO;
            if (pedido > tamanho) {
                pedido = tamanho;
            }
        }
    }
    uint32_t t_rede = micros() - t0;
    /* um byte a mais esvazia o buffer de 4 KB do Updater: a região inteira fica na flash */
    uint8_t pad = 0xFF;
    uint32_t tw = micros();
    Update.write(&pad, 1);
    t_flash += micros() - tw;
    uint32_t t_total = micros() - t0;
    uint8_t d[32];
    br_sha256_out(&h, d);
    bool sha_rede = memcmp(d, esperado, 32) == 0;
    /* Releitura da flash. O Updater (como o esptool) reescreve o byte 2 do cabeçalho, o modo da flash, com o do chip
     * quando os dois diferem (Updater.cpp, _writeBuffer): a cópia gravada só bate com o sha256 da imagem com esse byte
     * devolvido ao original. sha_flash_cru é a cópia como está; sha_flash, com o byte 2 de volta. */
    uint32_t tr = micros();
    br_sha256_context hc;
    br_sha256_init(&h);
    br_sha256_init(&hc);
    uint8_t gravado2 = 0;
    for (uint32_t o = 0; o < tamanho; o += 4096) {
        uint32_t q = tamanho - o < 4096 ? tamanho - o : 4096;
        ESP.flashRead(inicio + o, s_buf32, 4096);
        br_sha256_update(&hc, s_buf, q);
        if (o == 0) {
            gravado2 = s_buf[2];
            s_buf[2] = byte2;
        }
        br_sha256_update(&h, s_buf, q);
    }
    br_sha256_out(&h, d);
    uint32_t t_rele = micros() - tr;
    bool sha_flash = memcmp(d, esperado, 32) == 0;
    br_sha256_out(&hc, d);
    bool sha_flash_cru = memcmp(d, esperado, 32) == 0;
    bool fim = Update.end(false); /* incompleto de propósito: tem de dar false, sem comando ao eboot */
    unsigned heap_min = umm_free_heap_size_min();
    if (!ok || !sha_rede || !sha_flash || fim) {
        s_falhas++;
    }
    double kbs = (double)tamanho / 1024.0 / ((double)t_total / 1e6);
    snprintf(linha, sizeof linha,
             OUT "W|%d|%u|janela=%u|ok=%d|ms=%u|KBps=%.1f|flash_ms=%u|wants=%u|sha_rede=%d|sha_flash=%d|rele_ms=%u"
                 "|end=%d|em=0x%06x|cru=%d|byte2=%02x>%02x\n",
             mhz, (unsigned)tamanho, janela, ok, (unsigned)(t_total / 1000), kbs, (unsigned)(t_flash / 1000),
             (unsigned)wants, sha_rede, sha_flash, (unsigned)(t_rele / 1000), fim, (unsigned)inicio, sha_flash_cru,
             byte2, gravado2);
    sai("%s", linha);
    sai(OUT "H|%d|%u|janela=%u|heap_antes=%u|heap_updater=%u|heap_min=%u|maior_bloco_min=%u\n", mhz,
        (unsigned)tamanho, janela, heap_0, heap_upd, heap_min, (unsigned)maior_min);
    uint8_t r[120] = {'R'};
    size_t rl = (size_t)snprintf((char *)r + 1, sizeof r - 1, "%d MHz %u B jan %u: %u ms, %.1f KB/s, ok=%d",
                                 mhz, (unsigned)tamanho, janela, (unsigned)(t_total / 1000), kbs,
                                 ok && sha_rede && sha_flash && !fim);
    mandar(r, 1 + (rl < 70 ? rl : 70));
    (void)t_rede;
}

static void canal()
{
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.begin();
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 30000) {
        delay(100);
    }
    if (WiFi.status() != WL_CONNECTED) {
        sai(OUT "FALHA|wifi|sem conexao (ssid=%s)\n", WiFi.SSID().c_str());
        s_falhas++;
        return;
    }
    sai(OUT "N|wifi=%s|ip=%s|rssi=%d|canal_em=%d.%d.%d.%d:%d\n", WiFi.SSID().c_str(),
        WiFi.localIP().toString().c_str(), WiFi.RSSI(), CANAL_HOST, CANAL_PORTA);
    static const int RELOGIOS[] = {80, 160};
    static const uint32_t TAMANHOS[] = {102400u, 409600u};
    static const uint16_t JANELAS[] = {1, 4};
    for (int mhz : RELOGIOS) {
        system_update_cpu_freq((uint8)mhz);
        delay(100);
        unsigned ha, ht;
        uint32_t ms;
        if (!conectar(&ha, &ht, &ms)) {
            s_falhas++;
            delete s_cli;
            s_cli = nullptr;
            continue;
        }
        sai(OUT "N|%d|conectado|abrir_ms=%u|heap_antes=%u|heap_com_tls=%u\n", mhz, (unsigned)ms, ha, ht);
        for (uint32_t t : TAMANHOS) {
            for (uint16_t j : JANELAS) {
                for (int rep = 0; rep < MED_REPETE; rep++) {
                    rodar(mhz, t, j);
                    delay(200);
                }
            }
        }
        s_cli->stop();
        delete s_cli;
        s_cli = nullptr;
        delay(200);
    }
}
#endif /* MED_CANAL */

void setup()
{
    Serial.begin(115200);
    delay(300);
    Serial.println();
    sai(OUT "H|chip=esp8266|core=%s|sdk=%s|sketch=%u|livre_ota=%u|fs_start=0x%06x|candidatos=%u|cont=%u\n",
        ESP.getCoreVersion().c_str(), ESP.getSdkVersion(), (unsigned)ESP.getSketchSize(),
        (unsigned)ESP.getFreeSketchSpace(), (unsigned)(FS_start - 0x40200000u), (unsigned)(N_CANDIDATOS - 1),
        (unsigned)CONT_STACKSIZE);
    system_update_cpu_freq(80);
#if MED_THUNK
    stack_thunk_add_ref(); /* a pilha de 6.200 B no heap */
#endif
    correcao();
    pilha();
    static const int RELOGIOS[] = {80, 160};
    for (int mhz : RELOGIOS) {
        system_update_cpu_freq((uint8)mhz);
        delay(50);
        /* o relógio de fato, pelo contador de ciclos contra o micros() (o getCpuFreqMHz() devolve o F_CPU do build) */
        uint32_t c0 = ESP.getCycleCount(), t0 = micros();
        while (micros() - t0 < 50000u) {
        }
        uint32_t c1 = ESP.getCycleCount(), t1 = micros();
        sai(OUT "C|pedido=%d|medido=%u\n", mhz, (unsigned)((c1 - c0 + (t1 - t0) / 2u) / (t1 - t0)));
        tempo(mhz);
        sha(mhz);
    }
#if MED_CANAL
    system_update_cpu_freq(80);
    canal();
#endif
    sai(OUT "FIM|falhas=%d\n", s_falhas);
}

void loop()
{
    delay(15000);
    Serial.print(OUT "REPETE|inicio\n");
    Serial.write((const uint8_t *)s_log, s_log_len);
    Serial.print(OUT "REPETE|fim\n");
}
