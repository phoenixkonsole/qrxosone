/* QRXDarwin AppKit: controls, cells, images, tab and split views, scroll views, toolbars.
 * Included by qd_appkit.c (uses its helpers and the ak_t side table). Written from Apple's public AppKit
 * documentation and the documented keyed-archive names of nib files; drawing is a plain Aqua-like look.
 * See docs/QRXDARWIN.md. */

/* ---- helpers ---- */
static void self_retain(qd_t *q) { RET(retain(q, SELF)); }
static void rep_init_none(qd_t *q) { RET(SELF); }
static void nil_ret_eq(qd_t *q) { RET(SELF == ARG(0)); }
static uint32_t dec_obj(qd_t *q, uint32_t c, const char *k) { return send1(q, c, "decodeObjectForKey:", str(q, k)); }
static uint32_t dec_int(qd_t *q, uint32_t c, const char *k) { return send1(q, c, "decodeIntForKey:", str(q, k)); }
static int dec_bool(qd_t *q, uint32_t c, const char *k) { return send1(q, c, "decodeBoolForKey:", str(q, k)) & 0xFF; }
static int dec_has(qd_t *q, uint32_t c, const char *k) { return send1(q, c, "containsValueForKey:", str(q, k)) & 0xFF; }
/* doubles: the coder answers in f1, which the call does not hand back; the archive's number object does */
static double dec_dbl(qd_t *q, uint32_t c, const char *k)
{
    uint32_t o = dec_obj(q, c, k);
    if (o && qd_cf_type(q, o) == QD_TID_NUMBER) return qd_cf_number_value(q, o);
    return (double)(int32_t)dec_int(q, c, k);
}
static void set_obj(qd_t *q, uint32_t *slot, uint32_t v)
{
    uint32_t o = *slot;
    *slot = retain(q, v);
    release(q, o);
}
static uint32_t fdbl_bits_set(qd_t *q, int i, double v) { memcpy(&q->p.cpu.fpr[i], &v, 8); return 0; }
/* a message with one floating-point argument (f1), e.g. -setCurrentProgress: */
static void send_f(qd_t *q, uint32_t o, const char *s, double v)
{
    if (!o) return;
    uint64_t keep = q->p.cpu.fpr[1];
    fdbl_bits_set(q, 1, v);
    qd_objc_send(q, o, s, 0, NULL);
    q->p.cpu.fpr[1] = keep;
}
static void dirty(qd_t *q, uint32_t v)
{
    ak_t *a = akx(v);
    if (!a) return;
    a->needs_display = 1;
    mark_window_dirty(q, a->window);
}
static void fill_rgba(qd_t *q, double r, double g, double b, double al, double x, double y, double w, double h)
{
    uint32_t c = cur_ctx();
    if (!c || w <= 0 || h <= 0) return;
    qd_cg_gsave(q, c);
    qd_cg_set_fill(q, c, r, g, b, al);
    qd_cg_fill_rect(q, c, x, y, w, h);
    qd_cg_grestore(q, c);
}
static void frame_rgba(qd_t *q, double r, double g, double b, double x, double y, double w, double h)
{
    fill_rgba(q, r, g, b, 1, x, y, w, 1);
    fill_rgba(q, r, g, b, 1, x, y + h - 1, w, 1);
    fill_rgba(q, r, g, b, 1, x, y, 1, h);
    fill_rgba(q, r, g, b, 1, x + w - 1, y, 1, h);
}
static void fill_color(qd_t *q, uint32_t color, double x, double y, double w, double h)
{
    double v[4];
    color_rgba(q, color, v);
    fill_rgba(q, v[0], v[1], v[2], v[3], x, y, w, h);
}
static int flipped_now(void) { return gsp ? gstack[gsp - 1].flipped : 0; }
/* a line of text in a rectangle: alignment 0 left, 1 right, 2 center (NSLeft/Right/CenterTextAlignment) */
static void text_in_rect(qd_t *q, const char *s, double x, double y, double w, double h, uint32_t font, const float col[4], int align)
{
    if (!s || !*s) return;
    double tw = text_width(q, s, font), lh = font_size(q, font) * 1.2;
    double tx = align == 1 ? x + w - tw : align == 2 ? x + (w - tw) / 2 : x;
    double ty = y + (h - lh) / 2;
    (void)flipped_now;
    uint32_t c = cur_ctx();
    if (c) { qd_cg_gsave(q, c); qd_cg_clip_rect(q, c, x, y, w, h); }
    draw_text(q, s, tx, ty, font, col);
    if (c) qd_cg_grestore(q, c);
}
static void pt_in_view(qd_t *q, uint32_t v, uint32_t ev, double *x, double *y)
{
    conv_pt(q, 0, v, wf(qd_r32(q, ev + EV_X)), wf(qd_r32(q, ev + EV_Y)), x, y);
}
static int in_bounds(qd_t *q, uint32_t v, double x, double y)
{
    ak_t *a = ak(q, v);
    return x >= a->b[0] && y >= a->b[1] && x < a->b[0] + a->b[2] && y < a->b[1] + a->b[3];
}
static uint32_t default_font(qd_t *q, double size) { return font_new(q, "LucidaGrande", size > 0 ? size : 13); }

/* ---- image sizes from file headers (PNG, GIF, JPEG, TIFF, BMP, ICNS) ---- */
static int image_size_of(const uint8_t *d, size_t n, int *w, int *h)
{
    *w = *h = 0;
    if (n >= 24 && !memcmp(d, "\x89PNG", 4)) {
        *w = d[16] << 24 | d[17] << 16 | d[18] << 8 | d[19];
        *h = d[20] << 24 | d[21] << 16 | d[22] << 8 | d[23];
        return 1;
    }
    if (n >= 10 && !memcmp(d, "GIF", 3)) { *w = d[6] | d[7] << 8; *h = d[8] | d[9] << 8; return 1; }
    if (n >= 26 && d[0] == 'B' && d[1] == 'M') { *w = d[18] | d[19] << 8; *h = d[22] | d[23] << 8; return 1; }
    if (n >= 4 && d[0] == 0xFF && d[1] == 0xD8) {
        for (size_t i = 2; i + 9 < n;) {
            if (d[i] != 0xFF) { i++; continue; }
            int m = d[i + 1];
            size_t len = (size_t)(d[i + 2] << 8 | d[i + 3]);
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                *h = d[i + 5] << 8 | d[i + 6]; *w = d[i + 7] << 8 | d[i + 8];
                return 1;
            }
            i += 2 + len;
        }
        return 0;
    }
    if (n >= 8 && (!memcmp(d, "MM\0*", 4) || !memcmp(d, "II*\0", 4))) {
        int be = d[0] == 'M';
#define T16(p) (be ? (uint32_t)(d[p] << 8 | d[(p) + 1]) : (uint32_t)(d[p] | d[(p) + 1] << 8))
#define T32(p) (be ? ((uint32_t)d[p] << 24 | (uint32_t)d[(p) + 1] << 16 | (uint32_t)d[(p) + 2] << 8 | d[(p) + 3]) \
                   : ((uint32_t)d[p] | (uint32_t)d[(p) + 1] << 8 | (uint32_t)d[(p) + 2] << 16 | (uint32_t)d[(p) + 3] << 24))
        uint32_t ifd = T32(4);
        if (ifd + 2 > n) return 0;
        uint32_t cnt = T16(ifd);
        for (uint32_t i = 0; i < cnt && ifd + 2 + 12 * i + 12 <= n; i++) {
            uint32_t e = ifd + 2 + 12 * i, tag = T16(e), type = T16(e + 2);
            uint32_t v = type == 3 ? T16(e + 8) : T32(e + 8);
            if (tag == 256) *w = (int)v;
            else if (tag == 257) *h = (int)v;
        }
#undef T16
#undef T32
        return *w > 0;
    }
    if (n >= 8 && !memcmp(d, "icns", 4)) { *w = *h = 128; return 1; }
    return 0;
}
static int image_file_size(const char *path, int *w, int *h)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t *b = malloc(65536);
    size_t n = fread(b, 1, 65536, f);
    fclose(f);
    int ok = image_size_of(b, n, w, h);
    free(b);
    return ok;
}

/* ================= NSImage ================= */
/* host state: f[2],f[3] size, ident name, label file path, items representations, state template flag */
static uint32_t img_new(qd_t *q, double w, double h)
{
    uint32_t i = send0(q, send0(q, C(q, "NSImage"), "alloc"), "init");
    ak_t *a = ak(q, i);
    a->f[2] = (float)w; a->f[3] = (float)h;
    return i;
}
static uint32_t named_images;
static const char *image_types[] = { "png", "tiff", "tif", "icns", "jpg", "jpeg", "gif", "pdf", "bmp", NULL };
static uint32_t img_find_path(qd_t *q, uint32_t name)
{
    uint32_t b = qd_ns_main_bundle(q);
    const char *n = S(q, name);
    if (strchr(n, '.')) {
        uint32_t p = send2(q, b, "pathForResource:ofType:", name, 0);
        if (p) return p;
    }
    for (const char **t = image_types; *t; t++) {
        uint32_t p = send2(q, b, "pathForResource:ofType:", name, str(q, *t));
        if (p) return p;
    }
    /* the frameworks' bundles (WebKit, AppKit's own images are not there) */
    uint32_t all = send0(q, C(q, "NSBundle"), "allFrameworks");
    for (uint32_t k = 0, nb = arr_n(q, all); k < nb; k++)
        for (const char **t = image_types; *t; t++) {
            uint32_t p = send2(q, arr_at(q, all, k), "pathForResource:ofType:", name, str(q, *t));
            if (p) return p;
        }
    return 0;
}
static void img_set_file(qd_t *q, uint32_t img, const char *path)
{
    ak_t *a = ak(q, img);
    int w, h;
    if (image_file_size(path, &w, &h)) { a->f[2] = (float)w; a->f[3] = (float)h; }
    set_obj(q, &a->label, str(q, path));
}
static void imgc_imageNamed(qd_t *q)
{
    uint32_t name = ARG(0);
    if (!name) { RET(0); return; }
    if (!named_images) named_images = retain(q, send0(q, C(q, "NSMutableDictionary"), "dictionary"));
    uint32_t i = send1(q, named_images, "objectForKey:", name);
    if (i) { RET(i); return; }
    const char *n = S(q, name);
    uint32_t p = img_find_path(q, name);
    if (p) {
        i = img_new(q, 0, 0);
        img_set_file(q, i, S(q, p));
    } else if (!strncmp(n, "NS", 2)) {
        /* AppKit's own images: an empty image of the usual size */
        int sz = strstr(n, "Template") ? 12 : !strcmp(n, "NSApplicationIcon") ? 128 : 16;
        i = img_new(q, sz, sz);
    } else {
        RET(0);
        return;
    }
    set_obj(q, &ak(q, i)->ident, name);
    send2(q, named_images, "setObject:forKey:", i, name);
    release(q, i);
    RET(i);
}
static void img_init(qd_t *q) { ak(q, SELF); RET(SELF); }
static void img_initWithSize(qd_t *q) { ak_t *a = ak(q, SELF); a->f[2] = wf(ARG(0)); a->f[3] = wf(ARG(1)); RET(SELF); }
static void img_initWithContentsOfFile(qd_t *q)
{
    const char *p = S(q, ARG(0));
    struct stat st;
    if (!*p || stat(p, &st)) { release(q, SELF); RET(0); return; }
    img_set_file(q, SELF, p);
    RET(SELF);
}
static void img_initWithContentsOfURL(qd_t *q)
{
    uint32_t path = send0(q, ARG(0), "path");
    if (!path) { release(q, SELF); RET(0); return; }
    uint32_t a[1] = { path };
    RET(qd_objc_send(q, SELF, "initWithContentsOfFile:", 1, a));
}
static void img_initWithData(qd_t *q)
{
    uint32_t d = ARG(0);
    uint32_t n = d ? (uint32_t)send0(q, d, "length") : 0, p = d ? send0(q, d, "bytes") : 0;
    int w, h;
    if (!n || !p || !image_size_of(qd_ptr(q, p), n, &w, &h)) { ak(q, SELF)->f[2] = ak(q, SELF)->f[3] = 0; RET(SELF); return; }
    ak_t *a = ak(q, SELF);
    a->f[2] = (float)w; a->f[3] = (float)h;
    uint32_t keep = send0(q, d, "copy");
    ak(q, SELF)->img_data = keep;
    RET(SELF);
}
static void img_size(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), a->f[2], a->f[3]); }
static void img_setSize(qd_t *q) { ak_t *a = ak(q, SELF); a->f[2] = wf(ARG(0)); a->f[3] = wf(ARG(1)); }
static void img_name(qd_t *q) { RET(ak(q, SELF)->ident); }
static void img_setName(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    set_obj(q, &a->ident, ARG(0));
    if (ARG(0)) {
        if (!named_images) named_images = retain(q, send0(q, C(q, "NSMutableDictionary"), "dictionary"));
        send2(q, named_images, "setObject:forKey:", SELF, ARG(0));
    }
    RET(1);
}
static void img_isValid(qd_t *q) { ak_t *a = ak(q, SELF); RET(a->f[2] > 0 && a->f[3] > 0); }
static void img_reps(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!a->items) a->items = arr_new(q);
    RET(a->items);
}
static void img_addRep(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!a->items) a->items = arr_new(q);
    if (!ARG(0)) return;
    send1(q, a->items, "addObject:", ARG(0));
    ak_t *r = ak(q, ARG(0));
    if (a->f[2] <= 0 && r->f[2] > 0) { a->f[2] = r->f[2]; a->f[3] = r->f[3]; }
}
static void img_removeRep(qd_t *q) { ak_t *a = ak(q, SELF); if (a->items) send1(q, a->items, "removeObject:", ARG(0)); }
static void img_bestRep(qd_t *q) { ak_t *a = ak(q, SELF); RET(arr_n(q, a->items) ? arr_at(q, a->items, 0) : 0); }
/* ---- pixels: decoded once into a CGImage from the image's data, its file or its first representation ---- */
static uint32_t cg_from_bytes(qd_t *q, const uint8_t *d, size_t n)
{
    int w = 0, h = 0;
    uint8_t *px = qd_decode_image(d, n, &w, &h);
    if (!px) return 0;
    uint32_t cg = qd_cg_image_rgba(q, px, w, h);
    free(px);
    return cg;
}
static uint32_t cg_from_data_obj(qd_t *q, uint32_t d)
{
    uint32_t n = d ? (uint32_t)send0(q, d, "length") : 0, p = d ? send0(q, d, "bytes") : 0;
    return n && p ? cg_from_bytes(q, qd_ptr(q, p), n) : 0;
}
static uint32_t rep_cg(qd_t *q, uint32_t r)
{
    ak_t *a = ak(q, r);
    if (a->cgimg || a->img_tried) return a->cgimg;
    a->img_tried = 1;
    uint32_t cg = 0;
    if (a->img_data) cg = cg_from_data_obj(q, a->img_data);
    else if (a->extra[2] && a->extra[0] && a->extra[1]) {
        /* a bitmap in memory: 8 bits per sample, RGB or RGBA (or grey), meshed */
        uint32_t w = a->extra[0], h = a->extra[1], bpr = a->extra[3], spp = a->tag > 0 ? (uint32_t)a->tag : 4;
        uint8_t *px = malloc((size_t)w * h * 4);
        const uint8_t *src = qd_ptr(q, a->extra[2]);
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                const uint8_t *p = src + (size_t)y * bpr + (size_t)x * spp;
                uint8_t *o = px + ((size_t)y * w + x) * 4;
                if (spp >= 3) { o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = spp == 4 ? p[3] : 255; }
                else { o[0] = o[1] = o[2] = p[0]; o[3] = spp == 2 ? p[1] : 255; }
                /* NSBitmapImageRep data is premultiplied: undo it for the straight-alpha CGImage */
                if (spp == 4 && o[3] && o[3] < 255) for (int k = 0; k < 3; k++) { int v = o[k] * 255 / o[3]; o[k] = (uint8_t)(v > 255 ? 255 : v); }
            }
        cg = qd_cg_image_rgba(q, px, (int)w, (int)h);
        free(px);
    }
    a = ak(q, r);
    a->cgimg = cg;
    return cg;
}
static uint32_t img_cg(qd_t *q, uint32_t img)
{
    if (!img) return 0;
    ak_t *a = ak(q, img);
    if (a->cgimg || a->img_tried) return a->cgimg;
    a->img_tried = 1;
    uint32_t cg = 0;
    if (a->img_data) cg = cg_from_data_obj(q, a->img_data);
    if (!cg && a->label) {
        char hp[4096];
        const char *path = qd_host_path(q, S(q, a->label), hp, sizeof hp);
        FILE *f = path ? fopen(path, "rb") : NULL;
        if (f) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (n > 0 && n < (64 << 20)) {
                uint8_t *b = malloc((size_t)n);
                if (fread(b, 1, (size_t)n, f) == (size_t)n) cg = cg_from_bytes(q, b, (size_t)n);
                free(b);
            }
            fclose(f);
        }
    }
    a = ak(q, img);
    for (uint32_t i = 0, n = arr_n(q, a->items); !cg && i < n; i++) cg = rep_cg(q, arr_at(q, ak(q, img)->items, i));
    a = ak(q, img);
    a->cgimg = cg;
    if (getenv("QRX_DARWIN_TRACE_UI"))
        fprintf(stderr, "qrx-darwin: image %s file %s data %08x reps %u -> %s\n", S(q, a->ident), a->label ? S(q, a->label) : "-",
                a->img_data, arr_n(q, a->items), cg ? "pixels" : "none");
    return cg;
}
/* draw an image into a rect of the current context, upright also in flipped views; a source rect (zero: all)
   picks the part of the image that fills the rect */
static void img_draw_rect(qd_t *q, uint32_t img, double x, double y, double w, double h,
                          double sx, double sy, double sw, double sh)
{
    uint32_t ctx = cur_ctx(), cg = img_cg(q, img);
    if (!ctx || !cg || w <= 0 || h <= 0) return;
    ak_t *a = ak(q, img);
    double iw = a->f[2] > 0 ? a->f[2] : w, ih = a->f[3] > 0 ? a->f[3] : h;
    qd_cg_gsave(q, ctx);
    if (flipped_now()) qd_cg_concat(q, ctx, 1, 0, 0, -1, 0, 2 * y + h);
    if (sw > 0 && sh > 0 && (sx != 0 || sy != 0 || sw != iw || sh != ih)) {
        qd_cg_clip_rect(q, ctx, x, y, w, h);
        double kx = w / sw, ky = h / sh;
        x -= sx * kx; y -= sy * ky; w = iw * kx; h = ih * ky;
    }
    qd_cg_draw_image(q, ctx, cg, x, y, w, h);
    qd_cg_grestore(q, ctx);
}
static void img_draw(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    double iw = a->f[2], ih = a->f[3];
    const char *s = qd_str(q, A(1));
    if (!strncmp(s, "drawInRect:", 11)) {
        img_draw_rect(q, self, wf(ARG(0)), wf(ARG(1)), wf(ARG(2)), wf(ARG(3)), wf(ARG(4)), wf(ARG(5)), wf(ARG(6)), wf(ARG(7)));
    } else if (!strncmp(s, "drawAtPoint:", 12)) {
        double sw = wf(ARG(4)), sh = wf(ARG(5));
        if (sw <= 0 || sh <= 0) { sw = iw; sh = ih; }
        img_draw_rect(q, self, wf(ARG(0)), wf(ARG(1)), sw, sh, wf(ARG(2)), wf(ARG(3)), sw, sh);
    } else {
        /* composite/dissolve: the point is the lower left corner, also in flipped views */
        double px = wf(ARG(0)), py = wf(ARG(1)), sx = 0, sy = 0, sw = iw, sh = ih;
        if (strstr(s, "fromRect:")) { sx = wf(ARG(2)); sy = wf(ARG(3)); sw = wf(ARG(4)); sh = wf(ARG(5)); }
        if (flipped_now()) py -= sh;
        img_draw_rect(q, self, px, py, sw, sh, sx, sy, sw, sh);
    }
}
static void img_lockFocus(qd_t *q) { gctx_push(q, 0, 0); }
static void img_unlockFocus(qd_t *q) { gctx_pop(); }
static void img_isTemplate(qd_t *q) { RET(ak(q, SELF)->alternate); }
static void img_setTemplate(qd_t *q) { ak(q, SELF)->alternate = ARG(0) & 0xFF; }
static void img_isFlipped(qd_t *q) { RET(ak(q, SELF)->highlighted); }
static void img_setFlipped(qd_t *q) { ak(q, SELF)->highlighted = ARG(0) & 0xFF; }
static void img_copy(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t c = img_new(q, a->f[2], a->f[3]);
    if (a->label) set_obj(q, &ak(q, c)->label, a->label);
    ak(q, c)->alternate = a->alternate;
    RET(c);
}
static void img_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0), self = SELF;
    ak_t *a = ak(q, self);
    uint32_t sz = dec_obj(q, coder, "NSSize");
    if (sz && qd_cf_type(q, sz) == QD_TID_STRING) { float v[2]; scan_rect(S(q, sz), v, 2); a->f[2] = v[0]; a->f[3] = v[1]; }
    uint32_t reps = dec_obj(q, coder, "NSReps");
    for (uint32_t i = 0, n = arr_n(q, reps); i < n; i++) {
        uint32_t e = arr_at(q, reps, i);
        /* each entry is [type, representation] */
        uint32_t r = e && arr_n(q, e) > 1 ? arr_at(q, e, 1) : e;
        if (r && qd_objc_is_kind(q, r, C(q, "NSImageRep"))) {
            uint32_t args[1] = { r };
            qd_objc_send(q, self, "addRepresentation:", 1, args);
        }
    }
    a = ak(q, self);
    uint32_t name = dec_obj(q, coder, "NSImageName");
    if (name) set_obj(q, &a->ident, name);
    RET(self);
}
static void img_dealloc(qd_t *q)
{
    ak_t *a = akx(SELF);
    if (a) { release(q, a->items); release(q, a->label); release(q, a->ident); release(q, a->img_data); ak_drop(SELF); }
}
static void img_TIFF(qd_t *q) { RET(0); }
static void img_CGImage(qd_t *q) { RET(img_cg(q, SELF)); }
static void img_alignmentRect(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_rect(q, A(0), 0, 0, a->f[2], a->f[3]); }
static const qd_objc_method_t m_NSImage[] = {
    { "+imageNamed:", imgc_imageNamed }, { "-init", img_init }, { "-initWithSize:", img_initWithSize },
    { "-initWithContentsOfFile:", img_initWithContentsOfFile }, { "-initByReferencingFile:", img_initWithContentsOfFile },
    { "-initWithContentsOfURL:", img_initWithContentsOfURL }, { "-initByReferencingURL:", img_initWithContentsOfURL },
    { "-initWithData:", img_initWithData }, { "-initWithPasteboard:", img_init }, { "-initWithCoder:", img_initWithCoder },
    { "-initWithIconRef:", img_init }, { "-initWithCGImage:size:", img_initWithSize },
    { "-size", img_size }, { "-setSize:", img_setSize }, { "-name", img_name }, { "-setName:", img_setName },
    { "-isValid", img_isValid }, { "-representations", img_reps }, { "-addRepresentation:", img_addRep },
    { "-addRepresentations:", noop }, { "-removeRepresentation:", img_removeRep },
    { "-bestRepresentationForDevice:", img_bestRep }, { "-bestRepresentationForRect:context:hints:", img_bestRep },
    { "-drawInRect:fromRect:operation:fraction:", img_draw }, { "-drawAtPoint:fromRect:operation:fraction:", img_draw },
    { "-drawInRect:fromRect:operation:fraction:respectFlipped:hints:", img_draw }, { "-drawRepresentation:inRect:", yes_ret },
    { "-compositeToPoint:operation:", img_draw }, { "-compositeToPoint:operation:fraction:", img_draw },
    { "-compositeToPoint:fromRect:operation:", img_draw }, { "-compositeToPoint:fromRect:operation:fraction:", img_draw },
    { "-dissolveToPoint:fraction:", img_draw }, { "-dissolveToPoint:fromRect:fraction:", img_draw },
    { "-lockFocus", img_lockFocus }, { "-unlockFocus", img_unlockFocus }, { "-lockFocusFlipped:", img_lockFocus },
    { "-isTemplate", img_isTemplate }, { "-setTemplate:", img_setTemplate }, { "-isFlipped", img_isFlipped },
    { "-setFlipped:", img_setFlipped }, { "-setScalesWhenResized:", noop }, { "-scalesWhenResized", yes_ret },
    { "-setCacheMode:", noop }, { "-setCachedSeparately:", noop }, { "-setDataRetained:", noop }, { "-recache", noop },
    { "-setBackgroundColor:", noop }, { "-backgroundColor", nil_ret }, { "-setMatchesOnMultipleResolution:", noop },
    { "-setPrefersColorMatch:", noop }, { "-setUsesEPSOnResolutionMismatch:", noop }, { "-setCacheDepthMatchesImageDepth:", noop },
    { "-setAccessibilityDescription:", noop }, { "-accessibilityDescription", nil_ret }, { "-delegate", nil_ret },
    { "-setDelegate:", noop }, { "-TIFFRepresentation", img_TIFF }, { "-TIFFRepresentationUsingCompression:factor:", img_TIFF },
    { "-CGImageForProposedRect:context:hints:", img_CGImage }, { "-alignmentRect", img_alignmentRect },
    { "-copyWithZone:", img_copy }, { "-copy", img_copy }, { "-dealloc", img_dealloc }, { "-encodeWithCoder:", noop },
    { NULL }
};

/* NSImageRep / NSBitmapImageRep: size and pixel geometry; f[2..3] size, extra[0] pixels wide, extra[1] high,
 * extra[2] bitmap data (guest memory), extra[3] bytes per row; tag samples per pixel, state has alpha */
static void rep_initWithData(qd_t *q)
{
    uint32_t d = ARG(0);
    uint32_t n = d ? (uint32_t)send0(q, d, "length") : 0, p = d ? send0(q, d, "bytes") : 0;
    int w = 0, h = 0;
    if (!n || !p || !image_size_of(qd_ptr(q, p), n, &w, &h)) { release(q, SELF); RET(0); return; }
    ak_t *a = ak(q, SELF);
    a->f[2] = (float)w; a->f[3] = (float)h; a->extra[0] = (uint32_t)w; a->extra[1] = (uint32_t)h;
    a->tag = 4; a->state = 1;
    uint32_t keep = send0(q, d, "copy");
    ak(q, SELF)->img_data = keep;
    RET(SELF);
}
static void repc_withData(qd_t *q)
{
    uint32_t r = send0(q, SELF, "alloc");
    uint32_t a[1] = { ARG(0) };
    RET(ar(q, qd_objc_send(q, r, "initWithData:", 1, a)));
}
static void repc_withContentsOfFile(qd_t *q)
{
    uint32_t d = send1(q, C(q, "NSData"), "dataWithContentsOfFile:", ARG(0));
    uint32_t r = send0(q, SELF, "alloc");
    uint32_t a[1] = { d };
    RET(d ? ar(q, qd_objc_send(q, r, "initWithData:", 1, a)) : 0);
}
/* -initWithBitmapDataPlanes:pixelsWide:pixelsHigh:bitsPerSample:samplesPerPixel:hasAlpha:isPlanar:
 *  colorSpaceName:bytesPerRow:bitsPerPixel: */
static void rep_initWithPlanes(qd_t *q)
{
    uint32_t planes = ARG(0), w = ARG(1), h = ARG(2), spp = ARG(4), alpha = ARG(5) & 0xFF, bpr = ARG(8), bpp = ARG(9);
    ak_t *a = ak(q, SELF);
    if (!bpp) bpp = ARG(3) * spp;
    if (!bpr) bpr = (w * bpp + 7) / 8;
    uint32_t data = planes ? qd_r32(q, planes) : 0;
    uint32_t bytes = bpr * h;
    if (!data) { data = qd_malloc(q, bytes ? bytes : 4); memset(qd_ptr(q, data), 0, bytes); }
    a->extra[0] = w; a->extra[1] = h; a->extra[2] = data; a->extra[3] = bpr;
    a->f[2] = (float)w; a->f[3] = (float)h; a->tag = (int)spp; a->state = (int)alpha; a->indent = (int)bpp;
    RET(SELF);
}
static void rep_initWithFocused(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    a->extra[0] = (uint32_t)wf(ARG(2)); a->extra[1] = (uint32_t)wf(ARG(3));
    a->f[2] = wf(ARG(2)); a->f[3] = wf(ARG(3)); a->tag = 4; a->state = 1; a->indent = 32;
    a->extra[3] = a->extra[0] * 4;
    a->extra[2] = qd_malloc(q, a->extra[3] * a->extra[1] + 4);
    memset(qd_ptr(q, a->extra[2]), 0, a->extra[3] * a->extra[1]);
    RET(SELF);
}
static void rep_size(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), a->f[2], a->f[3]); }
static void rep_setSize(qd_t *q) { ak_t *a = ak(q, SELF); a->f[2] = wf(ARG(0)); a->f[3] = wf(ARG(1)); }
static void rep_pixelsWide(qd_t *q) { RET(ak(q, SELF)->extra[0]); }
static void rep_pixelsHigh(qd_t *q) { RET(ak(q, SELF)->extra[1]); }
static void rep_bitmapData(qd_t *q) { RET(ak(q, SELF)->extra[2]); }
static void rep_bytesPerRow(qd_t *q) { RET(ak(q, SELF)->extra[3]); }
static void rep_bitsPerPixel(qd_t *q) { int b = ak(q, SELF)->indent; RET(b ? b : 32); }
static void rep_samplesPerPixel(qd_t *q) { int s = ak(q, SELF)->tag; RET(s > 0 ? s : 4); }
static void rep_hasAlpha(qd_t *q) { RET(ak(q, SELF)->state); }
static void rep_bitsPerSample(qd_t *q) { RET(8); }
static void rep_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0), self = SELF;
    uint32_t d = dec_obj(q, coder, "NSTIFFRepresentation");
    ak_t *a = ak(q, self);
    if (d) {
        uint32_t n = (uint32_t)send0(q, d, "length"), p = send0(q, d, "bytes");
        int w, h;
        if (n && p && image_size_of(qd_ptr(q, p), n, &w, &h)) {
            a = ak(q, self);
            a->f[2] = (float)w; a->f[3] = (float)h; a->extra[0] = (uint32_t)w; a->extra[1] = (uint32_t)h;
            ak(q, self)->img_data = retain(q, d);
        }
    }
    RET(self);
}
static void rep_dealloc(qd_t *q) { ak_t *a = akx(SELF); if (a) { release(q, a->img_data); ak_drop(SELF); } }
static const qd_objc_method_t m_NSImageRep[] = {
    { "+imageRepWithData:", repc_withData }, { "+imageRepWithContentsOfFile:", repc_withContentsOfFile },
    { "+imageRepsWithData:", nil_ret }, { "+imageRepClassForType:", nil_ret }, { "+imageUnfilteredTypes", nil_ret },
    { "+imageRepClassForData:", nil_ret }, { "+canInitWithData:", yes_ret },
    { "-initWithData:", rep_initWithData }, { "-initWithCoder:", rep_initWithCoder },
    { "-initWithBitmapDataPlanes:pixelsWide:pixelsHigh:bitsPerSample:samplesPerPixel:hasAlpha:isPlanar:colorSpaceName:bytesPerRow:bitsPerPixel:", rep_initWithPlanes },
    { "-initWithBitmapDataPlanes:pixelsWide:pixelsHigh:bitsPerSample:samplesPerPixel:hasAlpha:isPlanar:colorSpaceName:bitmapFormat:bytesPerRow:bitsPerPixel:", rep_initWithPlanes },
    { "-initWithFocusedViewRect:", rep_initWithFocused }, { "-initWithCGImage:", rep_init_none },
    { "-size", rep_size }, { "-setSize:", rep_setSize }, { "-pixelsWide", rep_pixelsWide }, { "-pixelsHigh", rep_pixelsHigh },
    { "-bitmapData", rep_bitmapData }, { "-bytesPerRow", rep_bytesPerRow }, { "-bitsPerPixel", rep_bitsPerPixel },
    { "-samplesPerPixel", rep_samplesPerPixel }, { "-hasAlpha", rep_hasAlpha }, { "-setAlpha:", noop },
    { "-bitsPerSample", rep_bitsPerSample }, { "-isPlanar", nil_ret }, { "-bitmapFormat", nil_ret },
    { "-colorSpaceName", nil_ret }, { "-draw", yes_ret }, { "-drawInRect:", yes_ret }, { "-drawAtPoint:", yes_ret },
    { "-CGImage", img_CGImage }, { "-TIFFRepresentation", img_TIFF }, { "-representationUsingType:properties:", nil_ret },
    { "-setProperty:withValue:", noop }, { "-valueForProperty:", nil_ret }, { "-setOpaque:", noop }, { "-isOpaque", nil_ret },
    { "-setPixelsWide:", noop }, { "-setPixelsHigh:", noop }, { "-colorAtX:y:", nil_ret }, { "-setColor:atX:y:", noop },
    { "-copyWithZone:", self_retain }, { "-dealloc", rep_dealloc }, { "-encodeWithCoder:", noop },
    { NULL }
};

/* NSCustomResource (Interface Builder's named images and sounds) and NSButtonImageSource */
static void cres_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    const char *cn = S(q, dec_obj(q, coder, "NSClassName"));
    uint32_t name = dec_obj(q, coder, "NSResourceName");
    if (!strcmp(cn, "NSImage") && name) { RET(retain(q, send1(q, C(q, "NSImage"), "imageNamed:", name))); return; }
    RET(0);
}
static void bis_initWithCoder(qd_t *q)
{
    uint32_t name = dec_obj(q, ARG(0), "NSImageName");
    RET(name ? retain(q, send1(q, C(q, "NSImage"), "imageNamed:", name)) : 0);
}
static const qd_objc_method_t m_NSCustomResource[] = { { "-initWithCoder:", cres_initWithCoder }, { NULL } };
static const qd_objc_method_t m_NSButtonImageSource[] = { { "-initWithCoder:", bis_initWithCoder }, { NULL } };

/* ================= NSCell ================= */
/* host state: value (object value), dvalue, font, align, state, disabled, editable, selectable, bordered, bezeled,
 * scrollable, highlighted, tag, target, action, control_view, represented, image, cell_type, placeholder,
 * ctl_size, line_break, continuous, menu, formatter, color (text), bgcolor, draws_bg */
