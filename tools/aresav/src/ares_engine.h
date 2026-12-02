/* ARES AV engine layer: libclamav (ClamAV 1.5.4) for QRX OS One 64.
 * One compiled signature engine per program, shared by all scanner threads (libclamav scans in
 * parallel on one engine). Paths given to this layer are AmigaDOS paths ("SYS:Apps/x"); the program
 * links nixmain.o (Unix path mode of AROS's C library), the layer converts them for libclamav. */
#ifndef ARES_ENGINE_H
#define ARES_ENGINE_H
#include <stdint.h>

#define ARES_HOME        "SYS:ARES"
#define ARES_DB_DIR      "SYS:ARES/Signatures"
#define ARES_CERTS_DIR   "SYS:ARES/Certs"
#define ARES_QUAR_DIR    "SYS:ARES/Quarantine"
#define ARES_PREFS_FILE  "SYS:ARES/ARES.prefs"
#define ARES_LOG_FILE    "SYS:ARES/ARES.log"
#define ARES_AUTOSTART   "SYS:ARES/Autostart"
#define ARES_PORT_NAME   "ARES"

typedef struct {
    int threads;          /* 0: all cores the machine gives programs */
    int archives;         /* unpack archives (ZIP, RAR-less, 7z, CAB, ...) */
    int heuristics;       /* heuristic alerts (broken executables, phishing, encrypted archives) */
    int bytecode;         /* bytecode signatures (interpreter) */
    int pua;              /* potentially unwanted applications */
    int max_file_mb;      /* larger files are skipped */
    int autostart;        /* keep the engine ready from boot (SYS:ARES/Autostart) */
    int auto_quarantine;  /* move finds to the quarantine at once */
    int lang;             /* 1 German, 2 English */
} ares_prefs;

void ares_prefs_default(ares_prefs *p);
void ares_prefs_load(ares_prefs *p);
int  ares_prefs_save(const ares_prefs *p);

/* signature databases on disk */
typedef struct { char name[32]; unsigned version, sigs; char date[40]; long long bytes; int ok; } ares_dbfile;
int ares_db_list(ares_dbfile *out, int max);        /* .cvd/.cld/.cud and own .hdb/.ndb/... files */

/* engine */
enum { ARES_ENG_NONE, ARES_ENG_LOADING, ARES_ENG_READY, ARES_ENG_FAILED };
typedef struct {
    volatile int state;
    volatile unsigned long load_done, load_total;    /* progress of loading and compiling */
    volatile int load_phase;                         /* 0 load, 1 compile */
    unsigned sigs, db_version;
    long long db_time;                               /* newest database, seconds since 1970 */
    char error[160];
    unsigned long load_ms;
} ares_engine_info;
extern ares_engine_info ares_eng;
int  ares_engine_init(void);                         /* cl_init once */
void ares_engine_load_async(const ares_prefs *p, void (*done)(void *), void *ud);   /* in a thread */
int  ares_engine_load(const ares_prefs *p);          /* blocking; 0 ok */
void ares_engine_unload(void);
const char *ares_engine_version(void);               /* "1.5.4" */
unsigned long ares_db_need_mb(void);                 /* RAM the signatures will take, estimated (MB) */
unsigned long ares_free_mb(void);                    /* free RAM (MB); ares_engine_load refuses below the need */

/* one file, blocking (the port server, the download gate): 1 found, 0 clean, -1 error */
int ares_scan_one(const char *amiga_path, char *virus, int vlen);

/* scan jobs: a walker thread lists the files, N worker threads scan them */
#define ARES_MAX_FINDS 256
typedef struct { char path[512]; char virus[128]; int quarantined; } ares_find;
typedef struct {
    volatile int running, cancel, walking;
    volatile unsigned long files_seen, files_done, errors;
    volatile unsigned long long bytes_done;
    volatile int nfinds;
    ares_find finds[ARES_MAX_FINDS];
    char current[512];                               /* a file being scanned (display only) */
    unsigned long start_ms, end_ms;
    int threads;
} ares_job;
extern ares_job ares_job_state;
/* roots: AmigaDOS paths; files or directories. Returns 0 when started. */
int  ares_job_start(const char *const *roots, int nroots, const ares_prefs *p, void (*done)(void *), void *ud);
void ares_job_cancel(void);
void ares_job_wait(void);
void ares_job_reap(void);                         /* joins the threads of a finished job */
int  ares_quick_roots(const char **roots, int max); /* the quick scan: system and programs */
int  ares_full_roots(char roots[][64], int max);    /* every mounted volume */

/* quarantine: files moved away and scrambled (XOR) so they neither run nor match again */
typedef struct { char id[40]; char path[512]; char virus[128]; long long when; long long bytes; } ares_qentry;
int ares_quarantine(const char *amiga_path, const char *virus);  /* 0 ok */
int ares_quarantine_list(ares_qentry *out, int max);
int ares_quarantine_restore(const char *id);
int ares_quarantine_delete(const char *id);

/* the host (door service 11, /qrx/netctl ares-...): signature downloads */
int ares_host_ctl(const char *a0, const char *a1, char *out, int outlen);   /* exit status, -1 no host */

/* misc */
int  ares_cores(void);
unsigned long ares_now_ms(void);
void ares_log(const char *fmt, ...);
long long ares_last_scan(char *summary, int len);    /* time and summary of the last finished scan */
void ares_to_unix(char *d, int cap, const char *amiga);
void ares_to_amiga(char *d, int cap, const char *unixp);
#endif
