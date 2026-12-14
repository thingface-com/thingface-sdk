/* Stub of the ESP-IDF's esp_partition.h (tests/arduino, F2 T11.3): what DevUI.cpp calls to know whether the table has
 * the key's own partition. */
#ifndef ESP_PARTITION_H
#define ESP_PARTITION_H

#ifdef __cplusplus
extern "C" {
#endif
typedef enum { ESP_PARTITION_TYPE_APP = 0x00, ESP_PARTITION_TYPE_DATA = 0x01 } esp_partition_type_t;
typedef enum { ESP_PARTITION_SUBTYPE_DATA_NVS = 0x02 } esp_partition_subtype_t;
typedef struct esp_partition_t esp_partition_t;
const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                                const char *label);
#ifdef __cplusplus
}
#endif
#endif
