/* qd_iokit.c - QRXDarwin: IOKit with one HID keyboard.
 *
 * Mac OS X games read their controls through the HID Manager: IOServiceMatching("IOHIDDevice"),
 * IOServiceGetMatchingServices/IOIteratorNext, IORegistryEntryCreateCFProperties for the device
 * and its "Elements", then IOCreatePlugInInterfaceForService + QueryInterface for an
 * IOHIDDeviceInterface, whose getElementValue gives each key's state. Here the registry holds one
 * USB-style keyboard (usage page 1, usage 6) whose elements are the keys of page 7; their values
 * come from the host keyboard (the Mac KeyMap of qd_gl.c). The COM objects live in PowerPC memory,
 * their function pointers are HLE stubs.
 */
#include "qd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

#define KEYBOARD   0x5148494Bu      /* the keyboard's io_service_t */
#define kIOReturnNoDevice 0xE00002C0u
#define ITER_BASE  0x51490000u      /* io_iterator_t: ITER_BASE + position (0 = empty) */
#define kIOReturnSuccess 0
#define kIOReturnNotFound 0xE00002F0u
#define kIOReturnBadArgument 0xE00002C2u
#define COOKIE_BASE 16              /* key element cookie = COOKIE_BASE + usage */

/* Mac virtual key code -> HID usage (page 7) */
static const uint8_t hid_of_mac[128] = {
    [0x00] = 0x04, [0x01] = 0x16, [0x02] = 0x07, [0x03] = 0x09, [0x04] = 0x0B, [0x05] = 0x0A, [0x06] = 0x1D,
    [0x07] = 0x1B, [0x08] = 0x06, [0x09] = 0x19, [0x0B] = 0x05, [0x0C] = 0x14, [0x0D] = 0x1A, [0x0E] = 0x08,
    [0x0F] = 0x15, [0x10] = 0x1C, [0x11] = 0x17, [0x12] = 0x1E, [0x13] = 0x1F, [0x14] = 0x20, [0x15] = 0x21,
    [0x16] = 0x23, [0x17] = 0x22, [0x18] = 0x2E, [0x19] = 0x26, [0x1A] = 0x24, [0x1B] = 0x2D, [0x1C] = 0x25,
    [0x1D] = 0x27, [0x1E] = 0x30, [0x1F] = 0x12, [0x20] = 0x18, [0x21] = 0x2F, [0x22] = 0x0C, [0x23] = 0x13,
    [0x24] = 0x28, [0x25] = 0x0F, [0x26] = 0x0D, [0x27] = 0x34, [0x28] = 0x0E, [0x29] = 0x33, [0x2A] = 0x31,
    [0x2B] = 0x36, [0x2C] = 0x38, [0x2D] = 0x11, [0x2E] = 0x10, [0x2F] = 0x37, [0x30] = 0x2B, [0x31] = 0x2C,
    [0x32] = 0x35, [0x33] = 0x2A, [0x35] = 0x29, [0x37] = 0xE3, [0x38] = 0xE1, [0x39] = 0x39, [0x3A] = 0xE2,
    [0x3B] = 0xE0, [0x3C] = 0xE5, [0x3D] = 0xE6, [0x3E] = 0xE4, [0x41] = 0x63, [0x43] = 0x55, [0x45] = 0x57,
    [0x47] = 0x53, [0x4B] = 0x54, [0x4C] = 0x58, [0x4E] = 0x56, [0x51] = 0x67, [0x52] = 0x62, [0x53] = 0x59,
    [0x54] = 0x5A, [0x55] = 0x5B, [0x56] = 0x5C, [0x57] = 0x5D, [0x58] = 0x5E, [0x59] = 0x5F, [0x5B] = 0x60,
    [0x5C] = 0x61, [0x60] = 0x3E, [0x61] = 0x3F, [0x62] = 0x40, [0x63] = 0x3C, [0x64] = 0x41, [0x65] = 0x42,
    [0x67] = 0x44, [0x6D] = 0x43, [0x6F] = 0x45, [0x73] = 0x4A, [0x74] = 0x4B, [0x75] = 0x4C, [0x76] = 0x3D,
    [0x77] = 0x4D, [0x78] = 0x3B, [0x79] = 0x4E, [0x7A] = 0x3A, [0x7B] = 0x50, [0x7C] = 0x4F, [0x7D] = 0x51,
    [0x7E] = 0x52,
};
static int mac_of_hid[256];