static uint32_t cell_string(qd_t *q, uint32_t c)
{
    static int depth;
    ak_t *a = ak(q, c);
    uint32_t v = a->value, r;
    if (!v || depth > 4) return str(q, "");
    if (qd_cf_type(q, v) == QD_TID_STRING) return v;
    depth++;
    if (responds(q, v, "string") && !responds(q, v, "stringValue")) r = send0(q, v, "string");   /* attributed */
    else if (responds(q, v, "stringValue")) r = send0(q, v, "stringValue");
    else r = send0(q, v, "description");
    depth--;
    return r;
}
static void cell_set_value(qd_t *q, uint32_t c, uint32_t v)
{
    /* a view or cell is never a value (it would ask its cell for stringValue, which asks it back) */
    if (v && !qd_cf_type(q, v) && (qd_objc_is_kind(q, v, C(q, "NSView")) || qd_objc_is_kind(q, v, C(q, "NSCell")))) v = 0;
    ak_t *a = ak(q, c);
    uint32_t copy = v && responds(q, v, "copyWithZone:") ? send1(q, v, "copyWithZone:", 0) : retain(q, v);
    a = ak(q, c);
    uint32_t o = a->value;
    a->value = copy;
    release(q, o);
    const char *s = copy ? S(q, cell_string(q, c)) : "";
    a = ak(q, c);
    a->dvalue = atof(s);
    if (copy && qd_cf_type(q, copy) == QD_TID_NUMBER) a->dvalue = qd_cf_number_value(q, copy);
    if (a->control_view) dirty(q, a->control_view);
}
static void cell_set_string(qd_t *q, uint32_t c, const char *s) { cell_set_value(q, c, str(q, s)); }
static void cell_set_double(qd_t *q, uint32_t c, double d)
{
    char b[64];
    if (d == floor(d) && fabs(d) < 1e15) snprintf(b, sizeof b, "%.0f", d); else snprintf(b, sizeof b, "%g", d);
    cell_set_string(q, c, b);
    ak(q, c)->dvalue = d;
}
static void cell_defaults(qd_t *q, uint32_t c)
{
    ak_t *a = ak(q, c);
    a->tag = 0;
    a->align = 4;                /* NSNaturalTextAlignment */
    a->state = 0;
    a->cell_type = 1;            /* NSTextCellType */
}
static void cell_init(qd_t *q) { cell_defaults(q, SELF); RET(SELF); }
static void cell_initTextCell(qd_t *q)
{
    uint32_t self = SELF, s = ARG(0);
    cell_defaults(q, self);
    cell_set_value(q, self, s ? s : str(q, ""));
    ak(q, self)->font = retain(q, default_font(q, 13));
    RET(self);
}
static void cell_initImageCell(qd_t *q)
{
    uint32_t self = SELF;
    cell_defaults(q, self);
    ak_t *a = ak(q, self);
    a->cell_type = 2;
    a->image = retain(q, ARG(0));
    RET(self);
}
/* the keyed archive: NSContents, NSSupport (font), NSCellFlags, NSCellFlags2, NSControlView, NSTag */
static void cell_decode(qd_t *q, uint32_t self, uint32_t coder)
{
    cell_defaults(q, self);
    uint32_t contents = dec_obj(q, coder, "NSContents");
    uint32_t support = dec_obj(q, coder, "NSSupport");
    uint32_t f1 = dec_int(q, coder, "NSCellFlags"), f2 = dec_int(q, coder, "NSCellFlags2");
    ak_t *a = ak(q, self);
    if (contents && qd_objc_is_kind(q, contents, C(q, "NSImage"))) { a->cell_type = 2; a->image = retain(q, contents); }
    else cell_set_value(q, self, contents ? contents : str(q, ""));
    a = ak(q, self);
    if (support && qd_objc_is_kind(q, support, C(q, "NSFont"))) a->font = retain(q, support);
    else if (support && qd_objc_is_kind(q, support, C(q, "NSImage")) && !a->image) a->image = retain(q, support);
    if (!a->font) a->font = retain(q, default_font(q, 13));
    a->state = (f1 & 0x80000000u) ? 1 : 0;
    a->highlighted = (f1 & 0x40000000u) != 0;
    a->disabled = (f1 & 0x20000000u) != 0;
    a->editable = (f1 & 0x10000000u) != 0;
    a->bordered = (f1 & 0x00800000u) != 0;
    a->bezeled = (f1 & 0x00400000u) != 0;
    a->selectable = (f1 & 0x00200000u) != 0;
    a->scrollable = (f1 & 0x00100000u) != 0;
    a->continuous = (f1 & 0x00040000u) != 0;
    a->align = (int)((f2 >> 26) & 7);
    a->ctl_size = (int)((f2 >> 17) & 7);
    a->line_break = (int)((f2 >> 9) & 7);
    if (dec_has(q, coder, "NSTag")) a->tag = (int)dec_int(q, coder, "NSTag");
    uint32_t cv = dec_obj(q, coder, "NSControlView");
    a = ak(q, self);
    if (cv) a->control_view = cv;
    if (dec_has(q, coder, "NSState")) a->state = (int)dec_int(q, coder, "NSState");
    uint32_t menu = dec_obj(q, coder, "NSMenu");
    if (menu) set_obj(q, &ak(q, self)->menu, menu);
    uint32_t fmt = dec_obj(q, coder, "NSFormatter");
    if (fmt) set_obj(q, &ak(q, self)->formatter, fmt);
}
static void cell_initWithCoder(qd_t *q) { uint32_t self = SELF; cell_decode(q, self, ARG(0)); RET(self); }
static void cell_stringValue(qd_t *q) { RET(cell_string(q, SELF)); }
static void cell_setStringValue(qd_t *q)
{
    if (getenv("QRX_DARWIN_TRACE_UI") && ARG(0)) fprintf(stderr, "qrx-darwin: cell %x setStringValue \"%.300s\"\n", SELF, S(q, ARG(0)));
    cell_set_value(q, SELF, ARG(0) ? ARG(0) : str(q, ""));
}
static void cell_objectValue(qd_t *q) { RET(ak(q, SELF)->value); }
static void cell_setObjectValue(qd_t *q) { cell_set_value(q, SELF, ARG(0)); }
static void cell_intValue(qd_t *q) { RET((uint32_t)(int32_t)ak(q, SELF)->dvalue); }
static void cell_setIntValue(qd_t *q) { cell_set_double(q, SELF, (double)(int32_t)ARG(0)); }
static void cell_doubleValue(qd_t *q) { qd_fret(q, ak(q, SELF)->dvalue); }
static void cell_setDoubleValue(qd_t *q) { cell_set_double(q, SELF, qd_farg(q, 0)); }
static void cell_attributed(qd_t *q)
{
    uint32_t s = cell_string(q, SELF), cls = qd_objc_class(q, "NSAttributedString");
    if (!cls) { RET(s); return; }
    RET(ar(q, send1(q, send0(q, cls, "alloc"), "initWithString:", s)));
}
static void cell_setAttributed(qd_t *q)
{
    uint32_t v = ARG(0);
    uint32_t s = v && responds(q, v, "string") ? send0(q, v, "string") : v;
    cell_set_value(q, SELF, s ? s : str(q, ""));
}
static void cell_font(qd_t *q) { RET(ak(q, SELF)->font); }
static void cell_setFont(qd_t *q) { ak_t *a = ak(q, SELF); set_obj(q, &a->font, ARG(0)); if (a->control_view) dirty(q, a->control_view); }
static void cell_alignment(qd_t *q) { RET(ak(q, SELF)->align); }
static void cell_setAlignment(qd_t *q) { ak(q, SELF)->align = (int)ARG(0); }
static void cell_state(qd_t *q) { RET((uint32_t)ak(q, SELF)->state); }
static void cell_setState(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    int s = (int)ARG(0);
    a->state = s < 0 ? (a->allows_mixed ? -1 : 1) : s > 0 ? 1 : 0;
    if (a->control_view) dirty(q, a->control_view);
}
static void cell_nextState(qd_t *q) { ak_t *a = ak(q, SELF); RET(a->state == 1 ? 0 : 1); }
static void cell_setNextState(qd_t *q) { ak_t *a = ak(q, SELF); a->state = a->state == 1 ? 0 : 1; }
static void cell_isEnabled(qd_t *q) { RET(!ak(q, SELF)->disabled); }
static void cell_setEnabled(qd_t *q) { ak_t *a = ak(q, SELF); a->disabled = !(ARG(0) & 0xFF); if (a->control_view) dirty(q, a->control_view); }
static void cell_isEditable(qd_t *q) { RET(ak(q, SELF)->editable); }
static void cell_setEditable(qd_t *q) { ak_t *a = ak(q, SELF); a->editable = ARG(0) & 0xFF; if (a->editable) a->selectable = 1; }
static void cell_isSelectable(qd_t *q) { ak_t *a = ak(q, SELF); RET(a->selectable || a->editable); }
static void cell_setSelectable(qd_t *q) { ak(q, SELF)->selectable = ARG(0) & 0xFF; }
static void cell_isBordered(qd_t *q) { RET(ak(q, SELF)->bordered); }
static void cell_setBordered(qd_t *q) { ak_t *a = ak(q, SELF); a->bordered = ARG(0) & 0xFF; if (a->bordered) a->bezeled = 0; }
static void cell_isBezeled(qd_t *q) { RET(ak(q, SELF)->bezeled); }
static void cell_setBezeled(qd_t *q) { ak_t *a = ak(q, SELF); a->bezeled = ARG(0) & 0xFF; if (a->bezeled) a->bordered = 0; }
static void cell_isScrollable(qd_t *q) { RET(ak(q, SELF)->scrollable); }
static void cell_setScrollable(qd_t *q) { ak(q, SELF)->scrollable = ARG(0) & 0xFF; }
static void cell_isHighlighted(qd_t *q) { RET(ak(q, SELF)->highlighted); }
static void cell_setHighlighted(qd_t *q) { ak_t *a = ak(q, SELF); a->highlighted = ARG(0) & 0xFF; if (a->control_view) dirty(q, a->control_view); }
static void cell_tag(qd_t *q) { RET((uint32_t)ak(q, SELF)->tag); }
static void cell_setTag(qd_t *q) { ak(q, SELF)->tag = (int)ARG(0); }
static void cell_target(qd_t *q) { RET(ak(q, SELF)->target); }
static void cell_setTarget(qd_t *q) { ak(q, SELF)->target = ARG(0); }
static void cell_action(qd_t *q) { RET(ak(q, SELF)->action); }
static void cell_setAction(qd_t *q) { ak(q, SELF)->action = ARG(0); }
static void cell_controlView(qd_t *q) { RET(ak(q, SELF)->control_view); }
static void cell_setControlView(qd_t *q) { ak(q, SELF)->control_view = ARG(0); }
static void cell_represented(qd_t *q) { RET(ak(q, SELF)->represented); }
static void cell_setRepresented(qd_t *q) { set_obj(q, &ak(q, SELF)->represented, ARG(0)); }
static void cell_image(qd_t *q) { RET(ak(q, SELF)->image); }
static void cell_setImage(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    set_obj(q, &a->image, ARG(0));
    if (ARG(0) && a->cell_type != 1) a->cell_type = 2;
    if (a->control_view) dirty(q, a->control_view);
}
static void cell_type(qd_t *q) { RET(ak(q, SELF)->cell_type); }
static void cell_setType(qd_t *q) { ak(q, SELF)->cell_type = (int)ARG(0); }
static void cell_controlSize(qd_t *q) { RET(ak(q, SELF)->ctl_size); }
static void cell_setControlSize(qd_t *q) { ak(q, SELF)->ctl_size = (int)ARG(0); }
static void cell_lineBreak(qd_t *q) { RET(ak(q, SELF)->line_break); }
static void cell_setLineBreak(qd_t *q) { ak(q, SELF)->line_break = (int)ARG(0); }
static void cell_wraps(qd_t *q) { RET(ak(q, SELF)->line_break == 0); }
static void cell_setWraps(qd_t *q) { ak(q, SELF)->line_break = ARG(0) & 0xFF ? 0 : 2; }
static void cell_placeholder(qd_t *q) { RET(ak(q, SELF)->placeholder); }
static void cell_setPlaceholder(qd_t *q)
{
    uint32_t v = ARG(0);
    uint32_t s = v && responds(q, v, "string") ? send0(q, v, "string") : v;
    set_obj(q, &ak(q, SELF)->placeholder, s);
}
static void cell_isContinuous(qd_t *q) { RET(ak(q, SELF)->continuous); }
static void cell_setContinuous(qd_t *q) { ak(q, SELF)->continuous = ARG(0) & 0xFF; }
static void cell_menu(qd_t *q) { RET(ak(q, SELF)->menu); }
static void cell_setMenu(qd_t *q) { set_obj(q, &ak(q, SELF)->menu, ARG(0)); }
static void cell_formatter(qd_t *q) { RET(ak(q, SELF)->formatter); }
static void cell_setFormatter(qd_t *q) { set_obj(q, &ak(q, SELF)->formatter, ARG(0)); }
static void cell_allowsMixed(qd_t *q) { RET(ak(q, SELF)->allows_mixed); }
static void cell_setAllowsMixed(qd_t *q) { ak(q, SELF)->allows_mixed = ARG(0) & 0xFF; }
static void cell_backgroundStyle(qd_t *q) { RET(ak(q, SELF)->bg_style); }
static void cell_setBackgroundStyle(qd_t *q) { ak(q, SELF)->bg_style = (int)ARG(0); }
static void cell_sendActionOn(qd_t *q) { RET(1u << 2); }
static void cell_acceptsFirstResponder(qd_t *q) { ak_t *a = ak(q, SELF); RET(!a->disabled && !a->refuses_first); }
static void cell_setRefusesFirst(qd_t *q) { ak(q, SELF)->refuses_first = ARG(0) & 0xFF; }
static void cell_refusesFirst(qd_t *q) { RET(ak(q, SELF)->refuses_first); }
static void cell_hasValid(qd_t *q) { RET(1); }
static void cell_cellSize(qd_t *q)
{
    ak_t *a = ak(q, SELF_ST);
    const char *s = S(q, cell_string(q, SELF_ST));
    double w = text_width(q, s, a->font) + (a->bordered || a->bezeled ? 8 : 4), h = font_size(q, a->font) * 1.2 + (a->bezeled ? 6 : 4);
    if (a->image) { ak_t *i = ak(q, a->image); if (i->f[2] > 0) { w += i->f[2]; if (i->f[3] + 4 > h) h = i->f[3] + 4; } }
    put_pt(q, A(0), ceil(w), ceil(h));
}
static void cell_rectForBounds(qd_t *q)
{
    /* titleRectForBounds:, drawingRectForBounds:, imageRectForBounds:: the bounds inset by the border */
    ak_t *a = ak(q, SELF_ST);
    double in = a->bezeled ? 3 : a->bordered ? 2 : 0;
    double x = wf(ARG_ST(0)), y = wf(ARG_ST(1)), w = wf(ARG_ST(2)), h = wf(ARG_ST(3));
    put_rect(q, A(0), x + in, y + in, w - 2 * in > 0 ? w - 2 * in : 0, h - 2 * in > 0 ? h - 2 * in : 0);
}
static void cell_text_color(qd_t *q, ak_t *a, float col[4])
{
    double v[4] = { 0, 0, 0, 1 };
    if (a->color) color_rgba(q, a->color, v);
    for (int i = 0; i < 4; i++) col[i] = (float)v[i];
    if (a->disabled) { col[0] = col[1] = col[2] = .55f; }
    (void)q;
}
static int natural_align(int al) { return al == 4 || al == 3 ? 0 : al; }
/* an image centred in a rect, scaled down (never up) to fit */
static void img_fit(qd_t *q, uint32_t img, double x, double y, double w, double h)
{
    ak_t *i = ak(q, img);
    double iw = i->f[2] > 0 ? i->f[2] : w, ih = i->f[3] > 0 ? i->f[3] : h;
    double k = fmin(1.0, fmin(w / iw, h / ih));
    iw *= k; ih *= k;
    img_draw_rect(q, img, x + (w - iw) / 2, y + (h - ih) / 2, iw, ih, 0, 0, 0, 0);
}
/* -drawInteriorWithFrame:inView: of a plain cell: image, then the text */
static void cell_drawInterior(qd_t *q)
{
    uint32_t self = SELF;
    double x = wf(ARG(0)), y = wf(ARG(1)), w = wf(ARG(2)), h = wf(ARG(3));
    ak_t *a = ak(q, self);
    if (a->cell_type == 2 && a->image) {
        img_fit(q, a->image, x, y, w, h);
        return;
    }
    float col[4];
    cell_text_color(q, a, col);
    uint32_t s = cell_string(q, self);
    a = ak(q, self);
    const char *t = S(q, s);
    if (!*t && a->placeholder) { t = S(q, a->placeholder); col[0] = col[1] = col[2] = .6f; }
    text_in_rect(q, t, x + 2, y, w - 4, h, a->font, col, natural_align(a->align));
}
static void cell_drawWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    uint32_t args[5] = { ARG(0), ARG(1), ARG(2), ARG(3), ARG(4) };
    ak_t *a = ak(q, self);
    double x = wf(ARG(0)), y = wf(ARG(1)), w = wf(ARG(2)), h = wf(ARG(3));
    if (a->bezeled) { fill_rgba(q, 1, 1, 1, 1, x, y, w, h); frame_rgba(q, .6, .6, .6, x, y, w, h); }
    else if (a->bordered) frame_rgba(q, 0, 0, 0, x, y, w, h);
    qd_objc_send(q, self, "drawInteriorWithFrame:inView:", 5, args);
}
static void cell_highlight(qd_t *q) { ak_t *a = ak(q, SELF); a->highlighted = ARG(0) & 0xFF; if (ARG(5)) dirty(q, ARG(5)); }
static void cell_performClick(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    if (a->disabled) return;
    if (a->button_type == 1 || a->button_type == 3 || a->button_type == 6 || a->button_type == 2) a->state = a->state == 1 ? 0 : 1;
    if (a->button_type == 4) a->state = 1;
    uint32_t cv = a->control_view;
    if (a->action) send_action(q, a->action, a->target, cv ? cv : self);
    if (cv) dirty(q, cv);
}
static void cell_trackMouse(qd_t *q) { RET(1); }
static void cell_copy(qd_t *q)
{
    uint32_t self = SELF;
    uint32_t c = send0(q, send0(q, qd_r32(q, self), "alloc"), "init");
    ak_t *a = ak(q, self), *b = ak(q, c);
    uint32_t keep_self = b->self;
    struct ak *hn = b->hnext;
    *b = *a;
    b->self = keep_self;
    b->hnext = hn;
    retain(q, b->value); retain(q, b->font); retain(q, b->image); retain(q, b->alt_image); retain(q, b->represented);
    retain(q, b->placeholder); retain(q, b->menu); retain(q, b->formatter); retain(q, b->color); retain(q, b->bgcolor);
    retain(q, b->alt_title); retain(q, b->key_equiv);
    b->items = 0; b->subviews = 0;
    RET(c);
}
static void cell_dealloc(qd_t *q)
{
    ak_t *a = akx(SELF);
    if (!a) return;
    release(q, a->value); release(q, a->font); release(q, a->image); release(q, a->alt_image); release(q, a->represented);
    release(q, a->placeholder); release(q, a->menu); release(q, a->formatter); release(q, a->color); release(q, a->bgcolor);
    release(q, a->alt_title); release(q, a->key_equiv); release(q, a->items);
    ak_drop(SELF);
}
static void cell_takeStringFrom(qd_t *q) { uint32_t s = send0(q, ARG(0), "stringValue"); cell_set_value(q, SELF, s); }
static void cell_takeIntFrom(qd_t *q) { cell_set_double(q, SELF, (double)(int32_t)send0(q, ARG(0), "intValue")); }
static void cell_takeObjectFrom(qd_t *q) { cell_set_value(q, SELF, send0(q, ARG(0), "objectValue")); }
static void cell_keyEquivalent(qd_t *q) { uint32_t k = ak(q, SELF)->key_equiv; RET(k ? k : str(q, "")); }
static void cell_setKeyEquivalent(qd_t *q) { set_obj(q, &ak(q, SELF)->key_equiv, ARG(0)); }

#define CELL_METHODS \
    { "-init", cell_init }, { "-initTextCell:", cell_initTextCell }, { "-initImageCell:", cell_initImageCell }, \
    { "-initWithCoder:", cell_initWithCoder }, { "-encodeWithCoder:", noop }, \
    { "-stringValue", cell_stringValue }, { "-setStringValue:", cell_setStringValue }, \
    { "-objectValue", cell_objectValue }, { "-setObjectValue:", cell_setObjectValue }, \
    { "-intValue", cell_intValue }, { "-integerValue", cell_intValue }, { "-setIntValue:", cell_setIntValue }, \
    { "-setIntegerValue:", cell_setIntValue }, { "-floatValue", cell_doubleValue }, { "-doubleValue", cell_doubleValue }, \
    { "-setFloatValue:", cell_setDoubleValue }, { "-setDoubleValue:", cell_setDoubleValue }, \
    { "-attributedStringValue", cell_attributed }, { "-setAttributedStringValue:", cell_setAttributed }, \
    { "-title", cell_stringValue }, { "-setTitle:", cell_setStringValue }, \
    { "-font", cell_font }, { "-setFont:", cell_setFont }, { "-alignment", cell_alignment }, { "-setAlignment:", cell_setAlignment }, \
    { "-state", cell_state }, { "-setState:", cell_setState }, { "-nextState", cell_nextState }, { "-setNextState", cell_setNextState }, \
    { "-isEnabled", cell_isEnabled }, { "-setEnabled:", cell_setEnabled }, { "-isEditable", cell_isEditable }, \
    { "-setEditable:", cell_setEditable }, { "-isSelectable", cell_isSelectable }, { "-setSelectable:", cell_setSelectable }, \
    { "-isBordered", cell_isBordered }, { "-setBordered:", cell_setBordered }, { "-isBezeled", cell_isBezeled }, \
    { "-setBezeled:", cell_setBezeled }, { "-isScrollable", cell_isScrollable }, { "-setScrollable:", cell_setScrollable }, \
    { "-isHighlighted", cell_isHighlighted }, { "-setHighlighted:", cell_setHighlighted }, \
    { "-tag", cell_tag }, { "-setTag:", cell_setTag }, { "-target", cell_target }, { "-setTarget:", cell_setTarget }, \
    { "-action", cell_action }, { "-setAction:", cell_setAction }, { "-controlView", cell_controlView }, \
    { "-setControlView:", cell_setControlView }, { "-representedObject", cell_represented }, \
    { "-setRepresentedObject:", cell_setRepresented }, { "-image", cell_image }, { "-setImage:", cell_setImage }, \
    { "-type", cell_type }, { "-setType:", cell_setType }, { "-controlSize", cell_controlSize }, \
    { "-setControlSize:", cell_setControlSize }, { "-lineBreakMode", cell_lineBreak }, { "-setLineBreakMode:", cell_setLineBreak }, \
    { "-wraps", cell_wraps }, { "-setWraps:", cell_setWraps }, { "-truncatesLastVisibleLine", nil_ret }, \
    { "-setTruncatesLastVisibleLine:", noop }, { "-placeholderString", cell_placeholder }, \
    { "-setPlaceholderString:", cell_setPlaceholder }, { "-placeholderAttributedString", cell_placeholder }, \
    { "-setPlaceholderAttributedString:", cell_setPlaceholder }, \
    { "-isContinuous", cell_isContinuous }, { "-setContinuous:", cell_setContinuous }, { "-sendActionOn:", cell_sendActionOn }, \
    { "-menu", cell_menu }, { "-setMenu:", cell_setMenu }, { "-formatter", cell_formatter }, { "-setFormatter:", cell_setFormatter }, \
    { "-allowsMixedState", cell_allowsMixed }, { "-setAllowsMixedState:", cell_setAllowsMixed }, \
    { "-backgroundStyle", cell_backgroundStyle }, { "-setBackgroundStyle:", cell_setBackgroundStyle }, \
    { "-interiorBackgroundStyle", cell_backgroundStyle }, \
    { "-acceptsFirstResponder", cell_acceptsFirstResponder }, { "-setRefusesFirstResponder:", cell_setRefusesFirst }, \
    { "-refusesFirstResponder", cell_refusesFirst }, { "-setShowsFirstResponder:", noop }, { "-showsFirstResponder", nil_ret }, \
    { "-setFocusRingType:", noop }, { "-focusRingType", nil_ret }, { "-setUsesSingleLineMode:", noop }, \
    { "-usesSingleLineMode", yes_ret }, { "-setSendsActionOnEndEditing:", noop }, { "-sendsActionOnEndEditing", nil_ret }, \
    { "-setAllowsEditingTextAttributes:", noop }, { "-allowsEditingTextAttributes", nil_ret }, { "-setImportsGraphics:", noop }, \
    { "-setBaseWritingDirection:", noop }, { "-baseWritingDirection", nil_ret }, { "-setAllowsUndo:", noop }, \
    { "-setUserInterfaceLayoutDirection:", noop }, { "-setMnemonicLocation:", noop }, { "-setTitleWithMnemonic:", cell_setStringValue }, \
    { "-hasValidObjectValue", cell_hasValid }, { "-cellSize", cell_cellSize }, { "-cellSizeForBounds:", cell_cellSize }, \
    { "-titleRectForBounds:", cell_rectForBounds }, { "-drawingRectForBounds:", cell_rectForBounds }, \
    { "-imageRectForBounds:", cell_rectForBounds }, { "-drawWithFrame:inView:", cell_drawWithFrame }, \
    { "-drawInteriorWithFrame:inView:", cell_drawInterior }, { "-highlight:withFrame:inView:", cell_highlight }, \
    { "-performClick:", cell_performClick }, { "-trackMouse:inRect:ofView:untilMouseUp:", cell_trackMouse }, \
    { "-startTrackingAt:inView:", yes_ret }, { "-continueTracking:at:inView:", yes_ret }, \
    { "-stopTracking:at:inView:mouseIsUp:", noop }, { "+prefersTrackingUntilMouseUp", nil_ret }, \
    { "-calcDrawInfo:", noop }, { "-setUpFieldEditorAttributes:", self_ret }, { "-endEditing:", noop }, \
    { "-editWithFrame:inView:editor:delegate:event:", noop }, { "-selectWithFrame:inView:editor:delegate:start:length:", noop }, \
    { "-resetCursorRect:inView:", noop }, { "-copyWithZone:", cell_copy }, { "-copy", cell_copy }, { "-dealloc", cell_dealloc }, \
    { "-takeStringValueFrom:", cell_takeStringFrom }, { "-takeIntValueFrom:", cell_takeIntFrom }, \
    { "-takeIntegerValueFrom:", cell_takeIntFrom }, { "-takeObjectValueFrom:", cell_takeObjectFrom }, \
    { "-keyEquivalent", cell_keyEquivalent }, { "-setKeyEquivalent:", cell_setKeyEquivalent }, \
    { "-setHighlightsBy:", noop }, { "-highlightsBy", nil_ret }, { "-setShowsStateBy:", noop }, { "-showsStateBy", nil_ret }, \
    { "-isOpaque", nil_ret }, { "-setBackgroundColor:", ct_setBgColor }, { "-backgroundColor", ct_bgColor }, \
    { "-setTextColor:", ct_setTextColor }, { "-textColor", ct_textColor }, \
    { "-setDrawsBackground:", ct_setDrawsBg }, { "-drawsBackground", ct_drawsBg }, \
    { "-setAccessibilityElement:", noop }, { "-accessibilityAttributeNames", nil_ret }

static void ct_setBgColor(qd_t *q) { ak_t *a = ak(q, SELF); set_obj(q, &a->bgcolor, ARG(0)); if (a->control_view) dirty(q, a->control_view); }
static void ct_bgColor(qd_t *q) { RET(ak(q, SELF)->bgcolor); }
static void ct_setTextColor(qd_t *q) { ak_t *a = ak(q, SELF); set_obj(q, &a->color, ARG(0)); if (a->control_view) dirty(q, a->control_view); }
static void ct_textColor(qd_t *q) { uint32_t c = ak(q, SELF)->color; RET(c ? c : named_color(q, "controlTextColor")); }
static void ct_setDrawsBg(qd_t *q) { ak(q, SELF)->draws_bg = ARG(0) & 0xFF; }
static void ct_drawsBg(qd_t *q) { RET(ak(q, SELF)->draws_bg); }

static const qd_objc_method_t m_NSCell[] = {
    CELL_METHODS,
    { NULL }
};
static const qd_objc_method_t m_NSActionCell[] = { { NULL } };

/* ================= NSControl ================= */
static uint32_t ctl_cell(qd_t *q, uint32_t v) { ak_t *a = akx(v); return a ? a->cell : 0; }
static uint32_t ctl_cell_class(qd_t *q, uint32_t self)
{
    uint32_t c = send0(q, qd_r32(q, self), "cellClass");
    return c ? c : C(q, "NSActionCell");
}
static void ctl_set_cell(qd_t *q, uint32_t self, uint32_t cell)
{
    ak_t *a = ak(q, self);
    set_obj(q, &a->cell, cell);
    if (cell) ak(q, cell)->control_view = self;
    dirty(q, self);
}
static void ctl_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    uint32_t r[4] = { ARG(0), ARG(1), ARG(2), ARG(3) };
    v_initWithFrame(q);
    uint32_t cls = ctl_cell_class(q, self);
    uint32_t cell = send1(q, send0(q, cls, "alloc"), "initTextCell:", str(q, ""));
    ctl_set_cell(q, self, cell);
    release(q, cell);
    (void)r;
    RET(self);
}
static void ctl_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    uint32_t cell = dec_obj(q, coder, "NSCell");
    if (cell) ctl_set_cell(q, self, cell);
    else {
        uint32_t c = send1(q, send0(q, ctl_cell_class(q, self), "alloc"), "initTextCell:", str(q, ""));
        ctl_set_cell(q, self, c);
        release(q, c);
    }
    if (dec_has(q, coder, "NSEnabled") && !dec_bool(q, coder, "NSEnabled") && ak(q, self)->cell) ak(q, ak(q, self)->cell)->disabled = 1;
    if (dec_has(q, coder, "NSTag")) {
        ak(q, self)->tag = (int)dec_int(q, coder, "NSTag");
        if (ak(q, self)->cell && !ak(q, ak(q, self)->cell)->tag) ak(q, ak(q, self)->cell)->tag = ak(q, self)->tag;
    }
    RET(self);
}
static void ctlc_cellClass(qd_t *q) { RET(C(q, "NSActionCell")); }
static void ctl_cell_m(qd_t *q) { RET(ak(q, SELF)->cell); }
static void ctl_setCell(qd_t *q) { ctl_set_cell(q, SELF, ARG(0)); }
/* the value methods go to the cell: the same selector, the same arguments */
static void ctl_fwd(qd_t *q)
{
    uint32_t self = SELF, cell = ctl_cell(q, self);
    const char *s = sel_name(q, A(1));
    if (!cell) { RET(0); return; }
    int n = 0;
    for (const char *p = s; *p; p++) n += *p == ':';
    uint32_t args[6] = { 0 };
    for (int i = 0; i < n && i < 6; i++) args[i] = ARG(i);
    uint32_t r = qd_objc_send(q, cell, s, n, args);
    if (!strncmp(s, "set", 3)) dirty(q, self);
    RET(r);
}
static void ctl_fwd_double(qd_t *q)       /* floatValue, doubleValue: from the cell's host state */
{
    uint32_t cell = ctl_cell(q, SELF);
    qd_fret(q, cell ? ak(q, cell)->dvalue : 0);
}
static void ctl_setDouble(qd_t *q)
{
    uint32_t cell = ctl_cell(q, SELF);
    if (cell) { cell_set_double(q, cell, qd_farg(q, 0)); dirty(q, SELF); }
}
/* a control's tag is its cell's; nibs keep it on the control (NSTag), so the control's own counts too */
static void ctl_tag(qd_t *q) { uint32_t c = ctl_cell(q, SELF); RET(c && ak(q, c)->tag ? (uint32_t)ak(q, c)->tag : (uint32_t)ak(q, SELF)->tag); }
static void ctl_setTag(qd_t *q) { uint32_t c = ctl_cell(q, SELF); if (c) ak(q, c)->tag = (int)ARG(0); ak(q, SELF)->tag = (int)ARG(0); }
static void ctl_drawRect(qd_t *q)
{
    uint32_t self = SELF, cell = ctl_cell(q, self);
    if (!cell) return;
    ak_t *a = ak(q, self);
    uint32_t args[5] = { fw(a->b[0]), fw(a->b[1]), fw(a->b[2]), fw(a->b[3]), self };
    qd_objc_send(q, cell, "drawWithFrame:inView:", 5, args);
}
static void ctl_mouseDown(qd_t *q)
{
    uint32_t self = SELF, cell = ctl_cell(q, self);
    if (!cell || ak(q, cell)->disabled) return;
    ak(q, cell)->highlighted = 1;
    ak(q, self)->highlighted = 1;
    dirty(q, self);
}
static void ctl_mouseUp(qd_t *q)
{
    uint32_t self = SELF, cell = ctl_cell(q, self), e = ARG(0);
    if (!cell) return;
    ak(q, cell)->highlighted = 0;
    if (!ak(q, self)->highlighted) return;
    ak(q, self)->highlighted = 0;
    dirty(q, self);
    double x, y;
    pt_in_view(q, self, e, &x, &y);
    if (in_bounds(q, self, x, y)) send1(q, cell, "performClick:", self);
}
static void ctl_mouseDragged(qd_t *q) { (void)q; }
static void ctl_sendAction(qd_t *q) { RET(ARG(0) ? send_action(q, ARG(0), ARG(1), SELF) : 0); }
static void ctl_performClick(qd_t *q) { uint32_t c = ctl_cell(q, SELF); if (c) send1(q, c, "performClick:", SELF); }
static void ctl_sizeToFit(qd_t *q)
{
    uint32_t self = SELF, cell = ctl_cell(q, self);
    if (!cell) return;
    uint32_t sz = qd_data_alloc(q, 8, 4);
    uint32_t a0[2] = { sz, cell };
    /* -cellSize returns a structure: call the native method directly */
    (void)a0;
    ak_t *c = ak(q, cell);
    const char *s = S(q, cell_string(q, cell));
    double w = text_width(q, s, c->font) + (c->bordered || c->bezeled ? 8 : 4), h = font_size(q, c->font) * 1.2 + (c->bezeled ? 6 : 4);
    if (c->button_type || c->bezel_style) { w += 24; if (h < 21) h = 21; }
    ak_t *a = ak(q, self);
    view_set_frame(q, self, a->f[0], a->f[1], ceil(w), ceil(h));
}
static void ctl_isEnabled(qd_t *q) { uint32_t c = ctl_cell(q, SELF); RET(c ? !ak(q, c)->disabled : 1); }
static void ctl_setEnabled(qd_t *q) { uint32_t c = ctl_cell(q, SELF); if (c) ak(q, c)->disabled = !(ARG(0) & 0xFF); dirty(q, SELF); }
static void ctl_acceptsFirstResponder(qd_t *q)
{
    uint32_t c = ctl_cell(q, SELF);
    RET(c && !ak(q, c)->disabled && !ak(q, c)->refuses_first && (ak(q, c)->editable || ak(q, c)->selectable));
}
static void ctl_currentEditor(qd_t *q) { RET(0); }
static void ctl_selectedCell(qd_t *q) { RET(ctl_cell(q, SELF)); }
static void ctl_dealloc(qd_t *q)
{
    ak_t *a = akx(SELF);
    if (a) { release(q, a->cell); a->cell = 0; }
    v_dealloc(q);
}

