/* Aura's settings (AI Assistant Settings) and its models: the prefs file, the catalog, the models
 * on disk, free space and RAM, and the downloads through the host (door service 11). */
#ifndef AURA_PREFS_H
#define AURA_PREFS_H
#include "aura_engine.h"

#define AURA_DIR "SYS:Aura"
#define AURA_MODELS_DIR "SYS:Aura/Models"
#define AURA_PREFS_FILE "SYS:Aura/Aura.prefs"
#define AURA_CATALOG_FILE "SYS:Aura/models.tsv"
#define AURA_KNOWLEDGE_FILE "SYS:Aura/knowledge.tsv"

typedef struct aura_prefs {
    aura_params p;            /* what the engine uses */
    int lang;                 /* 0 automatic (from the question), 1 German, 2 English: interface and answers */
    int autoload;             /* load the chosen model when Aura starts */
} aura_prefs;

void prefs_default(aura_prefs *ap);
int prefs_load(aura_prefs *ap);           /* 0 if read */
int prefs_save(const aura_prefs *ap);     /* 0 if written */
/* the system prompt the engine gets: the user's, with the language rule of `lang` */
void prefs_engine_params(const aura_prefs *ap, aura_params *out);
void prefs_match_language(aura_prefs *ap);    /* the built-in prompt in the chosen language */

/* the model catalog (SYS:Aura/models.tsv, or the host's when it has one) */
#define MAX_MODELS 24
typedef struct aura_model {
    char id[44], name[48], params[12], quant[12], file[96], license[48], lang[12], desc_de[160], desc_en[160];
    unsigned long bytes;
    char state[12];           /* get, installed, loading, failed (from the host), or "local" */
    unsigned long done, total;
    char msg[64];
} aura_model;
extern aura_model models[MAX_MODELS];
extern int nmodels;
extern int host_ok;           /* the host's download service answers */

void models_load(void);       /* the catalog: from the host, else the local file; plus .gguf files on disk */
int models_poll(int i);       /* refresh a loading model's state from the host; 1 if it finished */
int models_any_loading(void);
/* start a download: 0 started; -1 no host; -2 not enough space (need/free filled in, bytes) */
int models_get(int i, unsigned long *need, unsigned long *free_b, char *msg, int msglen);
int models_remove(int i);
int model_installed(const aura_model *m);
void model_path(const aura_model *m, char *buf, int len);

/* free bytes in the models folder (the guest's view of it); 0 if unknown */
unsigned long models_dir_free(void);
/* RAM: total and free in bytes */
unsigned long ram_total(void);
unsigned long ram_free(void);

/* local .gguf files that are not in the catalog */
#define MAX_LOCAL 16
extern char local_files[MAX_LOCAL][96];
extern int nlocal;

/* the host's door service 11: argument strings, the answer in out; exit status or -1 */
int host_ctl(const char *a0, const char *a1, char *out, int outlen);
#endif
