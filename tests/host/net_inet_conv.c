#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../include/net_inet_conv.h"

int main(void)
{
    uint8_t addr[4];
    /* Valid parse, all octets. */
    assert(net_inet_pton4("192.168.10.7", addr) == 1);
    assert(addr[0] == 192 && addr[1] == 168 && addr[2] == 10 && addr[3] == 7);

    /* Zero and max octets. */
    assert(net_inet_pton4("0.0.0.0", addr) == 1 && !addr[0] && !addr[3]);
    assert(net_inet_pton4("255.255.255.255", addr) == 1
           && addr[0] == 255 && addr[3] == 255);

    /* Invalid: octet > 255, missing octet, leading garbage, empty, trailing
     * dot, non-digit. */
    assert(net_inet_pton4("256.1.1.1", addr) == 0);
    assert(net_inet_pton4("1.2.3", addr) == 0);
    assert(net_inet_pton4("a.b.c.d", addr) == 0);
    assert(net_inet_pton4("", addr) == 0);
    assert(net_inet_pton4("1.2.3.", addr) == 0);
    assert(net_inet_pton4("1.2.+3.4", addr) == 0);
    assert(net_inet_pton4("1.2.3.4.5", addr) == 0);

    /* Format: exact string with NUL, and too-small buffer returns NULL. */
    char text[20];
    const char *result = net_inet_ntop4(addr, text, sizeof(text));
    assert(result == text && strcmp(text, "255.255.255.255") == 0);
    assert(net_inet_ntop4(addr, text, 15) == NULL);
    result = net_inet_ntop4((uint8_t[]){1, 2, 3, 4}, text, sizeof(text));
    assert(result && strcmp(text, "1.2.3.4") == 0);

    /* Round-trip. */
    assert(net_inet_pton4(text, addr) == 1
           && addr[0] == 1 && addr[1] == 2 && addr[2] == 3 && addr[3] == 4);

    puts("Net inet conversion: dotted-quad parse validation, format, size guard and round-trip passed.");
}
