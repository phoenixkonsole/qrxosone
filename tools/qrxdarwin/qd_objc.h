/* QRXDarwin: the Objective-C runtime (qd_objc.c) and the native Foundation/AppKit classes on top of it. */
#ifndef QD_OBJC_H
#define QD_OBJC_H

#include "qd.h"

/* a native method: "-sel" or "+sel", the HLE function (self in A(0), _cmd in A(1), arguments from A(2)) */
typedef struct { const char *sel; qd_fn fn; const char *types; } qd_objc_method_t;

/* a native class: defined on first use */
typedef struct { const char *name, *super; uint32_t isize; const qd_objc_method_t *m; } qd_objc_ncls_t;

/* one section of an image's __OBJC segment */
typedef struct { const char *name; uint32_t addr, size; } qd_objc_section_t;

void qd_objc_init(qd_t *q);
void qd_objc_map_image(qd_t *q, const qd_objc_section_t *sec, int nsec);
uint32_t qd_objc_jump_symbol(qd_t *q, const char *name);   /* objc_msgSend & co: stubs ending in bctr */

uint32_t qd_objc_sel(qd_t *q, const char *name);
uint32_t qd_objc_class(qd_t *q, const char *name);
void qd_objc_alias_class(qd_t *q, uint32_t addr, uint32_t cls);   /* addr: a copy of cls's structure */
uint32_t qd_objc_define(qd_t *q, const char *name, const char *super, uint32_t isize, const qd_objc_method_t *m);
void qd_objc_add_methods(qd_t *q, uint32_t cls, const qd_objc_method_t *m);
uint32_t qd_objc_alloc(qd_t *q, uint32_t cls, uint32_t extra);
uint32_t qd_objc_retain(qd_t *q, uint32_t o);
void qd_objc_release(qd_t *q, uint32_t o);
uint32_t qd_objc_autorelease(qd_t *q, uint32_t o);
uint32_t qd_objc_retain_count(uint32_t o);
uint32_t qd_objc_send(qd_t *q, uint32_t self, const char *sel, int n, const uint32_t *args);
uint32_t qd_objc_send0(qd_t *q, uint32_t self, const char *sel);
uint32_t qd_objc_send1(qd_t *q, uint32_t self, const char *sel, uint32_t a);
int qd_objc_responds(qd_t *q, uint32_t self, const char *sel);
int qd_objc_is_kind(qd_t *q, uint32_t o, uint32_t cls);
int qd_objc_is_object(qd_t *q, uint32_t o);
const char *qd_objc_class_name(qd_t *q, uint32_t o);
void qd_objc_throw(qd_t *q, uint32_t exc);
uint32_t qd_objc_method_types(qd_t *q, uint32_t cls, uint32_t sel);
uint32_t qd_objc_imp(qd_t *q, uint32_t cls, uint32_t sel);
uint32_t qd_objc_ivar_offset(qd_t *q, uint32_t cls, const char *name, char *type);   /* 0: none */

/* Foundation services (qd_nsservices.c) */
void qd_nsservices_init(qd_t *q);
void qd_appkit_init(qd_t *q);
uint32_t qd_ns_main_bundle(qd_t *q);
uint32_t qd_ns_date(qd_t *q, double t);
double qd_ns_date_value(qd_t *q, uint32_t o);
uint32_t qd_ns_notification(qd_t *q, uint32_t name, uint32_t obj, uint32_t info);
uint32_t qd_ns_default_center(qd_t *q);
void qd_ns_post(qd_t *q, const char *name, uint32_t object, uint32_t info);
void qd_ns_raise(qd_t *q, const char *name, const char *reason);
double qd_ns_run_timers(qd_t *q);
void qd_ns_run_once(qd_t *q, double max_wait);
const char *qd_ns_home(void);                 /* the Mac home folder (host path) */
double qd_cf_run_timers(qd_t *q, double max);  /* CFRunLoopTimers: fire what is due */
void qd_cf_run_observers(qd_t *q, uint32_t activity);   /* CFRunLoopObservers (qd_cf.c) */
void qd_nsurl_pump(qd_t *q);                  /* NSURLConnection: deliver what came in (qd_nsurl.c) */
void qd_cfhttp_pump(qd_t *q);                 /* CFReadStreamCreateForHTTPRequest streams (qd_cfnet.c) */
int qd_cfhttp_is(qd_t *q, uint32_t o);
int qd_cfhttp_dispatch(qd_t *q, const char *fn);
uint32_t qd_cf_error(qd_t *q, const char *domain, int code);
int qd_nsurl_busy(void);
const char *qd_url_text(qd_t *q, uint32_t url, char *b, size_t n);
uint32_t qd_url_from_text(qd_t *q, const char *s);
void qd_url_resolve(const char *base, const char *rel, char *out, size_t n);
extern const qd_export_t qd_nsservices[];
uint32_t qd_objc_nil_imp(void);

