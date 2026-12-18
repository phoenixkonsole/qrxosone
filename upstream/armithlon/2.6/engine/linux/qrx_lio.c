/* QRX Linux I/O: display, input, console and sound straight on the Linux kernel, see qrx_lio.h. */
#define _GNU_SOURCE
#include "qrx_lio.h"
#include <alsa/asoundlib.h>
#include <dirent.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include <math.h>

static int testing;                 /* QRX_LIO_TEST: no hardware */
static const char *input_dir = "/dev/input";

/* ------------------------------------------------------------------ display */
typedef struct { uint32_t handle, fb, pitch; uint64_t size; uint8_t *map; } Buf;
static int drm = -1;
static uint32_t crtc_id, conn_id, plane_id;
static unsigned crtc_index;
static struct drm_mode_modeinfo mode;
static unsigned screen_w = 1280, screen_h = 720;
static Buf primary[2], frame_buf[2], cursor_buf;
static int primary_front, frame_front, use_plane, have_cursor;
static uint32_t *frame_mem;                       /* the frame as the caller writes it */
static unsigned frame_w, frame_h, prev_y0, prev_y1;
static unsigned dst_x, dst_y, dst_w, dst_h;       /* where the frame lands on the screen */
static int released;                              /* our terminal is not shown: hands off */
static int pointer_shape = -2, ptr_x, ptr_y, hot_x, hot_y;  /* the pointer: shape, frame pixels */

static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do r = ioctl(fd, req, arg); while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}

static int buf_create(Buf *b, unsigned w, unsigned h)
{
    struct drm_mode_create_dumb cd = { .width = w, .height = h, .bpp = 32 };
    if (xioctl(drm, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) return 0;
    b->handle = cd.handle; b->pitch = cd.pitch; b->size = cd.size;
    struct drm_mode_fb_cmd2 f = { .width = w, .height = h, .pixel_format = DRM_FORMAT_XRGB8888 };
    f.handles[0] = cd.handle; f.pitches[0] = cd.pitch;
    if (xioctl(drm, DRM_IOCTL_MODE_ADDFB2, &f)) return 0;
    b->fb = f.fb_id;
    struct drm_mode_map_dumb md = { .handle = cd.handle };
    if (xioctl(drm, DRM_IOCTL_MODE_MAP_DUMB, &md)) return 0;
    b->map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm, (off_t)md.offset);
    if (b->map == MAP_FAILED) { b->map = NULL; return 0; }
    memset(b->map, 0, cd.size);
    return 1;
}
static void buf_free(Buf *b)
{
    if (b->map) munmap(b->map, b->size);
    if (b->fb) xioctl(drm, DRM_IOCTL_MODE_RMFB, &b->fb);
    if (b->handle) { struct drm_mode_destroy_dumb d = { .handle = b->handle }; xioctl(drm, DRM_IOCTL_MODE_DESTROY_DUMB, &d); }
    memset(b, 0, sizeof *b);
}

/* The screen. On the Pi 4 vc4 has two HDMI connectors (HDMI-A-1 at the port next to the power
 * socket, HDMI-A-2 the other); v3d, the 3D unit, has no outputs. Adapters and some monitors do
 * not report hotplug or EDID reliably, and the kernel can force a connector on (cmdline.txt
 * video=HDMI-A-1:...D), so every connector is scored: connected beats unknown, a readable EDID
 * (a real monitor) beats a forced connector without one. Among its modes QRX_MODE=WxH wins, then
 * the cmdline mode (video=) when there is no EDID, then the monitor's preferred mode up to 1920x1200, else the largest
 * mode up to 1920x1080 near 60 Hz (4K needs four times the memory bandwidth and buys the guest
 * nothing); QRX_MODE=native takes the preferred mode whatever its size. */
#define LIO_MAX_MODES 128
static struct drm_mode_modeinfo conn_modes[LIO_MAX_MODES];
static unsigned conn_nmodes;
static int conn_edid;                             /* the chosen connector has a monitor's EDID */

static uint32_t connector_edid_blob(int fd, uint32_t id)
{
    struct drm_mode_obj_get_properties op = { .obj_id = id, .obj_type = DRM_MODE_OBJECT_CONNECTOR };
    if (xioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) || !op.count_props || op.count_props > 256) return 0;
    unsigned capacity = op.count_props;
    uint32_t props[capacity];
    uint64_t vals[op.count_props];
    op.props_ptr = (uintptr_t)props; op.prop_values_ptr = (uintptr_t)vals;
    if (xioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) || op.count_props > capacity) return 0;
    for (unsigned i = 0; i < op.count_props; i++) {
        struct drm_mode_get_property gp = { .prop_id = props[i] };
        if (xioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &gp)) continue;
        if (!strcmp(gp.name, "EDID")) return (uint32_t)vals[i];
    }
    return 0;
}

static int mode_better(const struct drm_mode_modeinfo *a, const struct drm_mode_modeinfo *b)
{   /* larger area first, then the refresh nearest 60 Hz, then progressive */
    unsigned aa = (unsigned)a->hdisplay * a->vdisplay, ba = (unsigned)b->hdisplay * b->vdisplay;
    if (aa != ba) return aa > ba;
    int da = abs((int)a->vrefresh - 60), db = abs((int)b->vrefresh - 60);
    if (da != db) return da < db;
    return !(a->flags & DRM_MODE_FLAG_INTERLACE) && (b->flags & DRM_MODE_FLAG_INTERLACE);
}

static int pick_mode(const struct drm_mode_modeinfo *m, unsigned n)
{
    unsigned want_w = 0, want_h = 0;
    const char *env = getenv("QRX_MODE");
    int native = env && !strcmp(env, "native");
    if (env && !native) sscanf(env, "%ux%u", &want_w, &want_h);
    for (unsigned k = 0; want_w && k < n; k++)
        if (m[k].hdisplay == want_w && m[k].vdisplay == want_h) return (int)k;
    int pref = -1;
    /* the cmdline mode only stands in for a monitor that tells nothing about itself */
    for (unsigned k = 0; !conn_edid && k < n; k++) if (m[k].type & DRM_MODE_TYPE_USERDEF) return (int)k;
    for (unsigned k = 0; k < n; k++) if (m[k].type & DRM_MODE_TYPE_PREFERRED) { pref = (int)k; break; }
    if (pref >= 0 && (native || ((unsigned)m[pref].hdisplay <= 1920 && (unsigned)m[pref].vdisplay <= 1200))) return pref;
    int best = -1;
    for (unsigned k = 0; k < n; k++) {
        if (m[k].hdisplay > 1920 || m[k].vdisplay > 1080 || (m[k].flags & DRM_MODE_FLAG_INTERLACE)) continue;
        if (best < 0 || mode_better(&m[k], &m[best])) best = (int)k;
    }
    if (best >= 0) return best;
    return pref >= 0 ? pref : 0;
}

