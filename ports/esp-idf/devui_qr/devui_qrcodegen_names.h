/* The SDK's own names for its copy of Project Nayuki's QR Code generator (qrcodegen/, MIT). LVGL (lv_qrcode) and other
 * libraries carry their own copy of the same encoder, with the same global names: a firmware with both failed to link
 * ("multiple definition of qrcodegen_getSize", LVGL 9.5 with LV_USE_QRCODE, 18/12/2026). devui_qr.c includes this before
 * the encoder's header and source, so every function the encoder exports is devui_qrcodegen_* in the SDK's object, and
 * the other copy keeps its names. The types (struct qrcodegen_Segment, the enums) make no symbol and keep theirs. */
#ifndef DEVUI_QRCODEGEN_NAMES_H
#define DEVUI_QRCODEGEN_NAMES_H

#define qrcodegen_encodeText devui_qrcodegen_encodeText
#define qrcodegen_encodeBinary devui_qrcodegen_encodeBinary
#define qrcodegen_encodeSegments devui_qrcodegen_encodeSegments
#define qrcodegen_encodeSegmentsAdvanced devui_qrcodegen_encodeSegmentsAdvanced
#define qrcodegen_isNumeric devui_qrcodegen_isNumeric
#define qrcodegen_isAlphanumeric devui_qrcodegen_isAlphanumeric
#define qrcodegen_calcSegmentBufferSize devui_qrcodegen_calcSegmentBufferSize
#define qrcodegen_makeBytes devui_qrcodegen_makeBytes
#define qrcodegen_makeNumeric devui_qrcodegen_makeNumeric
#define qrcodegen_makeAlphanumeric devui_qrcodegen_makeAlphanumeric
#define qrcodegen_makeEci devui_qrcodegen_makeEci
#define qrcodegen_getSize devui_qrcodegen_getSize
#define qrcodegen_getModule devui_qrcodegen_getModule

#endif /* DEVUI_QRCODEGEN_NAMES_H */