static int trace(void) { static int t = -1; if (t < 0) t = getenv("QRX_DARWIN_TRACE_HID") != NULL; return t; }

/* ---- registry ---- */
static void f_IOMasterPort(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0x51494F4Du); RET(kIOReturnSuccess); }

static void f_IOServiceMatching(qd_t *q)
{
    uint32_t d = qd_cf_dict(q);
    const char *name = (const char *)qd_ptr(q, A(0));
    qd_cf_dict_set(q, d, qd_cf_string(q, "IOProviderClass"), qd_cf_string(q, name));
    RET(d);
}

/* IOServiceGetMatchingServices(masterPort, CFDictionaryRef matching, io_iterator_t *) */
static void f_IOServiceGetMatchingServices(qd_t *q)
{
    const char *cls = qd_cf_cstr(q, qd_cf_dict_get(q, A(1), "IOProviderClass"));
    uint32_t page = qd_cf_dict_get(q, A(1), "PrimaryUsagePage") ? (uint32_t)qd_cf_number_value(q, qd_cf_dict_get(q, A(1), "PrimaryUsagePage")) : 1;
    uint32_t usage = qd_cf_dict_get(q, A(1), "PrimaryUsage") ? (uint32_t)qd_cf_number_value(q, qd_cf_dict_get(q, A(1), "PrimaryUsage")) : 6;
    int match = cls && !strcmp(cls, "IOHIDDevice") && page == 1 && usage == 6;
    if (trace()) fprintf(stderr, "qrx-darwin: IOServiceGetMatchingServices %s page %u usage %u -> %d\n", cls ? cls : "?", page, usage, match);
    if (A(2)) qd_w32(q, A(2), match ? ITER_BASE + 1 : ITER_BASE);
    RET(kIOReturnSuccess);
}

static uint32_t iter_pos[1];
static void f_IOIteratorNext(qd_t *q)
{
    if (A(0) != ITER_BASE + 1 || iter_pos[0]) { RET(0); return; }
    iter_pos[0] = 1;
    RET(KEYBOARD);
}
static void f_IOIteratorReset(qd_t *q) { if (A(0) == ITER_BASE + 1) iter_pos[0] = 0; }
static void f_IOObjectRelease(qd_t *q) { if (A(0) == ITER_BASE + 1) iter_pos[0] = 0; RET(kIOReturnSuccess); }

static void num(qd_t *q, uint32_t d, const char *k, double v) { qd_cf_dict_set(q, d, qd_cf_string(q, k), qd_cf_number(q, v)); }

static uint32_t key_element(qd_t *q, int usage)
{
    uint32_t e = qd_cf_dict(q);
    num(q, e, "ElementCookie", COOKIE_BASE + usage);
    num(q, e, "Type", 2);                 /* kIOHIDElementTypeInput_Button */
    num(q, e, "UsagePage", 7);
    num(q, e, "Usage", usage);
    num(q, e, "Min", 0); num(q, e, "Max", 1);
    num(q, e, "ScaledMin", 0); num(q, e, "ScaledMax", 1);
    num(q, e, "Size", 1); num(q, e, "ReportSize", 1); num(q, e, "ReportCount", 1); num(q, e, "ReportID", 0);
    qd_cf_dict_set(q, e, qd_cf_string(q, "IsArray"), qd_cf_bool(q, 0));
    qd_cf_dict_set(q, e, qd_cf_string(q, "IsRelative"), qd_cf_bool(q, 0));
    qd_cf_dict_set(q, e, qd_cf_string(q, "IsWrapping"), qd_cf_bool(q, 0));
    qd_cf_dict_set(q, e, qd_cf_string(q, "IsNonLinear"), qd_cf_bool(q, 0));
    qd_cf_dict_set(q, e, qd_cf_string(q, "HasPreferredState"), qd_cf_bool(q, 1));
    qd_cf_dict_set(q, e, qd_cf_string(q, "HasNullState"), qd_cf_bool(q, 0));
    return e;
}