static int find_output(void)
{
    char path[32];
    int best_score = -1, best_fd = -1;
    for (int n = 0; n < 8; n++) {
        snprintf(path, sizeof path, "/dev/dri/card%d", n);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        int keep = 0;
        struct drm_mode_card_res res = {0};
        if (xioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors || !res.count_crtcs) { close(fd); continue; }
        uint32_t conns[res.count_connectors], crtcs[res.count_crtcs], encs[res.count_encoders ? res.count_encoders : 1];
        res.count_fbs = 0;
        res.connector_id_ptr = (uintptr_t)conns; res.crtc_id_ptr = (uintptr_t)crtcs; res.encoder_id_ptr = (uintptr_t)encs;
        if (xioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) { close(fd); continue; }
        for (unsigned i = 0; i < res.count_connectors; i++) {
            struct drm_mode_get_connector c = { .connector_id = conns[i] };
            if (xioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;
            fprintf(stderr, "[LIO] %s connector %u: %s, %u mode(s)\n", path, conns[i],
                    c.connection == 1 ? "connected" : c.connection == 2 ? "disconnected" : "unknown", c.count_modes);
            if ((c.connection != 1 && c.connection != 3) || !c.count_modes) continue;
            unsigned capacity = c.count_modes;
            struct drm_mode_modeinfo modes[capacity];
            uint32_t cencs[c.count_encoders ? c.count_encoders : 1];
            c.modes_ptr = (uintptr_t)modes; c.encoders_ptr = (uintptr_t)cencs;
            c.count_props = 0;
            if (xioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes || c.count_modes > capacity) continue;
            uint32_t enc_id = c.encoder_id ? c.encoder_id : c.count_encoders ? cencs[0] : 0;
            struct drm_mode_get_encoder e = { .encoder_id = enc_id };
            if (!enc_id || xioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e)) continue;
            int ci = -1;
            for (unsigned k = 0; k < res.count_crtcs; k++) if (crtcs[k] == e.crtc_id) ci = (int)k;
            for (unsigned k = 0; ci < 0 && k < res.count_crtcs; k++) if (e.possible_crtcs & (1u << k)) ci = (int)k;
            if (ci < 0) continue;
            int edid = !!connector_edid_blob(fd, conns[i]);
            int score = (c.connection == 1 ? 4 : 0) + (edid ? 2 : 0);
            fprintf(stderr, "[LIO]   usable, EDID %s, score %d\n", edid ? "yes" : "no", score);
            if (score <= best_score) continue;
            best_score = score;
            if (best_fd >= 0 && best_fd != fd) close(best_fd);
            best_fd = fd; keep = 1;
            conn_id = conns[i]; crtc_id = crtcs[ci]; crtc_index = (unsigned)ci; conn_edid = edid;
            conn_nmodes = c.count_modes < LIO_MAX_MODES ? c.count_modes : LIO_MAX_MODES;
            memcpy(conn_modes, modes, conn_nmodes * sizeof modes[0]);
        }
        if (!keep && fd != best_fd) close(fd);
    }
    if (best_fd < 0) return 0;
    drm = best_fd;
    mode = conn_modes[pick_mode(conn_modes, conn_nmodes)];
    screen_w = mode.hdisplay; screen_h = mode.vdisplay;
    fprintf(stderr, "[LIO] screen: %ux%u@%u on connector %u (crtc %u)\n", screen_w, screen_h, mode.vrefresh, conn_id, crtc_id);
    return 1;
}

/* an overlay plane on our CRTC that takes XRGB8888: the display hardware scales it */
static uint32_t find_plane(void)
{
    struct drm_mode_get_plane_res pr = {0};
    if (xioctl(drm, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) || !pr.count_planes) return 0;
    uint32_t ids[pr.count_planes];
    pr.plane_id_ptr = (uintptr_t)ids;
    if (xioctl(drm, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr)) return 0;
    for (unsigned i = 0; i < pr.count_planes; i++) {
        struct drm_mode_get_plane p = { .plane_id = ids[i] };
        if (xioctl(drm, DRM_IOCTL_MODE_GETPLANE, &p) || !(p.possible_crtcs & (1u << crtc_index)) || !p.count_format_types) continue;
        uint32_t fmts[p.count_format_types];
        p.format_type_ptr = (uintptr_t)fmts;
        if (xioctl(drm, DRM_IOCTL_MODE_GETPLANE, &p)) continue;
        for (unsigned k = 0; k < p.count_format_types; k++) if (fmts[k] == DRM_FORMAT_XRGB8888) return ids[i];
    }
    return 0;
}

static int set_crtc(void)
{
    struct drm_mode_crtc cr = { .crtc_id = crtc_id, .fb_id = primary[primary_front].fb, .count_connectors = 1,
                                .set_connectors_ptr = (uintptr_t)&conn_id, .mode = mode, .mode_valid = 1 };
    return xioctl(drm, DRM_IOCTL_MODE_SETCRTC, &cr) == 0;
}

/* the chosen mode, else (a monitor that refuses it, too little CMA memory) the next smaller ones */
static int set_screen_mode(void)
{
    struct drm_mode_modeinfo tried[LIO_MAX_MODES];
    unsigned ntried = 0;
    for (;;) {
        screen_w = mode.hdisplay; screen_h = mode.vdisplay;
        if (buf_create(&primary[0], screen_w, screen_h) && buf_create(&primary[1], screen_w, screen_h) && set_crtc()) {
            fprintf(stderr, "[LIO] mode %ux%u@%u set\n", screen_w, screen_h, mode.vrefresh);
            return 1;
        }
        fprintf(stderr, "[LIO] mode %ux%u@%u failed: %s\n", screen_w, screen_h, mode.vrefresh, strerror(errno));
        buf_free(&primary[0]); buf_free(&primary[1]);
        if (ntried < LIO_MAX_MODES) tried[ntried++] = mode;
        int next = -1;
        for (unsigned k = 0; k < conn_nmodes; k++) {
            const struct drm_mode_modeinfo *m = &conn_modes[k];
            if ((unsigned)m->hdisplay * m->vdisplay > (unsigned)mode.hdisplay * mode.vdisplay) continue;
            int seen = 0;
            for (unsigned t = 0; t < ntried; t++) if (!memcmp(&tried[t], m, sizeof *m)) seen = 1;
            if (seen || (m->flags & DRM_MODE_FLAG_INTERLACE)) continue;
            if (next < 0 || mode_better(m, &conn_modes[next])) next = (int)k;
        }
        if (next < 0) return 0;
        mode = conn_modes[next];
    }
}

static void place_frame(void)
{
    double sx = (double)screen_w / frame_w, sy = (double)screen_h / frame_h, s = sx < sy ? sx : sy;
    if (getenv("QRX_SCALE_INTEGER") && s >= 1.0) s = (double)(unsigned)s;
    dst_w = (unsigned)(frame_w * s + 0.5); dst_h = (unsigned)(frame_h * s + 0.5);
    if (dst_w > screen_w) dst_w = screen_w;
    if (dst_h > screen_h) dst_h = screen_h;
    dst_x = (screen_w - dst_w) / 2; dst_y = (screen_h - dst_h) / 2;
}

static int set_plane(const Buf *b)
{
    struct drm_mode_set_plane sp = { .plane_id = plane_id, .crtc_id = crtc_id, .fb_id = b->fb,
        .crtc_x = (int32_t)dst_x, .crtc_y = (int32_t)dst_y, .crtc_w = dst_w, .crtc_h = dst_h,
        .src_w = frame_w << 16, .src_h = frame_h << 16 };
    return xioctl(drm, DRM_IOCTL_MODE_SETPLANE, &sp) == 0;
}

