/* qrx-win64 test: Winsock (MinGW x86-64). A local echo server on a thread; a blocking client, a
 * non-blocking one driven by WSAEventSelect, getaddrinfo, RegisterWaitForSingleObject, and the way Boost.Asio
 * works: AcceptEx/ConnectEx from WSAIoctl, overlapped WSASend/WSARecv, a completion port; the ROOT certificate store.
 * With an argument (a host name) it also fetches http://host/ and prints the status line. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <string.h>

static SOCKET ls;
static DWORD WINAPI server(LPVOID p)
{
    int i;
    (void)p;
    for (i = 0; i < 2; i++) {
        char b[256];
        int n;
        SOCKET c = accept(ls, NULL, NULL);
        if (c == INVALID_SOCKET) return 1;
        while ((n = recv(c, b, sizeof b, 0)) > 0) { int k; for (k = 0; k < n; k++) b[k] ^= 0x20; send(c, b, n, 0); }
        closesocket(c);
    }
    return 0;
}
static volatile LONG cb_runs; static volatile BOOLEAN cb_timeout = 2;
static VOID CALLBACK waited(PVOID ctx, BOOLEAN to) { InterlockedIncrement(&cb_runs); cb_timeout = to; SetEvent((HANDLE)ctx); }

int main(int argc, char **argv)
{
    WSADATA wd; struct sockaddr_in sa; int sl = sizeof sa, n, ok = 0;
    char b[64];
    if (WSAStartup(MAKEWORD(2, 2), &wd)) return 1;
    ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(ls, (struct sockaddr *)&sa, sizeof sa) || listen(ls, 4) || getsockname(ls, (struct sockaddr *)&sa, &sl)) return 2;
    CloseHandle(CreateThread(NULL, 0, server, NULL, 0, NULL));
    {   /* blocking client */
        SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(s, (struct sockaddr *)&sa, sizeof sa)) return 3;
        send(s, "hello", 5, 0);
        n = recv(s, b, sizeof b, 0);
        if (n == 5 && !memcmp(b, "HELLO", 5)) ok |= 1;
        closesocket(s);
    }
    {   /* non-blocking, WSAEventSelect */
        SOCKET s = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
        WSAEVENT ev = WSACreateEvent();
        WSANETWORKEVENTS ne;
        int got = 0, i;
        WSAEventSelect(s, ev, FD_CONNECT | FD_READ | FD_CLOSE);
        if (connect(s, (struct sockaddr *)&sa, sizeof sa) == 0 || WSAGetLastError() != WSAEWOULDBLOCK) return 4;
        for (i = 0; i < 50 && got < 3; i++) {
            if (WSAWaitForMultipleEvents(1, &ev, FALSE, 2000, FALSE) != WSA_WAIT_EVENT_0) return 5;
            WSAEnumNetworkEvents(s, ev, &ne);
            if ((ne.lNetworkEvents & FD_CONNECT) && !ne.iErrorCode[FD_CONNECT_BIT]) { got = 1; send(s, "abc", 3, 0); shutdown(s, SD_SEND); }
            if (ne.lNetworkEvents & FD_READ) { n = recv(s, b, sizeof b, 0); if (n == 3 && !memcmp(b, "ABC", 3)) got = 2; }
            if ((ne.lNetworkEvents & FD_CLOSE) && got == 2) got = 3;
        }
        if (got == 3) ok |= 2;
        closesocket(s); WSACloseEvent(ev);
    }
    {   /* names */
        struct addrinfo h, *r = NULL;
        memset(&h, 0, sizeof h); h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
        if (!getaddrinfo("localhost", "80", &h, &r) && r && r->ai_family == AF_INET && ntohs(((struct sockaddr_in *)r->ai_addr)->sin_port) == 80
            && ((struct sockaddr_in *)r->ai_addr)->sin_addr.s_addr == htonl(INADDR_LOOPBACK)) ok |= 4;
        if (r) freeaddrinfo(r);
    }
    {   /* RegisterWaitForSingleObject: once on the event, once on a timeout */
        HANDLE e = CreateEventW(NULL, FALSE, FALSE, NULL), done = CreateEventW(NULL, FALSE, FALSE, NULL), wh, e2 = CreateEventW(NULL, FALSE, FALSE, NULL), wh2;
        RegisterWaitForSingleObject(&wh, e, waited, done, INFINITE, WT_EXECUTEONLYONCE);
        SetEvent(e);
        if (WaitForSingleObject(done, 2000) == WAIT_OBJECT_0 && cb_runs == 1 && cb_timeout == 0) ok |= 8;
        RegisterWaitForSingleObject(&wh2, e2, waited, done, 50, WT_EXECUTEONLYONCE);
        if (WaitForSingleObject(done, 2000) == WAIT_OBJECT_0 && cb_runs == 2 && cb_timeout == 1) ok |= 16;
        UnregisterWait(wh); UnregisterWait(wh2);
    }
    {   /* completion port: AcceptEx, ConnectEx, WSASend, WSARecv */
        GUID ga = WSAID_ACCEPTEX, gc = WSAID_CONNECTEX, gs = WSAID_GETACCEPTEXSOCKADDRS;
        LPFN_ACCEPTEX acceptex = NULL; LPFN_CONNECTEX connectex = NULL; LPFN_GETACCEPTEXSOCKADDRS addrs = NULL;
        SOCKET l = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED), as = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
        SOCKET cs = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
        struct sockaddr_in la, any; int ll = sizeof la, got = 0, i;
        DWORD br; char abuf[2 * (sizeof(struct sockaddr_in6) + 16)], rb[16]; WSABUF wb, rbuf; DWORD fl = 0;
        OVERLAPPED oa, oc, os, orr, *po; ULONG_PTR key;
        HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
        memset(&oa, 0, sizeof oa); memset(&oc, 0, sizeof oc); memset(&os, 0, sizeof os); memset(&orr, 0, sizeof orr);
        WSAIoctl(l, SIO_GET_EXTENSION_FUNCTION_POINTER, &ga, sizeof ga, &acceptex, sizeof acceptex, &br, NULL, NULL);
        WSAIoctl(cs, SIO_GET_EXTENSION_FUNCTION_POINTER, &gc, sizeof gc, &connectex, sizeof connectex, &br, NULL, NULL);
        WSAIoctl(l, SIO_GET_EXTENSION_FUNCTION_POINTER, &gs, sizeof gs, &addrs, sizeof addrs, &br, NULL, NULL);
        memset(&la, 0, sizeof la); la.sin_family = AF_INET; la.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        any = la; any.sin_addr.s_addr = 0;
        if (acceptex && connectex && addrs && !bind(l, (struct sockaddr *)&la, sizeof la) && !listen(l, 4) && !getsockname(l, (struct sockaddr *)&la, &ll) && !bind(cs, (struct sockaddr *)&any, sizeof any)) {
            CreateIoCompletionPort((HANDLE)l, port, 1, 0); CreateIoCompletionPort((HANDLE)as, port, 2, 0); CreateIoCompletionPort((HANDLE)cs, port, 3, 0);
            if (!acceptex(l, as, abuf, 0, sizeof(struct sockaddr_in6) + 16, sizeof(struct sockaddr_in6) + 16, &br, &oa) && WSAGetLastError() != ERROR_IO_PENDING) got = -1;
            if (!connectex(cs, (struct sockaddr *)&la, sizeof la, NULL, 0, NULL, &oc) && WSAGetLastError() != ERROR_IO_PENDING) got = -1;
            for (i = 0; i < 4 && got >= 0; i++) {
                if (!GetQueuedCompletionStatus(port, &br, &key, &po, 2000)) { got = -2; break; }
                if (po == &oa) {   /* accepted: read what comes */
                    struct sockaddr *lp, *rp; int lpl, rpl;
                    addrs(abuf, 0, sizeof(struct sockaddr_in6) + 16, sizeof(struct sockaddr_in6) + 16, &lp, &lpl, &rp, &rpl);
                    if (lpl == sizeof la && ((struct sockaddr_in *)lp)->sin_port == la.sin_port) got |= 1;
                    rbuf.buf = rb; rbuf.len = sizeof rb;
                    if (WSARecv(as, &rbuf, 1, NULL, &fl, &orr, NULL) && WSAGetLastError() != WSA_IO_PENDING) got = -3;
                }
                else if (po == &oc) {   /* connected: send */
                    setsockopt(cs, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0);
                    wb.buf = "iocp"; wb.len = 4;
                    if (WSASend(cs, &wb, 1, NULL, 0, &os, NULL) && WSAGetLastError() != WSA_IO_PENDING) got = -4;
                    got |= 2;
                }
                else if (po == &os && br == 4) got |= 4;
                else if (po == &orr && br == 4 && !memcmp(rb, "iocp", 4)) got |= 8;
            }
            if (got == 15) ok |= 32;
            else printf("iocp=%d\n", got);
        }
        closesocket(cs); closesocket(as); closesocket(l); CloseHandle(port);
    }
    {   /* the ROOT store: enumerate, find by subject and by SHA-1 */
        HCERTSTORE st = CertOpenSystemStoreW(0, L"ROOT");
        PCCERT_CONTEXT c = NULL, first = NULL, f;
        int n = 0;
        while (st && (c = CertEnumCertificatesInStore(st, c))) { if (!first) first = CertDuplicateCertificateContext(c); n++; }
        if (st && !first) ok |= 64;                        /* an empty store is fine */
        else if (first) {
            BYTE h[20]; DWORD hl = sizeof h; CRYPT_HASH_BLOB hb;
            f = CertFindCertificateInStore(st, X509_ASN_ENCODING, 0, CERT_FIND_SUBJECT_NAME, &first->pCertInfo->Subject, NULL);
            CertGetCertificateContextProperty(first, CERT_SHA1_HASH_PROP_ID, h, &hl);
            hb.cbData = hl; hb.pbData = h;
            if (f && f->cbCertEncoded == first->cbCertEncoded && CertFindCertificateInStore(st, X509_ASN_ENCODING, 0, CERT_FIND_SHA1_HASH, &hb, NULL) == first) ok |= 64;
            else printf("certs=%d subject=%p\n", n, (void *)f);
            {   /* no usage restriction: TRUE, no identifiers, CRYPT_E_NOT_FOUND (Chromium's test for a trust anchor) */
                DWORD sz = 0; BYTE ub[64]; PCERT_ENHKEY_USAGE u = (PCERT_ENHKEY_USAGE)ub;
                if (!CertGetEnhancedKeyUsage(first, CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, NULL, &sz) || sz > sizeof ub
                    || !CertGetEnhancedKeyUsage(first, CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, u, &sz) || u->cUsageIdentifier || GetLastError() != (DWORD)CRYPT_E_NOT_FOUND) { ok &= ~64; printf("eku\n"); }
            }
        }
        {   /* a collection with ROOT twice (machine and user): the enumeration ends */
            HCERTSTORE col = CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0, 0, NULL);
            int m = 0;
            CertAddStoreToCollection(col, CertOpenSystemStoreW(0, L"ROOT"), 0, 0);
            CertAddStoreToCollection(col, CertOpenSystemStoreW(0, L"ROOT"), 0, 0);
            c = NULL;
            while ((c = CertEnumCertificatesInStore(col, c)) && m < 100000) m++;
            if (m != n) { ok &= ~64; printf("collection=%d of %d\n", m, n); }
            CertCloseStore(col, 0);
        }
        if (st) CertCloseStore(st, 0);
    }
    if (argc > 1) {   /* the network: http://argv[1]/ */
        struct addrinfo h, *r = NULL;
        memset(&h, 0, sizeof h); h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
        if (!getaddrinfo(argv[1], "80", &h, &r) && r) {
            SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
            char req[300], resp[512];
            if (!connect(s, r->ai_addr, (int)r->ai_addrlen)) {
                snprintf(req, sizeof req, "GET / HTTP/1.0\r\nHost: %s\r\n\r\n", argv[1]);
                send(s, req, (int)strlen(req), 0);
                n = recv(s, resp, sizeof resp - 1, 0);
                if (n > 0) { resp[n] = 0; resp[strcspn(resp, "\r\n")] = 0; printf("%s: %s\n", argv[1], resp); }
            } else printf("%s: connect failed %d\n", argv[1], WSAGetLastError());
            closesocket(s);
            freeaddrinfo(r);
        } else printf("%s: no address\n", argv[1]);
    }
    printf("net=%d\n", ok);
    WSACleanup();
    return ok == 127 ? 0 : 10;
}