#define CONTROL_METHODS \
    { "-initWithFrame:", ctl_initWithFrame }, { "-initWithCoder:", ctl_initWithCoder }, { "+cellClass", ctlc_cellClass }, \
    { "+setCellClass:", noop }, { "-cell", ctl_cell_m }, { "-setCell:", ctl_setCell }, { "-selectedCell", ctl_selectedCell }, \
    { "-stringValue", ctl_fwd }, { "-setStringValue:", ctl_fwd }, { "-objectValue", ctl_fwd }, { "-setObjectValue:", ctl_fwd }, \
    { "-intValue", ctl_fwd }, { "-integerValue", ctl_fwd }, { "-setIntValue:", ctl_fwd }, { "-setIntegerValue:", ctl_fwd }, \
    { "-floatValue", ctl_fwd_double }, { "-doubleValue", ctl_fwd_double }, { "-setFloatValue:", ctl_setDouble }, \
    { "-setDoubleValue:", ctl_setDouble }, { "-attributedStringValue", ctl_fwd }, { "-setAttributedStringValue:", ctl_fwd }, \
    { "-takeStringValueFrom:", ctl_fwd }, { "-takeIntValueFrom:", ctl_fwd }, { "-takeObjectValueFrom:", ctl_fwd }, \
    { "-takeIntegerValueFrom:", ctl_fwd }, \
    { "-font", ctl_fwd }, { "-setFont:", ctl_fwd }, { "-alignment", ctl_fwd }, { "-setAlignment:", ctl_fwd }, \
    { "-target", ctl_fwd }, { "-setTarget:", ctl_fwd }, { "-action", ctl_fwd }, { "-setAction:", ctl_fwd }, \
    { "-tag", ctl_tag }, { "-setTag:", ctl_setTag }, { "-isEnabled", ctl_isEnabled }, { "-setEnabled:", ctl_setEnabled }, \
    { "-isContinuous", ctl_fwd }, { "-setContinuous:", ctl_fwd }, { "-controlSize", ctl_fwd }, { "-setControlSize:", ctl_fwd }, \
    { "-lineBreakMode", ctl_fwd }, { "-setLineBreakMode:", ctl_fwd }, { "-formatter", ctl_fwd }, { "-setFormatter:", ctl_fwd }, \
    { "-refusesFirstResponder", ctl_fwd }, { "-setRefusesFirstResponder:", ctl_fwd }, \
    { "-baseWritingDirection", ctl_fwd }, { "-setBaseWritingDirection:", ctl_fwd }, { "-sendActionOn:", ctl_fwd }, \
    { "-setIgnoresMultiClick:", noop }, { "-ignoresMultiClick", nil_ret }, { "-setUsesSingleLineMode:", ctl_fwd }, \
    { "-sendAction:to:", ctl_sendAction }, { "-performClick:", ctl_performClick }, { "-drawRect:", ctl_drawRect }, \
    { "-mouseDown:", ctl_mouseDown }, { "-mouseUp:", ctl_mouseUp }, { "-mouseDragged:", ctl_mouseDragged }, \
    { "-sizeToFit", ctl_sizeToFit }, { "-calcSize", noop }, { "-acceptsFirstResponder", ctl_acceptsFirstResponder }, \
    { "-currentEditor", ctl_currentEditor }, { "-abortEditing", nil_ret }, { "-validateEditing", noop }, \
    { "-updateCell:", ctl_updateCell }, { "-updateCellInside:", ctl_updateCell }, { "-drawCell:", ctl_updateCell }, \
    { "-drawCellInside:", ctl_updateCell }, { "-selectCell:", noop }, { "-setNeedsDisplay", ctl_setNeedsDisplay0 }, \
    { "-dealloc", ctl_dealloc }

static void ctl_updateCell(qd_t *q) { dirty(q, SELF); }
static void ctl_setNeedsDisplay0(qd_t *q) { dirty(q, SELF); }

static const qd_objc_method_t m_NSControl[] = {
    CONTROL_METHODS,
    { NULL }
};

/* ================= NSButtonCell / NSButton ================= */
/* button_type: NSMomentaryLight 0, PushOnPushOff 1, Toggle 2, Switch 3, Radio 4, MomentaryChange 5, OnOff 6,
 * MomentaryPushIn 7; bezel_style 1 rounded ...; alt_title, alt_image, key_equiv, key_mods (mods), transparent */
static void bc_defaults(qd_t *q, uint32_t c)
{
    ak_t *a = ak(q, c);
    a->bordered = 1;
    a->bezel_style = 1;
    a->align = 2;
    a->button_type = 7;
    a->cell_type = 1;
}
static void bc_initTextCell(qd_t *q)
{
    uint32_t self = SELF, s = ARG(0);
    cell_defaults(q, self);
    bc_defaults(q, self);
    cell_set_value(q, self, s ? s : str(q, ""));
    ak(q, self)->font = retain(q, default_font(q, 13));
    RET(self);
}
static void bc_init(qd_t *q) { uint32_t a[1] = { str(q, "Button") }; RET(qd_objc_send(q, SELF, "initTextCell:", 1, a)); }
static void bc_initImageCell(qd_t *q)
{
    uint32_t self = SELF;
    cell_defaults(q, self);
    bc_defaults(q, self);
    ak_t *a = ak(q, self);
    a->image = retain(q, ARG(0));
    a->font = retain(q, default_font(q, 13));
    cell_set_value(q, self, str(q, ""));
    RET(self);
}
static int image_named(qd_t *q, uint32_t img, const char *n)
{
    ak_t *a = img ? akx(img) : NULL;
    return a && a->ident && !strcmp(S(q, a->ident), n);
}
static void bc_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    cell_decode(q, self, coder);
    ak_t *a = ak(q, self);
    a->align = 2;
    uint32_t bf = dec_int(q, coder, "NSButtonFlags"), bf2 = dec_int(q, coder, "NSButtonFlags2");
    uint32_t normal = dec_obj(q, coder, "NSNormalImage"), alt = dec_obj(q, coder, "NSAlternateImage");
    uint32_t alt_t = dec_obj(q, coder, "NSAlternateContents"), key = dec_obj(q, coder, "NSKeyEquivalent");
    a = ak(q, self);
    a->bordered = (bf & 0x00800000u) != 0;
    a->transparent = (bf & 0x00008000u) != 0;
    a->image_pos = (bf & 0x00400000u) ? 6 : (bf & 0x00080000u) ? ((bf & 0x00200000u) ? ((bf & 0x00100000u) ? 2 : 3) : ((bf & 0x00100000u) ? 4 : 5)) : (normal ? 1 : 0);
    a->bezel_style = (int)((bf2 & 7) | ((bf2 & 0x20) >> 2));
    a->mods = (int)(bf2 >> 8);
    if (normal && qd_objc_is_kind(q, normal, C(q, "NSImage"))) set_obj(q, &a->image, normal);
    if (alt && qd_objc_is_kind(q, alt, C(q, "NSImage"))) set_obj(q, &ak(q, self)->alt_image, alt);
    a = ak(q, self);
    if (alt_t) set_obj(q, &a->alt_title, alt_t);
    if (key) set_obj(q, &ak(q, self)->key_equiv, key);
    a = ak(q, self);
    a->button_type = image_named(q, a->image, "NSSwitch") ? 3 : image_named(q, a->image, "NSRadioButton") ? 4 :
                     (bf & 0x40000000u) && !(bf & 0x80000000u) ? 1 : 7;
    if (a->button_type == 3 || a->button_type == 4) a->align = 0;
    RET(self);
}
static void bc_setButtonType(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    a->button_type = (int)ARG(0);
    if (a->button_type == 3 || a->button_type == 4) { a->bordered = 0; a->align = 0; }
}
static void bc_bezelStyle(qd_t *q) { RET(ak(q, SELF)->bezel_style); }
static void bc_setBezelStyle(qd_t *q) { ak(q, SELF)->bezel_style = (int)ARG(0); }
static void bc_altTitle(qd_t *q) { uint32_t t = ak(q, SELF)->alt_title; RET(t ? t : str(q, "")); }
static void bc_setAltTitle(qd_t *q) { set_obj(q, &ak(q, SELF)->alt_title, ARG(0)); }
static void bc_altImage(qd_t *q) { RET(ak(q, SELF)->alt_image); }
static void bc_setAltImage(qd_t *q) { set_obj(q, &ak(q, SELF)->alt_image, ARG(0)); }
static void bc_imagePosition(qd_t *q) { RET(ak(q, SELF)->image_pos); }
static void bc_setImagePosition(qd_t *q) { ak(q, SELF)->image_pos = (int)ARG(0); }
static void bc_keyMods(qd_t *q) { RET(ak(q, SELF)->mods); }
static void bc_setKeyMods(qd_t *q) { ak(q, SELF)->mods = (int)ARG(0); }
static void bc_isTransparent(qd_t *q) { RET(ak(q, SELF)->transparent); }
static void bc_setTransparent(qd_t *q) { ak(q, SELF)->transparent = ARG(0) & 0xFF; }
static void bc_setPeriodic(qd_t *q) { (void)q; }
static void bc_drawWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    if (a->transparent) return;
    double x = wf(ARG(0)), y = wf(ARG(1)), w = wf(ARG(2)), h = wf(ARG(3));
    float col[4];
    cell_text_color(q, a, col);
    uint32_t title = (a->state == 1 && a->alt_title && a->button_type == 5) ? a->alt_title : cell_string(q, self);
    a = ak(q, self);
    const char *t = S(q, title);
    if (a->button_type == 3 || a->button_type == 4) {
        /* check box or radio button: a small box, then the title */
        double bs = 12, by = y + (h - bs) / 2;
        fill_rgba(q, 1, 1, 1, 1, x + 2, by, bs, bs);
        frame_rgba(q, .45, .45, .45, x + 2, by, bs, bs);
        if (a->state == 1) fill_rgba(q, .2, .35, .75, 1, x + 5, by + 3, bs - 6, bs - 6);
        else if (a->state == -1) fill_rgba(q, .2, .35, .75, 1, x + 5, by + bs / 2 - 1, bs - 6, 2);
        text_in_rect(q, t, x + bs + 6, y, w - bs - 6, h, a->font, col, 0);
        return;
    }
    int pressed = a->highlighted || ((a->button_type == 1 || a->button_type == 2 || a->button_type == 6) && a->state == 1);
    if (a->bordered) {
        double top = pressed ? .70 : .98, bottom = pressed ? .62 : .88;
        int fl = flipped_now();
        fill_rgba(q, bottom, bottom, bottom + (pressed ? .05 : 0), 1, x + 1, y + 1, w - 2, h - 2);
        fill_rgba(q, top, top, top + (pressed ? .05 : 0), 1, x + 1, fl ? y + 1 : y + h / 2, w - 2, h / 2 - 1);
        frame_rgba(q, .55, .55, .55, x, y, w, h);
    } else if (pressed) fill_rgba(q, 0, 0, 0, .15, x, y, w, h);
    uint32_t bimg = (a->state == 1 || a->highlighted) && a->alt_image ? a->alt_image : a->image;
    if (bimg && !*t) { img_fit(q, bimg, x, y, w, h); return; }
    if (bimg) {
        ak_t *ia = ak(q, bimg);
        double iw = ia->f[2] > 0 && ia->f[2] < w / 2 ? ia->f[2] : 0;
        if (iw > 0) { img_fit(q, bimg, x + 2, y, iw, h); x += iw + 2; w -= iw + 2; }
        a = ak(q, self);
    }
    text_in_rect(q, t, x + 4, y, w - 8, h, a->font, col, natural_align(a->align) == 0 && a->bordered ? 2 : natural_align(a->align));
}
static void bc_drawInterior(qd_t *q) { (void)q; }
static void btn_performKeyEquivalent(qd_t *q)
{
    uint32_t self = SELF, cell = ctl_cell(q, self), e = ARG(0);
    if (!cell || ak(q, cell)->disabled || !ak(q, cell)->key_equiv) { RET(0); return; }
    const char *k = S(q, ak(q, cell)->key_equiv);
    if (!*k) { RET(0); return; }
    uint32_t chars = send0(q, e, "charactersIgnoringModifiers");
    const char *c = S(q, chars);
    uint32_t mods = qd_r32(q, e + EV_MODS) & 0x1E0000u;
    if (strcmp(c, k) || (mods & ~0x20000u) != ((uint32_t)ak(q, cell)->mods & 0x1C0000u)) { RET(0); return; }
    send1(q, cell, "performClick:", self);
    RET(1);
}
static void btnc_cellClass(qd_t *q) { RET(C(q, "NSButtonCell")); }
static void btn_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    v_initWithFrame(q);
    uint32_t cell = send1(q, send0(q, send0(q, qd_r32(q, self), "cellClass"), "alloc"), "initTextCell:", str(q, "Button"));
    ctl_set_cell(q, self, cell);
    release(q, cell);
    RET(self);
}
static void btn_highlight(qd_t *q) { uint32_t c = ctl_cell(q, SELF); if (c) ak(q, c)->highlighted = ARG(0) & 0xFF; dirty(q, SELF); }

#define BUTTON_CELL_METHODS \
    { "-init", bc_init }, { "-initTextCell:", bc_initTextCell }, { "-initImageCell:", bc_initImageCell }, \
    { "-initWithCoder:", bc_initWithCoder }, { "-setButtonType:", bc_setButtonType }, \
    { "-bezelStyle", bc_bezelStyle }, { "-setBezelStyle:", bc_setBezelStyle }, \
    { "-alternateTitle", bc_altTitle }, { "-setAlternateTitle:", bc_setAltTitle }, \
    { "-alternateImage", bc_altImage }, { "-setAlternateImage:", bc_setAltImage }, \
    { "-imagePosition", bc_imagePosition }, { "-setImagePosition:", bc_setImagePosition }, \
    { "-keyEquivalentModifierMask", bc_keyMods }, { "-setKeyEquivalentModifierMask:", bc_setKeyMods }, \
    { "-isTransparent", bc_isTransparent }, { "-setTransparent:", bc_setTransparent }, \
    { "-setPeriodicDelay:interval:", bc_setPeriodic }, { "-attributedTitle", cell_attributed }, \
    { "-setAttributedTitle:", cell_setAttributed }, { "-attributedAlternateTitle", bc_altTitle }, \
    { "-setAttributedAlternateTitle:", bc_setAltTitle }, { "-setImageScaling:", noop }, { "-imageScaling", nil_ret }, \
    { "-setGradientType:", noop }, { "-setImageDimsWhenDisabled:", noop }, { "-imageDimsWhenDisabled", yes_ret }, \
    { "-setShowsBorderOnlyWhileMouseInside:", noop }, { "-showsBorderOnlyWhileMouseInside", nil_ret }, \
    { "-setSound:", noop }, { "-sound", nil_ret }, { "-mouseEntered:", noop }, { "-mouseExited:", noop }, \
    { "-drawWithFrame:inView:", bc_drawWithFrame }, { "-drawInteriorWithFrame:inView:", bc_drawInterior }, \
    { "-drawBezelWithFrame:inView:", bc_drawInterior }, { "-drawImage:withFrame:inView:", bc_drawInterior }, \
    { "-drawTitle:withFrame:inView:", zero_rect_ret }

static const qd_objc_method_t m_NSButtonCell[] = {
    BUTTON_CELL_METHODS,
    { NULL }
};
static const qd_objc_method_t m_NSButton[] = {
    { "+cellClass", btnc_cellClass }, { "-initWithFrame:", btn_initWithFrame },
    { "-title", ctl_fwd }, { "-setTitle:", ctl_fwd }, { "-alternateTitle", ctl_fwd }, { "-setAlternateTitle:", ctl_fwd },
    { "-attributedTitle", ctl_fwd }, { "-setAttributedTitle:", ctl_fwd }, { "-attributedAlternateTitle", ctl_fwd },
    { "-setAttributedAlternateTitle:", ctl_fwd }, { "-state", ctl_fwd }, { "-setState:", ctl_fwd },
    { "-setNextState", ctl_fwd }, { "-allowsMixedState", ctl_fwd }, { "-setAllowsMixedState:", ctl_fwd },
    { "-setButtonType:", ctl_fwd }, { "-bezelStyle", ctl_fwd }, { "-setBezelStyle:", ctl_fwd },
    { "-image", ctl_fwd }, { "-setImage:", ctl_fwd }, { "-alternateImage", ctl_fwd }, { "-setAlternateImage:", ctl_fwd },
    { "-imagePosition", ctl_fwd }, { "-setImagePosition:", ctl_fwd }, { "-keyEquivalent", ctl_fwd },
    { "-setKeyEquivalent:", ctl_fwd }, { "-keyEquivalentModifierMask", ctl_fwd }, { "-setKeyEquivalentModifierMask:", ctl_fwd },
    { "-isBordered", ctl_fwd }, { "-setBordered:", ctl_fwd }, { "-isTransparent", ctl_fwd }, { "-setTransparent:", ctl_fwd },
    { "-setImageScaling:", noop }, { "-setShowsBorderOnlyWhileMouseInside:", noop }, { "-setSound:", noop },
    { "-setPeriodicDelay:interval:", noop }, { "-performKeyEquivalent:", btn_performKeyEquivalent },
    { "-highlight:", btn_highlight }, { "-acceptsFirstResponder", nil_ret },
    { NULL }
};

/* ================= NSTextFieldCell / NSTextField ================= */
static void tfc_initTextCell(qd_t *q)
{
    uint32_t self = SELF, s = ARG(0);
    cell_defaults(q, self);
    cell_set_value(q, self, s ? s : str(q, ""));
    ak_t *a = ak(q, self);
    a->font = retain(q, default_font(q, 13));
    RET(self);
}
static void tfc_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    cell_decode(q, self, coder);
    uint32_t bg = dec_obj(q, coder, "NSBackgroundColor"), tc = dec_obj(q, coder, "NSTextColor");
    uint32_t ph = dec_obj(q, coder, "NSPlaceholderString");
    int draws = dec_bool(q, coder, "NSDrawsBackground");
    ak_t *a = ak(q, self);
    if (bg) set_obj(q, &a->bgcolor, bg);
    if (tc) set_obj(q, &ak(q, self)->color, tc);
    if (ph) set_obj(q, &ak(q, self)->placeholder, ph);
    ak(q, self)->draws_bg = draws;
    RET(self);
}
static void tfc_drawWithFrame(qd_t *q)
{
    uint32_t self = SELF, view = ARG(4);
    ak_t *a = ak(q, self);
    double x = wf(ARG(0)), y = wf(ARG(1)), w = wf(ARG(2)), h = wf(ARG(3));
    if (a->draws_bg || a->bezeled) {
        if (a->bgcolor) fill_color(q, a->bgcolor, x, y, w, h);
        else fill_rgba(q, 1, 1, 1, 1, x, y, w, h);
    }
    if (a->bezeled) { frame_rgba(q, .55, .55, .55, x, y, w, h); fill_rgba(q, .75, .75, .75, 1, x + 1, flipped_now() ? y + 1 : y + h - 2, w - 2, 1); }
    else if (a->bordered) frame_rgba(q, 0, 0, 0, x, y, w, h);
    double in = a->bezeled || a->bordered ? 3 : 0;
    float col[4];
    cell_text_color(q, a, col);
    uint32_t s = cell_string(q, self);
    a = ak(q, self);
    const char *t = S(q, s);
    char *bul = NULL;
    if (a->secure && *t) {
        size_t n = 0;
        for (const char *p = t; *p; p++) if ((*p & 0xC0) != 0x80) n++;
        bul = malloc(n * 3 + 1);
        for (size_t i = 0; i < n; i++) memcpy(bul + 3 * i, "\xE2\x80\xA2", 3);
        bul[n * 3] = 0;
        t = bul;
    }
    if (!*t && a->placeholder) { t = S(q, a->placeholder); col[0] = col[1] = col[2] = .6f; }
    double lead = a->search ? 18 : 0;
    text_in_rect(q, t, x + in + 1 + lead, y, w - 2 * in - 2 - lead, h, a->font, col, natural_align(a->align));
    /* the insertion point at the end of the text while the field is being edited */
    ak_t *va = view ? akx(view) : NULL;
    if (va && va->window && ak(q, va->window)->first == view && a->editable && key_win == va->window) {
        double tw = a->secure || !*S(q, cell_string(q, self)) ? (bul ? text_width(q, bul, a->font) : 0) : text_width(q, S(q, cell_string(q, self)), a->font);
        double lh = font_size(q, a->font) * 1.2;
        fill_rgba(q, 0, 0, 0, 1, x + in + 1 + lead + tw + 1, y + (h - lh) / 2, 1, lh);
    }
    free(bul);
}
static void tfc_setBezelStyle(qd_t *q) { (void)q; }
static void tfc_bezelStyle(qd_t *q) { RET(0); }
static const qd_objc_method_t m_NSTextFieldCell[] = {
    { "-initTextCell:", tfc_initTextCell }, { "-init", tfc_initTextCell }, { "-initWithCoder:", tfc_initWithCoder },
    { "-drawWithFrame:inView:", tfc_drawWithFrame }, { "-setBezelStyle:", tfc_setBezelStyle }, { "-bezelStyle", tfc_bezelStyle },
    { "-setWantsNotificationForMarkedText:", noop }, { "-allowedInputSourceLocales", nil_ret },
    { "-setAllowedInputSourceLocales:", noop }, { "-fieldEditorForView:", nil_ret },
    { NULL }
};
static void tfsc_initTextCell(qd_t *q) { tfc_initTextCell(q); ak(q, SELF)->secure = 1; }
static void tfsc_initWithCoder(qd_t *q) { tfc_initWithCoder(q); ak(q, SELF)->secure = 1; }
static const qd_objc_method_t m_NSSecureTextFieldCell[] = {
    { "-initTextCell:", tfsc_initTextCell }, { "-initWithCoder:", tfsc_initWithCoder }, { "-setEchosBullets:", noop },
    { "-echosBullets", yes_ret },
    { NULL }
};
/* search field cell: the search and cancel buttons are plain button cells */
static void sfc_initTextCell(qd_t *q) { tfc_initTextCell(q); ak_t *a = ak(q, SELF); a->search = 1; a->bezeled = 1; a->editable = 1; }
static void sfc_initWithCoder(qd_t *q)
{
    uint32_t self = SELF;
    tfc_initWithCoder(q);
    ak_t *a = ak(q, self);
    a->search = 1;
    a->editable = 1;
    RET(self);
}
static uint32_t sfc_button(qd_t *q, uint32_t self, int which)
{
    ak_t *a = ak(q, self);
    uint32_t *slot = &a->extra[which];
    if (!*slot) {
        uint32_t b = send0(q, send0(q, C(q, "NSButtonCell"), "alloc"), "init");
        ak(q, b)->transparent = 1;
        ak(q, self)->extra[which] = b;
    }
    return ak(q, self)->extra[which];
}
static void sfc_searchButton(qd_t *q) { RET(sfc_button(q, SELF, 0)); }
static void sfc_cancelButton(qd_t *q) { RET(sfc_button(q, SELF, 1)); }
static void sfc_setSearchButton(qd_t *q) { set_obj(q, &ak(q, SELF)->extra[0], ARG(0)); }
static void sfc_setCancelButton(qd_t *q) { set_obj(q, &ak(q, SELF)->extra[1], ARG(0)); }
static void sfc_recents(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!a->items) a->items = arr_new(q);
    RET(a->items);
}
static void sfc_setRecents(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t n = send1(q, send0(q, C(q, "NSMutableArray"), "alloc"), "initWithArray:", ARG(0));
    release(q, a->items);
    ak(q, SELF)->items = n;
}
static void sfc_textRect(qd_t *q)
{
    double x = wf(ARG_ST(0)), y = wf(ARG_ST(1)), w = wf(ARG_ST(2)), h = wf(ARG_ST(3));
    put_rect(q, A(0), x + 20, y, w - 40 > 0 ? w - 40 : 0, h);
}
static void sfc_buttonRect(qd_t *q)
{
    double x = wf(ARG_ST(0)), y = wf(ARG_ST(1)), h = wf(ARG_ST(3));
    put_rect(q, A(0), x + 3, y, 16, h);
}
static void sfc_cancelRect(qd_t *q)
{
    double x = wf(ARG_ST(0)), y = wf(ARG_ST(1)), w = wf(ARG_ST(2)), h = wf(ARG_ST(3));
    put_rect(q, A(0), x + w - 19, y, 16, h);
}
static void sfc_searchMenu(qd_t *q) { RET(ak(q, SELF)->menu); }
static void sfc_setSearchMenu(qd_t *q) { set_obj(q, &ak(q, SELF)->menu, ARG(0)); }
static const qd_objc_method_t m_NSSearchFieldCell[] = {
    { "-initTextCell:", sfc_initTextCell }, { "-init", sfc_initTextCell }, { "-initWithCoder:", sfc_initWithCoder },
    { "-searchButtonCell", sfc_searchButton }, { "-cancelButtonCell", sfc_cancelButton },
    { "-setSearchButtonCell:", sfc_setSearchButton }, { "-setCancelButtonCell:", sfc_setCancelButton },
    { "-resetSearchButtonCell", noop }, { "-resetCancelButtonCell", noop }, { "-recentSearches", sfc_recents },
    { "-setRecentSearches:", sfc_setRecents }, { "-recentsAutosaveName", nil_ret }, { "-setRecentsAutosaveName:", noop },
    { "-maximumRecents", nil_ret }, { "-setMaximumRecents:", noop }, { "-sendsWholeSearchString", nil_ret },
    { "-setSendsWholeSearchString:", noop }, { "-sendsSearchStringImmediately", nil_ret },
    { "-setSendsSearchStringImmediately:", noop }, { "-searchMenuTemplate", sfc_searchMenu },
    { "-setSearchMenuTemplate:", sfc_setSearchMenu }, { "-searchTextRectForBounds:", sfc_textRect },
    { "-searchButtonRectForBounds:", sfc_buttonRect }, { "-cancelButtonRectForBounds:", sfc_cancelRect },
    { NULL }
};

static void tfc_cellClass(qd_t *q) { RET(C(q, "NSTextFieldCell")); }
static void tf_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    v_initWithFrame(q);
    uint32_t cell = send1(q, send0(q, send0(q, qd_r32(q, self), "cellClass"), "alloc"), "initTextCell:", str(q, ""));
    ak_t *c = ak(q, cell);
    c->editable = c->selectable = c->bezeled = c->draws_bg = 1;
    ctl_set_cell(q, self, cell);
    release(q, cell);
    RET(self);
}
static void tf_delegate(qd_t *q) { RET(ak(q, SELF)->mdelegate); }
static void tf_setDelegate(qd_t *q) { ak(q, SELF)->mdelegate = ARG(0); }
static void tf_acceptsFirstResponder(qd_t *q)
{
    uint32_t c = ctl_cell(q, SELF);
    RET(c && !ak(q, c)->disabled && !ak(q, c)->refuses_first && (ak(q, c)->editable || ak(q, c)->selectable));
}
static void tf_becomeFirstResponder(qd_t *q)
{
    uint32_t self = SELF, d = ak(q, self)->mdelegate;
    dirty(q, self);
    if (d && responds(q, d, "controlTextDidBeginEditing:")) {
        uint32_t n = qd_ns_notification(q, str(q, "NSControlTextDidBeginEditingNotification"), self, 0);
        send1(q, d, "controlTextDidBeginEditing:", n);
    }
    RET(1);
}
static void tf_resignFirstResponder(qd_t *q) { dirty(q, SELF); RET(1); }
static void tf_text_changed(qd_t *q, uint32_t self)
{
    uint32_t d = ak(q, self)->mdelegate;
    uint32_t n = qd_ns_notification(q, str(q, "NSControlTextDidChangeNotification"), self, 0);
    qd_objc_send1(q, qd_ns_default_center(q), "postNotification:", n);
    if (d && responds(q, d, "controlTextDidChange:")) send1(q, d, "controlTextDidChange:", n);
    dirty(q, self);
}
/* typing into a field: characters are appended, delete removes the last one, return ends the editing */
static void tf_keyDown(qd_t *q)
{
    uint32_t self = SELF, e = ARG(0), cell = ctl_cell(q, self);
    if (!cell || !ak(q, cell)->editable) { RET(0); return; }
    const char *chars = S(q, send0(q, e, "characters"));
    uint32_t mods = qd_r32(q, e + EV_MODS);
    if (mods & 0x100000u) {                 /* command keys go to the menus */
        uint32_t w = ak(q, self)->window;
        if (w) send1(q, nsapp, "sendEvent:", e);
        return;
    }
    char *cur = strdup(S(q, cell_string(q, cell)));
    size_t len = strlen(cur);
    int changed = 0;
    unsigned char c0 = (unsigned char)chars[0];
    if (c0 == 0x7F || c0 == 8) {
        if (len) { size_t k = len - 1; while (k && (cur[k] & 0xC0) == 0x80) k--; cur[k] = 0; changed = 1; }
    } else if (c0 == 13 || c0 == 3) {
        free(cur);
        uint32_t d = ak(q, self)->mdelegate;
        uint32_t n = qd_ns_notification(q, str(q, "NSControlTextDidEndEditingNotification"), self, 0);
        if (d && responds(q, d, "controlTextDidEndEditing:")) send1(q, d, "controlTextDidEndEditing:", n);
        ak_t *ca = ak(q, cell);
        if (ca->action) send_action(q, ca->action, ca->target, self);
        return;
    } else if (c0 == 9) {
        free(cur);
        uint32_t w = ak(q, self)->window, nk = ak(q, self)->next_key;
        if (w && nk) send1(q, w, "makeFirstResponder:", nk);
        return;
    } else if (c0 == 27) {
        uint32_t d = ak(q, self)->mdelegate;
        if (d && responds(q, d, "control:textView:doCommandBySelector:")) {
            uint32_t a3[3] = { self, 0, qd_objc_sel(q, "cancelOperation:") };
            qd_objc_send(q, d, "control:textView:doCommandBySelector:", 3, a3);
        }
    } else if (c0 >= 0x20 && !(c0 >= 0xEF && (unsigned char)chars[1] == 0x9C)) {   /* not the function keys (U+F700..) */
        cur = realloc(cur, len + strlen(chars) + 1);
        strcat(cur, chars);
        changed = 1;
    }
    if (changed) { cell_set_string(q, cell, cur); tf_text_changed(q, self); }
    free(cur);
}
static void tf_selectText(qd_t *q) { uint32_t w = ak(q, SELF)->window; if (w) send1(q, w, "makeFirstResponder:", SELF); }
static void tf_textDidChange(qd_t *q) { tf_text_changed(q, SELF); }
static void tf_mouseDown(qd_t *q)
{
    uint32_t self = SELF, w = ak(q, self)->window;
    if (w && (send0(q, self, "acceptsFirstResponder") & 0xFF)) send1(q, w, "makeFirstResponder:", self);
}
static void tf_isEditable(qd_t *q) { uint32_t c = ctl_cell(q, SELF); RET(c && ak(q, c)->editable); }
static const qd_objc_method_t m_NSTextField[] = {
    { "+cellClass", tfc_cellClass }, { "-initWithFrame:", tf_initWithFrame },
    { "-delegate", tf_delegate }, { "-setDelegate:", tf_setDelegate },
    { "-textColor", ctl_fwd }, { "-setTextColor:", ctl_fwd }, { "-backgroundColor", ctl_fwd }, { "-setBackgroundColor:", ctl_fwd },
    { "-drawsBackground", ctl_fwd }, { "-setDrawsBackground:", ctl_fwd }, { "-isEditable", tf_isEditable },
    { "-setEditable:", ctl_fwd }, { "-isSelectable", ctl_fwd }, { "-setSelectable:", ctl_fwd }, { "-isBordered", ctl_fwd },
    { "-setBordered:", ctl_fwd }, { "-isBezeled", ctl_fwd }, { "-setBezeled:", ctl_fwd }, { "-bezelStyle", ctl_fwd },
    { "-setBezelStyle:", ctl_fwd }, { "-placeholderString", ctl_fwd }, { "-setPlaceholderString:", ctl_fwd },
    { "-placeholderAttributedString", ctl_fwd }, { "-setPlaceholderAttributedString:", ctl_fwd },
    { "-acceptsFirstResponder", tf_acceptsFirstResponder }, { "-becomeFirstResponder", tf_becomeFirstResponder },
    { "-resignFirstResponder", tf_resignFirstResponder }, { "-keyDown:", tf_keyDown }, { "-selectText:", tf_selectText },
    { "-textDidChange:", tf_textDidChange }, { "-textDidBeginEditing:", noop }, { "-textDidEndEditing:", noop },
    { "-textShouldBeginEditing:", yes_ret }, { "-textShouldEndEditing:", yes_ret }, { "-mouseDown:", tf_mouseDown },
    { "-mouseUp:", noop }, { "-setAllowsEditingTextAttributes:", noop }, { "-setImportsGraphics:", noop },
    { "-setTextBaselineOffset:", noop }, { "-setPreferredMaxLayoutWidth:", noop },
    { NULL }
};
static void stfc_cellClass(qd_t *q) { RET(C(q, "NSSecureTextFieldCell")); }
static const qd_objc_method_t m_NSSecureTextField[] = { { "+cellClass", stfc_cellClass }, { NULL } };
static void sfcc_cellClass(qd_t *q) { RET(C(q, "NSSearchFieldCell")); }
static const qd_objc_method_t m_NSSearchField[] = {
    { "+cellClass", sfcc_cellClass }, { "-recentSearches", ctl_fwd }, { "-setRecentSearches:", ctl_fwd },
    { "-recentsAutosaveName", ctl_fwd }, { "-setRecentsAutosaveName:", ctl_fwd },
    { "-searchMenuTemplate", ctl_fwd }, { "-setSearchMenuTemplate:", ctl_fwd },
    { "-sendsWholeSearchString", ctl_fwd }, { "-setSendsWholeSearchString:", ctl_fwd },
    { "-maximumRecents", ctl_fwd }, { "-setMaximumRecents:", ctl_fwd },
    { "-sendsSearchStringImmediately", ctl_fwd }, { "-setSendsSearchStringImmediately:", ctl_fwd },
    { NULL }
};

/* ================= NSImageCell / NSImageView ================= */
static void ic_initImageCell(qd_t *q) { cell_initImageCell(q); }
static void ic_imageScaling(qd_t *q) { RET(ak(q, SELF)->image_pos); }
static void ic_setImageScaling(qd_t *q) { ak(q, SELF)->image_pos = (int)ARG(0); }
static void ic_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    cell_decode(q, self, coder);
    ak_t *a = ak(q, self);
    a->cell_type = 2;
    a->image_pos = (int)dec_int(q, coder, "NSScale");
    RET(self);
}
static void ic_drawWithFrame(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    double x = wf(ARG(0)), y = wf(ARG(1)), w = wf(ARG(2)), h = wf(ARG(3));
    if (a->bezeled) { fill_rgba(q, .97, .97, .97, 1, x, y, w, h); frame_rgba(q, .6, .6, .6, x, y, w, h); }
}
static const qd_objc_method_t m_NSImageCell[] = {
    { "-initImageCell:", ic_initImageCell }, { "-initWithCoder:", ic_initWithCoder },
    { "-imageScaling", ic_imageScaling }, { "-setImageScaling:", ic_setImageScaling }, { "-imageAlignment", nil_ret },
    { "-setImageAlignment:", noop }, { "-imageFrameStyle", nil_ret }, { "-setImageFrameStyle:", noop },
    { "-drawWithFrame:inView:", ic_drawWithFrame },
    { NULL }
};
static void ivc_cellClass(qd_t *q) { RET(C(q, "NSImageCell")); }
static void iv_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    v_initWithFrame(q);
    uint32_t cell = send1(q, send0(q, send0(q, qd_r32(q, self), "cellClass"), "alloc"), "initImageCell:", 0);
    ctl_set_cell(q, self, cell);
    release(q, cell);
    RET(self);
}
static const qd_objc_method_t m_NSImageView[] = {
    { "+cellClass", ivc_cellClass }, { "-initWithFrame:", iv_initWithFrame }, { "-image", ctl_fwd }, { "-setImage:", ctl_fwd },
    { "-imageScaling", ctl_fwd }, { "-setImageScaling:", ctl_fwd }, { "-imageAlignment", nil_ret }, { "-setImageAlignment:", noop },
    { "-imageFrameStyle", nil_ret }, { "-setImageFrameStyle:", noop }, { "-setEditable:", noop }, { "-isEditable", nil_ret },
    { "-setAnimates:", noop }, { "-animates", nil_ret }, { "-setAllowsCutCopyPaste:", noop },
    { NULL }
};

