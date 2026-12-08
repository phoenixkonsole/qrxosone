/* qrx-remote: QRX OS One on the Pi, seen and driven from another computer (over SSH, see
 * qrx-pi in this folder). Runs on the Pi next to the engine; /qrx/session starts the engine with
 *   QRX_REMOTE_INPUT=/run/qrx-input           a FIFO: struct input_event records (linux/qrx_lio.c)
 *   QRX_SCREEN_CAPTURE / QRX_EC64_CAPTURE=/run/qrx-screen.ppm with ..._REPEAT: the engine writes
 *                                             the screen again whenever that file is gone
 *
 *   qrx-remote shot [FILE.png|-]       the screen as PNG (default: stdout)
 *   qrx-remote move X Y                the pointer to X,Y (pixels of the screen capture)
 *   qrx-remote click X Y [right|middle]   move and click;  dclick X Y: double click
 *   qrx-remote drag X1 Y1 X2 Y2        press at 1, move to 2, release
 *   qrx-remote wheel N                 scroll N steps (negative: down)
 *   qrx-remote key COMBO...            keys such as return esc tab f1 up a ctrl+c alt+f4 lamiga+w
 *   qrx-remote type TEXT               types TEXT (US layout, \n is Return)
 *   qrx-remote sleep MS                waits (between steps of one call)
 * Several commands can follow one another: qrx-remote click 100 200 type hello key return
 *
 * Built static for the Pi image: aarch64-linux-gnu-gcc -static -O2 -o qrx-remote qrx-remote.c */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static int fifo = -1;
static const char *fifo_path, *shot_path;

static void msleep(int ms) { struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&t, NULL); }

static void emit(unsigned type, unsigned code, int value)
{
    if (fifo < 0) {
        fifo = open(fifo_path, O_WRONLY | O_NONBLOCK);
        if (fifo < 0) { fprintf(stderr, "qrx-remote: %s: %s (is QRX OS One running?)\n", fifo_path, strerror(errno)); exit(1); }
    }
    struct input_event ev;
    memset(&ev, 0, sizeof ev);
    gettimeofday(&ev.time, NULL);
    ev.type = (uint16_t)type; ev.code = (uint16_t)code; ev.value = value;
    if (write(fifo, &ev, sizeof ev) != (ssize_t)sizeof ev) { perror("qrx-remote: write"); exit(1); }
}
static void syn(void) { emit(EV_SYN, SYN_REPORT, 0); }
static void key_event(unsigned code, int down) { emit(EV_KEY, code, down); syn(); msleep(25); }
static void move(int x, int y) { emit(EV_ABS, ABS_X, x); emit(EV_ABS, ABS_Y, y); syn(); msleep(30); }

