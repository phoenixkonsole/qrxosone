/* Aura's inference engine: llama.cpp behind a small C interface, for the Aura window (aura/Aura.c,
 * plain AROS C) and the command line program (aura-llm.cpp).
 *
 * Everything slow (loading a model, answering) runs on the engine's own thread; the caller starts
 * it and is told through its notify callback when there is something new (new text, a state change).
 * The callback runs on the engine's thread: it should only wake the caller (exec Signal()).
 * The text of the current answer and the state are read with aura_snapshot().
 *
 * Copyright: GPL-2.0-or-later like the rest of QRX OS One's own code; llama.cpp itself is MIT. */
#ifndef AURA_ENGINE_H
#define AURA_ENGINE_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* the settings of "AI Assistant Settings" that the engine uses (Aura.prefs, aura_prefs.c) */
typedef struct aura_params {
    char model[512];          /* path of the .gguf file */
    int threads;              /* 0: all cores the machine lets this program use */
    int ctx;                  /* context in tokens (the conversation the model sees) */
    int batch;                /* tokens per step when reading a prompt */
    int max_tokens;           /* longest answer */
    float temp, top_p, min_p, repeat_penalty;
    int top_k, repeat_last_n;
    unsigned seed;            /* 0: a new one every time */
    int kv_f32;               /* KV cache in float instead of half: more memory, less conversion */
    int flash_attn;           /* 0 off, 1 on, -1 auto */
    int poll;                 /* thread pool: busy wait 0..100 between steps */
    char name[32];            /* how the assistant introduces itself ("Aura") */
    char system[2048];        /* the system prompt; %s = name */
    char knowledge[512];      /* the knowledge file (knowledge.tsv), "" for none */
    int use_knowledge;        /* give matching entries to the model with the question */
    int lang;                 /* 1 German, 2 English, 0 automatic: the language of the knowledge texts */
} aura_params;

void aura_params_default(aura_params *p);
/* the built-in system prompt: English (answers in the user's language) or German (always German) */
const char *aura_default_system(int german);

enum aura_state {
    AURA_IDLE = 0,            /* no model */
    AURA_LOADING,             /* reading the model */
    AURA_READY,               /* waiting for a question */
    AURA_THINKING,            /* reading the question (prompt) */
    AURA_ANSWERING,           /* writing the answer */
    AURA_ERROR                /* the last action failed: see error */
};

typedef struct aura_snapshot_t {
    int state;
    int progress;             /* loading: 0..1000 */
    char error[256];
    char model_desc[160];     /* "qwen2 0.5B Q4_0, 409 MB" */
    /* the last answer, as far as written; text_len grows while ANSWERING */
    size_t text_len;
    /* statistics of the last answer */
    int prompt_tokens, gen_tokens, ctx_used, ctx_size, threads;
    double prompt_ms, gen_ms;
    int context_reset;        /* the conversation was too long: it starts again after the system prompt */
    int host_door;            /* ggml's matrix products run on the host (68100EC64 board service 14) */
    char knowledge_used[96];  /* ids of the knowledge entries given with the last question */
    int knowledge_entries;    /* entries in the knowledge file */
} aura_snapshot_t;

typedef void (*aura_notify_fn)(void *user);

/* once, before anything else; notify may be NULL */
void aura_init(aura_notify_fn notify, void *user);
/* stops the thread, frees the model */
void aura_shutdown(void);

/* load a model with these settings (asynchronous); a loaded model is freed first */
int aura_load(const aura_params *p);
/* new settings that do not need a reload (sampling, system prompt): take effect with the next chat */
void aura_update_sampling(const aura_params *p);
/* forget the conversation (asynchronous, cheap) */
void aura_new_chat(void);
/* ask (asynchronous); 0 if started, -1 if busy or no model */
int aura_ask(const char *question);
/* stop the answer being written */
void aura_stop(void);

/* the state; and up to cap-1 bytes of the current answer from offset off (NUL terminated) */
void aura_snapshot(aura_snapshot_t *s);
size_t aura_text(char *buf, size_t cap, size_t off);

/* the free RAM in bytes and an estimate of what a model file needs loaded (file + KV + work) */
unsigned long aura_mem_free(void);
unsigned long aura_mem_needed(unsigned long file_bytes, int ctx);
/* how many cores the engine would use with threads = 0 */
int aura_auto_threads(void);

#ifdef __cplusplus
}
#endif
#endif