/* ================= NSMenuItemCell / NSPopUpButtonCell / NSPopUpButton ================= */
static uint32_t pop_menu(qd_t *q, uint32_t cell)
{
    ak_t *a = ak(q, cell);
    if (!a->menu) {
        uint32_t m = send1(q, send0(q, C(q, "NSMenu"), "alloc"), "initWithTitle:", str(q, ""));
        ak(q, cell)->menu = m;
    }
    return ak(q, cell)->menu;
}
static uint32_t pop_items(qd_t *q, uint32_t cell) { return send0(q, pop_menu(q, cell), "itemArray"); }
static int pop_count(qd_t *q, uint32_t cell) { return (int)arr_n(q, pop_items(q, cell)); }
static uint32_t pop_item(qd_t *q, uint32_t cell, int i)
{
    uint32_t it = pop_items(q, cell);
    return i >= 0 && (uint32_t)i < arr_n(q, it) ? arr_at(q, it, (uint32_t)i) : 0;
}
static void pop_select(qd_t *q, uint32_t cell, int i)
{
    ak_t *a = ak(q, cell);
    int n = pop_count(q, cell);
    a = ak(q, cell);
    a->sel_index = i < n ? i : -1;
    uint32_t it = pop_item(q, cell, a->sel_index);
    for (int k = 0; k < n; k++) send1(q, pop_item(q, cell, k), "setState:", (uint32_t)(k == i));
    a = ak(q, cell);
    if (!a->pulls_down) cell_set_value(q, cell, it ? send0(q, it, "title") : str(q, ""));
    if (a->control_view) dirty(q, a->control_view);
}
static void pc_initTextCell(qd_t *q)
{
    uint32_t self = SELF;
    bc_initTextCell(q);
    ak_t *a = ak(q, self);
    a->align = 0;
    a->pulls_down = (int)(ARG(1) & 0xFF);
    a->sel_index = -1;
    pop_menu(q, self);
    RET(self);
}
static void pc_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    bc_initWithCoder(q);
    ak_t *a = ak(q, self);
    a->button_type = 7;
    a->align = 0;
    a->pulls_down = dec_bool(q, coder, "NSPullDown");
    a->sel_index = dec_has(q, coder, "NSSelectedIndex") ? (int)dec_int(q, coder, "NSSelectedIndex") : -1;
    uint32_t menu = dec_obj(q, coder, "NSMenu");
    if (menu) set_obj(q, &ak(q, self)->menu, menu);
    pop_menu(q, self);
    int sel = ak(q, self)->sel_index;
    if (sel >= 0) pop_select(q, self, sel);
    RET(self);
}
static void pc_addItemWithTitle(qd_t *q)
{
    uint32_t self = SELF, t = ARG(0);
    uint32_t a3[3] = { t, 0, str(q, "") };
    qd_objc_send(q, pop_menu(q, self), "addItemWithTitle:action:keyEquivalent:", 3, a3);
    if (ak(q, self)->sel_index < 0 && !ak(q, self)->pulls_down) pop_select(q, self, 0);
}
static void pc_addItemsWithTitles(qd_t *q)
{
    uint32_t self = SELF, arr = ARG(0);
    for (uint32_t i = 0, n = arr_n(q, arr); i < n; i++) {
        uint32_t a3[3] = { arr_at(q, arr, i), 0, str(q, "") };
        qd_objc_send(q, pop_menu(q, self), "addItemWithTitle:action:keyEquivalent:", 3, a3);
    }
    if (ak(q, self)->sel_index < 0 && !ak(q, self)->pulls_down && pop_count(q, self)) pop_select(q, self, 0);
}
static void pc_insertItem(qd_t *q)
{
    uint32_t self = SELF;
    uint32_t a4[4] = { ARG(0), 0, str(q, ""), ARG(1) };
    qd_objc_send(q, pop_menu(q, self), "insertItemWithTitle:action:keyEquivalent:atIndex:", 4, a4);
}
static void pc_removeAll(qd_t *q)
{
    uint32_t self = SELF, m = pop_menu(q, self);
    while (pop_count(q, self)) send1(q, m, "removeItemAtIndex:", 0);
    ak(q, self)->sel_index = -1;
    cell_set_value(q, self, str(q, ""));
}
static void pc_removeAt(qd_t *q) { send1(q, pop_menu(q, SELF), "removeItemAtIndex:", ARG(0)); }
static void pc_removeTitle(qd_t *q)
{
    uint32_t self = SELF;
    for (int i = 0, n = pop_count(q, self); i < n; i++)
        if (!strcmp(S(q, send0(q, pop_item(q, self, i), "title")), S(q, ARG(0)))) { send1(q, pop_menu(q, self), "removeItemAtIndex:", (uint32_t)i); return; }
}
static void pc_itemArray(qd_t *q) { RET(pop_items(q, SELF)); }
static void pc_numberOfItems(qd_t *q) { RET((uint32_t)pop_count(q, SELF)); }
static void pc_itemAtIndex(qd_t *q) { RET(pop_item(q, SELF, (int)ARG(0))); }
static int pc_find(qd_t *q, uint32_t self, const char *what, uint32_t key)
{
    for (int i = 0, n = pop_count(q, self); i < n; i++) {
        uint32_t it = pop_item(q, self, i);
        if (!strcmp(what, "title") && !strcmp(S(q, send0(q, it, "title")), S(q, key))) return i;
        if (!strcmp(what, "tag") && (int)send0(q, it, "tag") == (int)key) return i;
        if (!strcmp(what, "rep") && send0(q, it, "representedObject") == key) return i;
        if (!strcmp(what, "item") && it == key) return i;
    }
    return -1;
}
static void pc_indexOfTitle(qd_t *q) { RET((uint32_t)pc_find(q, SELF, "title", ARG(0))); }
static void pc_indexOfTag(qd_t *q) { RET((uint32_t)pc_find(q, SELF, "tag", ARG(0))); }
static void pc_indexOfRep(qd_t *q) { RET((uint32_t)pc_find(q, SELF, "rep", ARG(0))); }
static void pc_indexOfItem(qd_t *q) { RET((uint32_t)pc_find(q, SELF, "item", ARG(0))); }
static void pc_itemWithTitle(qd_t *q) { RET(pop_item(q, SELF, pc_find(q, SELF, "title", ARG(0)))); }
static void pc_selectIndex(qd_t *q) { pop_select(q, SELF, (int)ARG(0)); }
static void pc_selectItem(qd_t *q) { pop_select(q, SELF, pc_find(q, SELF, "item", ARG(0))); }
static void pc_selectTitle(qd_t *q) { pop_select(q, SELF, pc_find(q, SELF, "title", ARG(0))); }
static void pc_selectTag(qd_t *q) { int i = pc_find(q, SELF, "tag", ARG(0)); pop_select(q, SELF, i); RET(i >= 0); }
static void pc_indexOfSelected(qd_t *q) { RET((uint32_t)ak(q, SELF)->sel_index); }
static void pc_selectedItem(qd_t *q) { RET(pop_item(q, SELF, ak(q, SELF)->sel_index)); }
static void pc_titleOfSelected(qd_t *q) { uint32_t it = pop_item(q, SELF, ak(q, SELF)->sel_index); RET(it ? send0(q, it, "title") : 0); }
static void pc_itemTitles(qd_t *q)
{
    uint32_t r = ar(q, arr_new(q));
    for (int i = 0, n = pop_count(q, SELF); i < n; i++) send1(q, r, "addObject:", send0(q, pop_item(q, SELF, i), "title"));
    RET(r);
}
static void pc_lastItem(qd_t *q) { RET(pop_item(q, SELF, pop_count(q, SELF) - 1)); }
static void pc_menu(qd_t *q) { RET(pop_menu(q, SELF)); }
static void pc_setMenu(qd_t *q) { set_obj(q, &ak(q, SELF)->menu, ARG(0)); }
static void pc_pullsDown(qd_t *q) { RET(ak(q, SELF)->pulls_down); }
static void pc_setPullsDown(qd_t *q) { ak(q, SELF)->pulls_down = ARG(0) & 0xFF; }
static void pc_synchronize(qd_t *q) { pop_select(q, SELF, ak(q, SELF)->sel_index); }
/* a click picks the next item (there is no pop-up menu on screen yet) */
static void pc_performClick(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    int n = pop_count(q, self);
    if (a->disabled || !n) return;
    if (!a->pulls_down) pop_select(q, self, (ak(q, self)->sel_index + 1) % n);
    a = ak(q, self);
    uint32_t it = pop_item(q, self, a->sel_index);
    uint32_t act = it ? send0(q, it, "action") : 0, tgt = it ? send0(q, it, "target") : 0;
    if (act) send_action(q, act, tgt, it);
    a = ak(q, self);
    if (a->action) send_action(q, a->action, a->target, a->control_view ? a->control_view : self);
}
static void pc_drawWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    double x = wf(ARG(0)), y = wf(ARG(1)), w = wf(ARG(2)), h = wf(ARG(3));
    fill_rgba(q, .96, .96, .96, 1, x + 1, y + 1, w - 2, h - 2);
    frame_rgba(q, .55, .55, .55, x, y, w, h);
    fill_rgba(q, .3, .45, .8, 1, x + w - 18, y + 1, 17, h - 2);
    float col[4];
    cell_text_color(q, a, col);
    uint32_t t = cell_string(q, self);
    a = ak(q, self);
    text_in_rect(q, S(q, t), x + 8, y, w - 30, h, a->font, col, 0);
}
static const qd_objc_method_t m_NSMenuItemCell[] = {
    { "-menuItem", cell_represented }, { "-setMenuItem:", cell_setRepresented }, { "-needsSizing", nil_ret },
    { "-setNeedsSizing:", noop }, { "-calcSize", noop }, { "-needsDisplay", nil_ret }, { "-setNeedsDisplay:", noop },
    { NULL }
};
static const qd_objc_method_t m_NSPopUpButtonCell[] = {
    { "-initTextCell:pullsDown:", pc_initTextCell }, { "-initTextCell:", pc_initTextCell }, { "-initWithCoder:", pc_initWithCoder },
    { "-addItemWithTitle:", pc_addItemWithTitle }, { "-addItemsWithTitles:", pc_addItemsWithTitles },
    { "-insertItemWithTitle:atIndex:", pc_insertItem }, { "-removeAllItems", pc_removeAll }, { "-removeItemAtIndex:", pc_removeAt },
    { "-removeItemWithTitle:", pc_removeTitle }, { "-itemArray", pc_itemArray }, { "-numberOfItems", pc_numberOfItems },
    { "-itemAtIndex:", pc_itemAtIndex }, { "-indexOfItemWithTitle:", pc_indexOfTitle }, { "-indexOfItemWithTag:", pc_indexOfTag },
    { "-indexOfItemWithRepresentedObject:", pc_indexOfRep }, { "-indexOfItem:", pc_indexOfItem },
    { "-itemWithTitle:", pc_itemWithTitle }, { "-selectItemAtIndex:", pc_selectIndex }, { "-selectItem:", pc_selectItem },
    { "-selectItemWithTitle:", pc_selectTitle }, { "-selectItemWithTag:", pc_selectTag },
    { "-indexOfSelectedItem", pc_indexOfSelected }, { "-selectedItem", pc_selectedItem },
    { "-titleOfSelectedItem", pc_titleOfSelected }, { "-itemTitles", pc_itemTitles }, { "-itemTitleAtIndex:", pc_itemAtIndex },
    { "-lastItem", pc_lastItem }, { "-menu", pc_menu }, { "-setMenu:", pc_setMenu }, { "-pullsDown", pc_pullsDown },
    { "-setPullsDown:", pc_setPullsDown }, { "-synchronizeTitleAndSelectedItem", pc_synchronize },
    { "-setAutoenablesItems:", noop }, { "-autoenablesItems", yes_ret }, { "-setPreferredEdge:", noop },
    { "-preferredEdge", nil_ret }, { "-setUsesItemFromMenu:", noop }, { "-usesItemFromMenu", yes_ret },
    { "-setAltersStateOfSelectedItem:", noop }, { "-setArrowPosition:", noop }, { "-arrowPosition", nil_ret },
    { "-performClick:", pc_performClick }, { "-drawWithFrame:inView:", pc_drawWithFrame },
    { "-attachPopUpWithFrame:inView:", noop }, { "-dismissPopUp", noop },
    { NULL }
};
static void popc_cellClass(qd_t *q) { RET(C(q, "NSPopUpButtonCell")); }
static void pop_initWithFrame(qd_t *q)    /* -initWithFrame:pullsDown: and -initWithFrame: */
{
    uint32_t self = SELF;
    int pd = !strcmp(sel_name(q, A(1)), "initWithFrame:pullsDown:") ? (int)(ARG(4) & 0xFF) : 0;
    v_initWithFrame(q);
    uint32_t a2[2] = { str(q, ""), (uint32_t)pd };
    uint32_t cell = qd_objc_send(q, send0(q, send0(q, qd_r32(q, self), "cellClass"), "alloc"), "initTextCell:pullsDown:", 2, a2);
    ctl_set_cell(q, self, cell);
    release(q, cell);
    RET(self);
}
static const qd_objc_method_t m_NSPopUpButton[] = {
    { "+cellClass", popc_cellClass }, { "-initWithFrame:", pop_initWithFrame }, { "-initWithFrame:pullsDown:", pop_initWithFrame },
    { "-addItemWithTitle:", ctl_fwd }, { "-addItemsWithTitles:", ctl_fwd }, { "-insertItemWithTitle:atIndex:", ctl_fwd },
    { "-removeAllItems", ctl_fwd }, { "-removeItemAtIndex:", ctl_fwd }, { "-removeItemWithTitle:", ctl_fwd },
    { "-itemArray", ctl_fwd }, { "-numberOfItems", ctl_fwd }, { "-itemAtIndex:", ctl_fwd }, { "-indexOfItemWithTitle:", ctl_fwd },
    { "-indexOfItemWithTag:", ctl_fwd }, { "-indexOfItemWithRepresentedObject:", ctl_fwd }, { "-indexOfItem:", ctl_fwd },
    { "-itemWithTitle:", ctl_fwd }, { "-selectItemAtIndex:", ctl_fwd }, { "-selectItem:", ctl_fwd },
    { "-selectItemWithTitle:", ctl_fwd }, { "-selectItemWithTag:", ctl_fwd }, { "-indexOfSelectedItem", ctl_fwd },
    { "-selectedItem", ctl_fwd }, { "-titleOfSelectedItem", ctl_fwd }, { "-itemTitles", ctl_fwd },
    { "-lastItem", ctl_fwd }, { "-menu", ctl_fwd }, { "-setMenu:", ctl_fwd }, { "-pullsDown", ctl_fwd },
    { "-setPullsDown:", ctl_fwd }, { "-synchronizeTitleAndSelectedItem", ctl_fwd }, { "-setAutoenablesItems:", noop },
    { "-autoenablesItems", yes_ret }, { "-setPreferredEdge:", noop }, { "-preferredEdge", nil_ret },
    { NULL }
};

/* ================= NSSliderCell / NSSlider ================= */
static void sl_defaults(qd_t *q, uint32_t c) { ak_t *a = ak(q, c); a->dmin = 0; a->dmax = 1; }
static void slc_init(qd_t *q) { uint32_t self = SELF; cell_defaults(q, self); sl_defaults(q, self); ak(q, self)->font = retain(q, default_font(q, 13)); RET(self); }
static void slc_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    cell_decode(q, self, coder);
    ak_t *a = ak(q, self);
    a->dmin = dec_dbl(q, coder, "NSMinValue");
    a->dmax = dec_dbl(q, coder, "NSMaxValue");
    double v = dec_dbl(q, coder, "NSValue");
    a = ak(q, self);
    if (a->dmax <= a->dmin) a->dmax = a->dmin + 1;
    a->dvalue = v;
    RET(self);
}
static void slc_min(qd_t *q) { qd_fret(q, ak(q, SELF)->dmin); }
static void slc_max(qd_t *q) { qd_fret(q, ak(q, SELF)->dmax); }
static void slc_setMin(qd_t *q) { ak(q, SELF)->dmin = qd_farg(q, 0); }
static void slc_setMax(qd_t *q) { ak(q, SELF)->dmax = qd_farg(q, 0); }
static void slc_drawWithFrame(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    double x = wf(ARG(0)), y = wf(ARG(1)), w = wf(ARG(2)), h = wf(ARG(3));
    double f = a->dmax > a->dmin ? (a->dvalue - a->dmin) / (a->dmax - a->dmin) : 0;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    if (w >= h) {
        fill_rgba(q, .7, .7, .7, 1, x + 4, y + h / 2 - 2, w - 8, 4);
        fill_rgba(q, .95, .95, .95, 1, x + 4 + f * (w - 16), y + h / 2 - 6, 8, 12);
        frame_rgba(q, .45, .45, .45, x + 4 + f * (w - 16), y + h / 2 - 6, 8, 12);
    } else {
        fill_rgba(q, .7, .7, .7, 1, x + w / 2 - 2, y + 4, 4, h - 8);
        fill_rgba(q, .95, .95, .95, 1, x + w / 2 - 6, y + 4 + f * (h - 16), 12, 8);
        frame_rgba(q, .45, .45, .45, x + w / 2 - 6, y + 4 + f * (h - 16), 12, 8);
    }
}
static const qd_objc_method_t m_NSSliderCell[] = {
    { "-init", slc_init }, { "-initTextCell:", slc_init }, { "-initWithCoder:", slc_initWithCoder },
    { "-minValue", slc_min }, { "-maxValue", slc_max }, { "-setMinValue:", slc_setMin }, { "-setMaxValue:", slc_setMax },
    { "-drawWithFrame:inView:", slc_drawWithFrame }, { "-setNumberOfTickMarks:", noop }, { "-numberOfTickMarks", nil_ret },
    { "-setAllowsTickMarkValuesOnly:", noop }, { "-setTickMarkPosition:", noop }, { "-setSliderType:", noop },
    { "-isVertical", nil_ret }, { "-knobThickness", zero_f }, { "-setAltIncrementValue:", noop },
    { NULL }
};
static void slic_cellClass(qd_t *q) { RET(C(q, "NSSliderCell")); }
static void sli_track(qd_t *q, uint32_t self, uint32_t e)
{
    uint32_t cell = ctl_cell(q, self);
    if (!cell) return;
    ak_t *a = ak(q, self), *c = ak(q, cell);
    double x, y;
    pt_in_view(q, self, e, &x, &y);
    double f = a->b[2] >= a->b[3] ? (x - a->b[0] - 8) / (a->b[2] - 16) : (y - a->b[1] - 8) / (a->b[3] - 16);
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    cell_set_double(q, cell, c->dmin + f * (c->dmax - c->dmin));
    dirty(q, self);
    c = ak(q, cell);
    if (c->action) send_action(q, c->action, c->target, self);
}
static void sli_mouseDown(qd_t *q) { sli_track(q, SELF, ARG(0)); }
static void sli_mouseDragged(qd_t *q) { sli_track(q, SELF, ARG(0)); }
static void ctl_fwd_min(qd_t *q) { uint32_t c = ctl_cell(q, SELF); qd_fret(q, c ? ak(q, c)->dmin : 0); }
static void ctl_fwd_max(qd_t *q) { uint32_t c = ctl_cell(q, SELF); qd_fret(q, c ? ak(q, c)->dmax : 1); }
static void ctl_set_min(qd_t *q) { uint32_t c = ctl_cell(q, SELF); if (c) ak(q, c)->dmin = qd_farg(q, 0); }
static void ctl_set_max(qd_t *q) { uint32_t c = ctl_cell(q, SELF); if (c) ak(q, c)->dmax = qd_farg(q, 0); }
static const qd_objc_method_t m_NSSlider[] = {
    { "+cellClass", slic_cellClass }, { "-minValue", ctl_fwd_min }, { "-maxValue", ctl_fwd_max }, { "-setMinValue:", ctl_set_min },
    { "-setMaxValue:", ctl_set_max }, { "-mouseDown:", sli_mouseDown }, { "-mouseDragged:", sli_mouseDragged },
    { "-mouseUp:", noop }, { "-setNumberOfTickMarks:", noop }, { "-setAllowsTickMarkValuesOnly:", noop },
    { "-isVertical", nil_ret }, { "-acceptsFirstMouse:", yes_ret },
    { NULL }
};

/* ================= NSProgressIndicator ================= */
static void pi_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    v_initWithFrame(q);
    ak_t *a = ak(q, self);
    a->dmin = 0; a->dmax = 100; a->dvalue = 0; a->indeterminate = 1; a->displayed_stopped = 1;
    RET(self);
}
static void pi_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    double mn = dec_dbl(q, coder, "NSMinValue"), mx = dec_dbl(q, coder, "NSMaxValue");
    uint32_t fl = dec_int(q, coder, "NSpiFlags");
    ak_t *a = ak(q, self);
    a->dmin = mn; a->dmax = mx > mn ? mx : mn + 100;
    a->indeterminate = (fl & 2) != 0;
    a->spinning = (fl & 0x1000) != 0;
    a->displayed_stopped = !(fl & 0x2000);
    RET(self);
}
static void pi_dvalue(qd_t *q) { qd_fret(q, ak(q, SELF)->dvalue); }
static void pi_setDvalue(qd_t *q) { ak(q, SELF)->dvalue = qd_farg(q, 0); dirty(q, SELF); }
static void pi_incrementBy(qd_t *q) { ak(q, SELF)->dvalue += qd_farg(q, 0); dirty(q, SELF); }
static void pi_min(qd_t *q) { qd_fret(q, ak(q, SELF)->dmin); }
static void pi_max(qd_t *q) { qd_fret(q, ak(q, SELF)->dmax); }
static void pi_setMin(qd_t *q) { ak(q, SELF)->dmin = qd_farg(q, 0); }
static void pi_setMax(qd_t *q) { ak(q, SELF)->dmax = qd_farg(q, 0); }
static void pi_isIndeterminate(qd_t *q) { RET(ak(q, SELF)->indeterminate); }
static void pi_setIndeterminate(qd_t *q) { ak(q, SELF)->indeterminate = ARG(0) & 0xFF; dirty(q, SELF); }
static void pi_start(qd_t *q) { ak(q, SELF)->animating = 1; dirty(q, SELF); }
static void pi_stop(qd_t *q) { ak(q, SELF)->animating = 0; dirty(q, SELF); }
static void pi_style(qd_t *q) { RET(ak(q, SELF)->spinning); }
static void pi_setStyle(qd_t *q) { ak(q, SELF)->spinning = (int)ARG(0); }
static void pi_displayedStopped(qd_t *q) { RET(ak(q, SELF)->displayed_stopped); }
static void pi_setDisplayedStopped(qd_t *q) { ak(q, SELF)->displayed_stopped = ARG(0) & 0xFF; }
static void pi_drawRect(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    double x = a->b[0], y = a->b[1], w = a->b[2], h = a->b[3];
    if (a->spinning) {
        if (!a->animating && !a->displayed_stopped) return;
        if (a->animating) for (int i = 0; i < 3; i++) fill_rgba(q, .4, .4, .4, 1, x + w / 2 - 1, y + h / 2 - 1, 2, 2);
        return;
    }
    fill_rgba(q, .88, .88, .88, 1, x, y + h / 2 - 5, w, 10);
    frame_rgba(q, .55, .55, .55, x, y + h / 2 - 5, w, 10);
    double f = a->indeterminate ? (a->animating ? 1 : 0) : (a->dmax > a->dmin ? (a->dvalue - a->dmin) / (a->dmax - a->dmin) : 0);
    if (f > 1) f = 1;
    if (f > 0) fill_rgba(q, .3, .5, .9, 1, x + 1, y + h / 2 - 4, (w - 2) * f, 8);
}
static const qd_objc_method_t m_NSProgressIndicator[] = {
    { "-initWithFrame:", pi_initWithFrame }, { "-initWithCoder:", pi_initWithCoder }, { "-doubleValue", pi_dvalue },
    { "-setDoubleValue:", pi_setDvalue }, { "-incrementBy:", pi_incrementBy }, { "-minValue", pi_min }, { "-maxValue", pi_max },
    { "-setMinValue:", pi_setMin }, { "-setMaxValue:", pi_setMax }, { "-isIndeterminate", pi_isIndeterminate },
    { "-setIndeterminate:", pi_setIndeterminate }, { "-startAnimation:", pi_start }, { "-stopAnimation:", pi_stop },
    { "-animate:", noop }, { "-style", pi_style }, { "-setStyle:", pi_setStyle }, { "-isDisplayedWhenStopped", pi_displayedStopped },
    { "-setDisplayedWhenStopped:", pi_setDisplayedStopped }, { "-setUsesThreadedAnimation:", noop },
    { "-usesThreadedAnimation", nil_ret }, { "-setControlSize:", noop }, { "-controlSize", nil_ret }, { "-setControlTint:", noop },
    { "-setBezeled:", noop }, { "-isBezeled", yes_ret }, { "-setAnimationDelay:", noop }, { "-sizeToFit", noop },
    { "-drawRect:", pi_drawRect },
    { NULL }
};

/* ================= NSBox ================= */
static uint32_t box_content(qd_t *q, uint32_t self)
{
    ak_t *a = ak(q, self);
    return arr_n(q, a->subviews) ? arr_at(q, a->subviews, 0) : 0;
}
static void box_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    v_initWithFrame(q);
    ak_t *a = ak(q, self);
    uint32_t r[4] = { fw(5), fw(5), fw(a->f[2] - 10 > 0 ? a->f[2] - 10 : 0), fw(a->f[3] - 25 > 0 ? a->f[3] - 25 : 0) };
    uint32_t cv = qd_objc_send(q, send0(q, C(q, "NSView"), "alloc"), "initWithFrame:", 4, r);
    ak(q, cv)->autoresize = 18;
    view_add(q, self, cv, 1, 0);
    release(q, cv);
    set_obj(q, &ak(q, self)->label, str(q, "Title"));
    RET(self);
}
static void box_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    uint32_t tc = dec_obj(q, coder, "NSTitleCell"), cv = dec_obj(q, coder, "NSContentView");
    ak_t *a = ak(q, self);
    a->box_type = (int)dec_int(q, coder, "NSBoxType");
    a = ak(q, self);
    a->border_type = (int)dec_int(q, coder, "NSBorderType");
    a = ak(q, self);
    a->title_pos = (int)dec_int(q, coder, "NSTitlePosition");
    a = ak(q, self);
    a->transparent = dec_bool(q, coder, "NSTransparent");
    if (tc) set_obj(q, &ak(q, self)->label, cell_string(q, tc));
    if (cv && ak(q, cv)->superview != self) view_add(q, self, cv, 1, 0);
    RET(self);
}
static void box_title(qd_t *q) { uint32_t t = ak(q, SELF)->label; RET(t ? t : str(q, "")); }
static void box_setTitle(qd_t *q) { set_obj(q, &ak(q, SELF)->label, ARG(0)); dirty(q, SELF); }
static void box_contentView(qd_t *q) { RET(box_content(q, SELF)); }
static void box_setContentView(qd_t *q)
{
    uint32_t self = SELF, old = box_content(q, self), nv = ARG(0);
    if (old == nv) return;
    if (old) {
        ak_t *o = ak(q, old);
        if (nv) { uint32_t r[4] = { fw(o->f[0]), fw(o->f[1]), fw(o->f[2]), fw(o->f[3]) }; qd_objc_send(q, nv, "setFrame:", 4, r); }
        view_remove(q, old);
    }
    if (nv) view_add(q, self, nv, 1, 0);
}
static void box_type(qd_t *q) { RET(ak(q, SELF)->box_type); }
static void box_setType(qd_t *q) { ak(q, SELF)->box_type = (int)ARG(0); dirty(q, SELF); }
static void box_borderType(qd_t *q) { RET(ak(q, SELF)->border_type); }
static void box_setBorderType(qd_t *q) { ak(q, SELF)->border_type = (int)ARG(0); dirty(q, SELF); }
static void box_titlePosition(qd_t *q) { RET(ak(q, SELF)->title_pos); }
static void box_setTitlePosition(qd_t *q) { ak(q, SELF)->title_pos = (int)ARG(0); }
static void box_margins(qd_t *q) { put_pt(q, A(0), 5, 5); }
static void box_drawRect(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (a->transparent || a->box_type == 4) return;
    double x = a->b[0], y = a->b[1], w = a->b[2], h = a->b[3];
    if (a->box_type == 2) { fill_rgba(q, .6, .6, .6, 1, x, y + h / 2, w, 1); return; }   /* separator */
    if (a->border_type == 0) return;
    double th = a->title_pos && a->label && *S(q, a->label) ? 16 : 0;
    int fl = flipped_now();
    fill_rgba(q, 0, 0, 0, .04, x, fl ? y + th : y, w, h - th);
    frame_rgba(q, .7, .7, .7, x, fl ? y + th : y, w, h - th);
    if (th) {
        float col[4] = { 0, 0, 0, 1 };
        text_in_rect(q, S(q, a->label), x + 6, fl ? y : y + h - th, w - 12, th, default_font(q, 11), col, 0);
    }
}
static const qd_objc_method_t m_NSBox[] = {
    { "-initWithFrame:", box_initWithFrame }, { "-initWithCoder:", box_initWithCoder }, { "-title", box_title },
    { "-setTitle:", box_setTitle }, { "-contentView", box_contentView }, { "-setContentView:", box_setContentView },
    { "-boxType", box_type }, { "-setBoxType:", box_setType }, { "-borderType", box_borderType }, { "-setBorderType:", box_setBorderType },
    { "-titlePosition", box_titlePosition }, { "-setTitlePosition:", box_setTitlePosition }, { "-contentViewMargins", box_margins },
    { "-setContentViewMargins:", noop }, { "-sizeToFit", noop }, { "-setFrameFromContentFrame:", noop }, { "-setFillColor:", noop },
    { "-setBorderColor:", noop }, { "-setBorderWidth:", noop }, { "-setCornerRadius:", noop }, { "-setTransparent:", noop },
    { "-isTransparent", nil_ret }, { "-titleFont", nil_ret }, { "-setTitleFont:", noop }, { "-titleCell", nil_ret },
    { "-drawRect:", box_drawRect },
    { NULL }
};

/* ================= NSMatrix ================= */
/* items: the cells, row-major; extra[0] rows, extra[1] columns; dextra[0..1] cell size, dextra[2..3] spacing;
 * sel_index the selected cell; cell (prototype) */
static void mx_layout_size(qd_t *q, uint32_t self, double *cw, double *ch)
{
    ak_t *a = ak(q, self);
    *cw = a->dextra[0] > 0 ? a->dextra[0] : (a->extra[1] ? (a->b[2] - a->dextra[2] * (a->extra[1] - 1)) / a->extra[1] : a->b[2]);
    *ch = a->dextra[1] > 0 ? a->dextra[1] : (a->extra[0] ? (a->b[3] - a->dextra[3] * (a->extra[0] - 1)) / a->extra[0] : a->b[3]);
}
static void mx_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    uint32_t cells = dec_obj(q, coder, "NSCells"), sel = dec_obj(q, coder, "NSSelectedCell"), proto = dec_obj(q, coder, "NSProtoCell");
    uint32_t cs = dec_obj(q, coder, "NSCellSize"), sp = dec_obj(q, coder, "NSIntercellSpacing");
    uint32_t rows = dec_int(q, coder, "NSNumRows"), cols = dec_int(q, coder, "NSNumCols");
    ak_t *a = ak(q, self);
    a->items = arr_new(q);
    a = ak(q, self);
    a->extra[0] = rows; a->extra[1] = cols;
    float v[2];
    if (cs) { scan_rect(S(q, cs), v, 2); a->dextra[0] = v[0]; a->dextra[1] = v[1]; }
    if (sp) { scan_rect(S(q, sp), v, 2); a->dextra[2] = v[0]; a->dextra[3] = v[1]; }
    a->sel_index = -1;
    for (uint32_t i = 0, n = arr_n(q, cells); i < n; i++) {
        uint32_t c = arr_at(q, cells, i);
        send1(q, ak(q, self)->items, "addObject:", c);
        if (c) ak(q, c)->control_view = self;
        if (c == sel) ak(q, self)->sel_index = (int)i;
    }
    if (proto) ak(q, self)->cell = retain(q, proto);
    RET(self);
}
static void mx_cells(qd_t *q) { ak_t *a = ak(q, SELF); if (!a->items) a->items = arr_new(q); RET(a->items); }
static void mx_cellAt(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t r = ARG(0), c = ARG(1);
    if (r >= a->extra[0] || c >= a->extra[1]) { RET(0); return; }
    uint32_t i = r * a->extra[1] + c;
    RET(i < arr_n(q, a->items) ? arr_at(q, a->items, i) : 0);
}
static void mx_selectedCell(qd_t *q) { ak_t *a = ak(q, SELF); RET(a->sel_index >= 0 && (uint32_t)a->sel_index < arr_n(q, a->items) ? arr_at(q, a->items, (uint32_t)a->sel_index) : 0); }
static void mx_selectedRow(qd_t *q) { ak_t *a = ak(q, SELF); RET(a->sel_index >= 0 && a->extra[1] ? (uint32_t)a->sel_index / a->extra[1] : (uint32_t)-1); }
static void mx_selectedColumn(qd_t *q) { ak_t *a = ak(q, SELF); RET(a->sel_index >= 0 && a->extra[1] ? (uint32_t)a->sel_index % a->extra[1] : (uint32_t)-1); }
static void mx_select_index(qd_t *q, uint32_t self, int i)
{
    ak_t *a = ak(q, self);
    a->sel_index = i;
    for (uint32_t k = 0, n = arr_n(q, a->items); k < n; k++) {
        uint32_t c = arr_at(q, a->items, k);
        ak_t *ca = ak(q, c);
        if (ca->button_type == 4) ca->state = (int)k == i;
    }
    dirty(q, self);
}
static void mx_selectCellAt(qd_t *q) { ak_t *a = ak(q, SELF); mx_select_index(q, SELF, (int)(ARG(0) * a->extra[1] + ARG(1))); }
static void mx_selectCellWithTag(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    for (uint32_t k = 0, n = arr_n(q, a->items); k < n; k++)
        if (ak(q, arr_at(q, a->items, k))->tag == (int)ARG(0)) { mx_select_index(q, SELF, (int)k); RET(1); return; }
    RET(0);
}
static void mx_cellWithTag(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    for (uint32_t k = 0, n = arr_n(q, a->items); k < n; k++)
        if (ak(q, arr_at(q, a->items, k))->tag == (int)ARG(0)) { RET(arr_at(q, a->items, k)); return; }
    RET(0);
}
static void mx_rows(qd_t *q) { RET(ak(q, SELF)->extra[0]); }
static void mx_cols(qd_t *q) { RET(ak(q, SELF)->extra[1]); }
static void mx_getRowsCols(qd_t *q) { ak_t *a = ak(q, SELF); if (ARG(0)) qd_w32(q, ARG(0), a->extra[0]); if (ARG(1)) qd_w32(q, ARG(1), a->extra[1]); }
static void mx_cellSize(qd_t *q) { double w, h; mx_layout_size(q, SELF_ST, &w, &h); put_pt(q, A(0), w, h); }
static void mx_setCellSize(qd_t *q) { ak_t *a = ak(q, SELF); a->dextra[0] = wf(ARG(0)); a->dextra[1] = wf(ARG(1)); }
static void mx_drawRect(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    double cw, ch;
    mx_layout_size(q, self, &cw, &ch);
    int fl = is_flipped(q, self);
    for (uint32_t r = 0; r < a->extra[0]; r++)
        for (uint32_t c = 0; c < a->extra[1]; c++) {
            a = ak(q, self);
            uint32_t i = r * a->extra[1] + c;
            if (i >= arr_n(q, a->items)) continue;
            uint32_t cell = arr_at(q, a->items, i);
            double x = a->b[0] + c * (cw + a->dextra[2]);
            double y = fl ? a->b[1] + r * (ch + a->dextra[3]) : a->b[1] + a->b[3] - (r + 1) * ch - r * a->dextra[3];
            uint32_t args[5] = { fw((float)x), fw((float)y), fw((float)cw), fw((float)ch), self };
            qd_objc_send(q, cell, "drawWithFrame:inView:", 5, args);
        }
}
static void mx_mouseUp(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    double x, y, cw, ch;
    pt_in_view(q, self, ARG(0), &x, &y);
    mx_layout_size(q, self, &cw, &ch);
    int fl = is_flipped(q, self);
    int c = (int)((x - a->b[0]) / (cw + a->dextra[2]));
    int r = fl ? (int)((y - a->b[1]) / (ch + a->dextra[3])) : (int)((a->b[1] + a->b[3] - y) / (ch + a->dextra[3]));
    if (c < 0 || r < 0 || (uint32_t)c >= a->extra[1] || (uint32_t)r >= a->extra[0]) return;
    int i = r * (int)a->extra[1] + c;
    if ((uint32_t)i >= arr_n(q, a->items)) return;
    uint32_t cell = arr_at(q, a->items, (uint32_t)i);
    mx_select_index(q, self, i);
    ak_t *ca = ak(q, cell);
    if (ca->button_type == 3) ca->state = ca->state == 1 ? 0 : 1;
    uint32_t act = ca->action ? ca->action : ak(q, self)->action, tgt = ca->action ? ca->target : ak(q, self)->target;
    if (act) send_action(q, act, tgt, self);
}
static void mx_setTarget(qd_t *q) { ak(q, SELF)->target = ARG(0); }
static void mx_setAction(qd_t *q) { ak(q, SELF)->action = ARG(0); }
static void mx_target(qd_t *q) { RET(ak(q, SELF)->target); }
static void mx_action(qd_t *q) { RET(ak(q, SELF)->action); }
static void mx_renew(qd_t *q) { ak_t *a = ak(q, SELF); a->extra[0] = ARG(0); a->extra[1] = ARG(1); }
static const qd_objc_method_t m_NSMatrix[] = {
    { "-initWithCoder:", mx_initWithCoder }, { "-cells", mx_cells }, { "-cellAtRow:column:", mx_cellAt },
    { "-selectedCell", mx_selectedCell }, { "-selectedRow", mx_selectedRow }, { "-selectedColumn", mx_selectedColumn },
    { "-selectCellAtRow:column:", mx_selectCellAt }, { "-selectCellWithTag:", mx_selectCellWithTag },
    { "-cellWithTag:", mx_cellWithTag }, { "-numberOfRows", mx_rows }, { "-numberOfColumns", mx_cols },
    { "-getNumberOfRows:columns:", mx_getRowsCols }, { "-cellSize", mx_cellSize }, { "-setCellSize:", mx_setCellSize },
    { "-renewRows:columns:", mx_renew }, { "-sizeToCells", noop }, { "-setMode:", noop }, { "-mode", nil_ret },
    { "-setAllowsEmptySelection:", noop }, { "-deselectAllCells", noop }, { "-setIntercellSpacing:", noop },
    { "-drawRect:", mx_drawRect }, { "-mouseDown:", noop }, { "-mouseUp:", mx_mouseUp }, { "-target", mx_target },
    { "-setTarget:", mx_setTarget }, { "-action", mx_action }, { "-setAction:", mx_setAction },
    { "-setDoubleAction:", noop }, { "-prototype", ctl_cell_m }, { "-setPrototype:", ctl_setCell }, { "-setAutosizesCells:", noop },
    { "-sendAction", nil_ret }, { "-setTabKeyTraversesCells:", noop }, { "-setDrawsBackground:", noop },
    { NULL }
};