/* nearest-neighbour scaling of frame rows y0..y1-1 into a screen buffer (no scaling plane) */
static void scale_rows(Buf *b, unsigned y0, unsigned y1)
{
    if (!dst_w || !dst_h) return;
    unsigned dy0 = (unsigned)((uint64_t)y0 * dst_h / frame_h), dy1 = (unsigned)(((uint64_t)y1 * dst_h + frame_h - 1) / frame_h);
    if (dy1 > dst_h) dy1 = dst_h;
    static unsigned *xmap, xmap_w, xmap_src;
    if (xmap_w != dst_w || xmap_src != frame_w) {
        free(xmap);
        xmap = malloc(dst_w * sizeof *xmap);
        if (!xmap) { xmap_w = 0; return; }
        for (unsigned x = 0; x < dst_w; x++) xmap[x] = (unsigned)((uint64_t)x * frame_w / dst_w);
        xmap_w = dst_w; xmap_src = frame_w;
    }
    for (unsigned dy = dy0; dy < dy1; dy++) {
        const uint32_t *src = frame_mem + (size_t)((uint64_t)dy * frame_h / dst_h) * frame_w;
        uint32_t *o = (uint32_t *)(void *)(b->map + (size_t)(dst_y + dy) * b->pitch) + dst_x;
        for (unsigned x = 0; x < dst_w; x++) o[x] = src[xmap[x]];
    }
}

void qrx_lio_screen(unsigned *w, unsigned *h) { *w = screen_w; *h = screen_h; }

uint32_t *qrx_lio_frame_begin(unsigned w, unsigned h, unsigned *pitch)
{
    if (!w || !h || w > 8192 || h > 8192) return NULL;
    if (w != frame_w || h != frame_h || !frame_mem) {
        free(frame_mem);
        frame_mem = calloc((size_t)w * h, 4);
        if (!frame_mem) return NULL;
        frame_w = w; frame_h = h;
        place_frame();
        prev_y0 = 0; prev_y1 = h;
        if (drm >= 0) {
            buf_free(&frame_buf[0]); buf_free(&frame_buf[1]);
            use_plane = plane_id && buf_create(&frame_buf[0], w, h) && buf_create(&frame_buf[1], w, h) &&
                        !released && set_plane(&frame_buf[frame_front]);
            if (!use_plane) { buf_free(&frame_buf[0]); buf_free(&frame_buf[1]); }
            for (int i = 0; i < 2; i++) if (primary[i].map) memset(primary[i].map, 0, primary[i].size);
            fprintf(stderr, "[LIO] frame %ux%u -> %ux%u at %u,%u, %s\n", w, h, dst_w, dst_h, dst_x, dst_y,
                    use_plane ? "scaled by the display hardware" : "scaled by the CPU");
        }
    }
    *pitch = frame_w * 4;
    return frame_mem;
}

void qrx_lio_frame_end(unsigned y0, unsigned y1)
{
    if (!frame_mem || y0 >= y1 || y1 > frame_h) return;
    if (drm < 0 || released) {
        prev_y0 = 0; prev_y1 = frame_h;
        if (testing) usleep(16667);          /* no vertical blank to wait for: 60 frames a second */
        return;
    }
    /* the back buffer missed the rows of the last frame as well */
    unsigned a = y0 < prev_y0 ? y0 : prev_y0, b = y1 > prev_y1 ? y1 : prev_y1;
    prev_y0 = y0; prev_y1 = y1;
    if (use_plane) {
        Buf *back = &frame_buf[frame_front ^ 1];
        for (unsigned y = a; y < b; y++) memcpy(back->map + (size_t)y * back->pitch, frame_mem + (size_t)y * frame_w, frame_w * 4);
        if (set_plane(back)) frame_front ^= 1;           /* waits for the vertical blank */
    } else {
        Buf *back = &primary[primary_front ^ 1];
        scale_rows(back, a, b);
        struct drm_mode_crtc_page_flip pf = { .crtc_id = crtc_id, .fb_id = back->fb, .flags = DRM_MODE_PAGE_FLIP_EVENT };
        if (xioctl(drm, DRM_IOCTL_MODE_PAGE_FLIP, &pf) == 0) {
            char ev[256];
            struct pollfd p = { drm, POLLIN, 0 };
            if (poll(&p, 1, 100) > 0) (void)!read(drm, ev, sizeof ev);    /* the flip happened */
            primary_front ^= 1;
        }
    }
}

int qrx_lio_capture(const char *path)
{
    if (!frame_mem) return 0;
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%u %u\n255\n", screen_w, screen_h);
    uint8_t *row = malloc((size_t)screen_w * 3);
    for (unsigned y = 0; row && y < screen_h; y++) {
        for (unsigned x = 0; x < screen_w; x++) {
            uint32_t v = 0;
            if (x >= dst_x && x < dst_x + dst_w && y >= dst_y && y < dst_y + dst_h)
                v = frame_mem[(size_t)((uint64_t)(y - dst_y) * frame_h / dst_h) * frame_w + (uint64_t)(x - dst_x) * frame_w / dst_w];
            if (pointer_shape >= 0 && cursor_buf.map && frame_w) {      /* the pointer on top */
                int cx = (int)x - ((int)dst_x + (int)((int64_t)ptr_x * dst_w / frame_w) - hot_x);
                int cy = (int)y - ((int)dst_y + (int)((int64_t)ptr_y * dst_h / frame_h) - hot_y);
                if (cx >= 0 && cy >= 0 && cx < 64 && cy < 64) {
                    uint32_t c = ((uint32_t *)(void *)cursor_buf.map)[cy * 64 + cx], a = c >> 24;
                    uint32_t r = (c >> 16 & 255) + (v >> 16 & 255) * (255 - a) / 255;
                    uint32_t g = (c >> 8 & 255) + (v >> 8 & 255) * (255 - a) / 255;
                    uint32_t bl = (c & 255) + (v & 255) * (255 - a) / 255;
                    v = r << 16 | g << 8 | bl;
                }
            }
            row[x * 3] = (uint8_t)(v >> 16); row[x * 3 + 1] = (uint8_t)(v >> 8); row[x * 3 + 2] = (uint8_t)v;
        }
        fwrite(row, 1, (size_t)screen_w * 3, f);
    }
    free(row);
    fclose(f);
    return 1;
}

/* ------------------------------------------------------------------ pointer (hardware cursor) */
/* The pointers of QRX OS One's desktop (QRXDesktopPrefs), as the Mac drew them
 * (macos/qrx_aros_window.m): 0 the classic arrow, 1 "QRX neon", 2 "Amiga style", 3 crosshair,
 * 4 "Large white". Drawn with 4x4 samples a pixel; premultiplied ARGB for the cursor plane. */
