// aura-llm: Aura's engine on the command line (QRX OS One 64 shell, and the host for tests).
//   aura-llm -m MODEL [-t THREADS] [-c CTX] [-b BATCH] [-n TOKENS] [--temp T] [--seed S] [--kv-f32]
//            [--poll N] [-s SYSTEM] [-p QUESTION ...]
// With -p it answers each question in turn (one conversation) and ends; without, it reads
// questions from the console (an empty line ends). After each answer: tokens and tokens per second.
#include "aura_engine.h"
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

static std::mutex mu;
static std::condition_variable cv;
static int events;
static void on_notify(void *) { std::lock_guard<std::mutex> l(mu); events++; cv.notify_one(); }

static aura_snapshot_t wait_change() {
    std::unique_lock<std::mutex> l(mu);
    cv.wait(l, [] { return events > 0; });
    events = 0;
    l.unlock();
    aura_snapshot_t s;
    aura_snapshot(&s);
    return s;
}

static void usage() {
    fprintf(stderr, "usage: aura-llm -m MODEL.gguf [-t THREADS] [-c CTX] [-b BATCH] [-n TOKENS] [--temp T] [--top-k K]\n"
                    "                [--top-p P] [--min-p P] [--repeat-penalty R] [--seed S] [--kv-f32] [--fa]\n"
                    "                [--poll N] [-s SYSTEM | --de | --en] [-k KNOWLEDGE.tsv]\n"
                    "                [--no-knowledge] [-p QUESTION ...]\n");
}

// one answer: prints the text as it grows, then the statistics; false if it failed
static bool answer(const std::string & q) {
    { std::lock_guard<std::mutex> l(mu); events = 0; }
    if (aura_ask(q.c_str()) != 0) { fprintf(stderr, "busy\n"); return false; }
    size_t shown = 0;
    bool started = false;
    for (;;) {
        aura_snapshot_t s = wait_change();
        if (s.state == AURA_THINKING || s.state == AURA_ANSWERING) started = true;
        if (!started) continue;         // still the state before this question
        char buf[1024];
        size_t n;
        while ((n = aura_text(buf, sizeof buf, shown)) > 0) { fputs(buf, stdout); shown += n; }
        fflush(stdout);
        if (s.state == AURA_ERROR) { fprintf(stderr, "\nerror: %s\n", s.error); return false; }
        if (started && s.state == AURA_READY) {
            printf("\n");
            if (s.knowledge_used[0]) fprintf(stderr, "[knowledge: %s]\n", s.knowledge_used);
            fprintf(stderr, "[prompt %d tokens %.1f s (%.2f t/s), answer %d tokens %.1f s (%.2f t/s), context %d/%d, %d threads%s]\n",
                    s.prompt_tokens, s.prompt_ms / 1000, s.prompt_ms > 0 ? s.prompt_tokens * 1000.0 / s.prompt_ms : 0,
                    s.gen_tokens, s.gen_ms / 1000, s.gen_ms > 0 ? s.gen_tokens * 1000.0 / s.gen_ms : 0,
                    s.ctx_used, s.ctx_size, s.threads, s.context_reset ? ", context started again" : "");
            return true;
        }
    }
}

#if defined(__AROS__)
extern "C" void qrx_bt_anchor(void);   // libqrxaroscompat: gives the load base to tools/armithlon/ec64prof.py
#endif

int main(int argc, char ** argv) {
#if defined(__AROS__)
    if (getenv("QRX_PROFILE_ANCHOR")) printf("QRXBT anchor %lx\n", (unsigned long)(uintptr_t)&qrx_bt_anchor);
#endif
    aura_params p;
    aura_params_default(&p);
    std::vector<std::string> prompts;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> const char * { if (i + 1 >= argc) { usage(); exit(2); } return argv[++i]; };
        if (a == "-m") snprintf(p.model, sizeof p.model, "%s", next());
        else if (a == "-t") p.threads = atoi(next());
        else if (a == "-c") p.ctx = atoi(next());
        else if (a == "-b") p.batch = atoi(next());
        else if (a == "-n") p.max_tokens = atoi(next());
        else if (a == "--temp") p.temp = (float)atof(next());
        else if (a == "--top-k") p.top_k = atoi(next());
        else if (a == "--top-p") p.top_p = (float)atof(next());
        else if (a == "--min-p") p.min_p = (float)atof(next());
        else if (a == "--repeat-penalty") p.repeat_penalty = (float)atof(next());
        else if (a == "--seed") p.seed = (unsigned)strtoul(next(), nullptr, 10);
        else if (a == "--kv-f32") p.kv_f32 = 1;
        else if (a == "--fa") p.flash_attn = 1;
        else if (a == "--poll") p.poll = atoi(next());
        else if (a == "-s") snprintf(p.system, sizeof p.system, "%s", next());
        else if (a == "--de") snprintf(p.system, sizeof p.system, "%s", aura_default_system(1));   // Aura's German prompt
        else if (a == "--en") { snprintf(p.system, sizeof p.system, "%s", aura_default_system(0)); p.lang = 2; }
        else if (a == "-k") snprintf(p.knowledge, sizeof p.knowledge, "%s", next());           // knowledge.tsv
        else if (a == "--no-knowledge") p.use_knowledge = 0;
        else if (a == "-p") prompts.push_back(next());
        else { usage(); return 2; }
    }
    if (!p.model[0]) { usage(); return 2; }

    aura_init(on_notify, nullptr);
    aura_load(&p);
    for (;;) {
        aura_snapshot_t s = wait_change();
        if (s.state == AURA_ERROR) { fprintf(stderr, "error: %s\n", s.error); aura_shutdown(); return 1; }
        if (s.state == AURA_READY) {
            fprintf(stderr, "[%s, context %d, %d threads%s, %d knowledge entries]\n", s.model_desc, s.ctx_size, s.threads,
                    s.host_door ? ", matrix products on the host" : "", s.knowledge_entries);
            break;
        }
    }
    int rc = 0;
    if (!prompts.empty()) {
        for (auto & q : prompts) {
            printf("> %s\n", q.c_str());
            if (!answer(q)) { rc = 1; break; }
        }
    } else {
        std::string line;
        for (;;) {
            printf("> ");
            fflush(stdout);
            if (!std::getline(std::cin, line) || line.empty()) break;
            if (!answer(line)) { rc = 1; break; }
        }
    }
    aura_shutdown();
    return rc;
}
