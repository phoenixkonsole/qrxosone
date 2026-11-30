#!/bin/bash
# Checks inet_pton/inet_ntop of qrxnet.c (IPv4 and IPv6 text forms) against the build machine's
# C library: the two functions are compiled for the host from qrxnet.c itself and compared on
# valid and invalid addresses. Exit 0 when all agree.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
python3 -I - "$HERE/../qrxnet.c" "$T/t.c" <<'PY'
import sys
src = open(sys.argv[1]).read()
def func(start):   # one function: from its first line to the first "}" in column 0 after it
    i = src.index(start); return src[i:src.index('\n}\n', i) + 3]
body = func('static int parse_ipv4') + func('static int pton6') + func('int inet_pton(int af') + func('const char *inet_ntop(')
body = body.replace('int inet_pton(', 'int q_inet_pton(').replace('const char *inet_ntop(', 'const char *q_inet_ntop(')
open(sys.argv[2], 'w').write(r'''#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <arpa/inet.h>
#define AF_INET_ AF_INET
#define AF_INET6_ AF_INET6
typedef socklen_t qsocklen_t;
''' + body + r'''
int main(void)
{
    static const char *v6[] = { "ff02::fb", "::1", "::", "fe80::1", "2001:db8::1", "2001:db8:0:0:1:0:0:1",
        "1:2:3:4:5:6:7:8", "::ffff:1.2.3.4", "1::", "1:2:3:4:5:6:7::", "::2:3:4:5:6:7:8", "::1.2.3.4",
        "64:ff9b::192.0.2.33", "FE80::ABCD", "1:::2", "1::2::3", ":1", "1:", "1:2:3:4:5:6:7:8:9", "12345::",
        "g::1", "1:2:3:4:5:6:7:8::", "", ":::", 0 };
    static const char *v4[] = { "127.0.0.1", "0.0.0.0", "255.255.255.255", "1.2.3", "256.1.1.1", "1.2.3.4.5", "a.b.c.d", 0 };
    int bad = 0;
    for (int i = 0; v6[i]; i++) {
        unsigned char a[16], b[16]; char sa[64], sb[64];
        int r1 = q_inet_pton(AF_INET6, v6[i], a), r2 = inet_pton(AF_INET6, v6[i], b);
        int ok = r1 == r2 && (!r1 || !memcmp(a, b, 16));
        /* text form: the same as libc's, except for IPv4-compatible addresses (::a.b.c.d), which
           glibc still writes dotted and qrxnet.c in hex as RFC 5952 wants */
        static const unsigned char z12[12];
        int compat = r1 && !memcmp(a, z12, 12) && (a[12] | a[13]);
        if (ok && r1 && !compat) ok = q_inet_ntop(AF_INET6, a, sa, sizeof sa) && inet_ntop(AF_INET6, b, sb, sizeof sb) && !strcmp(sa, sb);
        if (!ok) { bad++; printf("DIFF v6 \"%s\": ours %d, libc %d\n", v6[i], r1, r2); }
    }
    for (int i = 0; v4[i]; i++) {
        unsigned char a[4], b[4];
        int r1 = q_inet_pton(AF_INET, v4[i], a), r2 = inet_pton(AF_INET, v4[i], b);
        /* qrxnet.c stores the address as a host-order value: network order on the big-endian 68k,
           reversed on a little-endian build machine */
        const uint16_t one = 1;
        if (r1 && *(const uint8_t *)&one) { unsigned char t = a[0]; a[0] = a[3]; a[3] = t; t = a[1]; a[1] = a[2]; a[2] = t; }
        if (r1 != r2 || (r1 && memcmp(a, b, 4))) { bad++; printf("DIFF v4 \"%s\": ours %d, libc %d\n", v4[i], r1, r2); }
    }
    printf("%d differences\n", bad);
    return bad != 0;
}
''')
PY
cc -O1 -Wall -o "$T/t" "$T/t.c" && "$T/t"
