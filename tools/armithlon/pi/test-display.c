/* Run on Linux without a monitor:
 * cc test-display.c -Wl,--wrap=ioctl -lasound -lm -pthread -o /tmp/test-display && /tmp/test-display */
#define DISPLAY_DIR "./"
#define PROFILE_DIR "./profiles"
static unsigned char monitor = 1;
#include "../../../upstream/armithlon/2.6/engine/linux/qrx_lio.c"
#include <assert.h>
#include <stdarg.h>

static int reject, connected = 1, edid = 1;
static struct drm_mode_modeinfo offer[] = {
    { .hdisplay=1280, .vdisplay=720, .vrefresh=60 },
    { .hdisplay=1920, .vdisplay=1080, .clock=148500, .htotal=2200, .vtotal=1125, .type=DRM_MODE_TYPE_PREFERRED },
    { .hdisplay=1920, .vdisplay=1080, .clock=148352, .htotal=2200, .vtotal=1125 },
    { .hdisplay=800, .vdisplay=600, .vrefresh=60, .flags=DRM_MODE_FLAG_INTERLACE },
    { .hdisplay=1280, .vdisplay=720, .vrefresh=60 },
    { .hdisplay=1024, .vdisplay=768, .vrefresh=75, .type=DRM_MODE_TYPE_USERDEF }
};

int __wrap_ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    static unsigned id;
    if (req == DRM_IOCTL_MODE_GETCONNECTOR) {
        struct drm_mode_get_connector *c = arg;
        c->connection = connected ? 1 : 2;
        c->count_modes = sizeof offer / sizeof offer[0];
        if (c->modes_ptr) memcpy((void *)(uintptr_t)c->modes_ptr, offer, sizeof offer);
    } else if (req == DRM_IOCTL_MODE_OBJ_GETPROPERTIES) {
        struct drm_mode_obj_get_properties *p = arg;
        p->count_props = 1;
        if (p->props_ptr) {
            *(uint32_t *)(uintptr_t)p->props_ptr = 1;
            *(uint64_t *)(uintptr_t)p->prop_values_ptr = edid;
        }
    } else if (req == DRM_IOCTL_MODE_GETPROPERTY) {
        strcpy(((struct drm_mode_get_property *)arg)->name, "EDID");
    } else if (req == DRM_IOCTL_MODE_GETPROPBLOB) {
        struct drm_mode_get_blob *b = arg;
        b->length = 128;
        if (b->data) {
            unsigned char *data = (void *)(uintptr_t)b->data;
            memset(data, 0, 128);
            memset(data + 1, 255, 6);
            data[10] = monitor;
            data[127] = monitor ? 6 - monitor : 0;
        }
    } else if (req == DRM_IOCTL_MODE_CREATE_DUMB) {
        struct drm_mode_create_dumb *b = arg;
        b->handle = ++id; b->pitch = b->width * 4; b->size = b->pitch * b->height;
        assert(!ftruncate(fd, 16*1024*1024));
    } else if (req == DRM_IOCTL_MODE_ADDFB2) {
        ((struct drm_mode_fb_cmd2 *)arg)->fb_id = id;
    } else if (req == DRM_IOCTL_MODE_SETCRTC && reject) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static void request(const char *cmd)
{
    FILE *f = fopen("request", "w");
    assert(f);
    fprintf(f, "%s\n", cmd);
    fclose(f);
    next_check = 0;
    display_poll();
}

int main(void)
{
    char dir[] = "/tmp/qrx-display-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    drm = memfd_create("display", 0);
    assert(drm >= 0);
    display_control = 1;
    mode = offer[0];
    assert(set_screen_mode());
    unsigned pitch;
    assert(qrx_lio_frame_begin(640, 480, &pitch));
    request("scan");
    assert(display_index("1920x1080@59.94") == 2 && display_index("1920x1080@60.00") == 1);
    assert(display_index("800x600@60.00") < 0 && display_index("1024x768@75.00") < 0);
    edid = 0;
    request("scan");
    assert(display_index("1024x768@75.00") == 5);
    unsigned original = primary[0].fb;
    request("1920x1080@60.00");
    assert(screen_h == 1080 && preview_until && dst_w == 1440);
    assert(!qrx_lio_screen_changed());
    preview_until = 1;
    request("keep");
    assert(!preview_until && screen_h == 720 && primary[0].fb == original);
    reject = 1;
    request("1920x1080@60.00");
    assert(!preview_until && primary[0].fb == original);
    reject = 0;
    request("1920x1080@59.94");
    request("keep");
    assert(qrx_lio_screen_changed() && !qrx_lio_screen_changed());
    assert(!preview_until && screen_h == 1080 && mode.clock == 148352);
    request("1280x720@60.00");
    request("revert");
    assert(screen_h == 1080 && !preview_until);
    edid = 1;
    request("scan");
    uint64_t id = monitor_id();
    assert(id);
    char path[128], key[32];
    profile_path(path, id);
    request("1280x720@60.00");
    request("save");
    assert(read_profile(id, key) == 0 && !preview_until);
    request("auto");
    request("revert");
    assert(read_profile(id, key) == 0);
    request("auto");
    request("save");
    assert(read_profile(id, key) == 1 && !strcmp(key, "auto"));
    request("1920x1080@59.94");
    monitor = 2;
    request("save");
    assert(read_profile(monitor_id(), key) < 0 && read_profile(id, key) == 1);
    monitor = 0;
    assert(!monitor_id());
    monitor = 1;
    request("save-current");
    assert(read_profile(id, key) == 2);
    setenv("QRX_DISPLAY_CTL", "1", 1);
    mode = offer[0];
    monitor = 2;
    restore_profile();
    assert(mode.vdisplay == 720);
    monitor = 1;
    setenv("QRX_IGNORE_PROFILE", "1", 1);
    restore_profile();
    assert(mode.vdisplay == 720);
    unsetenv("QRX_IGNORE_PROFILE");
    restore_profile();
    assert(mode.clock == 148352);
    assert(!unlink(path) && !rmdir(PROFILE_DIR));
    connected = 0;
    request("1280x720@60.00");
    assert(screen_h == 1080 && !preview_until && !conn_nmodes);
    free_pair(primary);
    free(frame_mem);
    close(drm);
    unlink("status");
    assert(!chdir("/") && !rmdir(dir));
    puts("display checks passed");
}