/* ================= NSSegmentItem / NSSegmentedCell / NSSegmentedControl ================= */
/* each segment: label, image, dvalue width, state selected, tag, disabled, menu, tooltip */
static void sgi_init(qd_t *q) { ak(q, SELF)->tag = 0; RET(SELF); }
static void sgi_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    uint32_t lab = dec_obj(q, coder, "NSSegmentItemLabel"), img = dec_obj(q, coder, "NSSegmentItemImage");
    uint32_t menu = dec_obj(q, coder, "NSSegmentItemMenu"), tip = dec_obj(q, coder, "NSSegmentItemTooltip");
    double w = dec_dbl(q, coder, "NSSegmentItemWidth");
    int sel = dec_bool(q, coder, "NSSegmentItemSelected"), dis = dec_bool(q, coder, "NSSegmentItemDisabled");
    int tag = (int)dec_int(q, coder, "NSSegmentItemTag");
    ak_t *a = ak(q, self);
    a->label = retain(q, lab); a->image = retain(q, img); a->menu = retain(q, menu); a->tooltip = retain(q, tip);
    a->dvalue = w; a->state = sel; a->disabled = dis; a->tag = tag;
    RET(self);
}
static const qd_objc_method_t m_NSSegmentItem[] = { { "-init", sgi_init }, { "-initWithCoder:", sgi_initWithCoder }, { NULL } };
static uint32_t seg_at(qd_t *q, uint32_t cell, uint32_t i)
{
    ak_t *a = ak(q, cell);
    if (!a->items) a->items = arr_new(q);
    while (arr_n(q, ak(q, cell)->items) <= i) {
        uint32_t s = send0(q, send0(q, C(q, "NSSegmentItem"), "alloc"), "init");
        send1(q, ak(q, cell)->items, "addObject:", s);
        release(q, s);
    }
    return arr_at(q, ak(q, cell)->items, i);
}
static uint32_t seg_cell(qd_t *q, uint32_t self)
{
    /* the control forwards to its cell; the cell is itself */
    return qd_objc_is_kind(q, self, C(q, "NSSegmentedControl")) ? ctl_cell(q, self) : self;
}
static void sgc_init(qd_t *q) { uint32_t self = SELF; cell_defaults(q, self); ak_t *a = ak(q, self); a->items = arr_new(q); a->sel_index = -1; ak(q, self)->font = retain(q, default_font(q, 13)); RET(self); }
static void sgc_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    cell_decode(q, self, coder);
    uint32_t segs = dec_obj(q, coder, "NSSegmentImages");
    int sel = dec_has(q, coder, "NSSelectedSegment") ? (int)dec_int(q, coder, "NSSelectedSegment") : -1;
    int style = (int)dec_int(q, coder, "NSSegmentStyle");
    ak_t *a = ak(q, self);
    a->items = arr_new(q);
    for (uint32_t i = 0, n = arr_n(q, segs); i < n; i++) send1(q, ak(q, self)->items, "addObject:", arr_at(q, segs, i));
    a = ak(q, self);
    a->sel_index = sel;
    a->bezel_style = style;
    RET(self);
}
static void sg_count(qd_t *q) { RET(arr_n(q, ak(q, seg_cell(q, SELF))->items)); }
static void sg_setCount(qd_t *q)
{
    uint32_t c = seg_cell(q, SELF), n = ARG(0);
    if (n) seg_at(q, c, n - 1);
    ak_t *a = ak(q, c);
    while (arr_n(q, a->items) > n) send0(q, a->items, "removeLastObject");
    dirty(q, SELF);
}
static void sg_setLabel(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(1)); set_obj(q, &ak(q, s)->label, ARG(0)); dirty(q, SELF); }
static void sg_label(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(0)); RET(ak(q, s)->label); }
static void sg_setImage(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(1)); set_obj(q, &ak(q, s)->image, ARG(0)); dirty(q, SELF); }
static void sg_image(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(0)); RET(ak(q, s)->image); }
static void sg_setMenu(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(1)); set_obj(q, &ak(q, s)->menu, ARG(0)); }
static void sg_menu(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(0)); RET(ak(q, s)->menu); }
static void sg_setToolTip(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(1)); set_obj(q, &ak(q, s)->tooltip, ARG(0)); }
static void sg_toolTip(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(0)); RET(ak(q, s)->tooltip); }
static void sg_setTag(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(1)); ak(q, s)->tag = (int)ARG(0); }
static void sg_tag(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(0)); RET((uint32_t)ak(q, s)->tag); }
static void sg_setWidth(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(1)); ak(q, s)->dvalue = qd_farg(q, 0); dirty(q, SELF); }
static void sg_width(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(0)); qd_fret(q, ak(q, s)->dvalue); }
static void sg_setEnabled(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(1)); ak(q, s)->disabled = !(ARG(0) & 0xFF); dirty(q, SELF); }
static void sg_isEnabled(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(0)); RET(!ak(q, s)->disabled); }
static void sg_select(qd_t *q, uint32_t self, int i)
{
    uint32_t c = seg_cell(q, self);
    ak_t *a = ak(q, c);
    if (a->tracking_mode != 1) {       /* NSSegmentSwitchTrackingSelectOne and momentary: one at a time */
        for (uint32_t k = 0, n = arr_n(q, a->items); k < n; k++) ak(q, arr_at(q, ak(q, c)->items, k))->state = (int)k == i;
    } else if (i >= 0) {
        uint32_t s = seg_at(q, c, (uint32_t)i);
        ak(q, s)->state = !ak(q, s)->state;
    }
    ak(q, c)->sel_index = i;
    dirty(q, self);
}
static void sg_setSelected(qd_t *q)
{
    uint32_t c = seg_cell(q, SELF), s = seg_at(q, c, ARG(1));
    int on = ARG(0) & 0xFF;
    if (on && ak(q, c)->tracking_mode != 1) sg_select(q, SELF, (int)ARG(1));
    else ak(q, s)->state = on;
    dirty(q, SELF);
}
static void sg_isSelected(qd_t *q) { uint32_t s = seg_at(q, seg_cell(q, SELF), ARG(0)); RET(ak(q, s)->state != 0); }
static void sg_selectedSegment(qd_t *q) { RET((uint32_t)ak(q, seg_cell(q, SELF))->sel_index); }
static void sg_setSelectedSegment(qd_t *q) { sg_select(q, SELF, (int)ARG(0)); }
static void sg_selectWithTag(qd_t *q)
{
    uint32_t c = seg_cell(q, SELF);
    ak_t *a = ak(q, c);
    for (uint32_t k = 0, n = arr_n(q, a->items); k < n; k++)
        if (ak(q, arr_at(q, ak(q, c)->items, k))->tag == (int)ARG(0)) { sg_select(q, SELF, (int)k); RET(1); return; }
    RET(0);
}
static void sg_trackingMode(qd_t *q) { RET(ak(q, seg_cell(q, SELF))->tracking_mode); }
static void sg_setTrackingMode(qd_t *q) { ak(q, seg_cell(q, SELF))->tracking_mode = (int)ARG(0); }
static void sg_segmentStyle(qd_t *q) { RET(ak(q, seg_cell(q, SELF))->bezel_style); }
static void sg_setSegmentStyle(qd_t *q) { ak(q, seg_cell(q, SELF))->bezel_style = (int)ARG(0); }
/* the segments' widths: fixed ones as given, the others share what is left */
static void seg_widths(qd_t *q, uint32_t c, double total, double *w, uint32_t n)
{
    double fixed = 0;
    uint32_t nfree = 0;
    for (uint32_t k = 0; k < n; k++) {
        double sw = ak(q, arr_at(q, ak(q, c)->items, k))->dvalue;
        if (sw > 0) fixed += sw; else nfree++;
    }
    double share = nfree ? (total - fixed) / nfree : 0;
    for (uint32_t k = 0; k < n; k++) {
        double sw = ak(q, arr_at(q, ak(q, c)->items, k))->dvalue;
        w[k] = sw > 0 ? sw : (share > 0 ? share : 0);
    }
}
static void sgc_drawWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    double x = wf(ARG(0)), y = wf(ARG(1)), w = wf(ARG(2)), h = wf(ARG(3));
    uint32_t n = arr_n(q, ak(q, self)->items);
    if (!n) return;
    double *ws = calloc(n, sizeof *ws);
    seg_widths(q, self, w, ws, n);
    double sx = x;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t s = arr_at(q, ak(q, self)->items, k);
        ak_t *sa = ak(q, s);
        double g = sa->state ? .72 : .95;
        fill_rgba(q, g, g, g + (sa->state ? .06 : 0), 1, sx, y, ws[k], h);
        frame_rgba(q, .55, .55, .55, sx, y, ws[k], h);
        if (sa->label) {
            float col[4] = { 0, 0, 0, 1 };
            if (sa->disabled) col[0] = col[1] = col[2] = .55f;
            text_in_rect(q, S(q, sa->label), sx + 2, y, ws[k] - 4, h, ak(q, self)->font, col, 2);
        }
        sx += ws[k];
    }
    free(ws);
}
static void sgcc_cellClass(qd_t *q) { RET(C(q, "NSSegmentedCell")); }
static void sg_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    v_initWithFrame(q);
    uint32_t cell = send0(q, send0(q, send0(q, qd_r32(q, self), "cellClass"), "alloc"), "init");
    ctl_set_cell(q, self, cell);
    release(q, cell);
    RET(self);
}
static void sg_mouseDown(qd_t *q)
{
    uint32_t self = SELF, c = ctl_cell(q, self);
    if (!c) return;
    ak_t *a = ak(q, self);
    double x, y;
    pt_in_view(q, self, ARG(0), &x, &y);
    uint32_t n = arr_n(q, ak(q, c)->items);
    if (!n) return;
    double *ws = calloc(n, sizeof *ws);
    seg_widths(q, c, a->b[2], ws, n);
    double sx = a->b[0];
    int hit = -1;
    for (uint32_t k = 0; k < n; k++) { if (x >= sx && x < sx + ws[k]) { hit = (int)k; break; } sx += ws[k]; }
    free(ws);
    if (hit < 0 || ak(q, arr_at(q, ak(q, c)->items, (uint32_t)hit))->disabled) return;
    sg_select(q, self, hit);
    ak_t *ca = ak(q, c);
    if (ca->action) send_action(q, ca->action, ca->target, self);
    if (ak(q, c)->tracking_mode == 2) {   /* momentary: the selection does not stay */
        for (uint32_t k = 0; k < n; k++) ak(q, arr_at(q, ak(q, c)->items, k))->state = 0;
        dirty(q, self);
    }
}
#define SEGMENT_METHODS \
    { "-segmentCount", sg_count }, { "-setSegmentCount:", sg_setCount }, { "-setLabel:forSegment:", sg_setLabel }, \
    { "-labelForSegment:", sg_label }, { "-setImage:forSegment:", sg_setImage }, { "-imageForSegment:", sg_image }, \
    { "-setMenu:forSegment:", sg_setMenu }, { "-menuForSegment:", sg_menu }, { "-setToolTip:forSegment:", sg_setToolTip }, \
    { "-toolTipForSegment:", sg_toolTip }, { "-setTag:forSegment:", sg_setTag }, { "-tagForSegment:", sg_tag }, \
    { "-setWidth:forSegment:", sg_setWidth }, { "-widthForSegment:", sg_width }, { "-setEnabled:forSegment:", sg_setEnabled }, \
    { "-isEnabledForSegment:", sg_isEnabled }, { "-setSelected:forSegment:", sg_setSelected }, \
    { "-isSelectedForSegment:", sg_isSelected }, { "-selectedSegment", sg_selectedSegment }, \
    { "-setSelectedSegment:", sg_setSelectedSegment }, { "-selectSegmentWithTag:", sg_selectWithTag }, \
    { "-trackingMode", sg_trackingMode }, { "-setTrackingMode:", sg_setTrackingMode }, { "-segmentStyle", sg_segmentStyle }, \
    { "-setSegmentStyle:", sg_setSegmentStyle }, { "-setImageScaling:forSegment:", noop }, { "-imageScalingForSegment:", nil_ret }
static const qd_objc_method_t m_NSSegmentedCell[] = {
    SEGMENT_METHODS,
    { "-init", sgc_init }, { "-initTextCell:", sgc_init }, { "-initWithCoder:", sgc_initWithCoder },
    { "-drawWithFrame:inView:", sgc_drawWithFrame }, { "-drawSegment:inFrame:withView:", noop }, { "-interiorBackgroundStyleForSegment:", nil_ret },
    { NULL }
};
static const qd_objc_method_t m_NSSegmentedControl[] = {
    SEGMENT_METHODS,
    { "+cellClass", sgcc_cellClass }, { "-initWithFrame:", sg_initWithFrame }, { "-mouseDown:", sg_mouseDown },
    { "-mouseUp:", noop },
    { NULL }
};

/* ================= NSTabViewItem / NSTabView ================= */
/* item: ident, label, view (represented), tabview, color; tab view: items, sel_item, mdelegate, box_type = type */
static void tvi_initWithIdentifier(qd_t *q) { uint32_t self = SELF; set_obj(q, &ak(q, self)->ident, ARG(0)); RET(self); }
static void tvi_init(qd_t *q) { RET(SELF); }
static void tvi_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    uint32_t id = dec_obj(q, coder, "NSIdentifier"), lab = dec_obj(q, coder, "NSLabel"), view = dec_obj(q, coder, "NSView");
    uint32_t tv = dec_obj(q, coder, "NSTabView"), col = dec_obj(q, coder, "NSColor");
    ak_t *a = ak(q, self);
    a->ident = retain(q, id); a->label = retain(q, lab); a->represented = retain(q, view); a->tabview = tv; a->color = retain(q, col);
    RET(self);
}
static void tvi_identifier(qd_t *q) { RET(ak(q, SELF)->ident); }
static void tvi_setIdentifier(qd_t *q) { set_obj(q, &ak(q, SELF)->ident, ARG(0)); }
static void tvi_label(qd_t *q) { uint32_t l = ak(q, SELF)->label; RET(l ? l : str(q, "")); }
static void tvi_setLabel(qd_t *q) { set_obj(q, &ak(q, SELF)->label, ARG(0)); if (ak(q, SELF)->tabview) dirty(q, ak(q, SELF)->tabview); }
static void tvi_view(qd_t *q) { RET(ak(q, SELF)->represented); }
static void tv_place(qd_t *q, uint32_t tv);
static void tvi_setView(qd_t *q)
{
    uint32_t self = SELF, nv = ARG(0);
    ak_t *a = ak(q, self);
    uint32_t old = a->represented, tv = a->tabview;
    if (old == nv) return;
    int shown = tv && ak(q, tv)->sel_item == self;
    if (shown && old) view_remove(q, old);
    set_obj(q, &ak(q, self)->represented, nv);
    if (shown) tv_place(q, tv);
}
static void tvi_tabView(qd_t *q) { RET(ak(q, SELF)->tabview); }
static void tvi_tabState(qd_t *q) { uint32_t tv = ak(q, SELF)->tabview; RET(tv && ak(q, tv)->sel_item == SELF ? 0 : 1); }
static void tvi_color(qd_t *q) { RET(ak(q, SELF)->color); }
static void tvi_setColor(qd_t *q) { set_obj(q, &ak(q, SELF)->color, ARG(0)); }
static void tvi_initialFR(qd_t *q) { RET(ak(q, SELF)->initial); }
static void tvi_setInitialFR(qd_t *q) { ak(q, SELF)->initial = ARG(0); }
static void tvi_dealloc(qd_t *q)
{
    ak_t *a = akx(SELF);
    if (!a) return;
    release(q, a->ident); release(q, a->label); release(q, a->represented); release(q, a->color);
    ak_drop(SELF);
}
static const qd_objc_method_t m_NSTabViewItem[] = {
    { "-initWithIdentifier:", tvi_initWithIdentifier }, { "-init", tvi_init }, { "-initWithCoder:", tvi_initWithCoder },
    { "-identifier", tvi_identifier }, { "-setIdentifier:", tvi_setIdentifier }, { "-label", tvi_label },
    { "-setLabel:", tvi_setLabel }, { "-view", tvi_view }, { "-setView:", tvi_setView }, { "-tabView", tvi_tabView },
    { "-tabState", tvi_tabState }, { "-color", tvi_color }, { "-setColor:", tvi_setColor },
    { "-initialFirstResponder", tvi_initialFR }, { "-setInitialFirstResponder:", tvi_setInitialFR },
    { "-toolTip", nil_ret }, { "-setToolTip:", noop }, { "-drawLabel:inRect:", noop }, { "-sizeOfLabel:", zero_rect_ret },
    { "-dealloc", tvi_dealloc }, { "-encodeWithCoder:", noop },
    { NULL }
};
static int tv_has_tabs(ak_t *a) { return a->box_type < 4; }
static void tv_content_rect(qd_t *q, uint32_t tv, double r[4])
{
    ak_t *a = ak(q, tv);
    r[0] = a->b[0]; r[1] = a->b[1]; r[2] = a->b[2]; r[3] = a->b[3];
    if (a->box_type == 6) return;                 /* NSNoTabsNoBorder */
    double top = tv_has_tabs(a) && a->box_type == 0 ? 12 : 0;
    double in = a->box_type == 5 ? 1 : 7;
    r[0] += in; r[2] -= 2 * in;
    int fl = is_flipped(q, tv);
    r[1] += fl ? in + top + 12 : in;
    r[3] -= 2 * in + top + (tv_has_tabs(a) ? 12 : 0);
    if (r[2] < 0) r[2] = 0;
    if (r[3] < 0) r[3] = 0;
}
static void tv_contentRect(qd_t *q) { double r[4]; tv_content_rect(q, SELF_ST, r); put_rect(q, A(0), r[0], r[1], r[2], r[3]); }
static void tv_place(qd_t *q, uint32_t tv)
{
    ak_t *a = ak(q, tv);
    uint32_t it = a->sel_item;
    uint32_t v = it ? ak(q, it)->represented : 0;
    if (!v) return;
    double r[4];
    tv_content_rect(q, tv, r);
    if (ak(q, v)->superview != tv) view_add(q, tv, v, 1, 0);
    view_set_frame(q, v, r[0], r[1], r[2], r[3]);
    ak(q, v)->autoresize = 18;
    dirty(q, tv);
}
static int tv_index(qd_t *q, uint32_t tv, uint32_t it) { return arr_index(q, ak(q, tv)->items, it); }
static void tv_select(qd_t *q, uint32_t tv, uint32_t it)
{
    ak_t *a = ak(q, tv);
    if (!it || a->sel_item == it) return;
    uint32_t d = a->mdelegate;
    if (d && responds(q, d, "tabView:shouldSelectTabViewItem:") && !(send2(q, d, "tabView:shouldSelectTabViewItem:", tv, it) & 0xFF)) return;
    if (d && responds(q, d, "tabView:willSelectTabViewItem:")) send2(q, d, "tabView:willSelectTabViewItem:", tv, it);
    a = ak(q, tv);
    uint32_t old = a->sel_item;
    if (old && ak(q, old)->represented) view_remove(q, ak(q, old)->represented);
    ak(q, tv)->sel_item = it;
    tv_place(q, tv);
    uint32_t w = ak(q, tv)->window, fr = ak(q, it)->initial;
    if (w && fr) send1(q, w, "makeFirstResponder:", fr);
    if (d && responds(q, d, "tabView:didSelectTabViewItem:")) send2(q, d, "tabView:didSelectTabViewItem:", tv, it);
    if (d && responds(q, d, "tabViewDidChangeNumberOfTabViewItems:") && 0) send1(q, d, "tabViewDidChangeNumberOfTabViewItems:", tv);
}
static void tv_initWithFrame(qd_t *q) { uint32_t self = SELF; v_initWithFrame(q); ak(q, self)->items = arr_new(q); ak(q, self)->font = retain(q, default_font(q, 13)); RET(self); }
static void tv_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    /* the item views come from the items; the archive's subviews show the selected one */
    ak_t *a = ak(q, self);
    while (arr_n(q, a->subviews)) { view_remove(q, arr_at(q, a->subviews, 0)); a = ak(q, self); }
    uint32_t items = dec_obj(q, coder, "NSTabViewItems"), sel = dec_obj(q, coder, "NSSelectedTabViewItem");
    uint32_t flags = dec_int(q, coder, "NSTvFlags"), font = dec_obj(q, coder, "NSFont");
    a = ak(q, self);
    a->items = arr_new(q);
    a = ak(q, self);
    a->box_type = (int)(flags & 7);
    a->draws_bg = dec_bool(q, coder, "NSDrawsBackground");
    if (font) set_obj(q, &ak(q, self)->font, font);
    for (uint32_t i = 0, n = arr_n(q, items); i < n; i++) {
        uint32_t it = arr_at(q, items, i);
        send1(q, ak(q, self)->items, "addObject:", it);
        ak(q, it)->tabview = self;
    }
    if (!sel && arr_n(q, ak(q, self)->items)) sel = arr_at(q, ak(q, self)->items, 0);
    if (sel) { ak(q, self)->sel_item = sel; tv_place(q, self); }
    RET(self);
}
static void tv_items(qd_t *q) { ak_t *a = ak(q, SELF); if (!a->items) a->items = arr_new(q); RET(a->items); }
static void tv_count(qd_t *q) { RET(arr_n(q, ak(q, SELF)->items)); }
static void tv_itemAt(qd_t *q) { ak_t *a = ak(q, SELF); RET(ARG(0) < arr_n(q, a->items) ? arr_at(q, a->items, ARG(0)) : 0); }
static void tv_indexOf(qd_t *q) { RET((uint32_t)tv_index(q, SELF, ARG(0))); }
static void tv_indexOfIdent(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    for (uint32_t i = 0, n = arr_n(q, a->items); i < n; i++) {
        uint32_t id = ak(q, arr_at(q, ak(q, SELF)->items, i))->ident;
        if (id == ARG(0) || (id && ARG(0) && (send1(q, id, "isEqual:", ARG(0)) & 0xFF))) { RET(i); return; }
    }
    RET(0x7FFFFFFFu);
}
static void tv_insert(qd_t *q, uint32_t self, uint32_t it, uint32_t at)
{
    ak_t *a = ak(q, self);
    if (!a->items) a->items = arr_new(q);
    uint32_t n = arr_n(q, ak(q, self)->items);
    send2(q, ak(q, self)->items, "insertObject:atIndex:", it, at > n ? n : at);
    ak(q, it)->tabview = self;
    uint32_t d = ak(q, self)->mdelegate;
    if (!ak(q, self)->sel_item) tv_select(q, self, it);
    if (d && responds(q, d, "tabViewDidChangeNumberOfTabViewItems:")) send1(q, d, "tabViewDidChangeNumberOfTabViewItems:", self);
    dirty(q, self);
}
static void tv_add(qd_t *q) { tv_insert(q, SELF, ARG(0), 0x7FFFFFFFu); }
static void tv_insertAt(qd_t *q) { tv_insert(q, SELF, ARG(0), ARG(1)); }
static void tv_remove(qd_t *q)
{
    uint32_t self = SELF, it = ARG(0);
    int i = tv_index(q, self, it);
    if (i < 0) return;
    retain(q, it);
    if (ak(q, self)->sel_item == it) {
        if (ak(q, it)->represented) view_remove(q, ak(q, it)->represented);
        ak(q, self)->sel_item = 0;
    }
    send1(q, ak(q, self)->items, "removeObjectAtIndex:", (uint32_t)i);
    ak(q, it)->tabview = 0;
    if (!ak(q, self)->sel_item && arr_n(q, ak(q, self)->items))
        tv_select(q, self, arr_at(q, ak(q, self)->items, (uint32_t)(i > 0 ? i - 1 : 0)));
    uint32_t d = ak(q, self)->mdelegate;
    if (d && responds(q, d, "tabViewDidChangeNumberOfTabViewItems:")) send1(q, d, "tabViewDidChangeNumberOfTabViewItems:", self);
    release(q, it);
    dirty(q, self);
}
static void tv_selectItem(qd_t *q) { tv_select(q, SELF, ARG(0)); }
static void tv_selectAt(qd_t *q) { ak_t *a = ak(q, SELF); if (ARG(0) < arr_n(q, a->items)) tv_select(q, SELF, arr_at(q, a->items, ARG(0))); }
static void tv_selectIdent(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    for (uint32_t i = 0, n = arr_n(q, a->items); i < n; i++) {
        uint32_t it = arr_at(q, ak(q, self)->items, i), id = ak(q, it)->ident;
        if (id == ARG(0) || (id && ARG(0) && (send1(q, id, "isEqual:", ARG(0)) & 0xFF))) { tv_select(q, self, it); return; }
    }
}
static void tv_selectFirst(qd_t *q) { ak_t *a = ak(q, SELF); if (arr_n(q, a->items)) tv_select(q, SELF, arr_at(q, a->items, 0)); }
static void tv_selectLast(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t n = arr_n(q, a->items); if (n) tv_select(q, SELF, arr_at(q, a->items, n - 1)); }
static void tv_selectNext(qd_t *q) { ak_t *a = ak(q, SELF); int i = tv_index(q, SELF, a->sel_item); if (i >= 0 && (uint32_t)i + 1 < arr_n(q, a->items)) tv_select(q, SELF, arr_at(q, a->items, (uint32_t)i + 1)); }
static void tv_selectPrev(qd_t *q) { ak_t *a = ak(q, SELF); int i = tv_index(q, SELF, a->sel_item); if (i > 0) tv_select(q, SELF, arr_at(q, a->items, (uint32_t)i - 1)); }
static void tv_selected(qd_t *q) { RET(ak(q, SELF)->sel_item); }
static void tv_delegate(qd_t *q) { RET(ak(q, SELF)->mdelegate); }
static void tv_setDelegate(qd_t *q) { ak(q, SELF)->mdelegate = ARG(0); }
static void tv_type(qd_t *q) { RET(ak(q, SELF)->box_type); }
static void tv_setType(qd_t *q) { ak(q, SELF)->box_type = (int)ARG(0); tv_place(q, SELF); dirty(q, SELF); }
static void tv_drawsBg(qd_t *q) { RET(ak(q, SELF)->draws_bg); }
static void tv_setDrawsBg(qd_t *q) { ak(q, SELF)->draws_bg = ARG(0) & 0xFF; }
static void tv_font(qd_t *q) { RET(ak(q, SELF)->font); }
static void tv_setFont(qd_t *q) { set_obj(q, &ak(q, SELF)->font, ARG(0)); }
static void tv_tabViewItemAtPoint(qd_t *q) { RET(0); }
static void tv_resizeSubviews(qd_t *q) { tv_place(q, SELF); }
static void tv_drawRect(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    if (a->box_type >= 5) return;
    double r[4];
    tv_content_rect(q, self, r);
    fill_rgba(q, 0, 0, 0, .05, r[0] - 1, r[1] - 1, r[2] + 2, r[3] + 2);
    frame_rgba(q, .65, .65, .65, r[0] - 1, r[1] - 1, r[2] + 2, r[3] + 2);
    if (!tv_has_tabs(a)) return;
    uint32_t n = arr_n(q, a->items);
    if (!n) return;
    int fl = is_flipped(q, self);
    double tabw = 0, th = 22;
    for (uint32_t i = 0; i < n; i++) tabw += text_width(q, S(q, ak(q, arr_at(q, ak(q, self)->items, i))->label), ak(q, self)->font) + 20;
    a = ak(q, self);
    double sx = a->b[0] + (a->b[2] - tabw) / 2, ty = fl ? a->b[1] + 1 : a->b[1] + a->b[3] - th - 1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t it = arr_at(q, ak(q, self)->items, i);
        const char *l = S(q, ak(q, it)->label);
        double tw = text_width(q, l, ak(q, self)->font) + 20;
        int sel = ak(q, self)->sel_item == it;
        fill_rgba(q, sel ? .45 : .93, sel ? .62 : .93, sel ? .92 : .93, 1, sx, ty, tw, th);
        frame_rgba(q, .55, .55, .55, sx, ty, tw, th);
        float col[4] = { sel ? 1.f : 0.f, sel ? 1.f : 0.f, sel ? 1.f : 0.f, 1 };
        text_in_rect(q, l, sx, ty, tw, th, ak(q, self)->font, col, 2);
        sx += tw;
    }
}
static void tv_mouseDown(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    if (!tv_has_tabs(a)) return;
    double x, y;
    pt_in_view(q, self, ARG(0), &x, &y);
    uint32_t n = arr_n(q, a->items);
    double tabw = 0, th = 22;
    for (uint32_t i = 0; i < n; i++) tabw += text_width(q, S(q, ak(q, arr_at(q, ak(q, self)->items, i))->label), ak(q, self)->font) + 20;
    a = ak(q, self);
    int fl = is_flipped(q, self);
    double ty = fl ? a->b[1] + 1 : a->b[1] + a->b[3] - th - 1;
    if (y < ty || y > ty + th) return;
    double sx = a->b[0] + (a->b[2] - tabw) / 2;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t it = arr_at(q, ak(q, self)->items, i);
        double tw = text_width(q, S(q, ak(q, it)->label), ak(q, self)->font) + 20;
        if (x >= sx && x < sx + tw) { tv_select(q, self, it); return; }
        sx += tw;
    }
}
static const qd_objc_method_t m_NSTabView[] = {
    { "-initWithFrame:", tv_initWithFrame }, { "-initWithCoder:", tv_initWithCoder }, { "-tabViewItems", tv_items },
    { "-numberOfTabViewItems", tv_count }, { "-tabViewItemAtIndex:", tv_itemAt }, { "-indexOfTabViewItem:", tv_indexOf },
    { "-indexOfTabViewItemWithIdentifier:", tv_indexOfIdent }, { "-addTabViewItem:", tv_add },
    { "-insertTabViewItem:atIndex:", tv_insertAt }, { "-removeTabViewItem:", tv_remove },
    { "-selectTabViewItem:", tv_selectItem }, { "-selectTabViewItemAtIndex:", tv_selectAt },
    { "-selectTabViewItemWithIdentifier:", tv_selectIdent }, { "-selectFirstTabViewItem:", tv_selectFirst },
    { "-selectLastTabViewItem:", tv_selectLast }, { "-selectNextTabViewItem:", tv_selectNext },
    { "-selectPreviousTabViewItem:", tv_selectPrev }, { "-selectedTabViewItem", tv_selected },
    { "-delegate", tv_delegate }, { "-setDelegate:", tv_setDelegate }, { "-tabViewType", tv_type }, { "-setTabViewType:", tv_setType },
    { "-drawsBackground", tv_drawsBg }, { "-setDrawsBackground:", tv_setDrawsBg }, { "-font", tv_font }, { "-setFont:", tv_setFont },
    { "-contentRect", tv_contentRect }, { "-minimumSize", zero_rect_ret }, { "-tabViewItemAtPoint:", tv_tabViewItemAtPoint },
    { "-setAllowsTruncatedLabels:", noop }, { "-allowsTruncatedLabels", nil_ret }, { "-setControlSize:", noop },
    { "-controlSize", nil_ret }, { "-setControlTint:", noop }, { "-controlTint", nil_ret },
    { "-resizeSubviewsWithOldSize:", tv_resizeSubviews }, { "-drawRect:", tv_drawRect }, { "-mouseDown:", tv_mouseDown },
    { "-takeSelectedTabViewItemFromSender:", noop },
    { NULL }
};