static int in_poly(const float *xy, int n, float x, float y)
{
    int in = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = xy[2 * i], yi = xy[2 * i + 1], xj = xy[2 * j], yj = xy[2 * j + 1];
        if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
    }
    return in;
}
static float seg_dist(float px, float py, float ax, float ay, float bx, float by)
{
    float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy, t = l > 0 ? ((px - ax) * dx + (py - ay) * dy) / l : 0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    float qx = ax + t * dx - px, qy = ay + t * dy - py;
    return sqrtf(qx * qx + qy * qy);
}
static void cursor_image(int shape)
{
    uint32_t *px = (uint32_t *)(void *)cursor_buf.map;
    unsigned stride = cursor_buf.pitch / 4;
    memset(px, 0, cursor_buf.size);
    float k = shape == 4 ? 1.5f : 1.0f;            /* 36 instead of 24 points */
    static const float arrow[] = { 2,2, 2,19, 7,15, 11,22, 14,20.5f, 10.5f,14, 16,13.5f };
    float poly[14];
    for (int i = 0; i < 14; i++) poly[i] = arrow[i] * k;
    uint32_t fill, line;
    float lw = 1.4f * k;
    if (shape == 1) { fill = 0x0D1426; line = 0x38E6C7; }          /* QRX neon */
    else if (shape == 2) { fill = 0xF24026; line = 0x000000; }     /* Amiga style */
    else { fill = 0xFFFFFF; line = 0x000000; }                      /* classic, large white */
    hot_x = hot_y = shape == 3 ? 12 : (int)(2 * k);
    for (int y = 0; y < 40; y++)
        for (int x = 0; x < 40; x++) {
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    float fx = x + (sx + 0.5f) / 4, fy = y + (sy + 0.5f) / 4;
                    uint32_t c;
                    int hit = 0;
                    if (shape == 3) {              /* crosshair: four arms and a ring, teal, 2 wide */
                        float d = fabsf(sqrtf((fx - 12) * (fx - 12) + (fy - 12) * (fy - 12)) - 4);
                        hit = d <= 1 || seg_dist(fx, fy, 12, 1, 12, 9) <= 1 || seg_dist(fx, fy, 12, 15, 12, 23) <= 1 ||
                              seg_dist(fx, fy, 1, 12, 9, 12) <= 1 || seg_dist(fx, fy, 15, 12, 23, 12) <= 1;
                        c = 0x38E6C7;
                    } else {
                        float d = 1e9f;
                        for (int i = 0, j = 6; i < 7; j = i++) {
                            float e = seg_dist(fx, fy, poly[2 * j], poly[2 * j + 1], poly[2 * i], poly[2 * i + 1]);
                            if (e < d) d = e;
                        }
                        if (d <= lw / 2) { hit = 1; c = line; }
                        else if (in_poly(poly, 7, fx, fy)) { hit = 1; c = fill; }
                    }
                    if (!hit) continue;
                    r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255; n++;
                }
            if (!n) continue;
            /* premultiplied: the sum over 16 samples is colour x coverage */
            px[y * stride + x] = (n * 255 / 16) << 24 | (r / 16) << 16 | (g / 16) << 8 | (b / 16);
        }
}
static void cursor_apply(int set_image)
{
    if (drm < 0 || !have_cursor || released || !frame_w) return;
    if (set_image && pointer_shape >= 0) cursor_image(pointer_shape);
    int sx = (int)dst_x + (int)((int64_t)ptr_x * dst_w / frame_w) - hot_x;
    int sy = (int)dst_y + (int)((int64_t)ptr_y * dst_h / frame_h) - hot_y;
    struct drm_mode_cursor2 c = { .crtc_id = crtc_id, .x = sx, .y = sy, .hot_x = hot_x, .hot_y = hot_y };
    if (set_image) {
        c.flags = DRM_MODE_CURSOR_BO | DRM_MODE_CURSOR_MOVE;
        if (pointer_shape >= 0) { c.handle = cursor_buf.handle; c.width = 64; c.height = 64; }
    } else c.flags = DRM_MODE_CURSOR_MOVE;
    xioctl(drm, DRM_IOCTL_MODE_CURSOR2, &c);
}
/* The display thread owns KMS. Keep both old buffers until the user accepts
 * the preview, so even a low-memory rollback requires no new scanout buffers. */
#ifndef DISPLAY_DIR
#define DISPLAY_DIR "/run/qrx-display/"
#endif
static Buf saved_primary[2];
static struct drm_mode_modeinfo saved_mode;
static int saved_front, display_control, display_changed;

int qrx_lio_screen_changed(void)
{
    int changed = display_changed;
    display_changed = 0;
    return changed;
}
static int64_t preview_until, next_check;

static int64_t display_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Re-probe the active connector. KMS validates EDID timings against the
 * HDMI hardware. Keep fractional rates distinct, e.g. 59.94 versus 60 Hz. */