static uint32_t keyboard_props(qd_t *q)
{
    static uint32_t props;
    if (props) return props;
    uint32_t d = qd_cf_dict(q);
    qd_cf_dict_set(q, d, qd_cf_string(q, "Transport"), qd_cf_string(q, "USB"));
    qd_cf_dict_set(q, d, qd_cf_string(q, "Product"), qd_cf_string(q, "QRX Keyboard"));
    qd_cf_dict_set(q, d, qd_cf_string(q, "Manufacturer"), qd_cf_string(q, "QRX"));
    qd_cf_dict_set(q, d, qd_cf_string(q, "SerialNumber"), qd_cf_string(q, "1"));
    num(q, d, "VendorID", 0x05AC); num(q, d, "ProductID", 0x0221); num(q, d, "VersionNumber", 0x100);
    num(q, d, "LocationID", 0x1D100000); num(q, d, "PrimaryUsagePage", 1); num(q, d, "PrimaryUsage", 6);
    num(q, d, "MaxInputReportSize", 8); num(q, d, "MaxOutputReportSize", 1); num(q, d, "MaxFeatureReportSize", 0);
    uint32_t keys = qd_cf_array(q);
    for (int u = 4; u < 256; u++)
        if (mac_of_hid[u] >= 0) qd_cf_array_append(q, keys, key_element(q, u));
    uint32_t col = qd_cf_dict(q);
    num(q, col, "ElementCookie", 1); num(q, col, "Type", 513);   /* kIOHIDElementTypeCollection */
    num(q, col, "CollectionType", 1); num(q, col, "UsagePage", 1); num(q, col, "Usage", 6);
    qd_cf_dict_set(q, col, qd_cf_string(q, "Elements"), keys);
    uint32_t top = qd_cf_array(q);
    qd_cf_array_append(q, top, col);
    qd_cf_dict_set(q, d, qd_cf_string(q, "Elements"), top);
    return props = d;
}

/* IORegistryEntryCreateCFProperties(entry, CFMutableDictionaryRef *, allocator, options) */
static void f_IORegistryEntryCreateCFProperties(qd_t *q)
{
    if (A(0) != KEYBOARD) { RET(kIOReturnBadArgument); return; }
    if (A(1)) qd_w32(q, A(1), keyboard_props(q));
    RET(kIOReturnSuccess);
}
/* IORegistryEntryCreateCFProperty(entry, CFStringRef key, allocator, options) */
static void f_IORegistryEntryCreateCFProperty(qd_t *q)
{
    const char *k = qd_cf_cstr(q, A(1));
    RET(A(0) == KEYBOARD && k ? qd_cf_dict_get(q, keyboard_props(q), k) : 0);
}
static void f_IORegistryEntryGetParentEntry(qd_t *q) { RET(kIOReturnNotFound); }

/* ---- plug-in and device interfaces (COM: an object is a pointer to its vtable) ---- */
static uint32_t plugin_obj, device_obj, queue_obj;
static int queue_cookies[256], nqueue;

static void com_ok(qd_t *q) { RET(0); }
static void com_addref(qd_t *q) { RET(1); }

/* QueryInterface(self, REFIID (16 bytes by value: r4..r7), void **ppv in r8) */
static void plugin_query(qd_t *q)
{
    if (trace()) fprintf(stderr, "qrx-darwin: HID QueryInterface %08x-%08x...\n", A(1), A(2));
    if (A(5)) qd_w32(q, A(5), device_obj);
    RET(0);
}

static int key_down(int usage)
{
    uint8_t km[16];
    int k = usage >= 0 && usage < 256 ? mac_of_hid[usage] : -1;
    if (k < 0) return 0;
    qd_host_keymap(km);
    return km[k >> 3] >> (k & 7) & 1;
}

/* getElementValue(self, cookie, IOHIDEventStruct *) */
static void dev_get_element_value(qd_t *q)
{
    uint32_t cookie = A(1), ev = A(2);
    int v = cookie >= COOKIE_BASE && cookie < COOKIE_BASE + 256 ? key_down((int)cookie - COOKIE_BASE) : 0;
    static unsigned long calls;
    if (trace() && (calls++ < 20 || v)) fprintf(stderr, "qrx-darwin: HID getElementValue cookie %u -> %d\n", cookie, v);
    if (ev) {
        memset(qd_ptr(q, ev), 0, 28);
        qd_w32(q, ev, 2);
        qd_w32(q, ev + 4, cookie);
        qd_w32(q, ev + 8, (uint32_t)v);
    }
    RET(0);
}
static void dev_open(qd_t *q) { if (trace()) fprintf(stderr, "qrx-darwin: HID device open\n"); RET(0); }
static void dev_alloc_queue(qd_t *q) { if (trace()) fprintf(stderr, "qrx-darwin: HID allocQueue\n"); RET(queue_obj); }
static void dev_unsupported(qd_t *q) { RET(0xE00002C7u); }   /* kIOReturnUnsupported */

