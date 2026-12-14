/* Stub of the Arduino core's Preferences.h (tests/arduino, F2 T12.1): only declared, for compiling the "Formulário"
 * sketch on the PC (arduino/examples/Formulario); the same signatures as the core 3.3. */
#ifndef PREFERENCES_H_STUB
#define PREFERENCES_H_STUB
#include <stddef.h>
class Preferences {
public:
    bool begin(const char *name, bool readOnly = false, const char *partition = nullptr);
    void end();
    size_t putBytes(const char *key, const void *value, size_t len);
    size_t getBytes(const char *key, void *buf, size_t maxLen);
};
#endif
