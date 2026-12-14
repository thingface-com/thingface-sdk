// "Arquivo" (SDK 1.14.0): a placa envia um arquivo para a nuvem, e quem abre o dispositivo o baixa na aba "Arquivos"
// da página dele no portal (ou na interface da placa, pela s.files da lib). Até 100 MiB, guardado por 30 dias, em
// partes de 5 MiB por HTTPS direto ao armazenamento. O mesmo exemplo em ESP-IDF: examples/arquivo. Só ESP32: o ESP8266
// não tem memória para a segunda sessão TLS do envio.
//
// O envio retoma. A nuvem é quem sabe o que já chegou: depois de uma queda, de um reinício ou de uma falta de energia,
// o mesmo envio (mesmo nome e tamanho) manda só as partes que faltam. Experimente desligar a placa no meio.
//
// Aqui o arquivo é inventado pela placa, sempre com os mesmos bytes. Com um cartão SD ou o LittleFS, troque por:
//     File f = SD.open("/log.bin");
//     DevUIFile.send(f, "log.bin", &r);
//
// A placa precisa ter dono (pareie pelo portal) e a conta precisa ter espaço na cota de arquivos do plano.
#include <WiFi.h>
#include <DevUI.h>
#include <DevUIFile.h>

static const uint32_t TAMANHO = 12UL * 1024UL * 1024UL;  // 12 MiB: três partes
static const int BOTAO = 0;                              // o BOOT: envia de novo

// O byte i do arquivo é uma mistura de i: o mesmo em todo boot, para a retomada.
static int ler(void *, uint32_t offset, uint8_t *buf, size_t len) {
  for (size_t k = 0; k < len; k++) buf[k] = (uint8_t)(((offset + (uint32_t)k) * 2654435761UL) >> 24);
  return 0;
}

static void progresso(void *, uint32_t enviado, uint32_t total) {
  Serial.printf("%lu de %lu bytes na nuvem (%u%%)\n", (unsigned long)enviado, (unsigned long)total,
                (unsigned)((uint64_t)enviado * 100 / total));
}

// A barra que anda dentro de uma parte (SDK 1.16.0): os bytes entregues ao armazenamento, a cada 5 %. Volta ao
// começo da parte quando ela é reenviada.
static void aCaminho(void *, uint32_t enviado, uint32_t total) {
  static unsigned ultimo = 101;
  unsigned pct = (unsigned)((uint64_t)enviado * 100 / total);
  if (pct / 5 != ultimo / 5) {
    ultimo = pct;
    Serial.printf("a caminho: %u%%\n", pct);
  }
}

static void enviar() {
  devui_file_send_t f = {};
  f.name = "medicao.bin";
  f.size = TAMANHO;
  f.read = ler;
  f.progress = progresso;
  f.sending = aCaminho;
  f.patience_s = 600;  // 10 min sem nada andar antes de desistir: a próxima chamada continua de onde parou
  devui_file_result_t r;
  Serial.printf("enviando medicao.bin, %lu bytes\n", (unsigned long)TAMANHO);
  devui_file_err_t e = DevUIFile.send(f, &r);
  if (e == DEVUI_FILE_OK) {
    Serial.printf("na nuvem%s: arquivo %s, guardado até %s\n", r.resumed ? " (retomado)" : "", r.id, r.expires);
  } else if (e == DEVUI_FILE_ERR_LIMIT) {
    Serial.printf("o teto de envios do dia acabou: espere %lu s\n", (unsigned long)(r.retry_after_ms / 1000));
  } else {
    Serial.printf("não foi: %s (aperte o botão para continuar de onde parou)\n", DevUIFile.errName(e));
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(BOTAO, INPUT_PULLUP);
  WiFi.begin("rede", "senha");
  static const DevUIBundle semUI = {nullptr, 0, nullptr, 0, nullptr};  // sem página: os arquivos aparecem no portal
  DevUI.begin(semUI, "1.0.0");
}

void loop() {
  static bool enviouUmaVez = false;
  // DevUIFile.send bloqueia até o arquivo estar na nuvem: no loop(), nunca num callback do SDK
  if (!enviouUmaVez && DevUI.status() == DEVUI_STATUS_ONLINE) {
    enviouUmaVez = true;
    enviar();
  }
  if (digitalRead(BOTAO) == LOW) {
    delay(30);
    if (digitalRead(BOTAO) == LOW) {
      while (digitalRead(BOTAO) == LOW) delay(20);
      enviar();
    }
  }
  delay(10);
}