/* Foundation (qd_foundation.c) */
void qd_objc_foundation_init(qd_t *q);
uint32_t qd_objc_native_class(qd_t *q, const char *name);   /* a native class defined on first use, or 0 */
uint32_t qd_objc_cf_isa(qd_t *q, uint32_t tid);              /* the class of a CoreFoundation object type */
int qd_objc_cf_tid(qd_t *q, uint32_t isa);                   /* its type id, or -1 */
void qd_objc_const_string_isa(qd_t *q, uint32_t addr);       /* __CFConstantStringClassReference */

/* CoreFoundation objects underneath (qd_cf.c) */
int qd_cf_type(qd_t *q, uint32_t o);
int qd_cf_equal(qd_t *q, uint32_t a, uint32_t b);
uint32_t qd_cf_new(qd_t *q, uint32_t tid, uint32_t size);
uint32_t qd_cf_string_n(qd_t *q, const char *s, size_t n);
uint32_t qd_cf_string_len(qd_t *q, uint32_t s);
void qd_cf_string_set(qd_t *q, uint32_t o, const char *s, size_t n);
uint32_t qd_cf_array_count(qd_t *q, uint32_t a);
uint32_t qd_cf_array_get(qd_t *q, uint32_t a, uint32_t i);
void qd_cf_array_set(qd_t *q, uint32_t a, uint32_t i, uint32_t v);
void qd_cf_array_insert(qd_t *q, uint32_t a, uint32_t i, uint32_t v);
void qd_cf_array_remove(qd_t *q, uint32_t a, uint32_t i);
uint32_t qd_cf_dict_count(qd_t *q, uint32_t d);
uint32_t qd_cf_dict_key(qd_t *q, uint32_t d, uint32_t i);
uint32_t qd_cf_dict_value(qd_t *q, uint32_t d, uint32_t i);
int qd_cf_dict_find(qd_t *q, uint32_t d, uint32_t key);
void qd_cf_dict_remove_at(qd_t *q, uint32_t d, uint32_t i);
uint32_t qd_cf_data(qd_t *q, const void *bytes, uint32_t n);
uint32_t qd_cf_data_len(qd_t *q, uint32_t o);
uint32_t qd_cf_data_ptr(qd_t *q, uint32_t o);
void qd_cf_data_set(qd_t *q, uint32_t o, uint32_t ptr, uint32_t len);
uint32_t qd_cf_url(qd_t *q, const char *s, int dir);
int qd_cf_bool_value(qd_t *q, uint32_t o);
enum { QD_TID_NULL = 1, QD_TID_STRING = 7, QD_TID_DICT = 17, QD_TID_ARRAY = 18, QD_TID_DATA = 20, QD_TID_BOOLEAN = 21,
       QD_TID_NUMBER = 22, QD_TID_BUNDLE = 25, QD_TID_URL = 29, QD_TID_UUID = 31 };

/* Foundation helpers (qd_foundation.c) */
const char *qd_ns_cstr(qd_t *q, uint32_t o);          /* UTF-8 of any string object, or NULL */
uint32_t qd_ns_string(qd_t *q, const char *s);        /* a new autoreleased string */
uint32_t qd_plist_parse(qd_t *q, const uint8_t *b, size_t n);   /* XML or binary property list -> objects */
char *qd_plist_xml(qd_t *q, uint32_t o);              /* objects -> XML property list (malloc'ed) */
char *qd_format_objc(qd_t *q, const char *fmt, int first_word, uint32_t va);   /* printf with %@ (malloc'ed) */

/* keyed unarchiving (qd_nscoder.c) */
uint32_t qd_coder_current(qd_t *q, uint32_t coder);
uint32_t qd_coder_decode(qd_t *q, uint32_t coder, uint32_t v);
void qd_coder_seed(qd_t *q, uint32_t coder, const char *key, uint32_t obj);

/* AppKit (qd_appkit.c) */
extern const qd_export_t qd_appkit[];

extern const qd_export_t qd_objc[];
extern const qd_export_t qd_foundation[];

#endif