/* ================= NSSplitView ================= */
/* state: vertical (bezeled), divider style (box_type), delegate (mdelegate) */
static double split_thickness(qd_t *q, uint32_t sv) { int st = ak(q, sv)->box_type; return st == 2 ? 1 : st == 3 ? 9 : 9; }
static void split_adjust(qd_t *q, uint32_t sv)
{
    ak_t *a = ak(q, sv);
    uint32_t subs = a->subviews, n = arr_n(q, subs);
    if (!n) return;
    int vert = a->vertical;
    double total = vert ? a->b[2] : a->b[3], th = split_thickness(q, sv), used = 0;
    double *sz = calloc(n, sizeof *sz);
    for (uint32_t i = 0; i < n; i++) {
        ak_t *s = ak(q, arr_at(q, subs, i));
        sz[i] = s->hidden ? 0 : (vert ? s->f[2] : s->f[3]);
        used += sz[i];
    }
    double avail = total - th * (n - 1);
    if (used <= 0) for (uint32_t i = 0; i < n; i++) sz[i] = avail / n;
    else {
        double scale = avail / used;
        for (uint32_t i = 0; i < n; i++) sz[i] *= scale;
    }
    int fl = is_flipped(q, sv);
    double pos = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t s = arr_at(q, ak(q, sv)->subviews, i);
        a = ak(q, sv);
        if (vert) view_set_frame(q, s, a->b[0] + pos, a->b[1], sz[i], a->b[3]);
        else if (fl) view_set_frame(q, s, a->b[0], a->b[1] + pos, a->b[2], sz[i]);
        else view_set_frame(q, s, a->b[0], a->b[1] + a->b[3] - pos - sz[i], a->b[2], sz[i]);
        pos += sz[i] + th;
    }
    free(sz);
    dirty(q, sv);
}
static void split_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    int vert = dec_bool(q, coder, "NSIsVertical");
    int st = dec_has(q, coder, "NSDividerStyle") ? (int)dec_int(q, coder, "NSDividerStyle") : 1;
    ak_t *a = ak(q, self);
    a->vertical = vert;
    a->box_type = st;
    RET(self);
}
static void split_initWithFrame(qd_t *q) { uint32_t self = SELF; v_initWithFrame(q); ak(q, self)->box_type = 1; RET(self); }
static void split_isVertical(qd_t *q) { RET(ak(q, SELF)->vertical); }
static void split_setVertical(qd_t *q) { ak(q, SELF)->vertical = ARG(0) & 0xFF; }
static void split_dividerThickness(qd_t *q) { qd_fret(q, split_thickness(q, SELF)); }
static void split_dividerStyle(qd_t *q) { RET(ak(q, SELF)->box_type); }
static void split_setDividerStyle(qd_t *q) { ak(q, SELF)->box_type = (int)ARG(0); }
static void split_adjustSubviews(qd_t *q) { split_adjust(q, SELF); }
static void split_resizeSubviews(qd_t *q)
{
    uint32_t self = SELF, d = ak(q, self)->mdelegate;
    if (d && responds(q, d, "splitView:resizeSubviewsWithOldSize:")) {
        uint32_t a3[3] = { self, ARG(0), ARG(1) };
        qd_objc_send(q, d, "splitView:resizeSubviewsWithOldSize:", 3, a3);
    } else split_adjust(q, self);
}
static void split_delegate(qd_t *q) { RET(ak(q, SELF)->mdelegate); }
static void split_setDelegate(qd_t *q) { ak(q, SELF)->mdelegate = ARG(0); }
static void split_isCollapsed(qd_t *q) { ak_t *s = ak(q, ARG(0)); RET(s->hidden || s->f[2] <= 0 || s->f[3] <= 0); }
/* -setPosition:ofDividerAtIndex: (the position in f1, the index in the next word) */
static void split_setPosition(qd_t *q)
{
    uint32_t self = SELF;
    double pos = qd_farg(q, 0);
    uint32_t i = ARG(1);
    ak_t *a = ak(q, self);
    uint32_t n = arr_n(q, a->subviews);
    if (i + 1 >= n) return;
    uint32_t s0 = arr_at(q, a->subviews, i), s1 = arr_at(q, a->subviews, i + 1);
    ak_t *p = ak(q, s0), *r = ak(q, s1);
    double th = split_thickness(q, self);
    int vert = a->vertical, fl = is_flipped(q, self);
    if (vert) {
        double end = r->f[0] + r->f[2];
        view_set_frame(q, s0, p->f[0], p->f[1], pos - p->f[0] > 0 ? pos - p->f[0] : 0, p->f[3]);
        r = ak(q, s1);
        view_set_frame(q, s1, pos + th, r->f[1], end - pos - th > 0 ? end - pos - th : 0, r->f[3]);
    } else if (fl) {
        double end = r->f[1] + r->f[3];
        view_set_frame(q, s0, p->f[0], p->f[1], p->f[2], pos - p->f[1] > 0 ? pos - p->f[1] : 0);
        r = ak(q, s1);
        view_set_frame(q, s1, r->f[0], pos + th, r->f[2], end - pos - th > 0 ? end - pos - th : 0);
    } else split_adjust(q, self);
    dirty(q, self);
}
static void split_minPossible(qd_t *q) { qd_fret(q, 0); }
static void split_maxPossible(qd_t *q) { ak_t *a = ak(q, SELF); qd_fret(q, a->vertical ? a->b[2] : a->b[3]); }
static void split_drawRect(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    uint32_t n = arr_n(q, a->subviews);
    for (uint32_t i = 0; i + 1 < n; i++) {
        ak_t *s = ak(q, arr_at(q, ak(q, self)->subviews, i));
        a = ak(q, self);
        double th = split_thickness(q, self);
        if (a->vertical) fill_rgba(q, .75, .75, .75, 1, s->f[0] + s->f[2], a->b[1], th, a->b[3]);
        else if (is_flipped(q, self)) fill_rgba(q, .75, .75, .75, 1, a->b[0], s->f[1] + s->f[3], a->b[2], th);
        else fill_rgba(q, .75, .75, .75, 1, a->b[0], s->f[1] - th, a->b[2], th);
    }
}
static const qd_objc_method_t m_NSSplitView[] = {
    { "-initWithCoder:", split_initWithCoder }, { "-initWithFrame:", split_initWithFrame }, { "-isVertical", split_isVertical },
    { "-setVertical:", split_setVertical }, { "-dividerThickness", split_dividerThickness }, { "-dividerStyle", split_dividerStyle },
    { "-setDividerStyle:", split_setDividerStyle }, { "-adjustSubviews", split_adjustSubviews },
    { "-resizeSubviewsWithOldSize:", split_resizeSubviews }, { "-delegate", split_delegate }, { "-setDelegate:", split_setDelegate },
    { "-isSubviewCollapsed:", split_isCollapsed }, { "-setPosition:ofDividerAtIndex:", split_setPosition },
    { "-minPossiblePositionOfDividerAtIndex:", split_minPossible }, { "-maxPossiblePositionOfDividerAtIndex:", split_maxPossible },
    { "-drawRect:", split_drawRect }, { "-drawDividerInRect:", noop }, { "-setAutosaveName:", noop }, { "-autosaveName", nil_ret },
    { "-setIsPaneSplitter:", noop }, { "-isPaneSplitter", nil_ret }, { "-dividerColor", nil_ret },
    { NULL }
};

/* ================= NSScroller / NSClipView / NSScrollView ================= */
#define SCROLLER_W 15.0
static void scr_initWithFrame(qd_t *q) { uint32_t self = SELF; v_initWithFrame(q); ak(q, self)->dextra[1] = 1; RET(self); }
static void scr_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    double v = dec_dbl(q, coder, "NSCurValue"), p = dec_dbl(q, coder, "NSPercent");
    ak_t *a = ak(q, self);
    a->dvalue = v;
    a->dextra[1] = p > 0 ? p : 1;
    RET(self);
}
static void scrc_width(qd_t *q) { qd_fret(q, SCROLLER_W); }
static void scr_value(qd_t *q) { qd_fret(q, ak(q, SELF)->dvalue); }
static void scr_setValue(qd_t *q) { ak(q, SELF)->dvalue = qd_farg(q, 0); dirty(q, SELF); }
static void scr_knob(qd_t *q) { qd_fret(q, ak(q, SELF)->dextra[1]); }
static void scr_setKnob(qd_t *q) { ak(q, SELF)->dextra[1] = qd_farg(q, 0); dirty(q, SELF); }
static void scr_setValueKnob(qd_t *q) { ak_t *a = ak(q, SELF); a->dvalue = qd_farg(q, 0); a->dextra[1] = qd_farg(q, 1); dirty(q, SELF); }
static void scr_drawRect(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    double x = a->b[0], y = a->b[1], w = a->b[2], h = a->b[3];
    fill_rgba(q, .93, .93, .93, 1, x, y, w, h);
    double p = a->dextra[1];
    if (p >= 1 || p <= 0) return;
    double v = a->dvalue < 0 ? 0 : a->dvalue > 1 ? 1 : a->dvalue;
    int fl = is_flipped(q, SELF);
    if (h >= w) {
        double kh = h * p, ky = fl ? y + v * (h - kh) : y + (1 - v) * (h - kh);
        fill_rgba(q, .62, .66, .74, 1, x + 3, ky + 1, w - 6, kh - 2);
    } else {
        double kw = w * p;
        fill_rgba(q, .62, .66, .74, 1, x + v * (w - kw) + 1, y + 3, kw - 2, h - 6);
    }
}
static void scr_hitPart(qd_t *q) { RET(ak(q, SELF)->extra[0]); }
static void scr_mouse(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    double x, y;
    pt_in_view(q, self, ARG(0), &x, &y);
    double p = a->dextra[1];
    if (p >= 1) return;
    int fl = is_flipped(q, self);
    double v = a->b[3] >= a->b[2] ? (fl ? (y - a->b[1]) / a->b[3] : 1 - (y - a->b[1]) / a->b[3]) : (x - a->b[0]) / a->b[2];
    v = (v - p / 2) / (1 - p);
    a->dvalue = v < 0 ? 0 : v > 1 ? 1 : v;
    a->extra[0] = 2;                     /* NSScrollerKnob */
    dirty(q, self);
    if (a->action) send_action(q, a->action, a->target, self);
}
static void scr_target(qd_t *q) { RET(ak(q, SELF)->target); }
static void scr_setTarget(qd_t *q) { ak(q, SELF)->target = ARG(0); }
static void scr_action(qd_t *q) { RET(ak(q, SELF)->action); }
static void scr_setAction(qd_t *q) { ak(q, SELF)->action = ARG(0); }
static const qd_objc_method_t m_NSScroller[] = {
    { "-initWithFrame:", scr_initWithFrame }, { "-initWithCoder:", scr_initWithCoder }, { "+scrollerWidth", scrc_width },
    { "+scrollerWidthForControlSize:", scrc_width }, { "+scrollerWidthForControlSize:scrollerStyle:", scrc_width },
    { "-floatValue", scr_value }, { "-doubleValue", scr_value }, { "-setFloatValue:", scr_setValue },
    { "-setDoubleValue:", scr_setValue }, { "-knobProportion", scr_knob }, { "-setKnobProportion:", scr_setKnob },
    { "-setFloatValue:knobProportion:", scr_setValueKnob }, { "-hitPart", scr_hitPart }, { "-usableParts", nil_ret },
    { "-arrowsPosition", nil_ret }, { "-setArrowsPosition:", noop }, { "-controlSize", nil_ret }, { "-setControlSize:", noop },
    { "-setControlTint:", noop }, { "-setEnabled:", noop }, { "-isEnabled", yes_ret }, { "-drawRect:", scr_drawRect },
    { "-drawKnob", noop }, { "-drawArrow:highlight:", noop }, { "-drawKnobSlotInRect:highlight:", noop },
    { "-mouseDown:", scr_mouse }, { "-mouseDragged:", scr_mouse }, { "-mouseUp:", noop }, { "-target", scr_target },
    { "-setTarget:", scr_setTarget }, { "-action", scr_action }, { "-setAction:", scr_setAction }, { "-checkSpaceForParts", noop },
    { "-rectForPart:", zero_rect_ret }, { "-testPart:", nil_ret }, { "-trackKnob:", noop }, { "-trackScrollButtons:", noop },
    { "-setKnobStyle:", noop }, { "-setScrollerStyle:", noop },
    { NULL }
};

/* clip view: represented = document view; scrolling moves the bounds origin */
static uint32_t clip_doc(qd_t *q, uint32_t cv) { ak_t *a = ak(q, cv); return arr_n(q, a->subviews) ? arr_at(q, a->subviews, 0) : 0; }
static void clip_constrain(qd_t *q, uint32_t cv, double *x, double *y)
{
    ak_t *a = ak(q, cv);
    uint32_t d = clip_doc(q, cv);
    if (!d) { *x = *y = 0; return; }
    ak_t *da = ak(q, d);
    double maxx = da->f[0] + da->f[2] - a->b[2], maxy = da->f[1] + da->f[3] - a->b[3];
    if (*x > maxx) *x = maxx;
    if (*y > maxy) *y = maxy;
    if (*x < da->f[0]) *x = da->f[0];
    if (*y < da->f[1]) *y = da->f[1];
}
static void clip_scroll_to(qd_t *q, uint32_t cv, double x, double y)
{
    clip_constrain(q, cv, &x, &y);
    ak_t *a = ak(q, cv);
    if (a->b[0] == (float)x && a->b[1] == (float)y) return;
    a->b[0] = (float)x; a->b[1] = (float)y;
    dirty(q, cv);
    if (a->superview && qd_objc_is_kind(q, a->superview, C(q, "NSScrollView"))) send1(q, a->superview, "reflectScrolledClipView:", cv);
    if (a->posts_bounds) qd_ns_post(q, "NSViewBoundsDidChangeNotification", cv, 0);
}
static void clip_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    uint32_t doc = dec_obj(q, coder, "NSDocView"), bg = dec_obj(q, coder, "NSBGColor");
    uint32_t fl = dec_int(q, coder, "NScvFlags");
    ak_t *a = ak(q, self);
    if (bg) set_obj(q, &a->bgcolor, bg);
    ak(q, self)->draws_bg = (fl & 4) != 0;
    if (doc && ak(q, doc)->superview != self) view_add(q, self, doc, 1, 0);
    RET(self);
}
static void clip_documentView(qd_t *q) { RET(clip_doc(q, SELF)); }
static void clip_setDocumentView(qd_t *q)
{
    uint32_t self = SELF, old = clip_doc(q, self), nv = ARG(0);
    if (old == nv) return;
    if (old) view_remove(q, old);
    if (nv) view_add(q, self, nv, 1, 0);
    ak_t *a = ak(q, self);
    a->b[0] = a->b[1] = 0;
    if (nv && ak(q, nv)->superview == self) {
        uint32_t sup = ak(q, self)->superview;
        if (sup && qd_objc_is_kind(q, sup, C(q, "NSScrollView"))) send1(q, sup, "reflectScrolledClipView:", self);
    }
    dirty(q, self);
}
static void clip_isFlipped(qd_t *q) { uint32_t d = clip_doc(q, SELF); RET(d ? is_flipped(q, d) : 0); }
static void clip_scrollToPoint(qd_t *q) { clip_scroll_to(q, SELF, wf(ARG(0)), wf(ARG(1))); }
static void clip_constrainPoint(qd_t *q) { double x = wf(ARG_ST(0)), y = wf(ARG_ST(1)); clip_constrain(q, SELF_ST, &x, &y); put_pt(q, A(0), x, y); }
static void clip_documentRect(qd_t *q)
{
    uint32_t d = clip_doc(q, SELF_ST);
    ak_t *a = ak(q, SELF_ST);
    if (!d) { put_rect(q, A(0), 0, 0, a->b[2], a->b[3]); return; }
    ak_t *da = ak(q, d);
    put_rect(q, A(0), da->f[0], da->f[1], fmax(da->f[2], a->b[2]), fmax(da->f[3], a->b[3]));
}
static void clip_visibleRect(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_rect(q, A(0), a->b[0], a->b[1], a->b[2], a->b[3]); }
static void clip_drawRect(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!a->draws_bg) return;
    if (a->bgcolor) fill_color(q, a->bgcolor, a->b[0], a->b[1], a->b[2], a->b[3]);
    else fill_rgba(q, 1, 1, 1, 1, a->b[0], a->b[1], a->b[2], a->b[3]);
}
static void clip_bg(qd_t *q) { uint32_t c = ak(q, SELF)->bgcolor; RET(c ? c : named_color(q, "controlBackgroundColor")); }
static void clip_setBg(qd_t *q) { set_obj(q, &ak(q, SELF)->bgcolor, ARG(0)); }
static void clip_drawsBg(qd_t *q) { RET(ak(q, SELF)->draws_bg); }
static void clip_setDrawsBg(qd_t *q) { ak(q, SELF)->draws_bg = ARG(0) & 0xFF; }
static void clip_initWithFrame(qd_t *q) { uint32_t self = SELF; v_initWithFrame(q); ak(q, self)->draws_bg = 1; RET(self); }
static void clip_postsBounds(qd_t *q) { RET(ak(q, SELF)->posts_bounds); }
static void clip_setPostsBounds(qd_t *q) { ak(q, SELF)->posts_bounds = ARG(0) & 0xFF; }
static void clip_scrollWheel(qd_t *q)
{
    uint32_t sup = ak(q, SELF)->superview;
    if (sup) send1(q, sup, "scrollWheel:", ARG(0));
}
static const qd_objc_method_t m_NSClipView[] = {
    { "-initWithFrame:", clip_initWithFrame }, { "-initWithCoder:", clip_initWithCoder }, { "-documentView", clip_documentView },
    { "-setDocumentView:", clip_setDocumentView }, { "-isFlipped", clip_isFlipped }, { "-scrollToPoint:", clip_scrollToPoint },
    { "-constrainScrollPoint:", clip_constrainPoint }, { "-documentRect", clip_documentRect },
    { "-documentVisibleRect", clip_visibleRect }, { "-drawRect:", clip_drawRect }, { "-backgroundColor", clip_bg },
    { "-setBackgroundColor:", clip_setBg }, { "-drawsBackground", clip_drawsBg }, { "-setDrawsBackground:", clip_setDrawsBg },
    { "-setCopiesOnScroll:", noop }, { "-copiesOnScroll", yes_ret }, { "-autoscroll:", nil_ret }, { "-setDocumentCursor:", noop },
    { "-documentCursor", nil_ret }, { "-viewFrameChanged:", noop }, { "-viewBoundsChanged:", noop },
    { "-postsBoundsChangedNotifications", clip_postsBounds }, { "-setPostsBoundsChangedNotifications:", clip_setPostsBounds },
    { "-scrollWheel:", clip_scrollWheel },
    { NULL }
};

/* scroll view: cell = clip view, extra[0] vertical scroller, extra[1] horizontal, flags in vertical/bezeled/... */
static uint32_t sv_clip(qd_t *q, uint32_t sv) { return ak(q, sv)->cell; }
static void sv_tile(qd_t *q, uint32_t sv)
{
    ak_t *a = ak(q, sv);
    double x = a->b[0], y = a->b[1], w = a->b[2], h = a->b[3];
    double in = a->border_type ? 1 : 0;
    x += in; y += in; w -= 2 * in; h -= 2 * in;
    uint32_t vs = a->extra[0], hs = a->extra[1], cv = a->cell;
    int hasv = a->has_v && vs, hash = a->has_h && hs;
    if (a->autohides && cv) {
        uint32_t d = clip_doc(q, cv);
        if (d) {
            ak_t *da = ak(q, d);
            if (hasv && da->f[3] <= h - (hash ? SCROLLER_W : 0)) hasv = 0;
            if (hash && da->f[2] <= w - (hasv ? SCROLLER_W : 0)) hash = 0;
        }
    }
    int fl = is_flipped(q, sv);
    double cw = w - (hasv ? SCROLLER_W : 0), ch = h - (hash ? SCROLLER_W : 0);
    if (vs) { ak(q, vs)->hidden = !hasv; if (hasv) view_set_frame(q, vs, x + cw, fl ? y : y + (hash ? SCROLLER_W : 0), SCROLLER_W, ch); }
    if (hs) { ak(q, hs)->hidden = !hash; if (hash) view_set_frame(q, hs, x, fl ? y + ch : y, cw, SCROLLER_W); }
    if (cv) view_set_frame(q, cv, x, fl ? y : y + (hash ? SCROLLER_W : 0), cw > 0 ? cw : 0, ch > 0 ? ch : 0);
    dirty(q, sv);
}
static void sv_reflect(qd_t *q, uint32_t sv)
{
    ak_t *a = ak(q, sv);
    uint32_t cv = a->cell, d = cv ? clip_doc(q, cv) : 0;
    if (!d) return;
    ak_t *c = ak(q, cv), *da = ak(q, d);
    double dh = da->f[3], dw = da->f[2];
    if (a->extra[0]) {
        ak_t *s = ak(q, a->extra[0]);
        s->dextra[1] = dh > 0 ? fmin(1, c->b[3] / dh) : 1;
        s->dvalue = dh > c->b[3] ? (c->b[1] - da->f[1]) / (dh - c->b[3]) : 0;
        if (!is_flipped(q, d)) s->dvalue = 1 - s->dvalue;
        dirty(q, a->extra[0]);
    }
    if (a->extra[1]) {
        ak_t *s = ak(q, a->extra[1]);
        s->dextra[1] = dw > 0 ? fmin(1, c->b[2] / dw) : 1;
        s->dvalue = dw > c->b[2] ? (c->b[0] - da->f[0]) / (dw - c->b[2]) : 0;
        dirty(q, a->extra[1]);
    }
    if (a->autohides) sv_tile(q, sv);
}
static void sv_set_clip(qd_t *q, uint32_t sv, uint32_t cv)
{
    ak_t *a = ak(q, sv);
    uint32_t old = a->cell;
    if (old == cv) return;
    if (old) view_remove(q, old);
    set_obj(q, &ak(q, sv)->cell, cv);
    if (cv && ak(q, cv)->superview != sv) view_add(q, sv, cv, -1, 0);
    sv_tile(q, sv);
}
static void sv_scroller_action(qd_t *q);
static void sv_set_scroller(qd_t *q, uint32_t sv, int which, uint32_t s)
{
    ak_t *a = ak(q, sv);
    uint32_t old = a->extra[which];
    if (old == s) return;
    if (old) { view_remove(q, old); release(q, old); }
    ak(q, sv)->extra[which] = retain(q, s);
    if (s) {
        if (ak(q, s)->superview != sv) view_add(q, sv, s, 1, 0);
        ak(q, s)->target = sv;
        ak(q, s)->action = qd_objc_sel(q, "_qrxScrollerMoved:");
    }
    sv_tile(q, sv);
}
static void sv_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    v_initWithFrame(q);
    ak_t *a = ak(q, self);
    uint32_t r[4] = { 0, 0, fw(a->f[2]), fw(a->f[3]) };
    uint32_t cv = qd_objc_send(q, send0(q, C(q, "NSClipView"), "alloc"), "initWithFrame:", 4, r);
    sv_set_clip(q, self, cv);
    release(q, cv);
    RET(self);
}
static void sv_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    uint32_t cv = dec_obj(q, coder, "NSContentView"), vs = dec_obj(q, coder, "NSVScroller"), hs = dec_obj(q, coder, "NSHScroller");
    uint32_t fl = dec_int(q, coder, "NSsFlags");
    ak_t *a = ak(q, self);
    a->has_v = (fl & 0x10) != 0;
    a->has_h = (fl & 0x20) != 0;
    a->autohides = (fl & 0x200) != 0;
    a->border_type = (int)(fl & 3);
    if (cv) { ak(q, self)->cell = retain(q, cv); if (ak(q, cv)->superview != self) view_add(q, self, cv, -1, 0); }
    if (vs) sv_set_scroller(q, self, 0, vs);
    if (hs) sv_set_scroller(q, self, 1, hs);
    sv_tile(q, self);
    sv_reflect(q, self);
    RET(self);
}
static void sv_documentView(qd_t *q) { uint32_t cv = sv_clip(q, SELF); RET(cv ? clip_doc(q, cv) : 0); }
static void sv_setDocumentView(qd_t *q) { uint32_t cv = sv_clip(q, SELF); if (cv) send1(q, cv, "setDocumentView:", ARG(0)); sv_tile(q, SELF); sv_reflect(q, SELF); }
static void sv_contentView(qd_t *q) { RET(sv_clip(q, SELF)); }
static void sv_setContentView(qd_t *q) { sv_set_clip(q, SELF, ARG(0)); }
static void sv_hasV(qd_t *q) { RET(ak(q, SELF)->has_v); }
static void sv_hasH(qd_t *q) { RET(ak(q, SELF)->has_h); }
static void sv_ensure_scroller(qd_t *q, uint32_t sv, int which)
{
    if (ak(q, sv)->extra[which]) return;
    uint32_t r[4] = { 0, 0, fw(SCROLLER_W), fw(SCROLLER_W) };
    uint32_t s = qd_objc_send(q, send0(q, C(q, "NSScroller"), "alloc"), "initWithFrame:", 4, r);
    sv_set_scroller(q, sv, which, s);
    release(q, s);
}
static void sv_setHasV(qd_t *q) { uint32_t self = SELF; ak(q, self)->has_v = ARG(0) & 0xFF; if (ak(q, self)->has_v) sv_ensure_scroller(q, self, 0); sv_tile(q, self); }
static void sv_setHasH(qd_t *q) { uint32_t self = SELF; ak(q, self)->has_h = ARG(0) & 0xFF; if (ak(q, self)->has_h) sv_ensure_scroller(q, self, 1); sv_tile(q, self); }
static void sv_autohides(qd_t *q) { RET(ak(q, SELF)->autohides); }
static void sv_setAutohides(qd_t *q) { ak(q, SELF)->autohides = ARG(0) & 0xFF; sv_tile(q, SELF); }
static void sv_vScroller(qd_t *q) { RET(ak(q, SELF)->extra[0]); }
static void sv_hScroller(qd_t *q) { RET(ak(q, SELF)->extra[1]); }
static void sv_setVScroller(qd_t *q) { sv_set_scroller(q, SELF, 0, ARG(0)); }
static void sv_setHScroller(qd_t *q) { sv_set_scroller(q, SELF, 1, ARG(0)); }
static void sv_visibleRect(qd_t *q)
{
    uint32_t cv = sv_clip(q, SELF_ST);
    ak_t *c = ak(q, cv);
    put_rect(q, A(0), c->b[0], c->b[1], c->b[2], c->b[3]);
}
static void sv_contentSize(qd_t *q) { uint32_t cv = sv_clip(q, SELF_ST); ak_t *c = ak(q, cv); put_pt(q, A(0), c->f[2], c->f[3]); }
static void sv_tile_m(qd_t *q) { sv_tile(q, SELF); }
static void sv_reflect_m(qd_t *q) { sv_reflect(q, SELF); }
static void sv_borderType(qd_t *q) { RET(ak(q, SELF)->border_type); }
static void sv_setBorderType(qd_t *q) { ak(q, SELF)->border_type = (int)ARG(0); sv_tile(q, SELF); }
static void sv_drawsBg(qd_t *q) { uint32_t cv = sv_clip(q, SELF); RET(cv ? ak(q, cv)->draws_bg : 0); }
static void sv_setDrawsBg(qd_t *q) { uint32_t cv = sv_clip(q, SELF); if (cv) ak(q, cv)->draws_bg = ARG(0) & 0xFF; }
static void sv_bg(qd_t *q) { uint32_t cv = sv_clip(q, SELF); RET(cv ? send0(q, cv, "backgroundColor") : 0); }
static void sv_setBg(qd_t *q) { uint32_t cv = sv_clip(q, SELF); if (cv) set_obj(q, &ak(q, cv)->bgcolor, ARG(0)); }
static void sv_resizeSubviews(qd_t *q) { sv_tile(q, SELF); sv_reflect(q, SELF); }
static void sv_scrollWheel(qd_t *q)
{
    uint32_t self = SELF, cv = sv_clip(q, self), e = ARG(0);
    if (!cv) return;
    double dy = wf(qd_r32(q, e + EV_DY)), dx = wf(qd_r32(q, e + EV_DX));
    ak_t *c = ak(q, cv);
    uint32_t d = clip_doc(q, cv);
    int fl = d ? is_flipped(q, d) : 0;
    clip_scroll_to(q, cv, c->b[0] - dx * 10, fl ? c->b[1] - dy * 10 : c->b[1] + dy * 10);
}
static void sv_scrollerMoved(qd_t *q)
{
    uint32_t self = SELF, s = ARG(0), cv = sv_clip(q, self);
    if (!cv) return;
    uint32_t d = clip_doc(q, cv);
    if (!d) return;
    ak_t *a = ak(q, self), *c = ak(q, cv), *da = ak(q, d), *sa = ak(q, s);
    if (s == a->extra[0]) {
        double v = is_flipped(q, d) ? sa->dvalue : 1 - sa->dvalue;
        clip_scroll_to(q, cv, c->b[0], da->f[1] + v * (da->f[3] - c->b[3]));
    } else clip_scroll_to(q, cv, da->f[0] + sa->dvalue * (da->f[2] - c->b[2]), c->b[1]);
}
static void sv_drawRect(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (a->border_type) frame_rgba(q, .6, .6, .6, a->b[0], a->b[1], a->b[2], a->b[3]);
}
/* +contentSizeForFrameSize:hasHorizontalScroller:hasVerticalScroller:borderType: (stret) */
static void svc_contentSize(qd_t *q)
{
    double w = wf(ARG_ST(0)), h = wf(ARG_ST(1)), b = ARG_ST(4) ? 2 : 0;
    put_pt(q, A(0), w - (ARG_ST(3) & 0xFF ? SCROLLER_W : 0) - b, h - (ARG_ST(2) & 0xFF ? SCROLLER_W : 0) - b);
}
static void svc_frameSize(qd_t *q)
{
    double w = wf(ARG_ST(0)), h = wf(ARG_ST(1)), b = ARG_ST(4) ? 2 : 0;
    put_pt(q, A(0), w + (ARG_ST(3) & 0xFF ? SCROLLER_W : 0) + b, h + (ARG_ST(2) & 0xFF ? SCROLLER_W : 0) + b);
}
static const qd_objc_method_t m_NSScrollView[] = {
    { "-initWithFrame:", sv_initWithFrame }, { "-initWithCoder:", sv_initWithCoder }, { "-documentView", sv_documentView },
    { "-setDocumentView:", sv_setDocumentView }, { "-contentView", sv_contentView }, { "-setContentView:", sv_setContentView },
    { "-hasVerticalScroller", sv_hasV }, { "-hasHorizontalScroller", sv_hasH }, { "-setHasVerticalScroller:", sv_setHasV },
    { "-setHasHorizontalScroller:", sv_setHasH }, { "-autohidesScrollers", sv_autohides }, { "-setAutohidesScrollers:", sv_setAutohides },
    { "-verticalScroller", sv_vScroller }, { "-horizontalScroller", sv_hScroller }, { "-setVerticalScroller:", sv_setVScroller },
    { "-setHorizontalScroller:", sv_setHScroller }, { "-documentVisibleRect", sv_visibleRect }, { "-contentSize", sv_contentSize },
    { "-tile", sv_tile_m }, { "-reflectScrolledClipView:", sv_reflect_m }, { "-borderType", sv_borderType },
    { "-setBorderType:", sv_setBorderType }, { "-drawsBackground", sv_drawsBg }, { "-setDrawsBackground:", sv_setDrawsBg },
    { "-backgroundColor", sv_bg }, { "-setBackgroundColor:", sv_setBg }, { "-setLineScroll:", noop }, { "-setPageScroll:", noop },
    { "-setVerticalLineScroll:", noop }, { "-setHorizontalLineScroll:", noop }, { "-setVerticalPageScroll:", noop },
    { "-setHorizontalPageScroll:", noop }, { "-lineScroll", one_f }, { "-verticalLineScroll", one_f }, { "-pageScroll", one_f },
    { "-setScrollsDynamically:", noop }, { "-scrollsDynamically", yes_ret }, { "-setDocumentCursor:", noop },
    { "-setHasVerticalRuler:", noop }, { "-setHasHorizontalRuler:", noop }, { "-setRulersVisible:", noop },
    { "-rulersVisible", nil_ret }, { "-setScrollerStyle:", noop }, { "-scrollerStyle", nil_ret },
    { "-resizeSubviewsWithOldSize:", sv_resizeSubviews }, { "-scrollWheel:", sv_scrollWheel },
    { "-_qrxScrollerMoved:", sv_scrollerMoved }, { "-drawRect:", sv_drawRect }, { "-isOpaque", nil_ret },
    { "+contentSizeForFrameSize:hasHorizontalScroller:hasVerticalScroller:borderType:", svc_contentSize },
    { "+frameSizeForContentSize:hasHorizontalScroller:hasVerticalScroller:borderType:", svc_frameSize },
    { NULL }
};