/* ---- key names */
static const struct { const char *n; unsigned c; } names[] = {
    {"return", KEY_ENTER}, {"enter", KEY_ENTER}, {"esc", KEY_ESC}, {"escape", KEY_ESC}, {"tab", KEY_TAB},
    {"space", KEY_SPACE}, {"backspace", KEY_BACKSPACE}, {"bs", KEY_BACKSPACE}, {"delete", KEY_DELETE}, {"del", KEY_DELETE},
    {"up", KEY_UP}, {"down", KEY_DOWN}, {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"home", KEY_HOME}, {"end", KEY_END},
    {"pageup", KEY_PAGEUP}, {"pagedown", KEY_PAGEDOWN}, {"help", KEY_HELP}, {"insert", KEY_INSERT},
    {"shift", KEY_LEFTSHIFT}, {"rshift", KEY_RIGHTSHIFT}, {"ctrl", KEY_LEFTCTRL}, {"alt", KEY_LEFTALT}, {"ralt", KEY_RIGHTALT},
    {"lamiga", KEY_LEFTMETA}, {"ramiga", KEY_RIGHTMETA}, {"meta", KEY_LEFTMETA}, {"cmd", KEY_LEFTMETA}, {"win", KEY_LEFTMETA},
    {"f1", KEY_F1}, {"f2", KEY_F2}, {"f3", KEY_F3}, {"f4", KEY_F4}, {"f5", KEY_F5}, {"f6", KEY_F6}, {"f7", KEY_F7},
    {"f8", KEY_F8}, {"f9", KEY_F9}, {"f10", KEY_F10}, {"f11", KEY_F11}, {"f12", KEY_F12},
    {"minus", KEY_MINUS}, {"equal", KEY_EQUAL}, {"comma", KEY_COMMA}, {"dot", KEY_DOT}, {"slash", KEY_SLASH},
};
/* US layout: the key for a character and whether it needs Shift */
static const char lo[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./";
static const char hi[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
static int char_key(int ch, unsigned *code, int *shift)
{
    if (ch == ' ') { *code = KEY_SPACE; *shift = 0; return 1; }
    for (unsigned i = 1; i < sizeof lo - 1; i++) {
        if (lo[i] == ch) { *code = i; *shift = 0; return 1; }
        if (hi[i] == ch) { *code = i; *shift = 1; return 1; }
    }
    return 0;
}
static int key_code(const char *n, unsigned *code)
{
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) if (!strcasecmp(n, names[i].n)) { *code = names[i].c; return 1; }
    int shift;
    if (strlen(n) == 1 && char_key((unsigned char)n[0], code, &shift)) return 1;
    if (!strncmp(n, "0x", 2) || (n[0] >= '0' && n[0] <= '9' && strlen(n) > 1)) { *code = (unsigned)strtoul(n, NULL, 0); return 1; }
    return 0;
}
static void combo(const char *s)
{
    unsigned held[8]; int n = 0;
    char buf[128]; snprintf(buf, sizeof buf, "%s", s);
    for (char *t = strtok(buf, "+"); t && n < 8; t = strtok(NULL, "+")) {
        unsigned c;
        if (!key_code(t, &c)) { fprintf(stderr, "qrx-remote: unknown key %s\n", t); exit(2); }
        held[n++] = c;
    }
    for (int i = 0; i < n; i++) key_event(held[i], 1);
    for (int i = n - 1; i >= 0; i--) key_event(held[i], 0);
}
static void type_text(const char *s)
{
    for (; *s; s++) {
        int ch = (unsigned char)*s, shift;
        unsigned c;
        if (ch == '\\' && s[1] == 'n') { ch = '\n'; s++; }
        if (!char_key(ch, &c, &shift)) { fprintf(stderr, "qrx-remote: cannot type 0x%02x\n", ch); continue; }
        if (shift) key_event(KEY_LEFTSHIFT, 1);
        key_event(c, 1); key_event(c, 0);
        if (shift) key_event(KEY_LEFTSHIFT, 0);
    }
}

/* ---- the screen: PPM from the engine to PNG (stored deflate, no zlib) */
static uint32_t crc_table[256];
static uint32_t crc(uint32_t c, const uint8_t *p, size_t n)
{
    if (!crc_table[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t k = i; for (int j = 0; j < 8; j++) k = k & 1 ? 0xEDB88320u ^ (k >> 1) : k >> 1; crc_table[i] = k; }
    c = ~c;
    while (n--) c = crc_table[(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}
static void be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void chunk(FILE *f, const char *type, const uint8_t *d, size_t n)
{
    uint8_t h[8]; be32(h, (uint32_t)n); memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f); if (n) fwrite(d, 1, n, f);
    uint32_t c = crc(0, (const uint8_t *)type, 4); c = crc(c, d, n);
    uint8_t t[4]; be32(t, c); fwrite(t, 1, 4, f);
}
static int shot(const char *out)
{
    unlink(shot_path);
    struct stat st;
    int waited = 0;
    while (stat(shot_path, &st) != 0) {
        if (waited >= 5000) { fprintf(stderr, "qrx-remote: no screen capture in %s after 5 s\n", shot_path); return 1; }
        msleep(50); waited += 50;
    }
    FILE *in = fopen(shot_path, "rb");
    unsigned w, h, maxv;
    if (!in || fscanf(in, "P6 %u %u %u", &w, &h, &maxv) != 3 || fgetc(in) == EOF || !w || !h || w > 16384 || h > 16384) {
        fprintf(stderr, "qrx-remote: bad capture\n"); return 1;
    }
    size_t row = (size_t)w * 3 + 1, raw = row * h;
    uint8_t *img = malloc(raw);
    for (unsigned y = 0; y < h; y++) {
        img[y * row] = 0;
        if (fread(img + y * row + 1, 1, row - 1, in) != row - 1) { fprintf(stderr, "qrx-remote: short capture\n"); return 1; }
    }
    fclose(in);
    size_t nblk = (raw + 65534) / 65535, zn = 2 + raw + nblk * 5 + 4;
    uint8_t *z = malloc(zn), *q = z;
    *q++ = 0x78; *q++ = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw; off += 65535) {
        size_t n = raw - off < 65535 ? raw - off : 65535;
        *q++ = off + n >= raw;
        *q++ = (uint8_t)n; *q++ = (uint8_t)(n >> 8); *q++ = (uint8_t)~n; *q++ = (uint8_t)(~n >> 8);
        memcpy(q, img + off, n); q += n;
        for (size_t i = 0; i < n; i++) { a = (a + img[off + i]) % 65521; b = (b + a) % 65521; }
    }
    be32(q, b << 16 | a); q += 4;
    FILE *f = !out || !strcmp(out, "-") ? stdout : fopen(out, "wb");
    if (!f) { perror(out); return 1; }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ih[13]; be32(ih, w); be32(ih + 4, h); ih[8] = 8; ih[9] = 2; ih[10] = ih[11] = ih[12] = 0;
    chunk(f, "IHDR", ih, 13);
    chunk(f, "IDAT", z, (size_t)(q - z));
    chunk(f, "IEND", NULL, 0);
    if (f != stdout) fclose(f); else fflush(f);
    free(img); free(z);
    return 0;
}

static int num(char **argv, int i, int argc)
{
    if (i >= argc) { fprintf(stderr, "qrx-remote: a number is missing\n"); exit(2); }
    return atoi(argv[i]);
}

int main(int argc, char **argv)
{
    fifo_path = getenv("QRX_REMOTE_INPUT") ? getenv("QRX_REMOTE_INPUT") : "/run/qrx-input";
    shot_path = getenv("QRX_REMOTE_SCREEN") ? getenv("QRX_REMOTE_SCREEN") : "/run/qrx-screen.ppm";
    if (argc < 2) { fprintf(stderr, "usage: qrx-remote shot|move|click|dclick|drag|wheel|key|type|sleep ... (see the source)\n"); return 2; }
    for (int i = 1; i < argc; i++) {
        const char *c = argv[i];
        if (!strcmp(c, "shot")) {
            const char *out = i + 1 < argc && strstr(argv[i + 1], ".png") ? argv[++i] : (i + 1 < argc && !strcmp(argv[i + 1], "-") ? argv[++i] : "-");
            if (shot(out)) return 1;
        } else if (!strcmp(c, "move")) { int x = num(argv, ++i, argc), y = num(argv, ++i, argc); move(x, y); }
        else if (!strcmp(c, "click") || !strcmp(c, "dclick")) {
            int x = num(argv, ++i, argc), y = num(argv, ++i, argc);
            unsigned btn = BTN_LEFT;
            if (i + 1 < argc && !strcmp(argv[i + 1], "right")) { btn = BTN_RIGHT; i++; }
            else if (i + 1 < argc && !strcmp(argv[i + 1], "middle")) { btn = BTN_MIDDLE; i++; }
            move(x, y);
            for (int k = 0; k < (c[0] == 'd' ? 2 : 1); k++) { key_event(btn, 1); msleep(40); key_event(btn, 0); msleep(60); }
        } else if (!strcmp(c, "drag")) {
            int x1 = num(argv, ++i, argc), y1 = num(argv, ++i, argc), x2 = num(argv, ++i, argc), y2 = num(argv, ++i, argc);
            move(x1, y1); key_event(BTN_LEFT, 1);
            for (int s = 1; s <= 10; s++) move(x1 + (x2 - x1) * s / 10, y1 + (y2 - y1) * s / 10);
            key_event(BTN_LEFT, 0);
        } else if (!strcmp(c, "wheel")) {
            int n = num(argv, ++i, argc);
            for (int k = 0; k < (n < 0 ? -n : n); k++) { emit(EV_REL, REL_WHEEL, n < 0 ? -1 : 1); syn(); msleep(30); }
        } else if (!strcmp(c, "key")) {
            if (++i >= argc) { fprintf(stderr, "qrx-remote: key what?\n"); return 2; }
            combo(argv[i]);
        } else if (!strcmp(c, "type")) {
            if (++i >= argc) { fprintf(stderr, "qrx-remote: type what?\n"); return 2; }
            type_text(argv[i]);
        } else if (!strcmp(c, "sleep")) msleep(num(argv, ++i, argc));
        else { fprintf(stderr, "qrx-remote: unknown command %s\n", c); return 2; }
    }
    return 0;
}
