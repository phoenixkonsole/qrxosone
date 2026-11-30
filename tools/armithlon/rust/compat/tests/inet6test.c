/* IPv6 in QRX OS One 64's socket layer (qrxnet.c), in the guest:
 *  1. inet_pton/inet_ntop on the big-endian 68100EC64 (bytes and text against fixed answers)
 *  2. getaddrinfo with numeric IPv6 addresses (no resolver involved)
 *  3. an AF_INET6 TCP socket: connect to PORT at ADDR (argv), send "ping", expect "pong"
 *     (ADDR ::ffff:127.0.0.1 works on every host: the engine falls back to IPv4 when the host has
 *     no IPv6; ::1 needs IPv6 on the host)
 * Prints "inet6test: N failures". Usage: inet6test [ADDR PORT]... */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

static int fails;
static void check(int ok, const char *what) { if (!ok) fails++; printf("%s %s\n", ok ? "ok  " : "FAIL", what); }

static void pton_case(const char *txt, const char *hex, const char *back)
{
    unsigned char a[16]; char s[64], h[40] = "";
    int r = inet_pton(AF_INET6, txt, a);
    if (!hex) { char w[96]; snprintf(w, sizeof w, "inet_pton rejects \"%s\"", txt); check(r == 0, w); return; }
    for (int i = 0; r == 1 && i < 16; i++) sprintf(h + 2 * i, "%02x", a[i]);
    char w[160]; snprintf(w, sizeof w, "inet_pton \"%s\" = %s", txt, h);
    check(r == 1 && !strcmp(h, hex), w);
    if (r == 1) {
        snprintf(w, sizeof w, "inet_ntop gives \"%s\"", back);
        check(inet_ntop(AF_INET6, a, s, sizeof s) && !strcmp(s, back), w);
    }
}

int main(int argc, char **argv)
{
    pton_case("ff02::fb", "ff0200000000000000000000000000fb", "ff02::fb");
    pton_case("fe80::1", "fe800000000000000000000000000001", "fe80::1");
    pton_case("2001:db8::1", "20010db8000000000000000000000001", "2001:db8::1");
    pton_case("::1", "00000000000000000000000000000001", "::1");
    pton_case("::", "00000000000000000000000000000000", "::");
    pton_case("1:2:3:4:5:6:7:8", "00010002000300040005000600070008", "1:2:3:4:5:6:7:8");
    pton_case("::ffff:192.0.2.1", "00000000000000000000ffffc0000201", "::ffff:192.0.2.1");
    pton_case("2001:DB8:0:0:1:0:0:1", "20010db8000000000001000000000001", "2001:db8::1:0:0:1");
    pton_case("1::2::3", NULL, NULL);
    pton_case("1:::2", NULL, NULL);
    pton_case("12345::", NULL, NULL);

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM; hints.ai_flags = AI_NUMERICHOST;
    int r = getaddrinfo("2001:db8::7", "443", &hints, &res);
    check(r == 0 && res && res->ai_family == AF_INET6 &&
          ntohs(((struct sockaddr_in6 *)res->ai_addr)->sin6_port) == 443 &&
          ((struct sockaddr_in6 *)res->ai_addr)->sin6_addr.s6_addr[15] == 7, "getaddrinfo numeric 2001:db8::7 port 443");
    if (res) freeaddrinfo(res);

    for (int i = 1; i + 1 < argc; i += 2) {
        char w[128]; snprintf(w, sizeof w, "AF_INET6 TCP to [%s]:%s, ping/pong", argv[i], argv[i + 1]);
        struct sockaddr_in6 sa; memset(&sa, 0, sizeof sa);
        sa.sin6_family = AF_INET6; sa.sin6_port = htons((unsigned short)atoi(argv[i + 1]));
        int ok = inet_pton(AF_INET6, argv[i], &sa.sin6_addr) == 1;
        int fd = ok ? socket(AF_INET6, SOCK_STREAM, 0) : -1;
        ok = fd >= 0 && connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0;
        char buf[8] = "";
        ok = ok && send(fd, "ping", 4, 0) == 4 && recv(fd, buf, 4, 0) == 4 && !memcmp(buf, "pong", 4);
        if (fd >= 0) close(fd);
        check(ok, w);
    }
    printf("inet6test: %d failures\n", fails);
    return fails ? 10 : 0;
}