/* ================= NSToolbar / NSToolbarItem ================= */
static void tbi_initWithIdentifier(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    a->ident = retain(q, ARG(0));
    a->maxsz[0] = a->maxsz[1] = 32;
    a->minsz[0] = a->minsz[1] = 32;
    RET(self);
}
static void tbi_ident(qd_t *q) { RET(ak(q, SELF)->ident); }
static void tbi_label(qd_t *q) { uint32_t l = ak(q, SELF)->label; RET(l ? l : str(q, "")); }
static void tbi_setLabel(qd_t *q) { set_obj(q, &ak(q, SELF)->label, ARG(0)); }
static void tbi_paletteLabel(qd_t *q) { uint32_t l = ak(q, SELF)->alt_title; RET(l ? l : ak(q, SELF)->label); }
static void tbi_setPaletteLabel(qd_t *q) { set_obj(q, &ak(q, SELF)->alt_title, ARG(0)); }
static void tbi_toolTip(qd_t *q) { RET(ak(q, SELF)->tooltip); }
static void tbi_setToolTip(qd_t *q) { set_obj(q, &ak(q, SELF)->tooltip, ARG(0)); }
static void tbi_view(qd_t *q) { RET(ak(q, SELF)->represented); }
static void tbi_setView(qd_t *q) { set_obj(q, &ak(q, SELF)->represented, ARG(0)); }
static void tbi_minSize(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), a->minsz[0], a->minsz[1]); }
static void tbi_maxSize(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), a->maxsz[0], a->maxsz[1]); }
static void tbi_setMinSize(qd_t *q) { ak_t *a = ak(q, SELF); a->minsz[0] = wf(ARG(0)); a->minsz[1] = wf(ARG(1)); }
static void tbi_setMaxSize(qd_t *q) { ak_t *a = ak(q, SELF); a->maxsz[0] = wf(ARG(0)); a->maxsz[1] = wf(ARG(1)); }
static void tbi_toolbar(qd_t *q) { RET(ak(q, SELF)->parent); }
static void tbi_menuForm(qd_t *q) { RET(ak(q, SELF)->submenu); }
static void tbi_setMenuForm(qd_t *q) { set_obj(q, &ak(q, SELF)->submenu, ARG(0)); }
static void tbi_validate(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    uint32_t t = a->action ? target_for_action(q, a->action, a->target, self) : 0;
    if (t && responds(q, t, "validateToolbarItem:")) ak(q, self)->disabled = !(send1(q, t, "validateToolbarItem:", self) & 0xFF);
}
static void tbi_copy(qd_t *q)
{
    uint32_t self = SELF;
    uint32_t c = send1(q, send0(q, qd_r32(q, self), "alloc"), "initWithItemIdentifier:", ak(q, self)->ident);
    ak_t *a = ak(q, self), *b = ak(q, c);
    b->label = retain(q, a->label); b->alt_title = retain(q, a->alt_title); b->tooltip = retain(q, a->tooltip);
    b->image = retain(q, a->image); b->target = a->target; b->action = a->action; b->tag = a->tag;
    RET(c);
}
static void tbi_dealloc(qd_t *q)
{
    ak_t *a = akx(SELF);
    if (!a) return;
    release(q, a->ident); release(q, a->label); release(q, a->alt_title); release(q, a->tooltip);
    release(q, a->represented); release(q, a->image); release(q, a->submenu);
    ak_drop(SELF);
}
static void tbi_initWithCoder(qd_t *q) { RET(SELF); }
static void tbi_clicked(qd_t *q);
static const qd_objc_method_t m_NSToolbarItem[] = {
    { "-initWithItemIdentifier:", tbi_initWithIdentifier }, { "-initWithCoder:", tbi_initWithCoder },
    { "-itemIdentifier", tbi_ident }, { "-label", tbi_label }, { "-setLabel:", tbi_setLabel },
    { "-paletteLabel", tbi_paletteLabel }, { "-setPaletteLabel:", tbi_setPaletteLabel }, { "-toolTip", tbi_toolTip },
    { "-setToolTip:", tbi_setToolTip }, { "-view", tbi_view }, { "-setView:", tbi_setView }, { "-minSize", tbi_minSize },
    { "-maxSize", tbi_maxSize }, { "-setMinSize:", tbi_setMinSize }, { "-setMaxSize:", tbi_setMaxSize },
    { "-target", cell_target }, { "-setTarget:", cell_setTarget }, { "-action", cell_action }, { "-setAction:", cell_setAction },
    { "-tag", cell_tag }, { "-setTag:", cell_setTag }, { "-image", cell_image }, { "-setImage:", cell_setImage },
    { "-isEnabled", cell_isEnabled }, { "-setEnabled:", cell_setEnabled }, { "-toolbar", tbi_toolbar },
    { "-menuFormRepresentation", tbi_menuForm }, { "-setMenuFormRepresentation:", tbi_setMenuForm },
    { "-visibilityPriority", nil_ret }, { "-setVisibilityPriority:", noop }, { "-autovalidates", yes_ret },
    { "-setAutovalidates:", noop }, { "-validate", tbi_validate }, { "-allowsDuplicatesInToolbar", nil_ret },
    { "-copyWithZone:", tbi_copy }, { "-copy", tbi_copy }, { "-dealloc", tbi_dealloc }, { "-encodeWithCoder:", noop },
    { "-qrxToolbarItemClicked:", tbi_clicked },
    { NULL }
};
/* toolbar: ident, mdelegate, items, visible (state), display mode (cell_type), size mode (align) */
static uint32_t tb_make_item(qd_t *q, uint32_t tb, uint32_t ident)
{
    uint32_t d = ak(q, tb)->mdelegate, it = 0;
    const char *id = S(q, ident);
    if (d && responds(q, d, "toolbar:itemForItemIdentifier:willBeInsertedIntoToolbar:") && strncmp(id, "NSToolbar", 9)) {
        uint32_t a3[3] = { tb, ident, 1 };
        it = qd_objc_send(q, d, "toolbar:itemForItemIdentifier:willBeInsertedIntoToolbar:", 3, a3);
    }
    if (!it) it = ar(q, send1(q, send0(q, C(q, "NSToolbarItem"), "alloc"), "initWithItemIdentifier:", ident));
    return it;
}
static void tb_insert(qd_t *q, uint32_t tb, uint32_t ident, uint32_t at)
{
    uint32_t it = tb_make_item(q, tb, ident);
    if (!it) return;
    ak_t *a = ak(q, tb);
    if (!a->items) a->items = arr_new(q);
    uint32_t n = arr_n(q, ak(q, tb)->items);
    send2(q, ak(q, tb)->items, "insertObject:atIndex:", it, at > n ? n : at);
    ak(q, it)->parent = tb;
    uint32_t d = ak(q, tb)->mdelegate;
    if (d && responds(q, d, "toolbarWillAddItem:")) {
        uint32_t info = send2(q, C(q, "NSDictionary"), "dictionaryWithObject:forKey:", it, str(q, "item"));
        uint32_t nt = qd_ns_notification(q, str(q, "NSToolbarWillAddItemNotification"), tb, info);
        send1(q, d, "toolbarWillAddItem:", nt);
    }
}
static void tb_populate(qd_t *q, uint32_t tb)
{
    ak_t *a = ak(q, tb);
    if (a->nib_loaded) return;
    uint32_t d = a->mdelegate;
    if (!d || !responds(q, d, "toolbarDefaultItemIdentifiers:")) return;
    ak(q, tb)->nib_loaded = 1;
    uint32_t ids = send1(q, d, "toolbarDefaultItemIdentifiers:", tb);
    retain(q, ids);
    for (uint32_t i = 0, n = arr_n(q, ids); i < n; i++) tb_insert(q, tb, arr_at(q, ids, i), 0x7FFFFFFFu);
    release(q, ids);
}
static void tb_initWithIdentifier(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    a->ident = retain(q, ARG(0));
    a->items = arr_new(q);
    a = ak(q, self);
    a->visible = 1;
    RET(self);
}
static void tb_ident(qd_t *q) { RET(ak(q, SELF)->ident); }
static void tb_delegate(qd_t *q) { RET(ak(q, SELF)->mdelegate); }
static void tb_setDelegate(qd_t *q) { uint32_t self = SELF; ak(q, self)->mdelegate = ARG(0); tb_populate(q, self); }
static void tb_items(qd_t *q) { uint32_t self = SELF; tb_populate(q, self); ak_t *a = ak(q, self); if (!a->items) a->items = arr_new(q); RET(a->items); }
static void tb_insertItem(qd_t *q) { tb_insert(q, SELF, ARG(0), ARG(1)); }
static void tb_removeItem(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (ARG(0) < arr_n(q, a->items)) send1(q, a->items, "removeObjectAtIndex:", ARG(0));
}
static void tb_isVisible(qd_t *q) { RET(ak(q, SELF)->visible); }
static void tb_setVisible(qd_t *q)
{
    uint32_t self = SELF, w = ak(q, self)->window;
    ak(q, self)->visible = ARG(0) & 0xFF;
    if (w && akx(w) && ak(q, w)->toolbar == self) win_apply_frame(q, w);
}
static void tb_displayMode(qd_t *q) { RET(ak(q, SELF)->cell_type); }
static void tb_setDisplayMode(qd_t *q) { ak(q, SELF)->cell_type = (int)ARG(0); }
static void tb_sizeMode(qd_t *q) { RET(ak(q, SELF)->align); }
static void tb_setSizeMode(qd_t *q) { ak(q, SELF)->align = (int)ARG(0); }
static void tb_validate(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    for (uint32_t i = 0, n = arr_n(q, a->items); i < n; i++) send0(q, arr_at(q, ak(q, self)->items, i), "validate");
}
static void tb_selected(qd_t *q) { RET(ak(q, SELF)->sel_item); }
static void tb_setSelected(qd_t *q) { set_obj(q, &ak(q, SELF)->sel_item, ARG(0)); }
static const qd_objc_method_t m_NSToolbar[] = {
    { "-initWithIdentifier:", tb_initWithIdentifier }, { "-identifier", tb_ident }, { "-delegate", tb_delegate },
    { "-setDelegate:", tb_setDelegate }, { "-items", tb_items }, { "-visibleItems", tb_items },
    { "-insertItemWithItemIdentifier:atIndex:", tb_insertItem }, { "-removeItemAtIndex:", tb_removeItem },
    { "-isVisible", tb_isVisible }, { "-setVisible:", tb_setVisible }, { "-displayMode", tb_displayMode },
    { "-setDisplayMode:", tb_setDisplayMode }, { "-sizeMode", tb_sizeMode }, { "-setSizeMode:", tb_setSizeMode },
    { "-allowsUserCustomization", nil_ret }, { "-setAllowsUserCustomization:", noop }, { "-autosavesConfiguration", nil_ret },
    { "-setAutosavesConfiguration:", noop }, { "-validateVisibleItems", tb_validate }, { "-showsBaselineSeparator", yes_ret },
    { "-setShowsBaselineSeparator:", noop }, { "-selectedItemIdentifier", tb_selected }, { "-setSelectedItemIdentifier:", tb_setSelected },
    { "-customizationPaletteIsRunning", nil_ret }, { "-runCustomizationPalette:", noop }, { "-configurationDictionary", nil_ret },
    { "-setConfigurationFromDictionary:", noop }, { "-setAllowsExtensionItems:", noop }, { "-isEqual:", nil_ret_eq },
    { NULL }
};

/* ================= NSTrackingArea, NSShadow ================= */
static void ta_init(qd_t *q)   /* -initWithRect:options:owner:userInfo: */
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    for (int i = 0; i < 4; i++) a->f[i] = wf(ARG(i));
    a->mods = (int)ARG(4);
    a->target = ARG(5);
    a->represented = retain(q, ARG(6));
    RET(self);
}
static void ta_rect(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_rect(q, A(0), a->f[0], a->f[1], a->f[2], a->f[3]); }
static void ta_options(qd_t *q) { RET((uint32_t)ak(q, SELF)->mods); }
static void ta_owner(qd_t *q) { RET(ak(q, SELF)->target); }
static void ta_userInfo(qd_t *q) { RET(ak(q, SELF)->represented); }
static void ta_dealloc(qd_t *q) { ak_t *a = akx(SELF); if (a) { release(q, a->represented); ak_drop(SELF); } }
static const qd_objc_method_t m_NSTrackingArea[] = {
    { "-initWithRect:options:owner:userInfo:", ta_init }, { "-rect", ta_rect }, { "-options", ta_options },
    { "-owner", ta_owner }, { "-userInfo", ta_userInfo }, { "-dealloc", ta_dealloc },
    { NULL }
};
static void v_addTrackingArea(qd_t *q) { ak_t *a = ak(q, SELF); if (!a->tracking) a->tracking = arr_new(q); if (ARG(0)) send1(q, ak(q, SELF)->tracking, "addObject:", ARG(0)); }
static void v_removeTrackingArea(qd_t *q) { ak_t *a = ak(q, SELF); if (a->tracking) send1(q, a->tracking, "removeObject:", ARG(0)); }
static void v_trackingAreas(qd_t *q) { ak_t *a = ak(q, SELF); if (!a->tracking) a->tracking = arr_new(q); RET(ak(q, SELF)->tracking); }
static const qd_objc_method_t m_NSView_tracking[] = {
    { "-addTrackingArea:", v_addTrackingArea }, { "-removeTrackingArea:", v_removeTrackingArea }, { "-trackingAreas", v_trackingAreas },
    { "-_setDrawsOwnDescendants:", noop }, { "-_drawsOwnDescendants", nil_ret }, { "-updateTrackingAreas", noop },
    { NULL }
};
/* NSApplication: scripting and window-server details */
static void app_orderedDocuments(qd_t *q)
{
    uint32_t dc = send0(q, C(q, "NSDocumentController"), "sharedDocumentController");
    uint32_t d = dc ? send0(q, dc, "documents") : 0;
    RET(d ? d : send0(q, C(q, "NSArray"), "array"));
}
static void app_contextID(qd_t *q) { RET(1); }
static const qd_objc_method_t m_NSApplication_more[] = {
    { "-orderedDocuments", app_orderedDocuments }, { "-contextID", app_contextID },
    { NULL }
};
static void sh_init(qd_t *q) { RET(SELF); }
static void sh_offset(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), a->f[0], a->f[1]); }
static void sh_setOffset(qd_t *q) { ak_t *a = ak(q, SELF); a->f[0] = wf(ARG(0)); a->f[1] = wf(ARG(1)); }
static void sh_blur(qd_t *q) { qd_fret(q, ak(q, SELF)->dvalue); }
static void sh_setBlur(qd_t *q) { ak(q, SELF)->dvalue = qd_farg(q, 0); }
static void sh_color(qd_t *q) { RET(ak(q, SELF)->color); }
static void sh_setColor(qd_t *q) { set_obj(q, &ak(q, SELF)->color, ARG(0)); }
static void sh_dealloc(qd_t *q) { ak_t *a = akx(SELF); if (a) { release(q, a->color); ak_drop(SELF); } }
static const qd_objc_method_t m_NSShadow[] = {
    { "-init", sh_init }, { "-shadowOffset", sh_offset }, { "-setShadowOffset:", sh_setOffset }, { "-shadowBlurRadius", sh_blur },
    { "-setShadowBlurRadius:", sh_setBlur }, { "-shadowColor", sh_color }, { "-setShadowColor:", sh_setColor }, { "-set", noop },
    { "-copyWithZone:", self_retain }, { "-dealloc", sh_dealloc }, { "-initWithCoder:", sh_init }, { "-encodeWithCoder:", noop },
    { NULL }
};

/* ================= NSViewController ================= */
/* nib_name, extra[0] bundle, represented, label = title, extra[1] view */
static void vc_initWithNib(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    a->nib_name = retain(q, ARG(0));
    ak(q, self)->extra[0] = retain(q, ARG(1));
    RET(self);
}
static void vc_init(qd_t *q) { RET(SELF); }
static void vc_loadView(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    if (!a->nib_name) return;
    uint32_t bundle = a->extra[0] ? a->extra[0] : send1(q, C(q, "NSBundle"), "bundleForClass:", qd_r32(q, self));
    uint32_t p = nib_path(q, bundle, a->nib_name);
    if (p) load_nib(q, S(q, p), self, 0);
    else fprintf(stderr, "qrx-darwin: view nib %s not found\n", S(q, a->nib_name));
}
static void vc_view(qd_t *q)
{
    uint32_t self = SELF;
    if (!ak(q, self)->extra[1] && !ak(q, self)->nib_loaded) {
        ak(q, self)->nib_loaded = 1;
        send0(q, self, "loadView");
    }
    RET(ak(q, self)->extra[1]);
}
static void vc_setView(qd_t *q) { set_obj(q, &ak(q, SELF)->extra[1], ARG(0)); }
static void vc_nibName(qd_t *q) { RET(ak(q, SELF)->nib_name); }
static void vc_nibBundle(qd_t *q) { RET(ak(q, SELF)->extra[0]); }
static void vc_represented(qd_t *q) { RET(ak(q, SELF)->represented); }
static void vc_setRepresented(qd_t *q) { set_obj(q, &ak(q, SELF)->represented, ARG(0)); }
static void vc_title(qd_t *q) { RET(ak(q, SELF)->label); }
static void vc_setTitle(qd_t *q) { set_obj(q, &ak(q, SELF)->label, ARG(0)); }
static const qd_objc_method_t m_NSViewController[] = {
    { "-initWithNibName:bundle:", vc_initWithNib }, { "-init", vc_init }, { "-loadView", vc_loadView }, { "-view", vc_view },
    { "-setView:", vc_setView }, { "-nibName", vc_nibName }, { "-nibBundle", vc_nibBundle }, { "-representedObject", vc_represented },
    { "-setRepresentedObject:", vc_setRepresented }, { "-title", vc_title }, { "-setTitle:", vc_setTitle },
    { "-commitEditing", yes_ret }, { "-discardEditing", noop }, { "-initWithCoder:", vc_init },
    { NULL }
};

/* ================= NSAnimation / NSViewAnimation ================= */
/* dvalue duration, dextra[0] progress, mdelegate, items view animations, animating */
static void an_initWithDuration(qd_t *q)   /* -initWithDuration:animationCurve: (a double, then the curve) */
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    a->dvalue = qd_farg(q, 0);
    a->tag = (int)ARG(2);
    RET(self);
}
static void an_init(qd_t *q) { ak(q, SELF)->dvalue = 0.5; RET(SELF); }
static void an_apply_views(qd_t *q, uint32_t self)
{
    ak_t *a = ak(q, self);
    uint32_t list = a->items;
    for (uint32_t i = 0, n = arr_n(q, list); i < n; i++) {
        uint32_t d = arr_at(q, list, i);
        uint32_t target = send1(q, d, "objectForKey:", str(q, "NSViewAnimationTargetKey"));
        uint32_t end = send1(q, d, "objectForKey:", str(q, "NSViewAnimationEndFrameKey"));
        uint32_t effect = send1(q, d, "objectForKey:", str(q, "NSViewAnimationEffectKey"));
        if (!target) continue;
        if (end) {
            uint32_t buf = qd_data_alloc(q, 16, 4);
            send1(q, end, "getValue:", buf);
            uint32_t r[4] = { qd_r32(q, buf), qd_r32(q, buf + 4), qd_r32(q, buf + 8), qd_r32(q, buf + 12) };
            if (qd_objc_is_kind(q, target, C(q, "NSWindow"))) { uint32_t r5[5] = { r[0], r[1], r[2], r[3], 1 }; qd_objc_send(q, target, "setFrame:display:", 5, r5); }
            else qd_objc_send(q, target, "setFrame:", 4, r);
        }
        if (effect) {
            const char *e = S(q, effect);
            if (strstr(e, "FadeOut")) { if (qd_objc_is_kind(q, target, C(q, "NSWindow"))) send1(q, target, "orderOut:", 0); else send1(q, target, "setHidden:", 1); }
            else if (strstr(e, "FadeIn")) { if (qd_objc_is_kind(q, target, C(q, "NSWindow"))) send1(q, target, "orderFront:", 0); else send1(q, target, "setHidden:", 0); }
        }
    }
}
/* the animation runs to its end at once: the progress jumps to 1 */
static void an_start(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    uint32_t d = a->mdelegate;
    if (d && responds(q, d, "animationShouldStart:") && !(send1(q, d, "animationShouldStart:", self) & 0xFF)) return;
    retain(q, self);
    ak(q, self)->animating = 1;
    send_f(q, self, "setCurrentProgress:", 1.0);
    ak(q, self)->animating = 0;
    if (d && responds(q, d, "animationDidEnd:")) send1(q, d, "animationDidEnd:", self);
    qd_ns_post(q, "NSAnimationDidEndNotification", self, 0);
    release(q, self);
}
static void an_stop(qd_t *q)
{
    uint32_t self = SELF;
    if (!ak(q, self)->animating) return;
    ak(q, self)->animating = 0;
    uint32_t d = ak(q, self)->mdelegate;
    if (d && responds(q, d, "animationDidStop:")) send1(q, d, "animationDidStop:", self);
}
static void an_setProgress(qd_t *q)
{
    uint32_t self = SELF;
    ak(q, self)->dextra[0] = qd_farg(q, 0);
    if (ak(q, self)->dextra[0] >= 1 && ak(q, self)->items) an_apply_views(q, self);
}
static void an_progress(qd_t *q) { qd_fret(q, ak(q, SELF)->dextra[0]); }
static void an_currentValue(qd_t *q) { qd_fret(q, ak(q, SELF)->dextra[0]); }
static void an_isAnimating(qd_t *q) { RET(ak(q, SELF)->animating); }
static void an_duration(qd_t *q) { qd_fret(q, ak(q, SELF)->dvalue); }
static void an_setDuration(qd_t *q) { ak(q, SELF)->dvalue = qd_farg(q, 0); }
static void an_delegate(qd_t *q) { RET(ak(q, SELF)->mdelegate); }
static void an_setDelegate(qd_t *q) { ak(q, SELF)->mdelegate = ARG(0); }
static void an_initWithViews(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    a->dvalue = 0.5;
    a->items = retain(q, ARG(0));
    RET(self);
}
static void an_viewAnimations(qd_t *q) { RET(ak(q, SELF)->items); }
static void an_setViewAnimations(qd_t *q) { set_obj(q, &ak(q, SELF)->items, ARG(0)); }
static void an_curve(qd_t *q) { RET((uint32_t)ak(q, SELF)->tag); }
static void an_setCurve(qd_t *q) { ak(q, SELF)->tag = (int)ARG(0); }
static void an_dealloc(qd_t *q) { ak_t *a = akx(SELF); if (a) { release(q, a->items); ak_drop(SELF); } }
static const qd_objc_method_t m_NSAnimation[] = {
    { "-initWithDuration:animationCurve:", an_initWithDuration }, { "-init", an_init }, { "-startAnimation", an_start },
    { "-stopAnimation", an_stop }, { "-setCurrentProgress:", an_setProgress }, { "-currentProgress", an_progress },
    { "-currentValue", an_currentValue }, { "-isAnimating", an_isAnimating }, { "-duration", an_duration },
    { "-setDuration:", an_setDuration }, { "-delegate", an_delegate }, { "-setDelegate:", an_setDelegate },
    { "-animationCurve", an_curve }, { "-setAnimationCurve:", an_setCurve }, { "-setAnimationBlockingMode:", noop },
    { "-animationBlockingMode", nil_ret }, { "-setFrameRate:", noop }, { "-frameRate", zero_f }, { "-runLoopModesForAnimating", nil_ret },
    { "-setProgressMarks:", noop }, { "-progressMarks", nil_ret }, { "-addProgressMark:", noop }, { "-removeProgressMark:", noop },
    { "-startWhenAnimation:reachesProgress:", noop }, { "-stopWhenAnimation:reachesProgress:", noop },
    { "-clearStartAnimation", noop }, { "-clearStopAnimation", noop }, { "-dealloc", an_dealloc },
    { NULL }
};
static const qd_objc_method_t m_NSViewAnimation[] = {
    { "-initWithViewAnimations:", an_initWithViews }, { "-viewAnimations", an_viewAnimations },
    { "-setViewAnimations:", an_setViewAnimations },
    { NULL }
};

/* ================= NSWorkspace ================= */
static void ws_shared(qd_t *q) { static uint32_t w; if (!w) w = send0(q, send0(q, C(q, "NSWorkspace"), "alloc"), "init"); RET(w); }
static void ws_center(qd_t *q)
{
    static uint32_t c;
    if (!c) c = send0(q, send0(q, C(q, "NSNotificationCenter"), "alloc"), "init");
    RET(c);
}
static void ws_icon(qd_t *q) { uint32_t i = img_new(q, 32, 32); RET(ar(q, i)); }
static void ws_emptyArray(qd_t *q) { RET(send0(q, C(q, "NSArray"), "array")); }
static void ws_isPackage(qd_t *q)
{
    const char *p = S(q, ARG(0));
    const char *e = strrchr(p, '.');
    RET(e && (!strcmp(e, ".app") || !strcmp(e, ".bundle") || !strcmp(e, ".framework") || !strcmp(e, ".plugin") || !strcmp(e, ".rtfd")));
}
static void ws_init(qd_t *q) { RET(SELF); }
static const qd_objc_method_t m_NSWorkspace[] = {
    { "+sharedWorkspace", ws_shared }, { "-init", ws_init }, { "-notificationCenter", ws_center }, { "-iconForFile:", ws_icon },
    { "-iconForFileType:", ws_icon }, { "-iconForFiles:", ws_icon }, { "-openURL:", nil_ret }, { "-openFile:", nil_ret },
    { "-openFile:withApplication:", nil_ret }, { "-openFile:withApplication:andDeactivate:", nil_ret },
    { "-openURLs:withAppBundleIdentifier:options:additionalEventParamDescriptor:launchIdentifiers:", nil_ret },
    { "-launchApplication:", nil_ret }, { "-launchAppWithBundleIdentifier:options:additionalEventParamDescriptor:launchIdentifier:", nil_ret },
    { "-fullPathForApplication:", nil_ret }, { "-absolutePathForAppBundleWithIdentifier:", nil_ret },
    { "-URLForApplicationWithBundleIdentifier:", nil_ret }, { "-URLForApplicationToOpenURL:", nil_ret },
    { "-activeApplication", nil_ret }, { "-launchedApplications", ws_emptyArray }, { "-runningApplications", ws_emptyArray },
    { "-frontmostApplication", nil_ret }, { "-selectFile:inFileViewerRootedAtPath:", nil_ret }, { "-isFilePackageAtPath:", ws_isPackage },
    { "-getInfoForFile:application:type:", nil_ret }, { "-mountedLocalVolumePaths", ws_emptyArray },
    { "-mountedRemovableMedia", ws_emptyArray }, { "-noteFileSystemChanged:", noop }, { "-noteFileSystemChanged", noop },
    { "-setIcon:forFile:options:", nil_ret }, { "-typeOfFile:error:", nil_ret }, { "-localizedDescriptionForType:", nil_ret },
    { "-performFileOperation:source:destination:files:tag:", nil_ret }, { "-desktopImageURLForScreen:", nil_ret },
    { "-getFileSystemInfoForPath:isRemovable:isWritable:isUnmountable:description:type:", nil_ret },
    { "-checkForRemovableMedia", noop }, { "-hideOtherApplications", noop }, { "-extendPowerOffBy:", nil_ret },
    { "-userDefaultsChanged", nil_ret }, { "-recycleURLs:completionHandler:", noop }, { "-type:conformsToType:", nil_ret },
    { "-preferredFilenameExtensionForType:", nil_ret }, { "-filenameExtension:isValidForType:", nil_ret },
    { NULL }
};

/* ---- NSAttributedString / NSMutableAttributedString / NSTextStorage: the characters only (ak->value), no
   attributes; RTF is read as plain text ---- */
static void rtf_put(char **o, size_t *n, size_t *cap, uint32_t c)
{
    if (*n + 5 >= *cap) { *cap = *cap ? *cap * 2 : 256; *o = realloc(*o, *cap); }
    char *p = *o + *n;
    if (c < 0x80) { p[0] = (char)c; *n += 1; }
    else if (c < 0x800) { p[0] = (char)(0xC0 | c >> 6); p[1] = (char)(0x80 | (c & 63)); *n += 2; }
    else { p[0] = (char)(0xE0 | c >> 12); p[1] = (char)(0x80 | (c >> 6 & 63)); p[2] = (char)(0x80 | (c & 63)); *n += 3; }
}
static uint32_t cp1252(uint8_t b)
{
    static const uint16_t hi[32] = { 0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039,
        0x152, 0x8D, 0x17D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A,
        0x153, 0x9D, 0x17E, 0x178 };
    return b >= 0x80 && b < 0xA0 ? hi[b - 0x80] : b;
}
/* RTF to UTF-8 plain text (malloc'ed): paragraphs become '\n', tables of fonts/colours/styles, info and
   ignorable destinations are skipped */
static char *rtf_to_text(const uint8_t *d, size_t len)
{
    char *o = NULL; size_t n = 0, cap = 0;
    int depth = 0, skip = 0, uc = 1, pend_skip = 0;   /* skip: group depth being skipped (0 none) */
    for (size_t i = 0; i < len; ) {
        uint8_t c = d[i];
        if (c == '{') { depth++; i++; continue; }
        if (c == '}') { if (skip && depth <= skip) skip = 0; depth--; i++; continue; }
        if (c == '\r' || c == '\n') { i++; continue; }
        if (c != '\\') {
            i++;
            if (pend_skip) { pend_skip--; continue; }
            if (!skip) rtf_put(&o, &n, &cap, c >= 0x80 ? cp1252(c) : c);
            continue;
        }
        i++;
        if (i >= len) break;
        c = d[i];
        if (c == '\\' || c == '{' || c == '}') { i++; if (!skip) rtf_put(&o, &n, &cap, c); continue; }
        if (c == '*') { i++; if (!skip) skip = depth; continue; }
        if (c == '\'') {
            unsigned v = 0;
            if (i + 2 < len + 0 && sscanf((const char *)d + i + 1, "%2x", &v) == 1) {}
            i += 3;
            if (pend_skip) { pend_skip--; continue; }
            if (!skip) rtf_put(&o, &n, &cap, cp1252((uint8_t)v));
            continue;
        }
        if (c == '\n' || c == '\r') { i++; if (!skip) rtf_put(&o, &n, &cap, '\n'); continue; }
        if (c == '~') { i++; if (!skip) rtf_put(&o, &n, &cap, 0xA0); continue; }
        if (c == '-' || c == '_') { i++; continue; }
        char w[32]; int wl = 0;
        while (i < len && ((d[i] >= 'a' && d[i] <= 'z') || (d[i] >= 'A' && d[i] <= 'Z'))) { if (wl < 31) w[wl++] = (char)d[i]; i++; }
        w[wl] = 0;
        int has = 0; long num = 0, sg = 1;
        if (i < len && d[i] == '-') { sg = -1; i++; }
        while (i < len && d[i] >= '0' && d[i] <= '9') { num = num * 10 + (d[i] - '0'); has = 1; i++; }
        num *= sg;
        if (i < len && d[i] == ' ') i++;
        if (!wl) continue;
        if (!strcmp(w, "fonttbl") || !strcmp(w, "colortbl") || !strcmp(w, "stylesheet") || !strcmp(w, "info") ||
            !strcmp(w, "pict") || !strcmp(w, "expandedcolortbl") || !strcmp(w, "listtable") || !strcmp(w, "listoverridetable") ||
            !strcmp(w, "header") || !strcmp(w, "footer") || !strcmp(w, "NeXTGraphic")) { if (!skip) skip = depth; continue; }
        if (skip) continue;
        if (!strcmp(w, "uc") && has) { uc = (int)num; continue; }
        if (!strcmp(w, "u") && has) { rtf_put(&o, &n, &cap, (uint32_t)(num < 0 ? num + 65536 : num)); pend_skip = uc; continue; }
        if (!strcmp(w, "par") || !strcmp(w, "line") || !strcmp(w, "sect") || !strcmp(w, "page")) rtf_put(&o, &n, &cap, '\n');
        else if (!strcmp(w, "tab")) rtf_put(&o, &n, &cap, '\t');
        else if (!strcmp(w, "emdash")) rtf_put(&o, &n, &cap, 0x2014);
        else if (!strcmp(w, "endash")) rtf_put(&o, &n, &cap, 0x2013);
        else if (!strcmp(w, "bullet")) rtf_put(&o, &n, &cap, 0x2022);
        else if (!strcmp(w, "lquote")) rtf_put(&o, &n, &cap, 0x2018);
        else if (!strcmp(w, "rquote")) rtf_put(&o, &n, &cap, 0x2019);
        else if (!strcmp(w, "ldblquote")) rtf_put(&o, &n, &cap, 0x201C);
        else if (!strcmp(w, "rdblquote")) rtf_put(&o, &n, &cap, 0x201D);
    }
    rtf_put(&o, &n, &cap, 0);
    return o;
}
/* the text of an NSData holding RTF (or plain text) as an NSString */
static uint32_t rtf_data_string(qd_t *q, uint32_t data)
{
    uint32_t n = data ? (uint32_t)send0(q, data, "length") : 0, p = data ? send0(q, data, "bytes") : 0;
    if (!n || !p) return str(q, "");
    const uint8_t *d = qd_ptr(q, p);
    if (n >= 5 && !memcmp(d, "{\\rtf", 5)) {
        char *t = rtf_to_text(d, n);
        uint32_t s = str(q, t ? t : "");
        free(t);
        return s;
    }
    char *t = malloc(n + 1);
    memcpy(t, d, n); t[n] = 0;
    uint32_t s = str(q, t);
    free(t);
    return s;
}
static uint32_t as_string(qd_t *q, uint32_t o) { uint32_t s = ak(q, o)->value; return s ? s : str(q, ""); }
static void as_changed(qd_t *q, uint32_t o)
{
    uint32_t tv = ak(q, o)->control_view;            /* NSTextStorage: its text view */
    if (tv) { ak(q, tv)->dvalue = -1; dirty(q, tv); }
}
static void as_set(qd_t *q, uint32_t o, uint32_t s)
{
    if (s && qd_objc_responds(q, s, "string") && !qd_objc_responds(q, s, "characterAtIndex:")) s = send0(q, s, "string");
    s = s ? send0(q, s, "copy") : 0;
    ak_t *a = ak(q, o);
    uint32_t old = a->value;
    a->value = s;
    release(q, old);
    as_changed(q, o);
}
static void as_init(qd_t *q) { as_set(q, SELF, 0); RET(SELF); }
static void as_initWithString(qd_t *q) { as_set(q, SELF, ARG(0)); RET(SELF); }
static void as_initWithRTF(qd_t *q)
{
    if (ARG(1)) qd_w32(q, ARG(1), 0);
    uint32_t s = rtf_data_string(q, ARG(0));
    as_set(q, SELF, s);
    RET(SELF);
}
static void as_initWithData(qd_t *q)   /* initWithData:options:documentAttributes:error: */
{
    if (ARG(2)) qd_w32(q, ARG(2), 0);
    as_set(q, SELF, rtf_data_string(q, ARG(0)));
    RET(SELF);
}
static void as_initWithPath(qd_t *q)   /* initWithPath:documentAttributes:, initWithURL:… */
{
    uint32_t p = ARG(0);
    if (p && qd_objc_responds(q, p, "path") && !qd_objc_responds(q, p, "characterAtIndex:")) p = send0(q, p, "path");
    uint32_t d = p ? send1(q, C(q, "NSData"), "dataWithContentsOfFile:", p) : 0;
    if (ARG(1)) qd_w32(q, ARG(1), 0);
    if (!d) { release(q, SELF); RET(0); return; }
    as_set(q, SELF, rtf_data_string(q, d));
    RET(SELF);
}
static void as_string_m(qd_t *q) { RET(as_string(q, SELF)); }
static void as_length(qd_t *q) { RET(send0(q, as_string(q, SELF), "length")); }
static void as_attributesAt(qd_t *q)
{
    if (ARG(1)) { qd_w32(q, ARG(1), 0); qd_w32(q, ARG(1) + 4, send0(q, as_string(q, SELF), "length")); }
    RET(send0(q, C(q, "NSDictionary"), "dictionary"));
}
static void as_attributeAt(qd_t *q) { if (ARG(2)) { qd_w32(q, ARG(2), 0); qd_w32(q, ARG(2) + 4, send0(q, as_string(q, SELF), "length")); } RET(0); }
static void as_copy(qd_t *q) { uint32_t o = send0(q, C(q, "NSAttributedString"), "alloc"); RET(send1(q, o, "initWithString:", as_string(q, SELF))); }
static void as_mutableCopy(qd_t *q) { uint32_t o = send0(q, C(q, "NSMutableAttributedString"), "alloc"); RET(send1(q, o, "initWithString:", as_string(q, SELF))); }
static void as_substring(qd_t *q)
{
    uint32_t r[2] = { ARG(0), ARG(1) };
    uint32_t s = qd_objc_send(q, as_string(q, SELF), "substringWithRange:", 2, r);
    RET(ar(q, send1(q, send0(q, C(q, "NSAttributedString"), "alloc"), "initWithString:", s)));
}
static void as_isEqual(qd_t *q)
{
    uint32_t o = ARG(0);
    RET(o && qd_objc_responds(q, o, "string") ? send1(q, as_string(q, SELF), "isEqualToString:", send0(q, o, "string")) & 0xFF : 0);
}
static void as_size(qd_t *q)   /* -size: the text in the default font, one line */
{
    const char *s = S(q, as_string(q, SELF));
    put_pt(q, A(0), text_width(q, s, default_font(q, 12)), 15);
}
static void mas_replace(qd_t *q)   /* replaceCharactersInRange:withString: / withAttributedString: */
{
    uint32_t s = ARG(2);
    if (s && qd_objc_responds(q, s, "string") && !qd_objc_responds(q, s, "characterAtIndex:")) s = send0(q, s, "string");
    uint32_t m = send1(q, C(q, "NSMutableString"), "stringWithString:", as_string(q, SELF));
    uint32_t r[3] = { ARG(0), ARG(1), s ? s : str(q, "") };
    qd_objc_send(q, m, "replaceCharactersInRange:withString:", 3, r);
    as_set(q, SELF, m);
}
static void mas_delete(qd_t *q)
{
    uint32_t m = send1(q, C(q, "NSMutableString"), "stringWithString:", as_string(q, SELF));
    uint32_t r[3] = { ARG(0), ARG(1), str(q, "") };
    qd_objc_send(q, m, "replaceCharactersInRange:withString:", 3, r);
    as_set(q, SELF, m);
}
static void mas_append(qd_t *q)
{
    uint32_t s = ARG(0);
    if (s && qd_objc_responds(q, s, "string") && !qd_objc_responds(q, s, "characterAtIndex:")) s = send0(q, s, "string");
    uint32_t m = send1(q, C(q, "NSMutableString"), "stringWithString:", as_string(q, SELF));
    if (s) send1(q, m, "appendString:", s);
    as_set(q, SELF, m);
}
static void mas_insert(qd_t *q)   /* insertAttributedString:atIndex: */
{
    uint32_t s = ARG(0);
    if (s && qd_objc_responds(q, s, "string")) s = send0(q, s, "string");
    uint32_t m = send1(q, C(q, "NSMutableString"), "stringWithString:", as_string(q, SELF));
    uint32_t r[3] = { ARG(1), 0, s ? s : str(q, "") };
    qd_objc_send(q, m, "replaceCharactersInRange:withString:", 3, r);
    as_set(q, SELF, m);
}
static void mas_setAttributed(qd_t *q) { as_set(q, SELF, ARG(0)); }
static void mas_mutableString(qd_t *q) { RET(send1(q, C(q, "NSMutableString"), "stringWithString:", as_string(q, SELF))); }
static void mas_readFromData(qd_t *q)   /* readFromData:options:documentAttributes:(error:) */
{
    if (ARG(2)) qd_w32(q, ARG(2), 0);
    as_set(q, SELF, rtf_data_string(q, ARG(0)));
    RET(1);
}

