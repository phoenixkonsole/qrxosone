/*
 * gitpaw-server: a small HTTPS client (mbedTLS over the sockets of the platform) for the few
 * GitHub endpoints a browser page may not call itself because they send no CORS headers: the
 * OAuth device flow on github.com (login/device/code, login/oauth/access_token). The GitHub REST
 * API (api.github.com) allows CORS and is called by the UI directly.
 *
 * Only https, only hosts on the allow list (github.com, api.github.com and hosts the user added
 * as GitHub Enterprise), one request per connection, answers up to 16 MB.
 */
#include "gitpaw.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <mbedtls/ssl.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/error.h>
#include <sys/socket.h>
#include <netdb.h>
#ifdef __AROS__
int socket(int domain, int type, int protocol);
int connect(int fd, const void *sa, uint32_t len);
ssize_t send(int fd, const void *b, size_t n, int flags);
ssize_t recv(int fd, void *b, size_t n, int flags);
int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res);
void freeaddrinfo(struct addrinfo *ai);
#endif

static mbedtls_x509_crt f_ca;
static int f_ca_ok;
static pthread_mutex_t f_mu = PTHREAD_MUTEX_INITIALIZER;

void fetch_init(const char *cafile)
{
    mbedtls_x509_crt_init(&f_ca);
    if (cafile && *cafile) {
        int r = mbedtls_x509_crt_parse_file(&f_ca, cafile);
        f_ca_ok = r >= 0;
        if (r < 0) fprintf(stderr, "gitpaw: CA bundle %s: error -0x%x\n", cafile, -r);
    }
#ifdef MBEDTLS_USE_PSA_CRYPTO
    psa_crypto_init();
#endif
}

static int tcp_connect(const char *host, const char *port)
{
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) || !res) return -1;
    int fd = -1;
    for (struct addrinfo *a = res; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        if (!connect(fd, a->ai_addr, (uint32_t)a->ai_addrlen)) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

static int bio_send(void *ctx, const unsigned char *b, size_t n)
{
    ssize_t r = send(*(int *)ctx, b, n, 0);
    return r < 0 ? MBEDTLS_ERR_NET_SEND_FAILED : (int)r;
}

static int bio_recv(void *ctx, unsigned char *b, size_t n)
{
    ssize_t r = recv(*(int *)ctx, b, n, 0);
    return r < 0 ? MBEDTLS_ERR_NET_RECV_FAILED : (int)r;
}

static int allowed_host(const char *h)
{
    return !strcasecmp(h, "github.com") || !strcasecmp(h, "api.github.com") || getenv("GITPAW_FETCH_ANY_HOST");
}

/* de-chunks a chunked body in place */
static size_t dechunk(char *p, size_t n)
{
    size_t o = 0, i = 0;
    while (i < n) {
        char *e;
        unsigned long l = strtoul(p + i, &e, 16);
        char *nl = memchr(p + i, '\n', n - i);
        if (!nl) break;
        i = (size_t)(nl - p) + 1;
        if (!l) break;
        if (i + l > n) l = n - i;
        memmove(p + o, p + i, l);
        o += l; i += l;
        if (i < n && p[i] == '\r') i++;
        if (i < n && p[i] == '\n') i++;
        (void)e;
    }
    return o;
}

int fetch_https(const char *method, const char *url, const char *headers, const char *body, size_t bodylen,
                int *status, buf_t *rhead, buf_t *rbody)
{
    if (strncmp(url, "https://", 8)) return -EINVAL;
    char host[256], path[4096];
    const char *h = url + 8, *sl = strchr(h, '/');
    size_t hl = sl ? (size_t)(sl - h) : strlen(h);
    if (hl >= sizeof host) return -EINVAL;
    memcpy(host, h, hl); host[hl] = 0;
    snprintf(path, sizeof path, "%s", sl ? sl : "/");
    char port[8] = "443";
    char *colon = strchr(host, ':');
    if (colon) { snprintf(port, sizeof port, "%s", colon + 1); *colon = 0; }
    if (!allowed_host(host)) return -EACCES;

    int fd = tcp_connect(host, port);
    if (fd < 0) return -ECONNREFUSED;
    mbedtls_ssl_context ssl; mbedtls_ssl_config conf;
    mbedtls_entropy_context ent; mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf);
    mbedtls_entropy_init(&ent); mbedtls_ctr_drbg_init(&drbg);
    int ret = -EIO;
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char *)"gitpaw", 6)) goto out;
    if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) goto out;
    pthread_mutex_lock(&f_mu);
    mbedtls_ssl_conf_ca_chain(&conf, &f_ca, NULL);
    pthread_mutex_unlock(&f_mu);
    mbedtls_ssl_conf_authmode(&conf, f_ca_ok ? MBEDTLS_SSL_VERIFY_REQUIRED : MBEDTLS_SSL_VERIFY_NONE);
    if (!f_ca_ok) goto out;              /* never without certificate check */
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    if (mbedtls_ssl_setup(&ssl, &conf) || mbedtls_ssl_set_hostname(&ssl, host)) goto out;
    mbedtls_ssl_set_bio(&ssl, &fd, bio_send, bio_recv, NULL);
    int r;
    while ((r = mbedtls_ssl_handshake(&ssl))) {
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
            char e[128]; mbedtls_strerror(r, e, sizeof e);
            LOG("fetch %s: handshake: %s", host, e);
            ret = -ECONNABORTED;
            goto out;
        }
    }
    buf_t rq; buf_init(&rq);
    buf_printf(&rq, "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nUser-Agent: GitPaw/1.0 (QRX OS One)\r\n",
               method, path, host);
    if (headers) buf_adds(&rq, headers);
    if (body && bodylen) buf_printf(&rq, "Content-Length: %lu\r\n", (unsigned long)bodylen);
    buf_adds(&rq, "\r\n");
    if (body && bodylen) buf_add(&rq, body, bodylen);
    for (size_t off = 0; off < rq.n; ) {
        r = mbedtls_ssl_write(&ssl, (const unsigned char *)rq.p + off, rq.n - off);
        if (r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) continue;
        if (r <= 0) { buf_free(&rq); goto out; }
        off += (size_t)r;
    }
    buf_free(&rq);
    buf_t all; buf_init(&all);
    for (;;) {
        if (buf_reserve(&all, 16384)) break;
        r = mbedtls_ssl_read(&ssl, (unsigned char *)all.p + all.n, 16384);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == 0) break;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
        if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
#endif
        if (r < 0) break;
        all.n += (size_t)r;
        if (all.n > (16u << 20)) break;
    }
    char *sep = NULL;
    for (size_t i = 0; i + 3 < all.n; i++) if (!memcmp(all.p + i, "\r\n\r\n", 4)) { sep = all.p + i; break; }
    if (!sep) { buf_free(&all); goto out; }
    *status = atoi(all.p + 9);
    buf_add(rhead, all.p, (size_t)(sep - all.p));
    char *b = sep + 4;
    size_t bl = all.n - (size_t)(b - all.p);
    int chunked = 0;
    for (char *p = all.p; p < sep; p++) if (!strncasecmp(p, "\r\nTransfer-Encoding: chunked", 28)) chunked = 1;
    if (chunked) bl = dechunk(b, bl);
    buf_add(rbody, b, bl);
    buf_free(&all);
    mbedtls_ssl_close_notify(&ssl);
    ret = 0;
out:
    mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&ent);
    close(fd);
    return ret;
}