static void display_scan(void)
{
    struct drm_mode_get_connector c = { .connector_id = conn_id };
    conn_nmodes = 0;
    conn_edid = 0;
    if (xioctl(drm, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes || c.count_modes > 4096) return;
    unsigned capacity = c.count_modes;
    struct drm_mode_modeinfo *list = calloc(capacity, sizeof *list);
    if (!list) return;
    c.modes_ptr = (uintptr_t)list;
    c.count_props = c.count_encoders = 0;
    if (!xioctl(drm, DRM_IOCTL_MODE_GETCONNECTOR, &c) && c.count_modes <= capacity && c.connection != 2) {
        conn_edid = !!connector_edid_blob(drm, conn_id);
        conn_nmodes = c.count_modes < LIO_MAX_MODES ? c.count_modes : LIO_MAX_MODES;
        memcpy(conn_modes, list, conn_nmodes * sizeof *list);
    }
    free(list);
}

static void display_key(const struct drm_mode_modeinfo *m, char key[32])
{
    uint64_t ticks = (uint64_t)m->htotal * m->vtotal;
    if (m->flags & DRM_MODE_FLAG_DBLSCAN) ticks *= 2;
    if (m->vscan > 1) ticks *= m->vscan;
    unsigned hz = ticks && m->clock ? (unsigned)(((uint64_t)m->clock * 100000 + ticks/2) / ticks) : m->vrefresh * 100;
    snprintf(key, 32, "%ux%u@%u.%02u", m->hdisplay, m->vdisplay, hz/100, hz%100);
}

static int display_allowed(const struct drm_mode_modeinfo *m)
{
    return m->hdisplay && m->vdisplay && !(m->flags & (DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_3D_MASK)) &&
           !(conn_edid && (m->type & DRM_MODE_TYPE_USERDEF) && !(m->type & DRM_MODE_TYPE_DRIVER));
}

static int display_index(const char *requested)
{
    char key[32];
    for (unsigned i = 0; i < conn_nmodes; ++i) {
        if (!display_allowed(&conn_modes[i])) continue;
        display_key(&conn_modes[i], key);
        if (!strcmp(key, requested)) return (int)i;
    }
    return -1;
}

#ifndef PROFILE_DIR
#define PROFILE_DIR "/data/display-profiles"
#endif
static uint64_t preview_monitor;
static int preview_auto;

/* A connector number or a transient KMS blob ID cannot identify a monitor.
 * Check the EDID header and checksums before using the bytes as a profile key. */
static uint64_t monitor_id(void)
{
    if (!conn_edid) return 0;
    struct drm_mode_get_blob b = { .blob_id = connector_edid_blob(drm, conn_id) };
    if (!b.blob_id || xioctl(drm, DRM_IOCTL_MODE_GETPROPBLOB, &b) ||
        b.length < 128 || b.length > 32768 || b.length % 128) return 0;
    uint32_t length = b.length;
    unsigned char *data = malloc(length);
    if (!data) return 0;
    b.data = (uintptr_t)data;
    uint64_t hash = UINT64_C(14695981039346656037);
    if (xioctl(drm, DRM_IOCTL_MODE_GETPROPBLOB, &b) || b.length != length ||
        memcmp(data, "\x00\xff\xff\xff\xff\xff\xff\x00", 8) ||
        length != (1u + data[126]) * 128u) hash = 0;
    unsigned sum = 0;
    for (unsigned i = 0; hash && i < length; ++i) {
        hash = (hash ^ data[i]) * UINT64_C(1099511628211);
        sum += data[i];
        if (i % 128 == 127 && (sum & 255)) hash = 0;
    }
    free(data);
    return hash;
}

static int preferred_index(void)
{
    for (unsigned i = 0; i < conn_nmodes; ++i)
        if (display_allowed(&conn_modes[i]) && (conn_modes[i].type & DRM_MODE_TYPE_PREFERRED)) return (int)i;
    return -1;
}

static void profile_path(char path[128], uint64_t id)
{
    snprintf(path, 128, PROFILE_DIR "/%016llx", (unsigned long long)id);
}

static int read_profile(uint64_t id, char key[32])
{
    if (!id) return -1;
    char path[128];
    profile_path(path, id);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int ok = fscanf(f, "%31s", key) == 1;
    fclose(f);
    if (!ok) return -1;
    return !strcmp(key, "auto") ? preferred_index() : display_index(key);
}

static int save_profile(uint64_t id, int automatic)
{
    char path[128], key[32], tmp[] = PROFILE_DIR "/.new-XXXXXX";
    display_key(&mode, key);
    if (!id || id != monitor_id() || display_index(key) < 0) return 0;
    if (automatic) strcpy(key, "auto");
    if (mkdir(PROFILE_DIR, 0700) && errno != EEXIST) return 0;
    profile_path(path, id);
    int fd = mkstemp(tmp);
    if (fd < 0) return 0;
    int ok = dprintf(fd, "%s\n", key) == (int)strlen(key) + 1 && !fsync(fd);
    if (close(fd) || !ok || rename(tmp, path)) { unlink(tmp); return 0; }
    fd = open(PROFILE_DIR, O_DIRECTORY | O_RDONLY);
    if (fd < 0) return 0;
    ok = !fsync(fd);
    close(fd);
    return ok;
}

static void restore_profile(void)
{
    char key[32];
    if (!getenv("QRX_DISPLAY_CTL") || getenv("QRX_NO_PLANE") || getenv("QRX_IGNORE_PROFILE")) return;
    int i = read_profile(monitor_id(), key);
    if (i >= 0) mode = conn_modes[i];
}

static void display_status(const char *state)
{
    FILE *f = fopen(DISPLAY_DIR "status.new", "w");
    if (!f) return;
    char key[32];
    display_key(&mode, key);
    uint64_t id = monitor_id();
    char profile[32] = {0};
    int saved = read_profile(id, profile);
    fprintf(f, "%s %s %s %s%s\n", key, state, id ? "EDID" : "fallback",
            saved >= 0 ? profile : "none", id && preferred_index() >= 0 ? " native" : "");
    for (unsigned i = 0; i < conn_nmodes; ++i) {
        display_key(&conn_modes[i], key);
        if (display_index(key) == (int)i)
            fprintf(f, "%s%s\n", key, conn_modes[i].type & DRM_MODE_TYPE_PREFERRED ? " preferred" : "");
    }
    if (!fclose(f)) rename(DISPLAY_DIR "status.new", DISPLAY_DIR "status");
}

static void free_pair(Buf *pair)
{
    buf_free(pair);
    buf_free(pair + 1);
}

static int activate_display(struct drm_mode_modeinfo target, Buf *pair, int front)
{
    struct drm_mode_crtc cr = { .crtc_id = crtc_id, .fb_id = pair[front].fb, .count_connectors = 1,
        .set_connectors_ptr = (uintptr_t)&conn_id, .mode = target, .mode_valid = 1 };
    if (use_plane) {
        struct drm_mode_set_plane off = { .plane_id = plane_id };
        if (xioctl(drm, DRM_IOCTL_MODE_SETPLANE, &off)) return 0;
    }
    if (xioctl(drm, DRM_IOCTL_MODE_SETCRTC, &cr)) {
        if (use_plane) set_plane(&frame_buf[frame_front]);
        return 0;
    }
    memcpy(primary, pair, sizeof primary);
    primary_front = front;
    mode = target;
    screen_w = mode.hdisplay; screen_h = mode.vdisplay;
    if (frame_mem) {
        place_frame();
        for (int i = 0; i < 2; ++i) memset(primary[i].map, 0, primary[i].size);
        if (use_plane && !set_plane(&frame_buf[frame_front])) use_plane = 0;
        if (!use_plane) for (int i = 0; i < 2; ++i) scale_rows(&primary[i], 0, frame_h);
        prev_y0 = 0; prev_y1 = frame_h;
        cursor_apply(1);
    }
    return 1;
}

static void display_poll(void)
{
    if (!display_control || released) return;
    int64_t now = display_ms();
    if (now < next_check) return;
    next_check = now + 100;
    char cmd[32] = {0};
    FILE *f = fopen(DISPLAY_DIR "request", "r");
    if (f) {
        unlink(DISPLAY_DIR "request");
        if (fscanf(f, "%31s", cmd) != 1) cmd[0] = 0;
        fclose(f);
    }
    if (preview_until) {
        if (now >= preview_until || !strcmp(cmd, "revert")) {
            Buf discard[2] = { primary[0], primary[1] };
            if (!activate_display(saved_mode, saved_primary, saved_front)) {
                preview_until = now;
                next_check = now + 1000;
                display_status("retrying");
                return;
            }
            memset(saved_primary, 0, sizeof saved_primary);
            free_pair(discard);
        } else if (!strcmp(cmd, "keep") || !strcmp(cmd, "save")) {
            int ok = 1;
            if (!strcmp(cmd, "save")) {
                display_scan();
                ok = save_profile(preview_monitor, preview_auto);
            }
            free_pair(saved_primary);
            display_changed = 1;
            if (!ok) { preview_until = 0; display_status("unsaved"); return; }
        }
        else return;
        preview_until = 0;
        display_status("active");
        return;
    }
    if (!cmd[0]) return;
    if (!strcmp(cmd, "keep") || !strcmp(cmd, "revert")) return;
    display_scan();
    if (!strcmp(cmd, "scan")) { display_status("active"); return; }
    uint64_t id = monitor_id();
    if (!strcmp(cmd, "save-current")) {
        display_status(save_profile(id, 0) ? "active" : "unsaved");
        return;
    }
    if (!strcmp(cmd, "save")) return; /* expired preview */
    int automatic = !strcmp(cmd, "auto");
    int i = automatic && id ? preferred_index() : display_index(cmd);
    if (i < 0) { display_status("failed"); return; }
    preview_monitor = id;
    preview_auto = automatic;
    if (!memcmp(&mode, &conn_modes[i], sizeof mode)) {
        display_status(automatic && !save_profile(id, 1) ? "unsaved" : "active");
        return;
    }
    Buf fresh[2] = {0};
    saved_mode = mode; saved_front = primary_front;
    memcpy(saved_primary, primary, sizeof primary);
    unsigned w = conn_modes[i].hdisplay, h = conn_modes[i].vdisplay;
    if (!buf_create(fresh, w, h) || !buf_create(fresh + 1, w, h) ||
        !activate_display(conn_modes[i], fresh, 0)) {
        memset(saved_primary, 0, sizeof saved_primary);
        free_pair(fresh);
        display_status("failed");
        return;
    }
    preview_until = display_ms() + 15000;
    display_status("preview");
}

void qrx_lio_pointer(int shape, int x, int y)
{
    int moved = x != ptr_x || y != ptr_y;
    ptr_x = x; ptr_y = y;
    if (shape != pointer_shape) {
        pointer_shape = shape;
        if (testing && shape >= 0) cursor_image(shape);       /* for the screen capture */
        cursor_apply(1);
    }
    else if (moved && shape >= 0) cursor_apply(0);
}
void qrx_lio_pointer_pos(int *x, int *y) { *x = ptr_x; *y = ptr_y; }

/* ------------------------------------------------------------------ console terminal */
static int tty = -1, our_vt;
static void input_grab(int on);
static void release_screen(void)
{
    if (released) return;
    released = 1;
    input_grab(0);
    if (tty >= 0) { ioctl(tty, KDSETMODE, KD_TEXT); }
    if (drm >= 0) ioctl(drm, DRM_IOCTL_DROP_MASTER, 0);
}
static void take_screen(void)
{
    if (!released) return;
    if (drm >= 0 && ioctl(drm, DRM_IOCTL_SET_MASTER, 0)) return;   /* not ours yet */
    released = 0;
    if (tty >= 0) ioctl(tty, KDSETMODE, KD_GRAPHICS);
    input_grab(1);
    if (drm >= 0) {
        set_crtc();
        if (use_plane) set_plane(&frame_buf[frame_front]);
        prev_y0 = 0; prev_y1 = frame_h;
        cursor_apply(1);
    }
}
static void switch_vt(int n)
{
    if (tty < 0 || n == our_vt) return;
    release_screen();
    ioctl(tty, VT_ACTIVATE, n);
}
static void watch_vt(void)
{
    if (tty < 0) return;
    struct vt_stat st;
    if (ioctl(tty, VT_GETSTATE, &st)) return;
    if (st.v_active == our_vt) take_screen();
    else release_screen();
}

/* ------------------------------------------------------------------ input */
#define MAX_DEV 32
typedef struct { int fd, abs, remote; struct input_absinfo ax, ay; char name[64]; } Dev;
static Dev devs[MAX_DEV];
static int ndev, inotify_fd = -1, grabbed;
static int rel_dx, rel_dy, abs_x = -1, abs_y = -1, moved;
static double mouse_speed = 1.0, rel_fx, rel_fy;
static unsigned mods;                              /* 1 shift, 2 ctrl, 4 alt */
#define QLEN 128
static qrx_lio_event queue[QLEN];
static unsigned qhead, qtail;
static void push(qrx_lio_event e) { unsigned n = (qtail + 1) % QLEN; if (n != qhead) { queue[qtail] = e; qtail = n; } }

static int test_bit(const unsigned long *bits, unsigned n) { return (bits[n / (8 * sizeof(long))] >> (n % (8 * sizeof(long)))) & 1; }
static void add_device(const char *name)
{
    char path[300];
    if (strncmp(name, "event", 5) || ndev >= MAX_DEV) return;
    snprintf(path, sizeof path, "%s/%s", input_dir, name);
    for (int i = 0; i < ndev; i++) if (!strcmp(devs[i].name, name)) return;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return;
    Dev d = { .fd = fd };
    snprintf(d.name, sizeof d.name, "%s", name);
    unsigned long ev[1] = {0}, abs[(ABS_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = {0};
    if (ioctl(fd, EVIOCGBIT(0, sizeof ev), ev) >= 0) {
        if (!test_bit(ev, EV_KEY) && !test_bit(ev, EV_REL) && !test_bit(ev, EV_ABS)) { close(fd); return; }
        if (test_bit(ev, EV_ABS) && ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) >= 0 && test_bit(abs, ABS_X) && test_bit(abs, ABS_Y) &&
            !ioctl(fd, EVIOCGABS(ABS_X), &d.ax) && !ioctl(fd, EVIOCGABS(ABS_Y), &d.ay) &&
            d.ax.maximum > d.ax.minimum && d.ay.maximum > d.ay.minimum) d.abs = 1;
        if (grabbed) ioctl(fd, EVIOCGRAB, 1);
    }
    devs[ndev++] = d;
}
/* QRX_REMOTE_INPUT=FIFO: input from another computer (qrx-remote over SSH, see
 * tools/armithlon/pi/remote): struct input_event records like evdev's, keys and buttons as
 * usual, EV_ABS ABS_X/ABS_Y in pixels of the whole screen as a screen capture shows it (the
 * frame's position and scale are taken off here). Opened read-write, so it never ends. */
static void add_remote(void)
{
    const char *path = getenv("QRX_REMOTE_INPUT");
    if (!path || !*path || ndev >= MAX_DEV) return;
    for (int i = 0; i < ndev; i++) if (devs[i].remote) return;
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) { fprintf(stderr, "[LIO] remote input %s: %s\n", path, strerror(errno)); return; }
    Dev d = { .fd = fd, .abs = 1, .remote = 1 };
    snprintf(d.name, sizeof d.name, "remote");
    devs[ndev++] = d;
    fprintf(stderr, "[LIO] remote input on %s\n", path);
}
static void scan_devices(void)
{
    add_remote();
    DIR *dir = opendir(input_dir);
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir))) add_device(e->d_name);
    closedir(dir);
}
static void input_grab(int on)
{
    grabbed = on && !testing;
    for (int i = 0; i < ndev; i++) if (!devs[i].remote) ioctl(devs[i].fd, EVIOCGRAB, grabbed ? 1 : 0);
}
static void drop_device(int i)
{
    close(devs[i].fd);
    devs[i] = devs[--ndev];
}
static void flush_motion(void)
{
    if (!moved || !frame_w) return;
    moved = 0;
    if (abs_x >= 0) { ptr_x = abs_x; ptr_y = abs_y; abs_x = abs_y = -1; }
    else {
        rel_fx += rel_dx * mouse_speed; rel_fy += rel_dy * mouse_speed;
        int ix = (int)rel_fx, iy = (int)rel_fy;
        rel_fx -= ix; rel_fy -= iy;
        ptr_x += ix; ptr_y += iy;
    }
    rel_dx = rel_dy = 0;
    if (ptr_x < 0) ptr_x = 0;
    if (ptr_y < 0) ptr_y = 0;
    if (ptr_x >= (int)frame_w) ptr_x = (int)frame_w - 1;
    if (ptr_y >= (int)frame_h) ptr_y = (int)frame_h - 1;
    push((qrx_lio_event){ .type = QRX_LIO_MOVE, .x = ptr_x, .y = ptr_y });
}
static void handle(const Dev *d, const struct input_event *ev)
{
    if (ev->type == EV_SYN && ev->code == SYN_REPORT) { flush_motion(); return; }
    if (ev->type == EV_REL) {
        if (ev->code == REL_X) { rel_dx += ev->value; moved = 1; }
        else if (ev->code == REL_Y) { rel_dy += ev->value; moved = 1; }
        else if (ev->code == REL_WHEEL && ev->value)   /* REL_WHEEL is positive away from the user */
            push((qrx_lio_event){ .type = QRX_LIO_WHEEL, .value = -ev->value });
        return;
    }
    if (ev->type == EV_ABS && d->remote && frame_w) {           /* screen pixels to frame pixels */
        unsigned w = dst_w ? dst_w : screen_w, h = dst_h ? dst_h : screen_h;
        int64_t v = ev->value;
        if (ev->code == ABS_X) {
            v = (v - (int64_t)dst_x) * frame_w / (w ? w : 1);
            abs_x = v < 0 ? 0 : v >= frame_w ? (int)frame_w - 1 : (int)v; if (abs_y < 0) abs_y = ptr_y; moved = 1;
        } else if (ev->code == ABS_Y) {
            v = (v - (int64_t)dst_y) * frame_h / (h ? h : 1);
            abs_y = v < 0 ? 0 : v >= frame_h ? (int)frame_h - 1 : (int)v; if (abs_x < 0) abs_x = ptr_x; moved = 1;
        }
        return;
    }
    if (ev->type == EV_ABS && d->abs && frame_w) {
        if (ev->code == ABS_X) { abs_x = (int)((int64_t)(ev->value - d->ax.minimum) * (frame_w - 1) / (d->ax.maximum - d->ax.minimum)); if (abs_y < 0) abs_y = ptr_y; moved = 1; }
        else if (ev->code == ABS_Y) { abs_y = (int)((int64_t)(ev->value - d->ay.minimum) * (frame_h - 1) / (d->ay.maximum - d->ay.minimum)); if (abs_x < 0) abs_x = ptr_x; moved = 1; }
        return;
    }
    if (ev->type != EV_KEY || ev->value == 2) return;          /* the guest repeats keys itself */
    unsigned c = ev->code;
    int down = ev->value != 0;
    if (c == BTN_LEFT || c == BTN_TOUCH || c == BTN_RIGHT || c == BTN_MIDDLE) {
        flush_motion();
        push((qrx_lio_event){ .type = QRX_LIO_BUTTON, .code = c == BTN_RIGHT ? 1u : c == BTN_MIDDLE ? 2u : 0u, .value = down });
        return;
    }
    if (c >= 256) return;
    unsigned bit = c == KEY_LEFTSHIFT || c == KEY_RIGHTSHIFT ? 1u : c == KEY_LEFTCTRL || c == KEY_RIGHTCTRL ? 2u :
                   c == KEY_LEFTALT || c == KEY_RIGHTALT ? 4u : 0u;
    if (bit) mods = down ? mods | bit : mods & ~bit;
    /* Ctrl+Alt+F1..F6: another terminal (the emergency shell on F2) */
    if (down && (mods & 6) == 6 && c >= KEY_F1 && c <= KEY_F6 && tty >= 0) { switch_vt((int)(c - KEY_F1) + 1); return; }
    push((qrx_lio_event){ .type = QRX_LIO_KEY, .code = c, .value = down, .shift = (mods & 1) != 0 });
}

