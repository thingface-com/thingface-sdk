/*
 * O "veneno" da testes do OTA (T37.5): cai logo no boot, antes de qualquer confirmação. Gravado como release de OTA
 * num slot inativo, ele nasce em ESP_OTA_IMG_PENDING_VERIFY; como nunca chama esp_ota_mark_app_valid_cancel_rollback,
 * o panic reinicia a placa e o bootloader (com CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE) marca o slot como inválido e
 * volta ao anterior: é o "veneno revertido" da prova da E1. Gravado por serial no slot de boot, só cai em laço.
 * Não faz parte do SDK publicado (tools/medicao).
 */
#include <stdio.h>
#include <stdlib.h>

#include "esp_ota_ops.h"
#include "esp_partition.h"

void app_main(void)
{
    const esp_partition_t *p = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    if (p != NULL) {
        esp_ota_get_state_partition(p, &st);
    }
    printf("VENENO|%s|particao=%s|0x%lx|estado=%d|panic de proposito, antes de qualquer confirmacao\n",
           CONFIG_IDF_TARGET, p ? p->label : "?", p ? (unsigned long)p->address : 0ul, (int)st);
    fflush(stdout);
    abort();
}
