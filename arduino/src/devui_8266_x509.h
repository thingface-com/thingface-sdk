#ifndef DEVUI_8266_X509_H
#define DEVUI_8266_X509_H

/* The cap of the clock floor on the ESP8266 port (devui_esp8266.cpp, decision 24 of 18/10), apart from the port so the
 * PC runs it (tests/arduino/test_x509_8266.cpp); nothing here touches BearSSL.
 *
 * Q24's rule (devui_floor_next) caps the floor at the notAfter of the certificate that signed the leaf. The ESP-IDF
 * port reads it at depth 1 of mbedTLS's verified chain, which ends in the trust anchor: when the leaf is signed by an
 * anchor itself (the chain sent is the leaf alone, or the leaf and a copy of the anchor), depth 1 is that anchor, and
 * the cap is its notAfter. BearSSL's minimal engine stops at the first certificate an anchor signed (x509_minimal.t0:
 * the rest of the chain is ignored) and its anchors carry no dates (br_x509_trust_anchor: a name and a key), so the
 * time callback never sees one: without this, the cap was gone in that case. Here the port takes it from the anchor's
 * own certificate (the roots' PEM it keeps until the handshake ends): the anchor whose name's hash is the hash
 * BearSSL matched (saved_dn_hash, the issuer of the last certificate it read). */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace devui8266 {

/* A DER header at *p (before end): its tag and the length of its value, *p moved past the header. Lengths of up to
 * 3 bytes (16 MB), more than any certificate here. */
inline bool der_head(const uint8_t **p, const uint8_t *end, uint8_t *tag, size_t *len)
{
    const uint8_t *q = *p;
    if (end - q < 2) {
        return false;
    }
    *tag = *q++;
    size_t l = *q++;
    if (l & 0x80u) {
        size_t k = l & 0x7Fu;
        if (k == 0 || k > 3 || (size_t)(end - q) < k) {
            return false;
        }
        l = 0;
        while (k-- > 0) {
            l = l << 8 | *q++;
        }
    }
    if ((size_t)(end - q) < l) {
        return false;
    }
    *p = q;
    *len = l;
    return true;
}

/* Seconds since 1970 of an X.509 Time (UTCTime, YYMMDDHHMMSSZ, years 1950 to 2049; GeneralizedTime,
 * YYYYMMDDHHMMSSZ), UTC, proleptic Gregorian (the ESP-IDF port's x509_unix). */
inline bool der_time(uint8_t tag, const uint8_t *v, size_t len, int64_t *out)
{
    size_t yl = tag == 0x17u ? 2u : tag == 0x18u ? 4u : 0u;
    if (yl == 0 || len != yl + 11u || v[len - 1] != 'Z') {
        return false;
    }
    for (size_t i = 0; i + 1 < len; i++) {
        if (v[i] < '0' || v[i] > '9') {
            return false;
        }
    }
    auto num = [v](size_t at, size_t n) {
        int64_t x = 0;
        for (size_t i = 0; i < n; i++) {
            x = x * 10 + (v[at + i] - '0');
        }
        return x;
    };
    int64_t y = num(0, yl);
    if (yl == 2) {
        y += y < 50 ? 2000 : 1900;
    }
    int64_t mon = num(yl, 2), day = num(yl + 2, 2), hh = num(yl + 4, 2), mm = num(yl + 6, 2), ss = num(yl + 8, 2);
    if (mon < 1 || mon > 12 || day < 1 || day > 31 || hh > 23 || mm > 59 || ss > 60) {
        return false;
    }
    y -= mon <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    *out = (era * 146097 + doe - 719468) * 86400 + hh * 3600 + mm * 60 + ss;
    return true;
}

/* The notAfter of a certificate in DER (RFC 5280 §4.1: Certificate, tbsCertificate, [0] version, serialNumber,
 * signature, issuer, validity). */
inline bool x509_not_after(const uint8_t *der, size_t n, int64_t *out)
{
    const uint8_t *p = der, *end = der + n;
    uint8_t tag;
    size_t len;
    if (!der_head(&p, end, &tag, &len) || tag != 0x30u) { /* Certificate */
        return false;
    }
    end = p + len;
    if (!der_head(&p, end, &tag, &len) || tag != 0x30u) { /* tbsCertificate */
        return false;
    }
    end = p + len;
    if (!der_head(&p, end, &tag, &len)) {
        return false;
    }
    if (tag == 0xA0u) { /* version */
        p += len;
        if (!der_head(&p, end, &tag, &len)) {
            return false;
        }
    }
    if (tag != 0x02u) { /* serialNumber */
        return false;
    }
    p += len;
    for (int i = 0; i < 2; i++) { /* signature, issuer */
        if (!der_head(&p, end, &tag, &len) || tag != 0x30u) {
            return false;
        }
        p += len;
    }
    if (!der_head(&p, end, &tag, &len) || tag != 0x30u) { /* validity */
        return false;
    }
    end = p + len;
    if (!der_head(&p, end, &tag, &len)) { /* notBefore */
        return false;
    }
    p += len;
    if (!der_head(&p, end, &tag, &len)) {
        return false;
    }
    return der_time(tag, p, len, out);
}

/* One anchor's part in the cap: when the hash of its name (dn_hash) is the hash of the issuer BearSSL matched
 * (issuer_hash), its notAfter (from its certificate, der) caps the floor. cap is the cap so far, 0 for none; two
 * anchors of the same name (a key's rollover) give the earlier notAfter, the lower floor. */
inline int64_t anchor_cap(int64_t cap, const uint8_t issuer_hash[32], const uint8_t dn_hash[32], const uint8_t *der,
                          size_t der_len)
{
    int64_t na;
    if (memcmp(issuer_hash, dn_hash, 32) != 0 || !x509_not_after(der, der_len, &na) || na == 0) {
        return cap;
    }
    return cap == 0 || na < cap ? na : cap;
}

/* The TLS's input buffer (the memory's review of 26/11/2026): the port holds one of the size of the records it asks
 * the gateway for (RFC 6066's max_fragment_length). Whether BearSSL's last error of a handshake that failed is the one
 * a gateway that does not send them at that size gives: a record above the buffer. Only that one takes the port to
 * the buffer of 4 KiB: the ClientHello is the same with either buffer (BearSSL asks for what fits the output buffer
 * too, the same in both), so an alert against the extension, or an answer with another length, would come again; and
 * any other error (the chain, the MAC, another alert) says nothing of the buffer. The number is BearSSL's
 * (bearssl_ssl.h; the port asserts it). */
constexpr int TLS_ERR_TOO_LARGE = 6; /* BR_ERR_TOO_LARGE */

inline bool tls_record_too_large(int err)
{
    return err == TLS_ERR_TOO_LARGE;
}

} // namespace devui8266

#endif /* DEVUI_8266_X509_H */