int qrx_lio_poll(qrx_lio_event *e, int timeout_ms)
{
    display_poll();
    if (qhead == qtail) {
        watch_vt();
        struct pollfd p[MAX_DEV + 1];
        int n = 0;
        for (int i = 0; i < ndev; i++) p[n++] = (struct pollfd){ devs[i].fd, POLLIN, 0 };
        int ino = -1;
        if (inotify_fd >= 0) { ino = n; p[n++] = (struct pollfd){ inotify_fd, POLLIN, 0 }; }
        if (released && timeout_ms > 100) timeout_ms = 100;          /* look for our terminal again */
        int nd = ndev;
        if (poll(p, (nfds_t)n, timeout_ms) > 0) {
            for (int i = nd - 1; i >= 0; i--) {
                if (!(p[i].revents & (POLLIN | POLLERR | POLLHUP))) continue;
                struct input_event ev[64];
                ssize_t r = read(devs[i].fd, ev, sizeof ev);
                if (r < 0 && errno == EAGAIN) continue;
                if (r <= 0) {
                    /* a FIFO in tests: its writer is gone, keep it open for the next one */
                    if ((testing && r == 0) || devs[i].remote) continue;
                    drop_device(i);
                    continue;
                }
                for (size_t k = 0; k < (size_t)r / sizeof ev[0]; k++) handle(&devs[i], &ev[k]);
                if (testing) flush_motion();                 /* test files may omit SYN_REPORT */
            }
            if (ino >= 0 && (p[ino].revents & POLLIN)) {     /* a device plugged in */
                char buf[4096] __attribute__((aligned(8)));
                ssize_t len = read(inotify_fd, buf, sizeof buf);
                for (char *q = buf; len > 0 && q < buf + len;) {
                    struct inotify_event *ie = (struct inotify_event *)(void *)q;
                    if (ie->len) add_device(ie->name);
                    q += sizeof *ie + ie->len;
                }
            }
        }
    }
    if (qhead == qtail) return 0;
    *e = queue[qhead];
    qhead = (qhead + 1) % QLEN;
    return 1;
}

