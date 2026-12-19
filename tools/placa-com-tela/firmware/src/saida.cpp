#include <Arduino.h>
#include <esp_log.h>

#include "config.h"

namespace
{
    SemaphoreHandle_t trava = nullptr;
    char buf[320];

    int aoLogar(const char *fmt, va_list ap)
    {
        if (!trava || xPortInIsrContext()) return vprintf(fmt, ap);
        xSemaphoreTakeRecursive(trava, portMAX_DELAY);
        const int n = vsnprintf(buf, sizeof buf, fmt, ap);
        Serial.write((const uint8_t *)buf, n < (int)sizeof buf ? n : (int)sizeof buf - 1);
        xSemaphoreGiveRecursive(trava);
        return n;
    }
}

void saidaIniciar()
{
    trava = xSemaphoreCreateRecursiveMutex();
    esp_log_set_vprintf(aoLogar);
}

void saidaLinha(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (!trava)
    {
        Serial.vprintf(fmt, ap);
    }
    else
    {
        xSemaphoreTakeRecursive(trava, portMAX_DELAY);
        const int n = vsnprintf(buf, sizeof buf, fmt, ap);
        Serial.write((const uint8_t *)buf, n < (int)sizeof buf ? n : (int)sizeof buf - 1);
        xSemaphoreGiveRecursive(trava);
    }
    va_end(ap);
}

void saidaTravar()
{
    if (trava) xSemaphoreTakeRecursive(trava, portMAX_DELAY);
}

void saidaSoltar()
{
    if (trava) xSemaphoreGiveRecursive(trava);
}
