/* DevUIFile (DevUIFile.h): devui_file_send for a sketch, and an fs::File as its source. */

#include "DevUIFile.h"

#if !defined(ARDUINO_ARCH_ESP8266)

DevUIFileClass DevUIFile;

namespace {

struct FromFile {
    fs::File *file;
    void (*progress)(uint32_t sent, uint32_t total);
    void (*sending)(uint32_t sent, uint32_t total);
};

int readFile(void *ctx, uint32_t offset, uint8_t *buf, size_t len)
{
    fs::File &f = *static_cast<FromFile *>(ctx)->file;
    size_t got = 0;
    if (!f.seek(offset)) {
        return 1;
    }
    while (got < len) {
        size_t n = f.read(buf + got, len - got);
        if (n == 0) {
            return 1; /* shorter than the size it had when the upload began */
        }
        got += n;
    }
    return 0;
}

void onProgress(void *ctx, uint32_t sent, uint32_t total)
{
    FromFile *s = static_cast<FromFile *>(ctx);
    if (s->progress != nullptr) {
        s->progress(sent, total);
    }
}

void onSending(void *ctx, uint32_t sent, uint32_t total)
{
    FromFile *s = static_cast<FromFile *>(ctx);
    if (s->sending != nullptr) {
        s->sending(sent, total);
    }
}

} /* namespace */

devui_file_err_t DevUIFileClass::send(const devui_file_send_t &f, devui_file_result_t *result)
{
    return devui_file_send(&f, result);
}

devui_file_err_t DevUIFileClass::send(fs::File &file, const char *name, devui_file_result_t *result, const char *type,
                                      uint32_t patienceS, void (*progress)(uint32_t sent, uint32_t total),
                                      void (*sending)(uint32_t sent, uint32_t total))
{
    FromFile src = {&file, progress, sending};
    devui_file_send_t f = {};
    size_t size = file ? file.size() : 0;
    if (size == 0 || size > DEVUI_FILE_MAX_SIZE) {
        if (result != nullptr) {
            *result = devui_file_result_t{};
        }
        return size == 0 ? DEVUI_FILE_ERR_ARG : DEVUI_FILE_ERR_TOO_LARGE;
    }
    f.name = name;
    f.type = type;
    f.size = static_cast<uint32_t>(size);
    f.read = readFile;
    f.progress = onProgress;
    f.sending = onSending;
    f.ctx = &src;
    f.patience_s = patienceS;
    return devui_file_send(&f, result);
}

const char *DevUIFileClass::errName(devui_file_err_t e)
{
    return devui_file_err_name(e);
}

#endif /* !ARDUINO_ARCH_ESP8266 */