#define ATTRIBUTED_METHODS \
    { "-init", as_init }, { "-initWithString:", as_initWithString }, { "-initWithString:attributes:", as_initWithString }, \
    { "-initWithAttributedString:", as_initWithString }, { "-initWithRTF:documentAttributes:", as_initWithRTF }, \
    { "-initWithRTFD:documentAttributes:", as_initWithRTF }, { "-initWithHTML:documentAttributes:", as_initWithRTF }, \
    { "-initWithData:options:documentAttributes:error:", as_initWithData }, \
    { "-initWithPath:documentAttributes:", as_initWithPath }, { "-initWithURL:documentAttributes:", as_initWithPath }, \
    { "-initWithURL:options:documentAttributes:error:", as_initWithPath }, \
    { "-string", as_string_m }, { "-length", as_length }, { "-attributesAtIndex:effectiveRange:", as_attributesAt }, \
    { "-attributesAtIndex:longestEffectiveRange:inRange:", as_attributesAt }, \
    { "-attribute:atIndex:effectiveRange:", as_attributeAt }, { "-attribute:atIndex:longestEffectiveRange:inRange:", as_attributeAt }, \
    { "-copyWithZone:", as_copy }, { "-copy", as_copy }, { "-mutableCopyWithZone:", as_mutableCopy }, \
    { "-mutableCopy", as_mutableCopy }, { "-attributedSubstringFromRange:", as_substring }, \
    { "-isEqualToAttributedString:", as_isEqual }, { "-size", as_size }, \
    { "-RTFFromRange:documentAttributes:", nil_ret }, { "-dataFromRange:documentAttributes:error:", nil_ret }, \
    { "-fontAttributesInRange:", as_attributeAt }, { "-containsAttachments", nil_ret }, \
    { "-description", as_string_m }

static const qd_objc_method_t m_NSAttributedString[] = { ATTRIBUTED_METHODS, { NULL } };
#define MUTABLE_ATTRIBUTED_METHODS \
    ATTRIBUTED_METHODS, \
    { "-replaceCharactersInRange:withString:", mas_replace }, { "-replaceCharactersInRange:withAttributedString:", mas_replace }, \
    { "-deleteCharactersInRange:", mas_delete }, { "-appendAttributedString:", mas_append }, \
    { "-insertAttributedString:atIndex:", mas_insert }, { "-setAttributedString:", mas_setAttributed }, \
    { "-mutableString", mas_mutableString }, { "-setAttributes:range:", noop }, { "-addAttribute:value:range:", noop }, \
    { "-addAttributes:range:", noop }, { "-removeAttribute:range:", noop }, { "-beginEditing", noop }, { "-endEditing", noop }, \
    { "-fixAttributesInRange:", noop }, { "-applyFontTraits:range:", noop }, { "-setAlignment:range:", noop }, \
    { "-readFromData:options:documentAttributes:", mas_readFromData }, \
    { "-readFromData:options:documentAttributes:error:", mas_readFromData }

static const qd_objc_method_t m_NSMutableAttributedString[] = { MUTABLE_ATTRIBUTED_METHODS, { NULL } };
static void ts_layoutManagers(qd_t *q) { RET(send0(q, C(q, "NSArray"), "array")); }
static const qd_objc_method_t m_NSTextStorage[] = {
    MUTABLE_ATTRIBUTED_METHODS, { "-addLayoutManager:", noop }, { "-removeLayoutManager:", noop },
    { "-layoutManagers", ts_layoutManagers }, { "-delegate", nil_ret }, { "-setDelegate:", noop },
    { "-edited:range:changeInLength:", noop }, { "-processEditing", noop }, { "-setFont:", noop }, { "-font", nil_ret },
    { "-setForegroundColor:", noop },
    { NULL }
};

/* ---- NSText / NSTextView: plain text from a text storage, wrapped at the view width; inside a clip view the
   frame grows to the height of the text so the scroll view scrolls. Editing is not supported. ---- */
#define TXV_INSET 5.0
typedef struct { uint32_t view; char *text; int n, cap; uint32_t *start, *len; double width; } txv_layout_t;
static txv_layout_t txv_lay[16];
static uint32_t txv_storage(qd_t *q, uint32_t tv)
{
    ak_t *a = ak(q, tv);
    if (!a->extra[0]) {
        uint32_t s = send0(q, send0(q, C(q, "NSTextStorage"), "alloc"), "init");
        a = ak(q, tv);
        a->extra[0] = s;
        ak(q, s)->control_view = tv;
    }
    return ak(q, tv)->extra[0];
}
static uint32_t txv_font(qd_t *q, uint32_t tv) { uint32_t f = ak(q, tv)->font; return f ? f : default_font(q, 12); }
static double txv_line_h(qd_t *q, uint32_t tv) { return font_size(q, txv_font(q, tv)) * 1.25; }
static txv_layout_t *txv_layout(qd_t *q, uint32_t tv)
{
    txv_layout_t *L = NULL;
    for (int i = 0; i < 16; i++) if (txv_lay[i].view == tv) { L = &txv_lay[i]; break; }
    if (!L) for (int i = 0; i < 16; i++) if (!txv_lay[i].view) { L = &txv_lay[i]; break; }
    if (!L) { L = &txv_lay[tv & 15]; }
    ak_t *a = ak(q, tv);
    double w = a->b[2] - 2 * TXV_INSET;
    if (w < 20) w = 20;
    if (L->view == tv && a->dvalue >= 0 && L->width == w) return L;
    L->view = tv; L->width = w; L->n = 0;
    free(L->text);
    L->text = strdup(S(q, as_string(q, txv_storage(q, tv))));
    a = ak(q, tv);
    a->dvalue = 0;
    uint32_t font = txv_font(q, tv);
    char *t = L->text, *line = malloc(strlen(t) + 1);
    size_t p = 0, tl = strlen(t);
    while (p <= tl) {
        size_t e = p;
        while (e < tl && t[e] != '\n') e++;
        /* the paragraph [p, e): greedy words */
        size_t ls = p;
        while (1) {
            size_t best = ls, q2 = ls;
            if (ls >= e) break;
            while (q2 < e) {
                size_t nx = q2;
                while (nx < e && t[nx] == ' ') nx++;
                while (nx < e && t[nx] != ' ') nx++;
                memcpy(line, t + ls, nx - ls); line[nx - ls] = 0;
                if (best > ls && text_width(q, line, font) > w) break;
                best = q2 = nx;
            }
            if (best == ls) best = e;
            if (L->n == L->cap) { L->cap = L->cap ? L->cap * 2 : 64; L->start = realloc(L->start, L->cap * 4); L->len = realloc(L->len, L->cap * 4); }
            L->start[L->n] = (uint32_t)ls; L->len[L->n] = (uint32_t)(best - ls); L->n++;
            ls = best;
            while (ls < e && t[ls] == ' ') ls++;
        }
        if (ls == p) {   /* empty paragraph */
            if (L->n == L->cap) { L->cap = L->cap ? L->cap * 2 : 64; L->start = realloc(L->start, L->cap * 4); L->len = realloc(L->len, L->cap * 4); }
            L->start[L->n] = (uint32_t)p; L->len[L->n] = 0; L->n++;
        }
        p = e + 1;
    }
    free(line);
    /* grow inside a clip view */
    uint32_t sup = ak(q, tv)->superview;
    if (sup && qd_objc_is_kind(q, sup, C(q, "NSClipView"))) {
        double h = L->n * txv_line_h(q, tv) + 2 * TXV_INSET, ch = ak(q, sup)->b[3];
        if (h < ch) h = ch;
        a = ak(q, tv);
        if (a->f[3] != (float)h) {
            uint32_t sz[2] = { fw(a->f[2]), fw((float)h) };
            qd_objc_send(q, tv, "setFrameSize:", 2, sz);
            uint32_t sv = send0(q, tv, "enclosingScrollView");
            if (sv && responds(q, sv, "reflectScrolledClipView:")) send1(q, sv, "reflectScrolledClipView:", sup);
        }
    }
    return L;
}
static void txv_initWithFrame(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    a->f[0] = wf(ARG(0)); a->f[1] = wf(ARG(1)); a->f[2] = wf(ARG(2)); a->f[3] = wf(ARG(3));
    a->b[0] = a->b[1] = 0; a->b[2] = a->f[2]; a->b[3] = a->f[3];
    a->draws_bg = 1; a->editable = 1; a->selectable = 1; a->needs_display = 1;
    txv_storage(q, self);
    RET(self);
}
static void txv_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    view_decode(q, self, coder);
    ak_t *a = ak(q, self);
    a->draws_bg = 1;
    uint32_t st = dec_obj(q, coder, "NSTextStorage");
    uint32_t s = txv_storage(q, self);
    if (st && qd_objc_responds(q, st, "string")) as_set(q, s, send0(q, st, "string"));
    RET(self);
}
static void txv_string(qd_t *q) { RET(as_string(q, txv_storage(q, SELF))); }
static void txv_setString(qd_t *q)
{
    if (getenv("QRX_DARWIN_TRACE_UI")) fprintf(stderr, "qrx-darwin: textview %x setString (%u chars)\n", SELF, ARG(0) ? (uint32_t)send0(q, ARG(0), "length") : 0);
    as_set(q, txv_storage(q, SELF), ARG(0));
}
static void txv_textStorage(qd_t *q) { RET(txv_storage(q, SELF)); }
static void txv_replaceRTF(qd_t *q)   /* replaceCharactersInRange:withRTF: / withRTFD: */
{
    uint32_t s = rtf_data_string(q, ARG(2)), st = txv_storage(q, SELF);
    if (getenv("QRX_DARWIN_TRACE_UI")) fprintf(stderr, "qrx-darwin: textview %x RTF (%u chars)\n", SELF, (uint32_t)send0(q, s, "length"));
    uint32_t m = send1(q, C(q, "NSMutableString"), "stringWithString:", as_string(q, st));
    uint32_t len = (uint32_t)send0(q, m, "length");
    uint32_t loc = ARG(0) > len ? len : ARG(0), n = ARG(1) > len - loc ? len - loc : ARG(1);
    uint32_t r[3] = { loc, n, s };
    qd_objc_send(q, m, "replaceCharactersInRange:withString:", 3, r);
    as_set(q, st, m);
}
static void txv_replaceString(qd_t *q)
{
    uint32_t st = txv_storage(q, SELF);
    uint32_t m = send1(q, C(q, "NSMutableString"), "stringWithString:", as_string(q, st));
    uint32_t len = (uint32_t)send0(q, m, "length");
    uint32_t loc = ARG(0) > len ? len : ARG(0), n = ARG(1) > len - loc ? len - loc : ARG(1);
    uint32_t r[3] = { loc, n, ARG(2) ? ARG(2) : str(q, "") };
    qd_objc_send(q, m, "replaceCharactersInRange:withString:", 3, r);
    as_set(q, st, m);
}
static void txv_readRTFD(qd_t *q)
{
    uint32_t d = ARG(0) ? send1(q, C(q, "NSData"), "dataWithContentsOfFile:", ARG(0)) : 0;
    if (!d) { RET(0); return; }
    as_set(q, txv_storage(q, SELF), rtf_data_string(q, d));
    RET(1);
}
static void txv_insertText(qd_t *q)
{
    uint32_t st = txv_storage(q, SELF), s = ARG(0);
    uint32_t m = send1(q, C(q, "NSMutableString"), "stringWithString:", as_string(q, st));
    if (s && qd_objc_responds(q, s, "string") && !qd_objc_responds(q, s, "characterAtIndex:")) s = send0(q, s, "string");
    if (s) send1(q, m, "appendString:", s);
    as_set(q, st, m);
}
static void txv_setFont(qd_t *q) { ak_t *a = ak(q, SELF); set_obj(q, &a->font, ARG(0)); ak(q, SELF)->dvalue = -1; dirty(q, SELF); }
static void txv_font_m(qd_t *q) { RET(txv_font(q, SELF)); }
static void txv_setTextColor(qd_t *q) { ak_t *a = ak(q, SELF); set_obj(q, &a->color, ARG(0)); dirty(q, SELF); }
static void txv_textColor(qd_t *q) { RET(ak(q, SELF)->color); }
static void txv_setBg(qd_t *q) { ak_t *a = ak(q, SELF); set_obj(q, &a->bgcolor, ARG(0)); dirty(q, SELF); }
static void txv_bg(qd_t *q) { RET(ak(q, SELF)->bgcolor); }
static void txv_setDrawsBg(qd_t *q) { ak(q, SELF)->draws_bg = ARG(0) & 0xFF; dirty(q, SELF); }
static void txv_drawsBg(qd_t *q) { RET(ak(q, SELF)->draws_bg); }
static void txv_setEditable(qd_t *q) { ak(q, SELF)->editable = ARG(0) & 0xFF; }
static void txv_isEditable(qd_t *q) { RET(ak(q, SELF)->editable); }
static void txv_setSelectable(qd_t *q) { ak(q, SELF)->selectable = ARG(0) & 0xFF; }
static void txv_isSelectable(qd_t *q) { RET(ak(q, SELF)->selectable); }
static void txv_selectedRange(qd_t *q) { qd_w32(q, A(0), 0); qd_w32(q, A(0) + 4, 0); }
static void txv_inset(qd_t *q) { put_pt(q, A(0), TXV_INSET, TXV_INSET); }
static void txv_setFrameSize(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    float w = wf(ARG(0));
    view_set_frame(q, SELF, a->f[0], a->f[1], w, wf(ARG(1)));
}
static int fl_of(qd_t *q, uint32_t v) { (void)q; (void)v; return 1; }   /* NSText is flipped */
static void txv_drawRect(qd_t *q)
{
    uint32_t self = SELF;
    txv_layout_t *L = txv_layout(q, self);
    ak_t *a = ak(q, self);
    double x = a->b[0], y = a->b[1], w = a->b[2], h = a->b[3];
    double rx = wf(ARG(0)), ry = wf(ARG(1)), rw = wf(ARG(2)), rh = wf(ARG(3));
    if (!(rw > 0 && rh > 0)) { rx = x; ry = y; rw = w; rh = h; }
    uint32_t sup = a->superview;   /* only the part the clip view shows */
    if (sup && qd_objc_is_kind(q, sup, C(q, "NSClipView"))) {
        ak_t *c = ak(q, sup);
        double vy0 = c->b[1] - 20, vy1 = c->b[1] + c->b[3] + 20;
        if (!fl_of(q, self)) { double t = h - vy1; vy1 = h - vy0; vy0 = t; }
        if (ry < vy0) { rh -= vy0 - ry; ry = vy0; }
        if (ry + rh > vy1) rh = vy1 - ry;
        a = ak(q, self);
    }
    if (a->draws_bg) {
        if (a->bgcolor) fill_color(q, a->bgcolor, rx, ry, rw, rh);
        else fill_rgba(q, 1, 1, 1, 1, rx, ry, rw, rh);
    }
    double v[4] = { 0, 0, 0, 1 };
    if (a->color) color_rgba(q, a->color, v);
    float col[4] = { (float)v[0], (float)v[1], (float)v[2], (float)v[3] };
    uint32_t font = txv_font(q, self);
    double lh = txv_line_h(q, self);
    int fl = flipped_now();
    char buf[1024];
    for (int i = 0; i < L->n; i++) {
        double top = TXV_INSET + i * lh;   /* from the top */
        double ly = fl ? y + top : y + h - top - lh;
        if (ly + lh < ry || ly > ry + rh) continue;
        uint32_t n = L->len[i] < sizeof buf - 1 ? L->len[i] : sizeof buf - 1;
        if (!n) continue;
        memcpy(buf, L->text + L->start[i], n); buf[n] = 0;
        for (uint32_t k = 0; k < n; k++) if (buf[k] == '\t') buf[k] = ' ';
        draw_text(q, buf, x + TXV_INSET, ly, font, col);
    }
}
static const qd_objc_method_t m_NSText[] = {
    { "-initWithFrame:", txv_initWithFrame }, { "-initWithCoder:", txv_initWithCoder },
    { "-initWithFrame:textContainer:", txv_initWithFrame },
    { "-string", txv_string }, { "-setString:", txv_setString }, { "-textStorage", txv_textStorage },
    { "-replaceCharactersInRange:withRTF:", txv_replaceRTF }, { "-replaceCharactersInRange:withRTFD:", txv_replaceRTF },
    { "-replaceCharactersInRange:withString:", txv_replaceString }, { "-readRTFDFromFile:", txv_readRTFD },
    { "-insertText:", txv_insertText }, { "-insertText:replacementRange:", txv_insertText },
    { "-font", txv_font_m }, { "-setFont:", txv_setFont }, { "-setFont:range:", noop },
    { "-textColor", txv_textColor }, { "-setTextColor:", txv_setTextColor }, { "-setTextColor:range:", noop },
    { "-backgroundColor", txv_bg }, { "-setBackgroundColor:", txv_setBg },
    { "-drawsBackground", txv_drawsBg }, { "-setDrawsBackground:", txv_setDrawsBg },
    { "-isEditable", txv_isEditable }, { "-setEditable:", txv_setEditable },
    { "-isSelectable", txv_isSelectable }, { "-setSelectable:", txv_setSelectable },
    { "-isRichText", yes_ret }, { "-setRichText:", noop }, { "-importsGraphics", nil_ret }, { "-setImportsGraphics:", noop },
    { "-isFieldEditor", nil_ret }, { "-setFieldEditor:", noop }, { "-alignment", nil_ret }, { "-setAlignment:", noop },
    { "-selectedRange", txv_selectedRange }, { "-setSelectedRange:", noop }, { "-setSelectedRange:affinity:stillSelecting:", noop },
    { "-scrollRangeToVisible:", noop }, { "-delegate", nil_ret }, { "-setDelegate:", noop },
    { "-setHorizontallyResizable:", noop }, { "-setVerticallyResizable:", noop }, { "-isHorizontallyResizable", nil_ret },
    { "-isVerticallyResizable", yes_ret }, { "-setMaxSize:", noop }, { "-setMinSize:", noop }, { "-sizeToFit", noop },
    { "-setUsesFontPanel:", noop }, { "-setUsesRuler:", noop }, { "-setRulerVisible:", noop }, { "-setAllowsUndo:", noop },
    { "-textContainer", nil_ret }, { "-layoutManager", nil_ret }, { "-setTextContainerInset:", noop },
    { "-textContainerInset", txv_inset }, { "-setContinuousSpellCheckingEnabled:", noop }, { "-setAutomaticLinkDetectionEnabled:", noop },
    { "-setLinkTextAttributes:", noop }, { "-setTypingAttributes:", noop }, { "-typingAttributes", nil_ret },
    { "-setAllowsDocumentBackgroundColorChange:", noop }, { "-setDisplaysLinkToolTips:", noop },
    { "-setSmartInsertDeleteEnabled:", noop }, { "-setAutomaticQuoteSubstitutionEnabled:", noop },
    { "-setInsertionPointColor:", noop }, { "-setSelectedTextAttributes:", noop }, { "-setUsesFindPanel:", noop },
    { "-didChangeText", noop }, { "-shouldChangeTextInRange:replacementString:", yes_ret },
    { "-isFlipped", yes_ret }, { "-isOpaque", txv_drawsBg }, { "-acceptsFirstResponder", txv_isSelectable },
    { "-setFrameSize:", txv_setFrameSize }, { "-drawRect:", txv_drawRect },
    { NULL }
};

#define QD_CONTROL_CLASSES \
    { "NSImage", "NSObject", 32, m_NSImage }, \
    { "NSImageRep", "NSObject", 36, m_NSImageRep }, \
    { "NSBitmapImageRep", "NSImageRep", 64, m_none }, \
    { "NSCustomResource", "NSObject", 12, m_NSCustomResource }, \
    { "NSButtonImageSource", "NSObject", 8, m_NSButtonImageSource }, \
    { "NSCell", "NSObject", 20, m_NSCell }, \
    { "NSActionCell", "NSCell", 36, m_NSActionCell }, \
    { "NSControl", "NSView", 92, m_NSControl }, \
    { "NSButtonCell", "NSActionCell", 68, m_NSButtonCell }, \
    { "NSButton", "NSControl", 92, m_NSButton }, \
    { "NSTextFieldCell", "NSActionCell", 48, m_NSTextFieldCell }, \
    { "NSTextField", "NSControl", 100, m_NSTextField }, \
    { "NSSecureTextFieldCell", "NSTextFieldCell", 52, m_NSSecureTextFieldCell }, \
    { "NSSecureTextField", "NSTextField", 100, m_NSSecureTextField }, \
    { "NSSearchFieldCell", "NSTextFieldCell", 96, m_NSSearchFieldCell }, \
    { "NSSearchField", "NSTextField", 116, m_NSSearchField }, \
    { "NSImageCell", "NSCell", 44, m_NSImageCell }, \
    { "NSImageView", "NSControl", 104, m_NSImageView }, \
    { "NSMenuItemCell", "NSButtonCell", 104, m_NSMenuItemCell }, \
    { "NSPopUpButtonCell", "NSMenuItemCell", 128, m_NSPopUpButtonCell }, \
    { "NSPopUpButton", "NSButton", 92, m_NSPopUpButton }, \
    { "NSSliderCell", "NSActionCell", 100, m_NSSliderCell }, \
    { "NSSlider", "NSControl", 92, m_NSSlider }, \
    { "NSProgressIndicator", "NSView", 120, m_NSProgressIndicator }, \
    { "NSBox", "NSView", 112, m_NSBox }, \
    { "NSMatrix", "NSControl", 180, m_NSMatrix }, \
    { "NSSegmentItem", "NSObject", 40, m_NSSegmentItem }, \
    { "NSSegmentedCell", "NSActionCell", 60, m_NSSegmentedCell }, \
    { "NSSegmentedControl", "NSControl", 92, m_NSSegmentedControl }, \
    { "NSTabViewItem", "NSObject", 72, m_NSTabViewItem }, \
    { "NSTabView", "NSView", 120, m_NSTabView }, \
    { "NSSplitView", "NSView", 84, m_NSSplitView }, \
    { "NSScroller", "NSControl", 120, m_NSScroller }, \
    { "NSClipView", "NSView", 100, m_NSClipView }, \
    { "NSScrollView", "NSView", 120, m_NSScrollView }, \
    { "NSToolbarItem", "NSObject", 72, m_NSToolbarItem }, \
    { "NSToolbar", "NSObject", 80, m_NSToolbar }, \
    { "NSTrackingArea", "NSObject", 32, m_NSTrackingArea }, \
    { "NSShadow", "NSObject", 24, m_NSShadow }, \
    { "NSViewController", "NSResponder", 52, m_NSViewController }, \
    { "NSAnimation", "NSObject", 100, m_NSAnimation }, \
    { "NSViewAnimation", "NSAnimation", 120, m_NSViewAnimation }, \
    { "NSWorkspace", "NSObject", 16, m_NSWorkspace }, \
    { "NSAttributedString", "NSObject", 8, m_NSAttributedString }, \
    { "NSMutableAttributedString", "NSAttributedString", 8, m_NSMutableAttributedString }, \
    { "NSTextStorage", "NSMutableAttributedString", 16, m_NSTextStorage }, \
    { "NSText", "NSView", 84, m_NSText }, \
    { "NSTextView", "NSText", 120, m_none },

/* ---- the toolbar strip of a window: item views (or a button per image item) in a row; flexible spaces and
   items with a larger maximum width share what is left ---- */
static uint32_t tbs_button(qd_t *q, uint32_t item)
{
    ak_t *ia = ak(q, item);
    if (ia->extra[3]) return ia->extra[3];
    uint32_t r[4] = { 0, 0, fw(30), fw(26) };
    uint32_t b = qd_objc_send(q, send0(q, C(q, "NSButton"), "alloc"), "initWithFrame:", 4, r);
    uint32_t img = ak(q, item)->image, lbl = ak(q, item)->label;
    if (img) send1(q, b, "setImage:", img);
    else send1(q, b, "setTitle:", lbl ? lbl : str(q, ""));
    send1(q, b, "setTarget:", item);
    send1(q, b, "setAction:", qd_objc_sel(q, "qrxToolbarItemClicked:"));
    ak(q, item)->extra[3] = b;
    return b;
}
static void tbi_clicked(qd_t *q)
{
    uint32_t item = SELF;
    ak_t *a = ak(q, item);
    if (!a->action || a->disabled) return;
    uint32_t args[3] = { a->action, a->target, item };
    qd_objc_send(q, send0(q, C(q, "NSApplication"), "sharedApplication"), "sendAction:to:from:", 3, args);
}
static void win_toolbar_layout(qd_t *q, uint32_t w)
{
    ak_t *a = ak(q, w);
    uint32_t tb = a->toolbar;
    if (!tb || !toolbar_h(q, a)) {
        if (a->tbview) { ak(q, a->tbview)->hidden = 1; }
        return;
    }
    if (!a->tbview) {
        uint32_t r[4] = { 0, 0, fw(a->wfr[2]), fw(TOOLBAR_H) };
        uint32_t v = qd_objc_send(q, send0(q, C(q, "NSView"), "alloc"), "initWithFrame:", 4, r);
        a = ak(q, w);
        a->tbview = v;
        ak(q, v)->next = w;
    }
    uint32_t tv = a->tbview;
    double W = a->wfr[2], top = a->wfr[3] - frame_top(q, a);
    ak(q, tv)->hidden = 0;
    view_set_frame(q, tv, 0, top, W, TOOLBAR_H);
    view_set_window(q, tv, w);
    uint32_t items = send0(q, tb, "items");
    uint32_t n = arr_n(q, items);
    if (n > 64) n = 64;
    uint32_t it[64], vw[64];
    double width[64], grow[64], fixed = 0, flex = 0;
    for (uint32_t i = 0; i < n; i++) {
        it[i] = arr_at(q, items, i);
        ak_t *ia = ak(q, it[i]);
        const char *id = S(q, ia->ident);
        vw[i] = 0; grow[i] = 0;
        if (!strcmp(id, "NSToolbarFlexibleSpaceItem")) { width[i] = 0; grow[i] = 1e9; }
        else if (!strcmp(id, "NSToolbarSpaceItem")) width[i] = 12;
        else if (!strcmp(id, "NSToolbarSeparatorItem")) width[i] = 12;
        else {
            vw[i] = ia->represented ? ia->represented : tbs_button(q, it[i]);
            ia = ak(q, it[i]);
            double mn = ia->minsz[0] > 0 ? ia->minsz[0] : ak(q, vw[i])->f[2];
            if (mn <= 0) mn = 30;
            width[i] = mn;
            if (ia->maxsz[0] > mn && ia->maxsz[0] < 1e29) grow[i] = ia->maxsz[0] - mn;
        }
        fixed += width[i] + 6;
        flex += grow[i] > 1e8 ? 0 : grow[i];
    }
    /* what is left goes to the growing items first, then to the flexible spaces */
    double left = W - 12 - fixed;
    if (left > 0 && flex > 0) {
        double give = left < flex ? left : flex;
        for (uint32_t i = 0; i < n; i++)
            if (grow[i] > 0 && grow[i] < 1e8) width[i] += give * grow[i] / flex;
        left -= give;
    }
    int nflex = 0;
    for (uint32_t i = 0; i < n; i++) nflex += grow[i] > 1e8;
    if (left > 0 && nflex)
        for (uint32_t i = 0; i < n; i++) if (grow[i] > 1e8) width[i] = left / nflex;
    double x = 6;
    for (uint32_t i = 0; i < n; i++) {
        if (vw[i]) {
            ak_t *va = ak(q, vw[i]);
            double h = va->f[3] > 0 && va->f[3] <= TOOLBAR_H - 4 ? va->f[3] : 24;
            if (ak(q, vw[i])->superview != tv) view_add(q, tv, vw[i], 1, 0);
            view_set_frame(q, vw[i], x, (TOOLBAR_H - h) / 2, width[i], h);
        }
        if (getenv("QRX_DARWIN_TRACE_UI"))
            fprintf(stderr, "qrx-darwin: toolbar item %s view %08x (%s) x %.0f w %.0f min %.0f max %.0f\n", S(q, ak(q, it[i])->ident), vw[i],
                    vw[i] ? qd_objc_class_name(q, qd_r32(q, vw[i])) : "-", x, width[i], ak(q, it[i])->minsz[0], ak(q, it[i])->maxsz[0]);
        if (getenv("QRX_DARWIN_TRACE_UI") && vw[i]) {
            uint32_t sv = ak(q, vw[i])->subviews;
            for (uint32_t k = 0; k < arr_n(q, sv); k++) {
                uint32_t c = arr_at(q, sv, k);
                ak_t *ca = ak(q, c);
                fprintf(stderr, "qrx-darwin:   sub %s %.0f,%.0f %.0fx%.0f hidden %d\n", qd_objc_class_name(q, qd_r32(q, c)), ca->f[0], ca->f[1], ca->f[2], ca->f[3], ca->hidden);
                uint32_t s2 = ca->subviews;
                for (uint32_t m = 0; m < arr_n(q, s2); m++) {
                    ak_t *da = ak(q, arr_at(q, s2, m));
                    fprintf(stderr, "qrx-darwin:     sub %s %.0f,%.0f %.0fx%.0f hidden %d\n", qd_objc_class_name(q, qd_r32(q, arr_at(q, s2, m))), da->f[0], da->f[1], da->f[2], da->f[3], da->hidden);
                }
            }
        }
        x += width[i] + 6;
    }
    ak(q, tv)->needs_display = 1;
    ak(q, w)->views_dirty = 1;
}

/* ---- NSDrawThreePartImage(frame, start, middle, end, vertical, op, fraction, flipped) and the private
   _NSDrawThreeSectionImage with the same arguments; NSDrawNinePartImage(frame, 9 images, op, fraction, flipped) ---- */
/* the image size, or the pixel size of its bitmap when none was set */
static void img_dims(qd_t *q, uint32_t i, double *w, double *h)
{
    *w = *h = 0;
    if (!i) return;
    *w = ak(q, i)->f[2]; *h = ak(q, i)->f[3];
    int pw, ph;
    if ((*w <= 0 || *h <= 0) && qd_cg_image_dims(q, img_cg(q, i), &pw, &ph)) { *w = pw; *h = ph; }
}
static double img_w(qd_t *q, uint32_t i) { double w, h; img_dims(q, i, &w, &h); return w; }
static double img_h(qd_t *q, uint32_t i) { double w, h; img_dims(q, i, &w, &h); return h; }
static void three_part(qd_t *q, double x, double y, double w, double h, uint32_t a, uint32_t m, uint32_t b, int vertical)
{
    if (!vertical) {
        double wa = img_w(q, a), wb = img_w(q, b);
        if (wa + wb > w) { wa = w / 2; wb = w - wa; }
        if (a) img_draw_rect(q, a, x, y, wa, h, 0, 0, 0, 0);
        if (m && w - wa - wb > 0) img_draw_rect(q, m, x + wa, y, w - wa - wb, h, 0, 0, 0, 0);
        if (b) img_draw_rect(q, b, x + w - wb, y, wb, h, 0, 0, 0, 0);
    } else {
        /* start at the top in an unflipped view: the higher y */
        double ha = img_h(q, a), hb = img_h(q, b);
        if (ha + hb > h) { ha = h / 2; hb = h - ha; }
        int fl = flipped_now();
        if (a) img_draw_rect(q, a, x, fl ? y : y + h - ha, w, ha, 0, 0, 0, 0);
        if (m && h - ha - hb > 0) img_draw_rect(q, m, x, fl ? y + ha : y + hb, w, h - ha - hb, 0, 0, 0, 0);
        if (b) img_draw_rect(q, b, x, fl ? y + h - hb : y, w, hb, 0, 0, 0, 0);
    }
}
static void f_NSDrawThreePartImage(qd_t *q)
{
    three_part(q, wf(A(0)), wf(A(1)), wf(A(2)), wf(A(3)), A(4), A(5), A(6), A(7) & 0xFF);
}
/* the private _NSDrawThreeSectionImage takes the caps first: (frame, start, end, middle, vertical, ...) */
static void f_NSDrawThreeSectionImage(qd_t *q)
{
    three_part(q, wf(A(0)), wf(A(1)), wf(A(2)), wf(A(3)), A(4), A(6), A(5), A(7) & 0xFF);
}
static void f_NSDrawNinePartImage(qd_t *q)
{
    double x = wf(A(0)), y = wf(A(1)), w = wf(A(2)), h = wf(A(3));
    uint32_t im[9];
    for (int i = 0; i < 9; i++) im[i] = A(4 + i);
    double ht = img_h(q, im[0]), hb = img_h(q, im[6]);
    if (ht + hb > h) { ht = h / 2; hb = h - ht; }
    int fl = flipped_now();
    double ytop = fl ? y : y + h - ht, ymid = fl ? y + ht : y + hb, ybot = fl ? y + h - hb : y;
    three_part(q, x, ytop, w, ht, im[0], im[1], im[2], 0);
    if (h - ht - hb > 0) three_part(q, x, ymid, w, h - ht - hb, im[3], im[4], im[5], 0);
    three_part(q, x, ybot, w, hb, im[6], im[7], im[8], 0);
}