/* queues: the queued elements report their changes through getNextEvent */
static uint8_t queue_last[256];
static void queue_add(qd_t *q) { if (nqueue < 256) queue_cookies[nqueue++] = (int)A(1); RET(0); }
static void queue_remove(qd_t *q)
{
    for (int i = 0; i < nqueue; i++) if (queue_cookies[i] == (int)A(1)) { queue_cookies[i] = queue_cookies[--nqueue]; break; }
    RET(0);
}
static void queue_has(qd_t *q)
{
    int r = 0;
    for (int i = 0; i < nqueue; i++) if (queue_cookies[i] == (int)A(1)) r = 1;
    RET(r);
}
/* getNextEvent(self, IOHIDEventStruct *, AbsoluteTime maxTime (2 words), timeoutMS) */
static void queue_next(qd_t *q)
{
    qd_host_pump(q);
    for (int i = 0; i < nqueue; i++) {
        int c = queue_cookies[i], u = c - COOKIE_BASE;
        if (u < 0 || u >= 256) continue;
        int v = key_down(u);
        if (v != queue_last[u]) {
            queue_last[u] = (uint8_t)v;
            uint32_t ev = A(1);
            memset(qd_ptr(q, ev), 0, 28);
            qd_w32(q, ev, 2);
            qd_w32(q, ev + 4, (uint32_t)c);
            qd_w32(q, ev + 8, (uint32_t)v);
            RET(0);
            return;
        }
    }
    RET(0xE0004061u);   /* kIOReturnUnderrun */
}

static uint32_t vtable(qd_t *q, const char *name, const qd_fn *fns, int n)
{
    uint32_t vt = qd_malloc(q, 4 * (n + 1)), obj = qd_malloc(q, 8);
    qd_w32(q, vt, 0);
    for (int i = 0; i < n; i++) qd_w32(q, vt + 4 + 4 * i, fns[i] ? qd_stub_for(q, name, fns[i]) : 0);
    qd_w32(q, obj, vt);
    return obj;
}

static void make_objects(qd_t *q)
{
    if (plugin_obj) return;
    /* IOCFPlugInInterface: QueryInterface, AddRef, Release, version+revision, Probe, Start, Stop */
    static const qd_fn plugin[] = { plugin_query, com_addref, com_ok, NULL, com_ok, com_ok, com_ok };
    plugin_obj = vtable(q, "IOCFPlugInInterface", plugin, 7);
    qd_w32(q, qd_r32(q, plugin_obj) + 16, 0x00010000u);   /* version 1, revision 0 */
    /* IOHIDDeviceInterface122 */
    static const qd_fn dev[] = {
        plugin_query, com_addref, com_ok,               /* QueryInterface AddRef Release */
        dev_unsupported, com_ok, dev_unsupported, com_ok, /* createAsyncEventSource getAsyncEventSource createAsyncPort getAsyncPort */
        dev_open, com_ok, com_ok,                       /* open close setRemovalCallback */
        dev_get_element_value, com_ok, dev_get_element_value, /* getElementValue setElementValue queryElementValue */
        com_ok, com_ok, dev_alloc_queue, com_ok,        /* startAllQueues stopAllQueues allocQueue allocOutputTransaction */
        dev_unsupported, dev_unsupported, dev_unsupported, dev_unsupported, /* setReport getReport copyMatchingElements setInterruptReportHandlerCallback */
    };
    device_obj = vtable(q, "IOHIDDeviceInterface", dev, (int)(sizeof dev / sizeof dev[0]));
    /* IOHIDQueueInterface */
    static const qd_fn queue[] = {
        plugin_query, com_addref, com_ok,               /* QueryInterface AddRef Release */
        dev_unsupported, com_ok, dev_unsupported, com_ok, /* createAsyncEventSource getAsyncEventSource createAsyncPort getAsyncPort */
        com_ok, com_ok,                                 /* create dispose */
        queue_add, queue_remove, queue_has,             /* addElement removeElement hasElement */
        com_ok, com_ok,                                 /* start stop */
        queue_next,                                     /* getNextEvent */
        com_ok, com_ok,                                 /* setEventCallout getEventCallout */
    };
    queue_obj = vtable(q, "IOHIDQueueInterface", queue, (int)(sizeof queue / sizeof queue[0]));
}

