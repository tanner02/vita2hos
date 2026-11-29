#ifndef NET_INET_CONV_H
#define NET_INET_CONV_H

#include <stdint.h>
#include <stddef.h>

/* Pure IPv4 dotted-quad parse/format helpers for sceNetInetPton/InetNtop.
 * Host-testable (no libc or switch.h dependencies). Semantics follow the
 * POSIX inet_pton/inet_ntop conventions:
 *  - pton: 1 = parsed OK (network byte order written to dst), 0 = not a
 *    valid presentation, -1 = unsupported address family
 *  - ntop: dst pointer on success, NULL when the family is unsupported or
 *    the buffer is too small (size includes the terminating NUL). */

#define NET_INET_AF_INET 2

static inline int net_inet_pton4(const char *src, void *dst)
{
    if (!src || !dst) return 0;
    uint32_t octets[4];
    unsigned count = 0;
    uint32_t value = 0;
    unsigned digits = 0;
    for (const char *p = src; ; ++p) {
        if (*p >= '0' && *p <= '9') {
            value = value * 10 + (uint32_t)(*p - '0');
            if (++digits > 3 || value > 255) return 0;
            continue;
        }
        if (digits == 0) return 0;
        if (count < 3) {
            if (*p != '.') return 0;
            octets[count++] = value;
            value = 0; digits = 0;
            continue;
        }
        octets[count++] = value;
        if (*p) return 0;
        break;
    }
    if (count != 4) return 0;
    ((uint8_t *)dst)[0] = (uint8_t)octets[0];
    ((uint8_t *)dst)[1] = (uint8_t)octets[1];
    ((uint8_t *)dst)[2] = (uint8_t)octets[2];
    ((uint8_t *)dst)[3] = (uint8_t)octets[3];
    return 1;
}

static inline const char *net_inet_ntop4(const void *src, char *dst, size_t size)
{
    if (!src || !dst) return NULL;
    const uint8_t *bytes = src;
    int written = 0;
    /* Each octet is at most 3 digits + dot; total max 16 bytes with NUL. */
    char temporary[20];
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t value = bytes[i];
        if (value >= 100) temporary[written++] = (char)('0' + value / 100);
        if (value >= 10) temporary[written++] = (char)('0' + (value / 10) % 10);
        temporary[written++] = (char)('0' + value % 10);
        if (i < 3) temporary[written++] = '.';
    }
    temporary[written++] = '\0';
    if ((size_t)written > size) return NULL;
    for (int i = 0; i < written; ++i) dst[i] = temporary[i];
    return dst;
}

#endif