int qrx_lio_key_char(unsigned code, int shift)
{
    static const char lo[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    static const char hi[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    if (code == KEY_KPENTER) return '\n';
    if (code >= sizeof lo - 1) return 0;
    return (unsigned char)(shift ? hi[code] : lo[code]);
}

/* ------------------------------------------------------------------ open / close */
int qrx_lio_open(void)
{
    const char *t = getenv("QRX_LIO_TEST");
    const char *ms = getenv("QRX_MOUSE_SPEED");
    if (ms && atof(ms) > 0) mouse_speed = atof(ms);
    if (t) {
        testing = 1;
        input_dir = t;
        const char *sz = getenv("QRX_LIO_TEST_SIZE");
        if (sz) sscanf(sz, "%ux%u", &screen_w, &screen_h);
        cursor_buf.pitch = 64 * 4; cursor_buf.size = 64 * 64 * 4;
        cursor_buf.map = calloc(1, cursor_buf.size);
    } else {
        /* vc4 can finish probing and HDMI hotplug can settle after init starts: wait for a
         * screen up to QRX_SCREEN_WAIT seconds (default 15) */
        const char *ws = getenv("QRX_SCREEN_WAIT");
        int wait_ms = (ws && atoi(ws) >= 0 ? atoi(ws) : 15) * 1000;
        int found;
        while (!(found = find_output()) && wait_ms > 0) { usleep(500000); wait_ms -= 500; }
        if (!found) { fprintf(stderr, "[LIO] no screen on /dev/dri/card* (no connector connected or unknown with modes)\n"); return 0; }
        restore_profile();
        if (!set_screen_mode()) {
            fprintf(stderr, "[LIO] cannot set any screen mode: %s\n", strerror(errno));
            return 0;
        }
        plane_id = getenv("QRX_NO_PLANE") ? 0 : find_plane();
        have_cursor = buf_create(&cursor_buf, 64, 64);
        /* our virtual terminal into graphics mode: the text console stays off the screen */
        struct vt_stat st;
        tty = open("/dev/tty0", O_RDWR | O_CLOEXEC);
        if (tty >= 0 && !ioctl(tty, VT_GETSTATE, &st)) {
            char path[32];
            our_vt = st.v_active;
            snprintf(path, sizeof path, "/dev/tty%d", our_vt);
            close(tty);
            tty = open(path, O_RDWR | O_CLOEXEC);
        } else if (tty >= 0) { close(tty); tty = -1; }
        if (tty >= 0) ioctl(tty, KDSETMODE, KD_GRAPHICS);
    }
    inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_fd >= 0 && inotify_add_watch(inotify_fd, input_dir, IN_CREATE | IN_ATTRIB | IN_MOVED_TO) < 0) { close(inotify_fd); inotify_fd = -1; }
    scan_devices();
    input_grab(1);
    display_control = drm >= 0 && getenv("QRX_DISPLAY_CTL") != NULL;
    if (display_control) {
        unlink(DISPLAY_DIR "request");
        display_status("active");
    }
    fprintf(stderr, "[LIO] %d input device(s)%s\n", ndev, testing ? " (test)" : "");
    return 1;
}

void qrx_lio_close(void)
{
    if (display_control) {
        unlink(DISPLAY_DIR "status");
        free_pair(saved_primary);
        preview_until = next_check = display_control = display_changed = 0;
    }
    qrx_lio_audio_close();
    input_grab(0);
    for (int i = 0; i < ndev; i++) close(devs[i].fd);
    ndev = 0;
    if (inotify_fd >= 0) close(inotify_fd);
    inotify_fd = -1;
    if (testing) { free(cursor_buf.map); memset(&cursor_buf, 0, sizeof cursor_buf); }
    if (drm >= 0) {
        buf_free(&frame_buf[0]); buf_free(&frame_buf[1]); buf_free(&cursor_buf);
        buf_free(&primary[0]); buf_free(&primary[1]);
        close(drm);
        drm = -1;
    }
    if (tty >= 0) { ioctl(tty, KDSETMODE, KD_TEXT); close(tty); tty = -1; }
    free(frame_mem);
    frame_mem = NULL; frame_w = frame_h = 0;
}

/* ------------------------------------------------------------------ sound */
static pthread_t audio_thread;
static atomic_int audio_run;
static snd_pcm_t *pcm;
static qrx_lio_pull audio_pull;
static void *audio_ctx;
/* Volume, mute and the output, from the file QRX_AUDIO_CTL names (on the Pi /run/qrx-audio, written
 * by qrx-audio for the taskbar's mixer): lines volume=0..100, mute=0|1, device=ALSA-NAME. Read again
 * whenever it changes (checked twice a second); a new device reopens the sound card. */
static int audio_gain = 256;                       /* 256 = 100 % */
static char audio_dev[96];
static struct timespec audio_ctl_mtime;
static int audio_ctl_read(int first)
{
    const char *path = getenv("QRX_AUDIO_CTL");
    struct stat st;
    if (!path || stat(path, &st) != 0) return 0;
    if (!first && st.st_mtim.tv_sec == audio_ctl_mtime.tv_sec && st.st_mtim.tv_nsec == audio_ctl_mtime.tv_nsec) return 0;
    audio_ctl_mtime = st.st_mtim;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[160], dev[96] = "";
    int vol = 100, mute = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "volume=", 7)) vol = atoi(line + 7);
        else if (!strncmp(line, "mute=", 5)) mute = atoi(line + 5);
        else if (!strncmp(line, "device=", 7)) snprintf(dev, sizeof dev, "%s", line + 7);
    }
    fclose(f);
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    /* a curve that sounds even: the square of the setting */
    audio_gain = mute ? 0 : (vol * vol * 256 + 5000) / 10000;
    if (dev[0] && strcmp(dev, audio_dev)) { snprintf(audio_dev, sizeof audio_dev, "%s", dev); return 2; }
    return 1;
}
static snd_pcm_t *audio_pcm_open(const char *dev)
{
    snd_pcm_t *p = NULL;
    if (snd_pcm_open(&p, dev, SND_PCM_STREAM_PLAYBACK, 0) < 0) {
        fprintf(stderr, "[LIO] no sound device %s\n", dev);
        return NULL;
    }
    /* 40 ms of buffer: low latency, safe against the scheduler on a busy Pi */
    if (snd_pcm_set_params(p, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1, 40000) < 0) {
        fprintf(stderr, "[LIO] sound device %s does not take 48 kHz stereo 16-bit\n", dev);
        snd_pcm_close(p);
        return NULL;
    }
    fprintf(stderr, "[LIO] sound: %s\n", dev);
    return p;
}
static void *audio_main(void *arg)
{
    (void)arg;
    int16_t buf[480 * 2];                              /* 10 ms */
    unsigned n = 0;
    while (atomic_load(&audio_run)) {
        size_t got = audio_pull(audio_ctx, buf, 480);
        if (got < 480) memset(buf + got * 2, 0, (480 - got) * 4);
        if (++n % 50 == 0 && audio_ctl_read(0) == 2) {           /* another output chosen */
            snd_pcm_t *p = audio_pcm_open(audio_dev);
            if (p) { snd_pcm_drop(pcm); snd_pcm_close(pcm); pcm = p; }
        }
        int g = audio_gain;
        if (g != 256)
            for (int i = 0; i < 960; i++) buf[i] = (int16_t)((buf[i] * g) >> 8);
        snd_pcm_sframes_t w = snd_pcm_writei(pcm, buf, 480);       /* blocks: paced by the card */
        if (w < 0) snd_pcm_recover(pcm, (int)w, 1);
    }
    return NULL;
}
int qrx_lio_audio_open(qrx_lio_pull pull, void *ctx)
{
    const char *dev = getenv("QRX_ALSA_DEVICE");
    audio_ctl_read(1);
    if (audio_dev[0]) dev = audio_dev;
    pcm = audio_pcm_open(dev ? dev : "default");
    if (!pcm && dev) pcm = audio_pcm_open("default");
    if (!pcm) return 0;
    audio_pull = pull; audio_ctx = ctx;
    atomic_store(&audio_run, 1);
    if (pthread_create(&audio_thread, NULL, audio_main, NULL)) { atomic_store(&audio_run, 0); snd_pcm_close(pcm); pcm = NULL; return 0; }
    return 1;
}
void qrx_lio_audio_close(void)
{
    if (!pcm) return;
    atomic_store(&audio_run, 0);
    pthread_join(audio_thread, NULL);
    snd_pcm_drop(pcm);
    snd_pcm_close(pcm);
    pcm = NULL;
}