/* IOCreatePlugInInterfaceForService(service, CFUUIDRef pluginType, CFUUIDRef interfaceType,
 *                                   IOCFPlugInInterface ***, SInt32 *score) */
static void f_IOCreatePlugInInterfaceForService(qd_t *q)
{
    if (A(0) != KEYBOARD) { RET(kIOReturnBadArgument); return; }
    make_objects(q);
    if (A(3)) qd_w32(q, A(3), plugin_obj);
    if (A(4)) qd_w32(q, A(4), 0);
    RET(kIOReturnSuccess);
}
static void f_IODestroyPlugInInterface(qd_t *q) { RET(kIOReturnSuccess); }
static void f_IOServiceAddMatchingNotification(qd_t *q) { RET(kIOReturnBadArgument); }
static void ret0(qd_t *q) { RET(0); }
/* (entry, plane, options, io_iterator_t *): nothing below anything */
static void f_no_iterator(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0); RET(kIOReturnNoDevice); }
/* (object, io_name_t className) */
static void f_object_class(qd_t *q)
{
    const char *c = A(0) == KEYBOARD ? "IOHIDDevice" : "IOService";
    if (A(1)) memcpy(qd_ptr(q, A(1)), c, strlen(c) + 1);
    RET(0);
}
/* notifications: a port and run loop source that never fire (no device comes or goes) */
static void f_IONotificationPortCreate(qd_t *q) { RET(0x494F4E50u); }
/* IORegisterForSystemPower(refcon, IONotificationPortRef *, callback, io_object_t *): no power events arrive */
static void f_IORegisterForSystemPower(qd_t *q)
{
    if (A(1)) qd_w32(q, A(1), 0x494F4E50u);
    if (A(3)) qd_w32(q, A(3), 0x494F5057u);
    RET(0x494F5043u);
}
static void f_IONotificationPortGetRunLoopSource(qd_t *q) { RET(0x494F4E53u); }
/* (port, service, interestType, callback, refCon, io_object_t *notification) */
static void f_IOServiceAddInterestNotification(qd_t *q) { if (A(5)) qd_w32(q, A(5), 0x494F4E31u); RET(0); }

__attribute__((constructor)) static void init_tables(void)
{
    for (int i = 0; i < 256; i++) mac_of_hid[i] = -1;
    for (int k = 0; k < 128; k++) if (hid_of_mac[k]) mac_of_hid[hid_of_mac[k]] = k;
}

#define X(n) { "_" #n, f_##n }
const qd_export_t qd_iokit[] = {
    X(IOMasterPort), X(IOServiceMatching), X(IOServiceGetMatchingServices), X(IOIteratorNext), X(IOIteratorReset),
    X(IOObjectRelease), X(IORegistryEntryCreateCFProperties), X(IORegistryEntryCreateCFProperty),
    X(IORegistryEntryGetParentEntry), X(IOCreatePlugInInterfaceForService), X(IODestroyPlugInInterface),
    X(IORegisterForSystemPower), { "_IODeregisterForSystemPower", ret0 }, { "_IOAllowPowerChange", ret0 },
    X(IOServiceAddMatchingNotification), X(IONotificationPortCreate), X(IONotificationPortGetRunLoopSource),
    X(IOServiceAddInterestNotification), { "_IONotificationPortDestroy", ret0 },
    { "_IOObjectConformsTo", ret0 }, { "_IOObjectRetain", ret0 },
    { "_IORegistryEntryCreateIterator", f_no_iterator }, { "_IOObjectGetClass", f_object_class },
    { "_IOBSDNameMatching", ret0 }, { "_IOIteratorIsValid", ret0 },
    { NULL, NULL },
};
